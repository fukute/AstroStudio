#include "polar/PolarAlign.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "algo/Registration.hpp"
#include "polar/PoleCatalog.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace polar {

using sky::Vec3;
using sky::kDeg;

namespace {

constexpr double kArcsec = 206264.80624709636;  // arcseconds per radian
constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxChance = -12;  // log10: the most a solution may be due to chance (see chanceLog10)

// the tangent plane's axes at (ra0, dec0): east, north
void basis(double ra0, double dec0, Vec3& c, Vec3& e, Vec3& n) {
    const double a = ra0 * kDeg, d = dec0 * kDeg;
    c = {std::cos(d) * std::cos(a), std::cos(d) * std::sin(a), std::sin(d)};
    e = {-std::sin(a), std::cos(a), 0};
    n = {-std::sin(d) * std::cos(a), -std::sin(d) * std::sin(a), std::cos(d)};
}

bool project(const Vec3& v, const Vec3& c, const Vec3& e, const Vec3& n, double& xi, double& eta) {
    const double z = sky::dot(v, c);
    if (z <= 1e-6) return false;
    xi = sky::dot(v, e) / z;
    eta = sky::dot(v, n) / z;
    return true;
}

// the apparent places of the pole catalogue (recomputed when the time moves on by a few minutes)
struct CatStar {
    Vec3 v;
    float mag;
    int hip;
};
struct Catalog {
    double jd = 0;
    std::vector<CatStar> stars;
};

std::shared_ptr<const Catalog> catalogAt(double jd) {
    static std::mutex m;
    static std::shared_ptr<const Catalog> cached;
    std::lock_guard<std::mutex> g(m);
    if (cached && std::fabs(cached->jd - jd) < 0.002) return cached;
    auto c = std::make_shared<Catalog>();
    c->jd = jd;
    size_t n = 0;
    const CatalogStar* s = poleStars(n);
    c->stars.reserve(n);
    for (size_t i = 0; i < n; ++i) c->stars.push_back({sky::apparent(sky::fromRaDec(s[i].ra, s[i].dec), jd), s[i].mag, s[i].hip});
    cached = c;
    return cached;
}

const std::unordered_map<int, std::string>& names() {
    static const std::unordered_map<int, std::string> map = [] {
        std::unordered_map<int, std::string> m;
        size_t n = 0;
        const NamedStar* s = poleStarNames(n);
        for (size_t i = 0; i < n; ++i) {
            if (s[i].name && *s[i].name) m[s[i].hip] = s[i].name;
            else if (s[i].desig && (static_cast<unsigned char>(s[i].desig[0]) >= 0x80)) m[s[i].hip] = s[i].desig;  // Greek
        }
        return m;
    }();
    return map;
}

// least squares (ξ, η) = m · (x, y, 1)
bool fitAffine(const std::vector<std::array<double, 4>>& p, double m[6]) {
    if (p.size() < 4) return false;
    double mx = 0, my = 0;
    for (const auto& q : p) { mx += q[0]; my += q[1]; }
    mx /= p.size();
    my /= p.size();
    double sxx = 0, sxy = 0, syy = 0, sx1 = 0, sy1 = 0, sx2 = 0, sy2 = 0, s1 = 0, s2 = 0;
    for (const auto& q : p) {
        const double x = q[0] - mx, y = q[1] - my;
        sxx += x * x; sxy += x * y; syy += y * y;
        sx1 += x * q[2]; sy1 += y * q[2]; s1 += q[2];
        sx2 += x * q[3]; sy2 += y * q[3]; s2 += q[3];
    }
    const double det = sxx * syy - sxy * sxy;
    if (std::fabs(det) < 1e-12) return false;
    const double a = (sx1 * syy - sy1 * sxy) / det, b = (sy1 * sxx - sx1 * sxy) / det;
    const double d = (sx2 * syy - sy2 * sxy) / det, e = (sy2 * sxx - sx2 * sxy) / det;
    const double n = double(p.size());
    m[0] = a; m[1] = b; m[2] = s1 / n - a * mx - b * my;
    m[3] = d; m[4] = e; m[5] = s2 / n - d * mx - e * my;
    return true;
}

// a solution improved with every catalogue star in the field: matched to the nearest detected star, fitted again
// about the field's centre
bool refine(const StarField& field, const Catalog& cat, Wcs& w, double tolerance, int& matched, double& rms,
            int& inFrame, std::vector<SolvedStar>* out) {
    const double W = w.width, H = w.height;
    // a grid of the detected stars
    const double cell = std::max(8.0, tolerance * 2);
    const int gw = int(W / cell) + 3, gh = int(H / cell) + 3;
    std::vector<std::vector<int>> grid(size_t(gw) * gh);
    auto gi = [&](double x, double y) {
        const int ix = std::min(gw - 1, std::max(0, int(x / cell) + 1)), iy = std::min(gh - 1, std::max(0, int(y / cell) + 1));
        return size_t(iy) * gw + ix;
    };
    for (size_t i = 0; i < field.stars.size(); ++i) grid[gi(field.stars[i].x, field.stars[i].y)].push_back(int(i));

    for (int iter = 0; iter < 4; ++iter) {
        Vec3 centre;
        if (!w.toSky(W / 2, H / 2, centre)) return false;
        const double radius = std::atan(std::hypot(W, H) / 2 * w.scale() / kArcsec) * 1.1;
        const double cosR = std::cos(std::max(radius, 0.2 * kDeg));
        double ra0, dec0;
        sky::toRaDec(centre, ra0, dec0);
        Vec3 c, e, n;
        basis(ra0, dec0, c, e, n);
        const double tol = iter == 0 ? tolerance * 1.6 : tolerance;
        std::vector<int> owner(field.stars.size(), -1);
        std::vector<double> best(field.stars.size(), 1e30);
        inFrame = 0;
        for (size_t k = 0; k < cat.stars.size(); ++k) {
            const CatStar& s = cat.stars[k];
            if (sky::dot(s.v, centre) < cosR) continue;
            double x, y;
            if (!w.toPixel(s.v, x, y) || x < -tol || y < -tol || x > W + tol || y > H + tol) continue;
            if (x >= 4 && y >= 4 && x < W - 4 && y < H - 4) ++inFrame;
            const int cx = int(x / cell) + 1, cy = int(y / cell) + 1;
            int bj = -1;
            double bd = tol;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int ix = cx + dx, iy = cy + dy;
                    if (ix < 0 || iy < 0 || ix >= gw || iy >= gh) continue;
                    for (int j : grid[size_t(iy) * gw + ix]) {
                        const double d = std::hypot(field.stars[j].x - x, field.stars[j].y - y);
                        if (d < bd) { bd = d; bj = j; }
                    }
                }
            if (bj >= 0 && bd < best[bj]) { best[bj] = bd; owner[bj] = int(k); }
        }
        std::vector<std::array<double, 4>> pairs;
        std::vector<std::pair<int, int>> ids;
        for (size_t j = 0; j < owner.size(); ++j) {
            if (owner[j] < 0) continue;
            double xi, eta;
            if (!project(cat.stars[owner[j]].v, c, e, n, xi, eta)) continue;
            pairs.push_back({field.stars[j].x, field.stars[j].y, xi, eta});
            ids.emplace_back(int(j), owner[j]);
        }
        if (pairs.size() < 5) return false;
        Wcs nw = w;
        nw.ra0 = ra0;
        nw.dec0 = dec0;
        if (!fitAffine(pairs, nw.m)) return false;
        nw.valid = true;
        // residuals; the worst (> 3 rms) left out once
        double se = 0;
        std::vector<double> r(pairs.size());
        for (size_t i = 0; i < pairs.size(); ++i) {
            double x, y;
            nw.toPixel(cat.stars[ids[i].second].v, x, y);
            r[i] = std::hypot(x - pairs[i][0], y - pairs[i][1]);
            se += r[i] * r[i];
        }
        double rr = std::sqrt(se / pairs.size());
        if (pairs.size() > 10) {
            std::vector<std::array<double, 4>> keep;
            std::vector<std::pair<int, int>> keepIds;
            for (size_t i = 0; i < pairs.size(); ++i)
                if (r[i] < std::max(1.0, 3 * rr)) { keep.push_back(pairs[i]); keepIds.push_back(ids[i]); }
            if (keep.size() >= 5 && keep.size() < pairs.size() && fitAffine(keep, nw.m)) {
                pairs.swap(keep);
                ids.swap(keepIds);
                se = 0;
                for (size_t i = 0; i < pairs.size(); ++i) {
                    double x, y;
                    nw.toPixel(cat.stars[ids[i].second].v, x, y);
                    se += std::pow(std::hypot(x - pairs[i][0], y - pairs[i][1]), 2);
                }
                rr = std::sqrt(se / pairs.size());
            }
        }
        w = nw;
        matched = int(pairs.size());
        rms = rr;
        if (iter == 3 && out) {
            out->clear();
            const auto& nm = names();
            for (const auto& id : ids) {
                const CatStar& s = cat.stars[id.second];
                SolvedStar o;
                o.x = field.stars[id.first].x;
                o.y = field.stars[id.first].y;
                sky::toRaDec(s.v, o.ra, o.dec);
                o.mag = s.mag;
                o.hip = s.hip;
                auto it = nm.find(s.hip);
                if (it != nm.end()) o.name = it->second;
                out->push_back(o);
            }
            std::sort(out->begin(), out->end(), [](const SolvedStar& a, const SolvedStar& b) { return a.mag < b.mag; });
        }
    }
    return true;
}

