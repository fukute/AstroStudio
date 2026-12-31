#include "algo/StarDetect.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>

#include "core/Parallel.hpp"
#include "core/Stats.hpp"

namespace astro {
namespace {

// The k-th smallest value (as std::nth_element gives it), for large planes: counted in classes by all cores, then only
// the class with the k-th one is looked through.
// below: the one before it.
float kthOfMany(const std::vector<float>& v, size_t k, float* below) {
    const int parts = 64;
    const size_t n = v.size(), step = (n + parts - 1) / parts;
    float lo[parts], hi[parts];
    parallelFor(0, parts, [&](int p) {
        const size_t b = std::min(n, p * step), e = std::min(n, b + step);
        float l = v[0], h = v[0];
        for (size_t i = b; i < e; ++i) { l = std::min(l, v[i]); h = std::max(h, v[i]); if (!std::isfinite(v[i])) h = std::numeric_limits<float>::infinity(); }
        lo[p] = l;
        hi[p] = h;
    }, 1);
    const float mn = *std::min_element(lo, lo + parts), mx = *std::max_element(hi, hi + parts);
    if (!(mx > mn)) return *below = mn;
    constexpr int kClasses = 2048;
    const float scale = float(kClasses - 1) / (mx - mn);
    if (!std::isfinite(scale) || !std::isfinite(mn)) return std::numeric_limits<float>::quiet_NaN();
    auto classOf = [&](float x) { return std::min(kClasses - 1, std::max(0, int((x - mn) * scale))); };
    std::vector<size_t> count(size_t(parts) * kClasses, 0);
    parallelFor(0, parts, [&](int p) {
        size_t* c = count.data() + size_t(p) * kClasses;
        for (size_t i = std::min(n, p * step), e = std::min(n, i + step); i < e; ++i) ++c[classOf(v[i])];
    }, 1);
    size_t before = 0;
    int cls = 0;
    for (; cls < kClasses; ++cls) {
        size_t here = 0;
        for (int p = 0; p < parts; ++p) here += count[size_t(p) * kClasses + cls];
        if (before + here > k) break;
        before += here;
    }
    std::vector<std::vector<float>> found(parts);
    parallelFor(0, parts, [&](int p) {
        for (size_t i = std::min(n, p * step), e = std::min(n, i + step); i < e; ++i)
            if (classOf(v[i]) == cls) found[size_t(p)].push_back(v[i]);
    }, 1);
    std::vector<float> all;
    for (const auto& f : found) all.insert(all.end(), f.begin(), f.end());
    if (k - before >= all.size()) return std::numeric_limits<float>::quiet_NaN();
    std::nth_element(all.begin(), all.begin() + long(k - before), all.end());
    if (k > before) *below = *std::max_element(all.begin(), all.begin() + long(k - before));
    else if (k > 0) {
        float none = 0;
        *below = kthOfMany(v, k - 1, &none);
    }
    return all[k - before];
}

float median(std::vector<float>& v) { 
    if (v.size() >= (size_t(1) << 18)) {
        float below = 0;
        const float m = kthOfMany(v, v.size() / 2, &below);
        if (std::isfinite(m) && std::isfinite(below)) return v.size() & 1 ? m : 0.5f * (m + below);
    }
    return medianInPlace(v);
 }

// Background map from a coarse grid of sigma-clipped tile medians
std::vector<float> backgroundMap(const Image& L, int tile) {
    const int W = L.width, H = L.height;
    const int gw = std::max(1, (W + tile - 1) / tile), gh = std::max(1, (H + tile - 1) / tile);
    std::vector<float> grid(static_cast<size_t>(gw) * gh);
    parallelFor(0, gh, [&](int gy) {
        std::vector<float> v;
        for (int gx = 0; gx < gw; ++gx) {
            v.clear();
            const int x0 = gx * tile, y0 = gy * tile;
            const int x1 = std::min(W, x0 + tile), y1 = std::min(H, y0 + tile);
            for (int y = y0; y < y1; y += 2)
                for (int x = x0; x < x1; x += 2) v.push_back(L.at(x, y));
            float m = 0;
            for (int it = 0; it < 3 && !v.empty(); ++it) {
                std::vector<float> t = v;
                m = median(t);
                std::vector<float> t2(v.size());
                for (size_t k = 0; k < v.size(); ++k) t2[k] = std::fabs(v[k] - m);
                const float s = 1.4826f * median(t2) + 1e-9f;
                std::vector<float> keep;
                keep.reserve(v.size());
                for (float a : v)
                    if (a < m + 2.5f * s && a > m - 4.0f * s) keep.push_back(a);
                if (keep.size() < 8 || keep.size() == v.size()) break;
                v.swap(keep);
            }
            grid[static_cast<size_t>(gy) * gw + gx] = m;
        }
    });
    // 3x3 median of the grid: removes tiles dominated by bright objects
    std::vector<float> g2 = grid;
    for (int gy = 0; gy < gh; ++gy)
        for (int gx = 0; gx < gw; ++gx) {
            std::vector<float> n;
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = gx + dx, yy = gy + dy;
                    if (xx >= 0 && yy >= 0 && xx < gw && yy < gh) n.push_back(grid[static_cast<size_t>(yy) * gw + xx]);
                }
            g2[static_cast<size_t>(gy) * gw + gx] = median(n);
        }
    // bilinear interpolation between tile centres
    std::vector<float> bg(static_cast<size_t>(W) * H);
    parallelFor(0, H, [&](int y) {
        const double fy = std::min(std::max((y + 0.5) / tile - 0.5, 0.0), double(gh - 1));
        const int y0 = std::min(static_cast<int>(fy), gh - 1), y1 = std::min(y0 + 1, gh - 1);
        const double ty = fy - y0;
        for (int x = 0; x < W; ++x) {
            const double fx = std::min(std::max((x + 0.5) / tile - 0.5, 0.0), double(gw - 1));
            const int x0 = std::min(static_cast<int>(fx), gw - 1), x1 = std::min(x0 + 1, gw - 1);
            const double tx = fx - x0;
            const double a = g2[static_cast<size_t>(y0) * gw + x0], b = g2[static_cast<size_t>(y0) * gw + x1];
            const double c = g2[static_cast<size_t>(y1) * gw + x0], d = g2[static_cast<size_t>(y1) * gw + x1];
            bg[static_cast<size_t>(y) * W + x] =
                static_cast<float>((a * (1 - tx) + b * tx) * (1 - ty) + (c * (1 - tx) + d * tx) * ty);
        }
    }, 16);
    return bg;
}

float robustSigma(const std::vector<float>& v, size_t maxSamples) {
    std::vector<float> s;
    const size_t step = std::max<size_t>(1, v.size() / maxSamples);
    for (size_t i = 0; i < v.size(); i += step) s.push_back(v[i]);
    const float m = median(s);
    for (auto& a : s) a = std::fabs(a - m);
    return 1.4826f * median(s);
}

}  // namespace