// a first solution from a pattern match: catalogue plane (x = ±ξ f, y = η f about the centre c) -> image
Wcs fromMatch(const Transform2D& t, double ra0, double dec0, double f, bool flip, int width, int height) {
    // image -> catalogue plane: the inverse; then ξ = ±u / f, η = v / f
    const Transform2D inv = t.inverse();
    Wcs w;
    w.valid = true;
    w.ra0 = ra0;
    w.dec0 = dec0;
    w.width = width;
    w.height = height;
    const double s = flip ? -1.0 : 1.0;
    w.m[0] = s * inv.a / f; w.m[1] = s * inv.b / f; w.m[2] = s * inv.c / f;
    w.m[3] = inv.d / f;     w.m[4] = inv.e / f;     w.m[5] = inv.f / f;
    return w;
}

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// log10 of the probability that `matched` or more of `n` catalogue stars find a detected star within `radius`
// pixels by chance, when `detected` stars are scattered at random over the picture (binomial tail)
double binomialTail(int n, int matched, int detected, double radius, double width, double height) {
    if (matched <= 0) return 0;
    n = std::max(n, matched);
    const double density = detected / std::max(1.0, width * height);
    const double p = std::min(1 - 1e-12, std::max(1e-12, 1 - std::exp(-density * kPi * radius * radius)));
    const double lp = std::log(p), lq = std::log1p(-p), ln = std::lgamma(n + 1.0);
    double top = -1e300, sum = 0;
    std::vector<double> terms;
    for (int k = matched; k <= n; ++k) {
        terms.push_back(ln - std::lgamma(k + 1.0) - std::lgamma(n - k + 1.0) + k * lp + (n - k) * lq);
        top = std::max(top, terms.back());
    }
    for (double t : terms) sum += std::exp(t - top);
    return (top + std::log(sum)) / std::log(10.0);
}

// How likely a solution is to be chance (log10): random stars (a field away from the pole, a wrong scale) also
// find catalogue stars within the tolerance, the more the denser they are. Counted within the tolerance, half
// and a quarter of it (a true solution has its matches close; the most telling count is used, paying for the
// three tries); the residuals are widened for the 6 parameters the fit took from the matches themselves.
double chanceLog10(const Wcs& w, const std::vector<SolvedStar>& stars, int inFrame, int detected, double tolerance) {
    const int m = int(stars.size());
    if (m < 4) return 0;
    const double widen = std::sqrt(double(m) / (m - 3));
    std::vector<double> d;
    for (const SolvedStar& s : stars) {
        double x, y;
        d.push_back(w.toPixel(s.ra, s.dec, x, y) ? std::hypot(x - s.x, y - s.y) * widen : 1e30);
    }
    double best = 0;
    for (double f : {1.0, 0.5, 0.25}) {
        const double r = std::max(1.0, tolerance * f);
        const int k = int(std::count_if(d.begin(), d.end(), [&](double v) { return v <= r; }));
        best = std::min(best, binomialTail(inFrame, k, detected, r, w.width, w.height));
    }
    return best + std::log10(3.0);
}

}  // namespace

// ---- the solution -----------------------------------------------------------------------------------------