Image detectionLuminance(const Image& img, int& scale) {
    if (img.isCFA()) {
        scale = 2;
        Image L(img.width / 2, img.height / 2, 1);
        parallelFor(0, L.height, [&](int y) {
            const float* r0 = img.row(2 * y);
            const float* r1 = img.row(2 * y + 1);
            float* d = L.row(y);
            for (int x = 0; x < L.width; ++x) d[x] = 0.25f * (r0[2 * x] + r0[2 * x + 1] + r1[2 * x] + r1[2 * x + 1]);
        }, 16);
        return L;
    }
    scale = 1;
    Image L(img.width, img.height, 1);
    if (img.channels >= 3) {
        const float *r = img.plane(0), *g = img.plane(1), *b = img.plane(2);
        parallelFor(0, img.height, [&](int y) {
            for (size_t i = size_t(y) * img.width, e = i + img.width; i < e; ++i) L.data[i] = (r[i] + g[i] + b[i]) / 3.0f;
        }, 64);
    } else {
        L.data.assign(img.plane(0), img.plane(0) + img.planeSize());
    }
    return L;
}

StarField detectStars(const Image& img, const StarDetectParams& p) {
    StarField field;
    field.width = img.width;
    field.height = img.height;
    int scale = 1;
    Image L = detectionLuminance(img, scale);
    const int W = L.width, H = L.height;
    if (W < 32 || H < 32) return field;

    // background-subtracted residual
    std::vector<float> bg = backgroundMap(L, 64);
    std::vector<float> R(L.data.size());
    parallelFor(0, H, [&](int y) {
        for (size_t i = size_t(y) * W, e = i + W; i < e; ++i) {
            const float v = L.data[i] - bg[i];
            R[i] = std::isfinite(v) ? v : 0.0f;  // NaN / Inf pixels (missing data) are not stars
        }
    }, 64);
    {
        std::vector<float> b = bg;
        field.background = median(b);
    }
    const float noise = std::max(robustSigma(R, 2000000), 1e-7f);
    field.noise = noise;

    // 3x3 smoothing for detection
    std::vector<float> S(R.size(), 0.0f);
    parallelFor(1, H - 1, [&](int y) {
        for (int x = 1; x < W - 1; ++x) {
            const size_t i = static_cast<size_t>(y) * W + x;
            S[i] = (4 * R[i] + 2 * (R[i - 1] + R[i + 1] + R[i - W] + R[i + W]) + R[i - W - 1] + R[i - W + 1] +
                    R[i + W - 1] + R[i + W + 1]) / 16.0f;
        }
    }, 16);
    const float noiseS = std::max(robustSigma(S, 2000000), 1e-8f);
    const float thr = static_cast<float>(p.sigma) * noiseS;

    // local maxima
    const int border = 6;
    std::vector<std::pair<float, int>> cand;
    std::mutex mtx;
    parallelFor(border, H - border, [&](int y) {
        std::vector<std::pair<float, int>> local;
        for (int x = border; x < W - border; ++x) {
            const size_t i = static_cast<size_t>(y) * W + x;
            const float v = S[i];
            if (v <= thr) continue;
            if (v <= S[i - 1] || v < S[i + 1] || v <= S[i - W] || v < S[i + W] || v <= S[i - W - 1] ||
                v <= S[i - W + 1] || v < S[i + W - 1] || v < S[i + W + 1])
                continue;
            local.emplace_back(v, static_cast<int>(i));
        }
        std::lock_guard<std::mutex> lock(mtx);
        cand.insert(cand.end(), local.begin(), local.end());
    }, 16);
    std::sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if (cand.size() > 20000) cand.resize(20000);

    // measure: centroid, moments, flux
    const int rad = 5;
    // (each candidate by itself, side by side; then in the order of their brightness)
    std::vector<Star> measured(cand.size());
    std::vector<char> good(cand.size(), 0);
    parallelFor(0, int(cand.size()), [&](int ci) {
        const auto& c = cand[size_t(ci)];
        const int cx = c.second % W, cy = c.second / W;
        double sx = cx, sy = cy;
        double sw = 0, mxx = 0, myy = 0, mxy = 0, flux = 0, peak = 0;
        for (int it = 0; it < 2; ++it) {
            const int ix = static_cast<int>(std::lround(sx)), iy = static_cast<int>(std::lround(sy));
            if (ix < rad || iy < rad || ix >= W - rad || iy >= H - rad) { sw = 0; break; }
            double ax = 0, ay = 0;
            sw = 0; flux = 0; peak = 0;
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (dx * dx + dy * dy > rad * rad) continue;
                    const float v = R[static_cast<size_t>(iy + dy) * W + ix + dx];
                    flux += v;
                    peak = std::max(peak, double(v));
                    if (v <= 3.0f * noise) continue;
                    ax += v * (ix + dx);
                    ay += v * (iy + dy);
                    sw += v;
                }
            if (!(sw > 0)) { sw = 0; break; }
            sx = ax / sw;
            sy = ay / sw;
        }
        if (!(sw > 0) || !std::isfinite(sx) || !std::isfinite(sy)) return;
        {
            // the refined centre can move next to the border: measure only fully inside the image
            if (sx < rad || sy < rad || sx > W - 1 - rad || sy > H - 1 - rad) return;
            const int ix = static_cast<int>(std::lround(sx)), iy = static_cast<int>(std::lround(sy));
            if (ix < rad || iy < rad || ix >= W - rad || iy >= H - rad) return;
            double w2 = 0;
            for (int dy = -rad; dy <= rad; ++dy)
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (dx * dx + dy * dy > rad * rad) continue;
                    const float v = R[static_cast<size_t>(iy + dy) * W + ix + dx];
                    if (v <= 3.0f * noise) continue;
                    const double ddx = ix + dx - sx, ddy = iy + dy - sy;
                    mxx += v * ddx * ddx;
                    myy += v * ddy * ddy;
                    mxy += v * ddx * ddy;
                    w2 += v;
                }
            if (w2 <= 0) return;
            mxx /= w2; myy /= w2; mxy /= w2;
        }
        const double tr = mxx + myy, det = mxx * myy - mxy * mxy;
        const double disc = std::sqrt(std::max(0.0, tr * tr / 4 - det));
        const double l1 = tr / 2 + disc, l2 = std::max(0.0, tr / 2 - disc);
        // second moments of a pixelated gaussian include the pixel width (1/12)
        const double sigma2 = std::max(0.0, tr / 2 - 1.0 / 12.0);
        const double fwhm = 2.3548 * std::sqrt(sigma2);
        const double round = l1 > 0 ? std::sqrt(l2 / l1) : 1.0;
        if (fwhm < p.minFwhm || fwhm > p.maxFwhm || round < p.minRoundness) return;

        Star& s = measured[size_t(ci)];
        s.x = scale * sx + (scale - 1) * 0.5;
        s.y = scale * sy + (scale - 1) * 0.5;
        s.flux = flux;
        s.peak = peak;
        s.fwhm = fwhm * scale;
        s.roundness = round;
        good[size_t(ci)] = 1;
    }, 64);

    // reject duplicates close to an already accepted (brighter) star: looked for in the cells around it (each star
    // against all the others took most of the time in a rich field)
    std::vector<Star> stars;
    const double reach = 2.0 * scale;
    const int cw = int(img.width / reach) + 3, ch = int(img.height / reach) + 3;
    std::vector<int> cellFirst(size_t(cw) * ch, -1), cellNext;
    for (size_t k = 0; k < measured.size(); ++k) {
        if (!good[k]) continue;
        const Star& s = measured[k];
        const int gx = std::min(cw - 2, std::max(1, int(s.x / reach) + 1)), gy = std::min(ch - 2, std::max(1, int(s.y / reach) + 1));
        bool dup = false;
        for (int y = gy - 1; y <= gy + 1 && !dup; ++y)
            for (int x = gx - 1; x <= gx + 1 && !dup; ++x)
                for (int j = cellFirst[size_t(y) * cw + x]; j >= 0 && !dup; j = cellNext[size_t(j)]) {
                    const Star& o = stars[size_t(j)];
                    dup = (o.x - s.x) * (o.x - s.x) + (o.y - s.y) * (o.y - s.y) < 4.0 * scale * scale;
                }
        if (dup) continue;
        int& cell = cellFirst[size_t(gy) * cw + gx];
        cellNext.push_back(cell);
        cell = int(stars.size());
        stars.push_back(s);
        if (static_cast<int>(stars.size()) >= p.maxStars * 2) break;
    }
    std::sort(stars.begin(), stars.end(), [](const Star& a, const Star& b) { return a.flux > b.flux; });
    if (static_cast<int>(stars.size()) > p.maxStars) stars.resize(static_cast<size_t>(p.maxStars));

    if (!stars.empty()) {
        std::vector<float> f, r;
        for (size_t i = 0; i < stars.size() && i < 200; ++i) {
            f.push_back(static_cast<float>(stars[i].fwhm));
            r.push_back(static_cast<float>(stars[i].roundness));
        }
        field.medianFwhm = median(f);
        field.medianRoundness = median(r);
    }
    field.stars = std::move(stars);
    return field;
}

}  // namespace astro