bool Wcs::toSky(double x, double y, Vec3& v) const {
    if (!valid) return false;
    Vec3 c, e, n;
    basis(ra0, dec0, c, e, n);
    const double xi = m[0] * x + m[1] * y + m[2], eta = m[3] * x + m[4] * y + m[5];
    v = sky::normalize(c + e * xi + n * eta);
    return true;
}

bool Wcs::toSky(double x, double y, double& ra, double& dec) const {
    Vec3 v;
    if (!toSky(x, y, v)) return false;
    sky::toRaDec(v, ra, dec);
    return true;
}

bool Wcs::toPixel(const Vec3& v, double& x, double& y) const {
    if (!valid) return false;
    Vec3 c, e, n;
    basis(ra0, dec0, c, e, n);
    double xi, eta;
    if (!project(v, c, e, n, xi, eta)) return false;
    const double det = m[0] * m[4] - m[1] * m[3];
    if (std::fabs(det) < 1e-30) return false;
    const double u = xi - m[2], w = eta - m[5];
    x = (m[4] * u - m[1] * w) / det;
    y = (-m[3] * u + m[0] * w) / det;
    return true;
}

bool Wcs::toPixel(double ra, double dec, double& x, double& y) const { return toPixel(sky::fromRaDec(ra, dec), x, y); }

double Wcs::scale() const { return std::sqrt(std::fabs(m[0] * m[4] - m[1] * m[3])) * kArcsec; }

bool Wcs::mirrored() const {
    // the image (x right, y down) as the sky is seen: north up, east to the left (ξ = -x, η = -y: det > 0)
    return (m[0] * m[4] - m[1] * m[3]) < 0;
}

double Wcs::rotation() const {
    // the image's up (-y) in standard coordinates: (-m1, -m4); position angle from north through east
    return std::fmod(std::atan2(-m[1], -m[4]) / kDeg + 360.0, 360.0);
}

// ---- plate solving ------------------------------------------------------------------------------------------

SolveResult solve(const StarField& field, int width, int height, const SolveOptions& o) {
    const double t0 = now();
    SolveResult res;
    res.detected = int(field.stars.size());
    if (field.stars.size() < 6) {
        res.message = tr("星が少なすぎます（") + std::to_string(field.stars.size()) + tr(" 個）。露出・ゲインを上げるか、ピントを確認してください");
        return res;
    }
    const double jd = sky::julianDate(o.unixTime);
    const auto cat = catalogAt(jd);
    const bool north = o.latitude >= 0;
    const double tolerance = std::max(2.5, 0.0035 * std::max(width, height));
    auto finish = [&](Wcs w, bool hint) {
        int matched = 0, inFrame = 0;
        double rms = 0;
        std::vector<SolvedStar> stars;
        if (!refine(field, *cat, w, tolerance, matched, rms, inFrame, &stars)) return false;
        const double chance = chanceLog10(w, stars, inFrame, int(field.stars.size()), tolerance);
        if (std::getenv("ASTRO_POLAR_DEBUG"))
            std::fprintf(stderr, "candidate: matched %d of %d expected, detected %zu, rms %.2f (tol %.2f), chance 1e%.1f, fov %.2f\n",
                         matched, inFrame, field.stars.size(), rms, tolerance, chance, width * w.scale() / 3600.0);
        // enough stars, or (a narrow field: few catalogue stars) most of those that should be there, closely;
        // and far beyond chance (random fields reach 1e-7 at the most, true solutions 1e-20 or less)
        const bool enough = matched >= 8 && rms <= tolerance;
        const bool few = matched >= 5 && matched >= 0.6 * inFrame && rms <= 0.5 * tolerance;
        if ((!enough && !few) || chance > kMaxChance) return false;
        res.ok = true;
        res.wcs = w;
        res.matched = matched;
        res.expected = inFrame;
        res.chance = chance;
        res.rms = rms;
        res.fromHint = hint;
        res.stars = std::move(stars);
        res.fov = width * w.scale() / 3600.0;
        w.toSky(width / 2.0, height / 2.0, res.centerRa, res.centerDec);
        return true;
    };

    // live: the last solution first
    if (o.hint && o.hint->valid && o.hint->width == width && o.hint->height == height) {
        if (finish(*o.hint, true)) {
            res.seconds = now() - t0;
            return res;
        }
    }

    // the brightest detected stars (the pattern)
    StarField img;
    img.width = width;
    img.height = height;
    for (size_t i = 0; i < field.stars.size() && img.stars.size() < 80; ++i) img.stars.push_back(field.stars[i]);

    std::vector<double> fovs;
    if (o.fov > 0) fovs = {o.fov};
    else fovs = {11, 7, 16, 4.5, 24, 2.8, 1.6};
    int bestInliers = 0;
    for (double fov : fovs) {
        const double f = (width / 2.0) / std::tan(fov * kDeg / 2);
        const double window = std::atan(std::hypot(width, height) / 2 / f);  // radians
        double radius = o.searchRadius > 0 ? o.searchRadius * kDeg : std::min(15 * kDeg, std::max(4 * kDeg, 20 * kDeg - window));
        radius = std::min(radius, 20 * kDeg);
        const double step = std::max(0.25 * kDeg, window * 0.7);
        // field centres about the pole, nearest first
        std::vector<std::pair<double, Vec3>> centres;
        const int nr = int(std::ceil(radius / step));
        Vec3 pc, pe, pn;
        basis(0, north ? 90 : -90, pc, pe, pn);
        for (int iy = -nr; iy <= nr; ++iy)
            for (int ix = -nr; ix <= nr; ++ix) {
                const double xi = ix * step, eta = iy * step;
                const double r = std::hypot(xi, eta);
                if (r > radius + 1e-9) continue;
                centres.emplace_back(r, sky::normalize(pc + pe * std::tan(xi) + pn * std::tan(eta)));
            }
        std::sort(centres.begin(), centres.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        // the catalogue window covers the whole picture from any centre of the grid
        const double cosW = std::cos(window * 1.02 + step * 0.72);
        for (const auto& cc : centres) {
            double ra0, dec0;
            sky::toRaDec(cc.second, ra0, dec0);
            Vec3 c, e, n;
            basis(ra0, dec0, c, e, n);
            // the brightest catalogue stars in the window
            StarField ref[2];
            for (const CatStar& s : cat->stars) {
                if (sky::dot(s.v, c) < cosW) continue;
                double xi, eta;
                if (!project(s.v, c, e, n, xi, eta)) continue;
                Star st;
                st.flux = std::pow(10.0, -0.4 * s.mag);
                st.y = eta * f;
                st.x = xi * f;
                ref[0].stars.push_back(st);
                st.x = -xi * f;
                ref[1].stars.push_back(st);
                if (ref[0].stars.size() >= 80) break;  // (the catalogue is sorted by brightness)
            }
            if (ref[0].stars.size() < 6) continue;
            // the brightest detected stars, about as many as the catalogue has here (a narrow field: a few
            // catalogue stars among many fainter ones that are not in it)
            const double cover = (double(width) * height / (f * f)) / (kPi * std::pow(window * 1.02 + step * 0.72, 2));
            const size_t want = std::max<size_t>(12, size_t(std::ceil(2.5 * ref[0].stars.size() * std::min(1.0, cover))));
            StarField few;
            if (want < img.stars.size()) {
                few.width = width;
                few.height = height;
                few.stars.assign(img.stars.begin(), img.stars.begin() + long(want));
            }
            const StarField& pattern = want < img.stars.size() ? few : img;
            for (int flip = 0; flip < 2; ++flip) {
                const MatchResult mr = matchStars(ref[flip], pattern, TransformModel::Similarity, tolerance * 1.5, 60);
                if (!mr.ok || mr.inliers < 6) continue;
                const double sc = mr.transform.scale();
                if (sc < 0.55 || sc > 1.8) continue;
                bestInliers = std::max(bestInliers, mr.inliers);
                if (finish(fromMatch(mr.transform, ra0, dec0, f, flip != 0, width, height), false)) {
                    res.seconds = now() - t0;
                    return res;
                }
            }
        }
    }
    res.seconds = now() - t0;
    res.message = bestInliers > 0 ? tr("星の並びが星表と一致しません（候補 ") + std::to_string(bestInliers) + tr(" 個）。写る範囲（画角）を指定すると見つかりやすくなります")
                                  : tr("天の極の近くの星と一致しません。極の方向を向いているか、写る範囲（画角）が合っているか確認してください");
    return res;
}

SolveResult solve(const Image& img, const SolveOptions& o, StarField* detected) {
    StarDetectParams p;
    p.maxStars = std::max(30, o.maxStars);
    p.sigma = 5.0;
    p.maxFwhm = 30.0;
    const StarField f = detectStars(img, p);
    if (detected) *detected = f;
    return solve(f, img.width, img.height, o);
}

// ---- the RA axis --------------------------------------------------------------------------------------------

bool axisPixel(const Wcs& a, const Wcs& b, double& x, double& y, double& angle) {
    if (!a.valid || !b.valid) return false;
    // G: a pixel of the first frame -> the pixel of the second frame that sees the same place
    auto G = [&](double px, double py, double& qx, double& qy) {
        Vec3 v;
        return a.toSky(px, py, v) && b.toPixel(v, qx, qy);
    };
    double px = a.width / 2.0, py = a.height / 2.0;
    const double h = std::max(4.0, a.width * 0.01);
    bool converged = false;
    for (int it = 0; it < 60; ++it) {
        double gx, gy, gx1, gy1, gx2, gy2;
        if (!G(px, py, gx, gy) || !G(px + h, py, gx1, gy1) || !G(px, py + h, gx2, gy2)) return false;
        // J - I, J = dG/dp
        const double j00 = (gx1 - gx) / h - 1, j01 = (gx2 - gx) / h, j10 = (gy1 - gy) / h, j11 = (gy2 - gy) / h - 1;
        const double det = j00 * j11 - j01 * j10;
        if (std::fabs(det) < 1e-10) return false;  // (not turned)
        const double fx = gx - px, fy = gy - py;
        double dx = -(j11 * fx - j01 * fy) / det, dy = -(-j10 * fx + j00 * fy) / det;
        // damped far from the start
        const double lim = std::max(a.width, a.height) * 2.0;
        const double len = std::hypot(dx, dy);
        if (len > lim) { dx *= lim / len; dy *= lim / len; }
        px += dx;
        py += dy;
        if (std::hypot(px - a.width / 2.0, py - a.height / 2.0) > 50.0 * std::max(a.width, a.height)) return false;
        if (len < 1e-4) { converged = true; break; }
    }
    if (!converged) return false;
    x = px;
    y = py;
    // how far it was turned: a pixel off the axis, before and after
    const double r = std::max(a.width, a.height) * 0.25;
    double qx, qy;
    if (!G(px + r, py, qx, qy)) return false;
    angle = std::atan2(qy - py, qx - px) / kDeg;
    return true;
}

// ---- the error of the axis ----------------------------------------------------------------------------------

void poleTarget(double unixTime, double latitude, double longitude, bool refraction, double& ra, double& dec) {
    const bool north = latitude >= 0;
    if (!refraction) {
        ra = 0;
        dec = north ? 90 : -90;
        return;
    }
    // the mount's axis on the true pole sees the place R lower (refraction lifts it into view)
    const double alt = std::fabs(latitude);
    const double lowered = alt - sky::refraction(alt) / 60.0;
    double ha, d;
    sky::toEquatorial(lowered, north ? 0.0 : 180.0, latitude, ha, d);
    const double lst = sky::lst(sky::julianDate(unixTime), longitude);
    ra = std::fmod(lst - ha + 720.0, 360.0);
    dec = d;
}

PolarError polarError(const Wcs& w, double axisX, double axisY, double unixTime, double latitude, double longitude,
                      bool refraction) {
    PolarError r;
    Vec3 a;
    if (!w.toSky(axisX, axisY, a)) return r;
    sky::toRaDec(a, r.axisRa, r.axisDec);
    poleTarget(unixTime, latitude, longitude, refraction, r.targetRa, r.targetDec);
    const double lst = sky::lst(sky::julianDate(unixTime), longitude);
    double altA, azA, altT, azT;
    sky::toHorizontal(lst - r.axisRa, r.axisDec, latitude, altA, azA);
    sky::toHorizontal(lst - r.targetRa, r.targetDec, latitude, altT, azT);
    double daz = azA - azT;
    while (daz > 180) daz -= 360;
    while (daz < -180) daz += 360;
    r.alt = (altA - altT) * 60.0;
    r.az = daz * std::cos(altT * kDeg) * 60.0;
    r.total = std::acos(std::min(1.0, std::max(-1.0, sky::dot(a, sky::fromRaDec(r.targetRa, r.targetDec))))) / kDeg * 60.0;
    r.refraction = sky::refraction(std::fabs(latitude));
    auto inImage = [&](double x, double y) { return x >= 0 && y >= 0 && x < w.width && y < w.height; };
    if (w.toPixel(r.targetRa, r.targetDec, r.targetX, r.targetY)) r.targetVisible = inImage(r.targetX, r.targetY);
    if (w.toPixel(0, latitude >= 0 ? 90 : -90, r.poleX, r.poleY)) r.poleVisible = inImage(r.poleX, r.poleY);
    // the image's directions of altitude and azimuth at the axis pixel
    auto direction = [&](double dAlt, double dAz, double& ux, double& uy) {
        double ha, dec, x, y;
        sky::toEquatorial(altA + dAlt, azA + dAz / std::max(0.05, std::cos(altA * kDeg)), latitude, ha, dec);
        if (!w.toPixel(lst - ha, dec, x, y)) return;
        const double l = std::hypot(x - axisX, y - axisY);
        if (l > 1e-9) { ux = (x - axisX) / l; uy = (y - axisY) / l; }
    };
    direction(0.1, 0, r.upX, r.upY);
    direction(0, 0.1, r.eastX, r.eastY);
    r.ok = true;
    return r;
}

// ---- drift --------------------------------------------------------------------------------------------------

namespace {
Vec3 neu(double alt, double az) {
    const double a = alt * kDeg, z = az * kDeg;
    return {std::cos(a) * std::cos(z), std::cos(a) * std::sin(z), std::sin(a)};
}

// the declination drift (radians per second) for an axis error (arcminutes)
double decDrift(double ha, double dec, double latitude, double eAlt, double eAz) {
    const bool north = latitude >= 0;
    const Vec3 Pn = neu(latitude, 0);  // the north celestial pole (below the horizon in the south)
    const double alt = std::fabs(latitude) + eAlt / 60.0;
    const Vec3 A = neu(alt, (north ? 0.0 : 180.0) + (eAz / 60.0) / std::max(0.05, std::cos(alt * kDeg)));
    const Vec3 n = north ? A : A * -1.0;  // the mount's axis on the north side
    // the sky turns +Ω about the north pole (north, east, up is right-handed), the telescope about its axis
    const Vec3 w = (Pn - n) * sky::kSiderealRate;  // the star's turn relative to the telescope
    double sAlt, sAz;
    sky::toHorizontal(ha, dec, latitude, sAlt, sAz);
    const Vec3 s = neu(sAlt, sAz);
    const Vec3 v = sky::cross(w, s);
    const Vec3 toNorth = sky::normalize(Pn - s * sky::dot(s, Pn));
    return sky::dot(v, toNorth);
}
}  // namespace

void driftCoefficients(double ha, double dec, double latitude, double& kAlt, double& kAz) {
    const double e = 10.0;  // arcminutes (linear for small errors)
    const double k = kArcsec * 60.0 / e;
    kAlt = decDrift(ha, dec, latitude, e, 0) * k;
    kAz = decDrift(ha, dec, latitude, 0, e) * k;
}

double driftRefraction(double ha, double dec, double latitude) {
    // the declination where the star is seen (lifted toward the zenith), a minute before and after
    auto seen = [&](double h) {
        double alt, az, h2, d2;
        sky::toHorizontal(h, dec, latitude, alt, az);
        if (alt < -0.5) return dec;
        sky::toEquatorial(alt + sky::refraction(alt) / 60.0, az, latitude, h2, d2);
        return d2;
    };
    const double dh = sky::kSiderealRate * 60.0 / kDeg;  // degrees of hour angle per minute
    return (seen(ha + dh) - seen(ha - dh)) / 2.0 * 3600.0;
}

}  // namespace polar
}  // namespace astro
