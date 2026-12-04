#include "planetary/Lucky.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <numeric>

#include "algo/Align.hpp"
#include "algo/Demosaic.hpp"
#include "core/Parallel.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace lucky {
namespace {

struct Plane {
    int w = 0, h = 0;
    std::vector<float> v;
    Plane() = default;
    Plane(int W, int H, float fill = 0.0f) : w(W), h(H), v(size_t(W) * size_t(H), fill) {}
    float& at(int x, int y) { return v[size_t(y) * w + x]; }
    float at(int x, int y) const { return v[size_t(y) * w + x]; }
    // bilinear; NaN outside
    float sample(double x, double y) const {
        if (!(x >= 0 && y >= 0 && x <= w - 1 && y <= h - 1) || w < 2 || h < 2) return NAN;
        const int x0 = std::min(w - 2, int(x)), y0 = std::min(h - 2, int(y));
        const float fx = float(x - x0), fy = float(y - y0);
        return (1 - fx) * (1 - fy) * at(x0, y0) + fx * (1 - fy) * at(x0 + 1, y0) + (1 - fx) * fy * at(x0, y0 + 1) +
               fx * fy * at(x0 + 1, y0 + 1);
    }
};

// luminance of a frame (Bayer: the mean of each 2x2 window, which holds every colour once)
Plane luma(const Image& im) {
    Plane p(im.width, im.height);
    const int w = im.width, h = im.height;
    if (im.isCFA()) {
        const float* s = im.plane(0);
        for (int y = 0; y < h; ++y) {
            const int y1 = std::min(h - 1, y + 1);
            for (int x = 0; x < w; ++x) {
                const int x1 = std::min(w - 1, x + 1);
                p.at(x, y) = 0.25f * (s[size_t(y) * w + x] + s[size_t(y) * w + x1] + s[size_t(y1) * w + x] + s[size_t(y1) * w + x1]);
            }
        }
    } else if (im.channels >= 3) {
        for (size_t i = 0; i < p.v.size(); ++i) p.v[i] = (im.plane(0)[i] + im.plane(1)[i] + im.plane(2)[i]) / 3.0f;
    } else {
        std::copy(im.plane(0), im.plane(0) + p.v.size(), p.v.begin());
    }
    for (float& x : p.v)
        if (x != x) x = 0;
    return p;
}

// separable Gaussian, one thread (frames are processed in parallel)
void blur(Plane& p, double sigma) {
    if (sigma <= 0.05 || p.w < 3 || p.h < 3) return;
    const int r = std::max(1, int(std::ceil(3 * sigma)));
    std::vector<float> k(size_t(2 * r + 1));
    float sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[size_t(i + r)] = float(std::exp(-0.5 * i * i / (sigma * sigma)));
    for (float& x : k) x /= sum;
    std::vector<float> t(p.v.size());
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x) {
            float s = 0;
            for (int i = -r; i <= r; ++i) s += k[size_t(i + r)] * p.at(std::min(p.w - 1, std::max(0, x + i)), y);
            t[size_t(y) * p.w + x] = s;
        }
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x) {
            float s = 0;
            for (int i = -r; i <= r; ++i) s += k[size_t(i + r)] * t[size_t(std::min(p.h - 1, std::max(0, y + i))) * p.w + x];
            p.at(x, y) = s;
        }
}

Plane half(const Plane& p) {
    Plane q(std::max(1, p.w / 2), std::max(1, p.h / 2));
    for (int y = 0; y < q.h; ++y)
        for (int x = 0; x < q.w; ++x) {
            const int x0 = std::min(p.w - 1, 2 * x), y0 = std::min(p.h - 1, 2 * y);
            const int x1 = std::min(p.w - 1, x0 + 1), y1 = std::min(p.h - 1, y0 + 1);
            q.at(x, y) = 0.25f * (p.at(x0, y0) + p.at(x1, y0) + p.at(x0, y1) + p.at(x1, y1));
        }
    return q;
}

struct Range {
    float lo = 0, hi = 0;
};
// the sky (5 %) and the brightest part (99.9 %)
Range range(const Plane& p) {
    std::vector<float> s;
    const size_t step = std::max<size_t>(1, p.v.size() / 200000);
    for (size_t i = 0; i < p.v.size(); i += step) s.push_back(p.v[i]);
    if (s.empty()) return {};
    auto pct = [&](double f) {
        const size_t k = std::min(s.size() - 1, size_t(f * double(s.size() - 1)));
        std::nth_element(s.begin(), s.begin() + long(k), s.end());
        return s[k];
    };
    Range r;
    r.lo = pct(0.05);
    r.hi = pct(0.999);
    return r;
}

// mean squared gradient of a region (inside: only where that plane is above thr)
double energy(const Plane& g, int x0, int y0, int x1, int y1, const Plane* inside, float thr, double* mean) {
    double e = 0, m = 0;
    size_t n = 0;
    x0 = std::max(1, x0);
    y0 = std::max(1, y0);
    x1 = std::min(g.w - 2, x1);
    y1 = std::min(g.h - 2, y1);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            if (inside && inside->at(x, y) <= thr) continue;
            const double gx = g.at(x + 1, y) - g.at(x - 1, y), gy = g.at(x, y + 1) - g.at(x, y - 1);
            e += gx * gx + gy * gy;
            m += g.at(x, y);
            ++n;
        }
    if (n < 16) return 0;
    if (mean) *mean = m / double(n);
    return e / double(n);
}

// sharpness: fine detail relative to coarse structure (gradient energy after a small and a larger
// smoothing). A sharp edge (a planet's limb, the Moon's) has much fine energy, a blurred one little,
// whatever its brightness, so the limb does not hide the seeing
double sharpness(const Plane& fine, const Plane& coarse, int x0, int y0, int x1, int y1, const Plane* inside, float thr,
                 double* mean) {
    const double ef = energy(fine, x0, y0, x1, y1, inside, thr, mean);
    const double ec = energy(coarse, x0, y0, x1, y1, inside, thr, nullptr);
    return ec > 1e-18 ? 100.0 * ef / ec : 0.0;
}

// structure of a region relative to its brightness (where alignment points go)
double contrast(const Plane& g, int x0, int y0, int x1, int y1, const Plane* inside, float thr, double* mean) {
    double e = 0, m = 0;
    size_t n = 0;
    x0 = std::max(1, x0);
    y0 = std::max(1, y0);
    x1 = std::min(g.w - 2, x1);
    y1 = std::min(g.h - 2, y1);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            if (inside && inside->at(x, y) <= thr) continue;
            const double gx = g.at(x + 1, y) - g.at(x - 1, y), gy = g.at(x, y + 1) - g.at(x, y - 1);
            e += gx * gx + gy * gy;
            m += g.at(x, y);
            ++n;
        }
    if (n < 16) return 0;
    m /= double(n);
    if (mean) *mean = m;
    return m > 1e-9 ? 1000.0 * (e / double(n)) / (m * m) : 0;
}

double coarseSigma(double fine) { return std::max(3.0, 2.5 * fine); }

void analyzeFrame(const Image& im, const AnalyzeOptions& o, FrameInfo& f) {
    const Plane L = luma(im);
    Plane B = L;
    blur(B, std::max(1.5, o.blur));  // the object (no noise, no hot pixels)
    const Range r = range(B);
    if (r.hi - r.lo < 1e-4f) { f.why = tr("真っ暗（写っていません）"); return; }
    const bool planet = o.target == Target::Planet;
    const float thr = r.lo + (planet ? 0.25f : 0.10f) * (r.hi - r.lo);
    double sw = 0, sx = 0, sy = 0, sxx = 0, syy = 0;
    int n = 0, x0 = L.w, y0 = L.h, x1 = -1, y1 = -1;
    for (int y = 0; y < L.h; ++y)
        for (int x = 0; x < L.w; ++x) {
            const double v = B.at(x, y) - thr;
            if (v <= 0) continue;
            sw += v;
            sx += v * x;
            sy += v * y;
            sxx += v * double(x) * x;
            syy += v * double(y) * y;
            ++n;
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, x);
            y1 = std::max(y1, y);
        }
    if (n < 16 || sw <= 0) { f.why = tr("天体が見つかりません"); return; }
    f.cx = sx / sw;
    f.cy = sy / sw;
    f.spreadX = std::sqrt(std::max(0.0, sxx / sw - f.cx * f.cx));
    f.spreadY = std::sqrt(std::max(0.0, syy / sw - f.cy * f.cy));
    f.x0 = x0;
    f.y0 = y0;
    f.x1 = x1;
    f.y1 = y1;
    f.inside = !(x0 <= 1 || y0 <= 1 || x1 >= L.w - 2 || y1 >= L.h - 2);
    f.edge = planet && !f.inside;
    Plane G = L, K = L;
    blur(G, o.blur);
    blur(K, coarseSigma(o.blur));
    double mean = 0;
    f.quality = sharpness(G, K, x0 - 2, y0 - 2, x1 + 2, y1 + 2, &B, thr, &mean);
    f.brightness = mean;
    // torn frames (a USB transfer error: bands of rows shifted or from another frame) have steps between rows that
    // nothing in the sky makes (a limb is curved: it spreads over many rows)
    {
        const int ya = std::max(0, y0 - 4), yb = std::min(L.h - 2, y1 + 4), xa = std::max(0, x0), xb = std::min(L.w - 1, x1);
        std::vector<double> d;
        for (int y = ya; y <= yb && xb > xa; ++y) {
            double s = 0;
            for (int x = xa; x <= xb; ++x) s += std::fabs(L.at(x, y + 1) - L.at(x, y));
            d.push_back(s / (xb - xa + 1));
        }
        if (d.size() >= 8) {
            std::vector<double> m = d;
            std::nth_element(m.begin(), m.begin() + long(m.size() / 2), m.end());
            const double med = m[m.size() / 2];
            f.tear = med > 1e-9 ? *std::max_element(d.begin(), d.end()) / med : 0;
        }
        // pixel-scale pattern in each row of the object, colour by colour (a band of a raw Bayer mosaic in a colour
        // frame), the strongest 8 rows against the usual row
        const bool planes = !im.isCFA() && im.channels >= 3 && im.width == L.w && im.height == L.h;
        for (int c = 0; c < (planes ? 3 : 1); ++c) {
            const float* P = planes ? im.plane(c) : nullptr;
            auto at = [&](int x, int y) { return P ? P[size_t(y) * L.w + x] : L.at(x, y); };
            std::vector<double> p;
            for (int y = std::max(0, y0); y <= std::min(L.h - 1, y1) && xb - xa >= 4; ++y) {
                double s = 0;
                for (int x = xa + 1; x < xb; ++x) s += std::fabs(at(x, y) - 0.5f * (at(x - 1, y) + at(x + 1, y)));
                p.push_back(s / (xb - xa - 1));
            }
            if (p.size() < 16) continue;
            std::vector<double> m = p;
            std::nth_element(m.begin(), m.begin() + long(m.size() / 2), m.end());
            const double med = m[m.size() / 2];
            double best = 0, run = 0;
            for (size_t k = 0; k < p.size(); ++k) {
                run += p[k];
                if (k >= 8) run -= p[k - 8];
                if (k >= 7) best = std::max(best, run / 8);
            }
            if (med > 1e-9) f.pattern = std::max(f.pattern, best / med);
        }
    }
    f.ok = f.quality > 0;
    if (!f.ok) f.why = tr("評価できません");
}

// a region of a plane (padded with the edge)
Image cropImage(const Plane& p, int x0, int y0, int w, int h) {
    Image im(w, h, 1);
    for (int y = 0; y < h; ++y) {
        const int yy = std::min(p.h - 1, std::max(0, y0 + y));
        for (int x = 0; x < w; ++x) im.plane(0)[size_t(y) * w + x] = p.at(std::min(p.w - 1, std::max(0, x0 + x)), yy);
    }
    return im;
}

// bicubic (Catmull-Rom) of one plane; false outside
bool bicubic(const float* s, int w, int h, double x, double y, float& out) {
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    if (ix < 1 || iy < 1 || ix + 2 >= w || iy + 2 >= h) {
        // near the edge: bilinear
        if (ix < 0 || iy < 0 || ix + 1 >= w || iy + 1 >= h) return false;
        const float fx = float(x - ix), fy = float(y - iy);
        out = (1 - fx) * (1 - fy) * s[size_t(iy) * w + ix] + fx * (1 - fy) * s[size_t(iy) * w + ix + 1] +
              (1 - fx) * fy * s[size_t(iy + 1) * w + ix] + fx * fy * s[size_t(iy + 1) * w + ix + 1];
        return true;
    }
    const float fx = float(x - ix), fy = float(y - iy);
    auto wts = [](float t, float k[4]) {
        const float t2 = t * t, t3 = t2 * t;
        k[0] = -0.5f * t3 + t2 - 0.5f * t;
        k[1] = 1.5f * t3 - 2.5f * t2 + 1.0f;
        k[2] = -1.5f * t3 + 2.0f * t2 + 0.5f * t;
        k[3] = 0.5f * t3 - 0.5f * t2;
    };
    float kx[4], ky[4];
    wts(fx, kx);
    wts(fy, ky);
    float v = 0;
    for (int j = 0; j < 4; ++j) {
        const float* row = s + size_t(iy - 1 + j) * w + (ix - 1);
        v += ky[j] * (kx[0] * row[0] + kx[1] * row[1] + kx[2] * row[2] + kx[3] * row[3]);
    }
    out = v;
    return true;
}

struct Patch {
    std::vector<float> v;  // zero mean
    double norm = 0;       // sqrt of the sum of squares
};

// a box of a plane, zero mean; false when it leaves the plane
bool patchAt(const Plane& p, int cx, int cy, int size, Patch& out) {
    const int x0 = cx - size / 2, y0 = cy - size / 2;
    if (x0 < 0 || y0 < 0 || x0 + size > p.w || y0 + size > p.h) return false;
    out.v.resize(size_t(size) * size);
    double s = 0;
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) s += out.v[size_t(y) * size + x] = p.at(x0 + x, y0 + y);
    const float m = float(s / double(out.v.size()));
    double q = 0;
    for (float& v : out.v) {
        v -= m;
        q += double(v) * v;
    }
    out.norm = std::sqrt(q);
    return true;
}

// normalised cross-correlation of a reference patch with the frame's box centred at (cx, cy)
double ncc(const Patch& ref, const Plane& p, int cx, int cy, int size) {
    const int x0 = cx - size / 2, y0 = cy - size / 2;
    if (x0 < 0 || y0 < 0 || x0 + size > p.w || y0 + size > p.h || ref.norm <= 0) return -2;
    double s = 0, sa = 0, saa = 0;
    for (int y = 0; y < size; ++y) {
        const float* row = &p.v[size_t(y0 + y) * p.w + x0];
        const float* r = &ref.v[size_t(y) * size];
        for (int x = 0; x < size; ++x) {
            s += double(r[x]) * row[x];
            sa += row[x];
            saa += double(row[x]) * row[x];
        }
    }
    const double n = double(size) * size;
    const double var = saa - sa * sa / n;
    if (var <= 1e-18) return -2;
    return s / (ref.norm * std::sqrt(var));  // (the reference has zero mean)
}

struct ApRef {
    double x = 0, y = 0;     // centre (anchor coordinates)
    int gx = 0, gy = 0;      // its cell of the grid
    Patch level[3];          // full, 1/2, 1/4
    int sizes[3] = {0, 0, 0};
    int levels = 1;
};

// where the box of an alignment point is in a frame: from the predicted centre (px, py), within radius;
// returns the shift from the prediction and the correlation
bool matchPoint(const ApRef& ap, const std::vector<Plane>& pyr, double px, double py, int radius, double& lx, double& ly,
                double& score) {
    const int top = ap.levels - 1;
    const double f = 1.0 / double(1 << top);
    int bx = int(std::lround(px * f)), by = int(std::lround(py * f));
    const int r = std::max(1, int(std::ceil(radius * f)) + 1);
    double best = -3;
    int ox = bx, oy = by;
    for (int dy = -r; dy <= r; ++dy)
        for (int dx = -r; dx <= r; ++dx) {
            const double c = ncc(ap.level[top], pyr[size_t(top)], bx + dx, by + dy, ap.sizes[top]);
            if (c > best) {
                best = c;
                ox = bx + dx;
                oy = by + dy;
            }
        }
    if (best < -1) return false;
    for (int l = top - 1; l >= 0; --l) {
        bx = ox * 2;
        by = oy * 2;
        best = -3;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                const double c = ncc(ap.level[l], pyr[size_t(l)], bx + dx, by + dy, ap.sizes[l]);
                if (c > best) {
                    best = c;
                    ox = bx + dx;
                    oy = by + dy;
                }
            }
        if (best < -1) return false;
    }
    // sub-pixel: parabolas through the correlation around the best
    const Plane& p0 = pyr[0];
    const int s0 = ap.sizes[0];
    const double c0 = best;
    const double cxm = ncc(ap.level[0], p0, ox - 1, oy, s0), cxp = ncc(ap.level[0], p0, ox + 1, oy, s0);
    const double cym = ncc(ap.level[0], p0, ox, oy - 1, s0), cyp = ncc(ap.level[0], p0, ox, oy + 1, s0);
    auto para = [](double m, double c, double p) {
        if (m < -1 || p < -1) return 0.0;
        const double den = m - 2 * c + p;
        return den < -1e-12 ? std::max(-0.5, std::min(0.5, 0.5 * (m - p) / den)) : 0.0;
    };
    // the box is centred at size / 2 (integer): the match of a box starting at ox - size/2
    lx = ox + para(cxm, c0, cxp) - px;
    ly = oy + para(cym, c0, cyp) - py;
    score = c0;
    return std::fabs(lx) <= radius + 1.5 && std::fabs(ly) <= radius + 1.5;
}

std::string fmt(const char* f, double a, double b = 0, double c = 0, double d = 0) {
    char buf[256];
    std::snprintf(buf, sizeof buf, f, a, b, c, d);
    return buf;
}
}  // namespace

std::vector<int> ranking(const std::vector<FrameInfo>& info) {
    std::vector<int> r;
    bool anyInside = false;
    for (const FrameInfo& f : info) anyInside = anyInside || (f.ok && !f.edge);
    for (int i = 0; i < int(info.size()); ++i)
        if (info[size_t(i)].ok && (!anyInside || !info[size_t(i)].edge)) r.push_back(i);
    std::stable_sort(r.begin(), r.end(), [&](int a, int b) { return info[size_t(a)].quality > info[size_t(b)].quality; });
    return r;
}

bool analyze(FrameSource& src, const AnalyzeOptions& opts, std::vector<FrameInfo>& out, const Progress& progress,
             std::string& error) {
    const int n = src.count();
    out.assign(size_t(std::max(0, n)), FrameInfo());
    if (n <= 0) { error = tr("フレームがありません"); return false; }
    const int chunk = std::max(4, int(workerCount()) * 2);
    for (int b = 0; b < n; b += chunk) {
        const int e = std::min(n, b + chunk);
        parallelFor(b, e, [&](int i) {
            Image im;
            std::string er;
            if (!src.frame(i, im, er)) {
                out[size_t(i)].why = er;
                return;
            }
            analyzeFrame(im, opts, out[size_t(i)]);
        }, 1);
        if (progress && !progress(double(e) / n, tr("フレームを評価中… ") + std::to_string(e) + " / " + std::to_string(n))) {
            error = tr("中止しました");
            return false;
        }
    }
    markDamaged(out, opts);
    int ok = 0;
    for (const FrameInfo& f : out) ok += f.ok ? 1 : 0;
    if (ok == 0) {
        error = tr("使えるフレームがありません（") + out[0].why + tr("）");
        return false;
    }
    return true;
}

namespace {
double median(std::vector<double> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return v[v.size() / 2];
}
}  // namespace

// broken frames, told from the others of the same video: torn (rows shifted), far sharper than any (the edges of a
// tear look sharp: such a frame would be taken as the best), or a planet's disc of another shape
int markDamaged(std::vector<FrameInfo>& info, const AnalyzeOptions& opts) {
    std::vector<double> q, t, pt, w, h;
    const bool planet = opts.target == Target::Planet;
    for (const FrameInfo& f : info) {
        if (!f.ok) continue;
        q.push_back(f.quality);
        t.push_back(f.tear);
        pt.push_back(f.pattern);
        if (planet && f.inside) {
            w.push_back(f.spreadX);
            h.push_back(f.spreadY);
        }
    }
    if (q.size() < 20) return 0;
    auto mad = [](const std::vector<double>& v, double m) {
        std::vector<double> d;
        for (double x : v) d.push_back(std::fabs(x - m));
        return median(d) * 1.4826 + 1e-9;
    };
    const double mq = median(q), sq = mad(q, mq), mt = median(t), st = mad(t, mt), mp = median(pt), sp = mad(pt, mp);
    std::vector<double> qs = q;
    std::sort(qs.begin(), qs.end());
    const double q95 = qs[size_t(0.95 * double(qs.size() - 1))];
    const double mw = median(w), mh = median(h);
    int n = 0;
    for (FrameInfo& f : info) {
        if (!f.ok) continue;
        std::string why;
        if (f.tear > std::max(4.0, 2.5 * mt) && f.tear > mt + 10 * st) {
            why = tr("壊れたフレーム（行がずれています：転送エラー）");
        } else if (f.pattern > std::max(2.0, 1.8 * mp) && f.pattern > mp + 10 * sp) {
            why = tr("壊れたフレーム（色の並びが混ざった帯があります：転送エラー）");
        } else if (f.quality > std::max(1.5 * q95, mq + 15 * sq)) {
            why = tr("壊れたフレーム（ほかより極端にシャープ：転送エラー・ノイズ）");
        } else if (planet && f.inside && w.size() >= 20 &&
                   (std::fabs(f.spreadY - mh) > std::max(2.0, 0.08 * mh) || std::fabs(f.spreadX - mw) > std::max(2.0, 0.08 * mw))) {
            why = tr("壊れたフレーム（円盤の形がほかと違います）");
        }
        if (why.empty()) continue;
        f.ok = false;
        f.damaged = true;
        f.quality = 0;
        f.why = why;
        ++n;
    }
    return n;
}

bool stack(FrameSource& src, const std::vector<FrameInfo>& info, const AnalyzeOptions& aopts, const StackOptions& opts,
           StackResult& out, const Progress& progress, std::string& error) {
    out = StackResult();
    const std::vector<int> rank = ranking(info);
    if (rank.empty() || int(info.size()) != src.count()) { error = tr("使えるフレームがありません（先に評価してください）"); return false; }
    const int usable = int(rank.size());
    const int N = opts.keepCount > 0 ? std::min(usable, opts.keepCount)
                                     : std::max(1, std::min(usable, int(std::lround(usable * opts.keepPercent / 100.0))));
    const bool useAP = opts.apSize >= 16;
    const bool localSel = useAP && opts.localSelection;
    const int C = localSel ? std::min(usable, 2 * N) : N;
    const std::vector<int> cand(rank.begin(), rank.begin() + C);
    const bool planet = aopts.target == Target::Planet;
    const int W = src.width(), H = src.height();
    const int anchor = rank[0];
    const FrameInfo& A = info[size_t(anchor)];
    const int S = useAP ? opts.apSize : 0;
    const int R = opts.searchRadius > 0 ? opts.searchRadius : std::max(4, S / 4);
    auto report = [&](double f, const std::string& m) { return !progress || progress(f, m); };

    // the part of the frames that is stacked (a planet: around its disc), anchor coordinates
    int rx0 = 0, ry0 = 0, rx1 = W - 1, ry1 = H - 1;
    if (planet) {
        const int bw = A.x1 - A.x0 + 1, bh = A.y1 - A.y0 + 1;
        const int m = std::max(16, int(0.15 * std::max(bw, bh))) + (useAP ? S / 2 : 0) + 8;
        rx0 = std::max(0, A.x0 - m);
        ry0 = std::max(0, A.y0 - m);
        rx1 = std::min(W - 1, A.x1 + m);
        ry1 = std::min(H - 1, A.y1 + m);
    }
    const int rw = rx1 - rx0 + 1, rh = ry1 - ry0 + 1;

    auto load = [&](int i, Image& im) {
        std::string er;
        return src.frame(i, im, er);
    };
    // frame coordinates = anchor coordinates + d, matched on the part of the reference
    // (the centre of the object is the first guess when it is whole in both frames: a planet, the whole Moon)
    auto globalShift = [&](const Plane& ref, const Plane& L, const FrameInfo& fi, double& dx, double& dy) {
        const bool guided = planet || (A.inside && fi.inside);
        const double px = guided ? fi.cx - A.cx : 0.0, py = guided ? fi.cy - A.cy : 0.0;
        const int ix = int(std::lround(px)), iy = int(std::lround(py));
        const Image a = cropImage(ref, 0, 0, rw, rh), b = cropImage(L, rx0 + ix, ry0 + iy, rw, rh);
        const int maxShift = guided ? std::max(8, R) : std::max(16, int(0.15 * std::min(W, H)));
        double sx = 0, sy = 0;
        if (!estimateShift(a, b, sx, sy, maxShift, guided ? 360 : 96)) return false;
        dx = ix + sx;
        dy = iy + sy;
        return true;
    };
    auto brightnessFactor = [&](int i) {
        return opts.normalize && info[size_t(i)].brightness > 1e-9 ? float(A.brightness / info[size_t(i)].brightness) : 1.0f;
    };

    // 1. the reference: the mean of the best frames, aligned on the best one
    Image anchorImg;
    if (!load(anchor, anchorImg)) { error = tr("基準のフレームを読めません"); return false; }
    const Plane LA = luma(anchorImg);
    Plane ref0(rw, rh);
    for (int y = 0; y < rh; ++y)
        for (int x = 0; x < rw; ++x) ref0.at(x, y) = LA.at(rx0 + x, ry0 + y);
    const int Rn = opts.referenceFrames > 0 ? std::min(N, opts.referenceFrames)
                                            : std::min(N, std::max(std::min(3, N), std::min(30, N / 4)));
    Plane ref(rw, rh), refW(rw, rh);
    {
        std::mutex m;
        std::vector<int> frames(rank.begin(), rank.begin() + Rn);
        std::sort(frames.begin(), frames.end());
        parallelFor(0, Rn, [&](int k) {
            const int i = frames[size_t(k)];
            Image im;
            if (!load(i, im)) return;
            const Plane L = luma(im);
            double dx = 0, dy = 0;
            if (i != anchor && !globalShift(ref0, L, info[size_t(i)], dx, dy)) return;
            const float kb = brightnessFactor(i);
            Plane s(rw, rh, NAN);
            for (int y = 0; y < rh; ++y)
                for (int x = 0; x < rw; ++x) s.at(x, y) = L.sample(rx0 + x + dx, ry0 + y + dy);
            std::lock_guard<std::mutex> g(m);
            for (size_t j = 0; j < s.v.size(); ++j)
                if (s.v[j] == s.v[j]) {
                    ref.v[j] += kb * s.v[j];
                    refW.v[j] += 1;
                }
        }, 1);
        for (size_t j = 0; j < ref.v.size(); ++j) ref.v[j] = refW.v[j] > 0 ? ref.v[j] / refW.v[j] : ref0.v[j];
    }
    if (!report(0.08, tr("基準を作成しました（") + std::to_string(Rn) + tr(" 枚）"))) { error = tr("中止しました"); return false; }

    // 2. alignment points on the structure of the reference
    std::vector<ApRef> aps;
    int apStep = 0, apGW = 0, apGH = 0;
    std::vector<int> apGrid;  // grid cell -> point (or -1)
    if (useAP && rw >= S && rh >= S) {
        apStep = std::max(8, S / 2);
        Plane rb = ref;
        blur(rb, aopts.blur);
        const Range rr = range(ref);
        const float bright = rr.lo + float(opts.apMinBrightness) * (rr.hi - rr.lo);
        struct Cand { int gx, gy, cx, cy; double e; };
        std::vector<Cand> cands;
        apGW = (rw - S) / apStep + 1;
        apGH = (rh - S) / apStep + 1;
        for (int gy = 0; gy < apGH; ++gy)
            for (int gx = 0; gx < apGW; ++gx) {
                const int x0 = gx * apStep, y0 = gy * apStep;
                double mean = 0;
                const double e = contrast(rb, x0, y0, x0 + S - 1, y0 + S - 1, nullptr, 0, &mean);
                if (mean < bright || e <= 0) continue;
                cands.push_back({gx, gy, rx0 + x0 + S / 2, ry0 + y0 + S / 2, e * mean * mean});
            }
        if (!cands.empty()) {
            std::vector<double> es;
            for (const Cand& c : cands) es.push_back(c.e);
            std::nth_element(es.begin(), es.begin() + long(es.size() / 2), es.end());
            const double minE = opts.apMinContrast * es[es.size() / 2];
            // the reference at full, half and quarter size (anchor coordinates within the part)
            std::vector<Plane> rp{ref};
            rp.push_back(half(rp[0]));
            rp.push_back(half(rp[1]));
            apGrid.assign(size_t(apGW) * apGH, -1);
            for (const Cand& c : cands) {
                if (c.e < minE) continue;
                ApRef a;
                a.x = c.cx;
                a.y = c.cy;
                a.gx = c.gx;
                a.gy = c.gy;
                a.levels = S >= 64 ? 3 : S >= 32 ? 2 : 1;
                bool ok = true;
                for (int l = 0; l < a.levels && ok; ++l) {
                    a.sizes[l] = S >> l;
                    ok = patchAt(rp[size_t(l)], (c.cx - rx0) >> l, (c.cy - ry0) >> l, a.sizes[l], a.level[l]) && a.level[l].norm > 0;
                }
                if (!ok) continue;
                apGrid[size_t(c.gy) * apGW + c.gx] = int(aps.size());
                aps.push_back(std::move(a));
            }
        }
    }
    const int nAP = int(aps.size());

    // 3. every candidate: its shift (global, then at each point) and its sharpness at each point
    struct Measure {
        bool ok = false;
        double gx = 0, gy = 0;
        double shiftSum = 0;  // of the local shifts
        long shifts = 0;
        std::vector<float> lx, ly, q;
        std::vector<uint8_t> good;
    };
    std::vector<Measure> meas(static_cast<size_t>(C));
    std::vector<int> order(static_cast<size_t>(C));
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int a, int b) { return cand[size_t(a)] < cand[size_t(b)]; });  // file order
    const int chunk = std::max(4, int(workerCount()) * 2);
    for (int b = 0; b < C; b += chunk) {
        const int e = std::min(C, b + chunk);
        parallelFor(b, e, [&](int k) {
            const int ci = order[size_t(k)];
            const int i = cand[size_t(ci)];
            Measure& M = meas[size_t(ci)];
            Image im;
            if (!load(i, im)) return;
            const Plane L = luma(im);
            if (!globalShift(ref, L, info[size_t(i)], M.gx, M.gy)) return;
            M.ok = true;
            if (nAP == 0) return;
            M.lx.assign(size_t(nAP), 0);
            M.ly.assign(size_t(nAP), 0);
            M.q.assign(size_t(nAP), 0);
            M.good.assign(size_t(nAP), 0);
            std::vector<Plane> pyr{L};
            pyr.push_back(half(pyr[0]));
            pyr.push_back(half(pyr[1]));
            Plane G = L, K = L;
            blur(G, aopts.blur);
            blur(K, coarseSigma(aopts.blur));
            double s = 0;
            long cnt = 0;
            for (int a = 0; a < nAP; ++a) {
                const ApRef& ap = aps[size_t(a)];
                const double px = ap.x + M.gx, py = ap.y + M.gy;
                double lx = 0, ly = 0, sc = 0;
                if (!matchPoint(ap, pyr, px, py, R, lx, ly, sc) || sc < 0.5) continue;
                M.lx[size_t(a)] = float(lx);
                M.ly[size_t(a)] = float(ly);
                M.good[size_t(a)] = 1;
                const int cx = int(std::lround(px + lx)), cy = int(std::lround(py + ly));
                M.q[size_t(a)] = float(sharpness(G, K, cx - S / 2, cy - S / 2, cx + S / 2 - 1, cy + S / 2 - 1, nullptr, 0, nullptr));
            }
            // a point whose shift disagrees with its neighbours' matched something else (the limb, noise):
            // the seeing bends the picture smoothly over the spacing of the points
            const double tol = std::max(2.0, 0.3 * R);
            std::vector<uint8_t> keep = M.good;
            for (int a = 0; a < nAP; ++a) {
                if (!M.good[size_t(a)]) continue;
                const ApRef& ap = aps[size_t(a)];
                float nx[8], ny[8];
                int nn = 0;
                for (int yy = ap.gy - 1; yy <= ap.gy + 1; ++yy)
                    for (int xx = ap.gx - 1; xx <= ap.gx + 1; ++xx) {
                        if ((xx == ap.gx && yy == ap.gy) || xx < 0 || yy < 0 || xx >= apGW || yy >= apGH) continue;
                        const int b = apGrid[size_t(yy) * apGW + xx];
                        if (b < 0 || !M.good[size_t(b)]) continue;
                        nx[nn] = M.lx[size_t(b)];
                        ny[nn] = M.ly[size_t(b)];
                        ++nn;
                    }
                if (nn < 3) continue;
                auto median = [nn](float* v) {
                    for (int i = 1; i < nn; ++i)  // (at most 8: insertion sort)
                        for (int j = i; j > 0 && v[j - 1] > v[j]; --j) std::swap(v[j - 1], v[j]);
                    return nn % 2 ? double(v[nn / 2]) : 0.5 * (double(v[nn / 2 - 1]) + double(v[nn / 2]));
                };
                const double mx = median(nx), my = median(ny);
                if (std::hypot(M.lx[size_t(a)] - mx, M.ly[size_t(a)] - my) > tol) keep[size_t(a)] = 0;
            }
            M.good.swap(keep);
            for (int a = 0; a < nAP; ++a)
                if (M.good[size_t(a)]) {
                    s += std::hypot(M.lx[size_t(a)], M.ly[size_t(a)]);
                    ++cnt;
                }
            M.shiftSum = s;
            M.shifts = cnt;
        }, 1);
        if (!report(0.08 + 0.37 * double(e) / C, tr("位置合わせ中… ") + std::to_string(e) + " / " + std::to_string(C))) {
            error = tr("中止しました");
            return false;
        }
    }

    // 4. which frames are stacked where: the best N overall, at each point the N sharpest there
    std::vector<uint8_t> selG(size_t(C), 0);
    for (int ci = 0; ci < C; ++ci) selG[size_t(ci)] = ci < N && meas[size_t(ci)].ok ? 1 : 0;
    std::vector<std::vector<uint8_t>> sel(static_cast<size_t>(C));  // [candidate][point]
    std::vector<int> apFrames(size_t(nAP), 0);
    if (nAP > 0) {
        for (int ci = 0; ci < C; ++ci) sel[size_t(ci)].assign(size_t(nAP), 0);
        for (int a = 0; a < nAP; ++a) {
            std::vector<std::pair<float, int>> qs;
            for (int ci = 0; ci < C; ++ci) {
                const Measure& M = meas[size_t(ci)];
                if (M.ok && M.good[size_t(a)]) qs.push_back({localSel ? M.q[size_t(a)] : float(-ci), ci});
            }
            std::sort(qs.begin(), qs.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
            const int take = std::min(int(qs.size()), N);
            for (int k = 0; k < take; ++k) sel[size_t(qs[size_t(k)].second)][size_t(a)] = 1;
            apFrames[size_t(a)] = take;
        }
    }

    // 5. every frame resampled with its field of shifts and averaged
    const double scale = std::max(1.0, std::min(3.0, opts.scale));
    const int OW = std::max(1, int(std::lround(rw * scale))), OH = std::max(1, int(std::lround(rh * scale)));
    const bool colour = src.isColor() || src.bayer() != CFAPattern::None || anchorImg.channels >= 3 || anchorImg.isCFA();
    const int ch = colour ? 3 : 1;
    std::vector<float> acc(size_t(OW) * OH * ch, 0.0f), wacc(size_t(OW) * OH, 0.0f);
    std::vector<uint16_t> cover(size_t(OW) * OH, 0);
    const int cell = 4;  // the field of shifts on a grid of 4 px (anchor coordinates), bilinear between
    const int FW = rw / cell + 2, FH = rh / cell + 2;
    std::vector<int> stackOrder;
    for (int k = 0; k < C; ++k) {
        const int ci = order[size_t(k)];
        if (!meas[size_t(ci)].ok) continue;
        bool any = selG[size_t(ci)] != 0;
        for (int a = 0; a < nAP && !any; ++a) any = sel[size_t(ci)][size_t(a)] != 0;
        if (any) stackOrder.push_back(ci);
    }
    const int batch = std::max(1, int(workerCount()));
    int done = 0;
    std::vector<int> usedFrames;
    for (size_t b = 0; b < stackOrder.size(); b += size_t(batch)) {
        const size_t e = std::min(stackOrder.size(), b + size_t(batch));
        std::vector<Image> pics(e - b);
        parallelFor(0, int(e - b), [&](int k) {
            Image im;
            if (!load(cand[size_t(stackOrder[b + size_t(k)])], im)) return;
            pics[size_t(k)] = im.isCFA() ? demosaic(im, DemosaicMethod::RCD) : std::move(im);
        }, 1);
        for (size_t k = 0; k < pics.size(); ++k) {
            const Image& F = pics[k];
            const int ci = stackOrder[b + k];
            const int i = cand[size_t(ci)];
            if (F.width != W || F.height != H) continue;
            const Measure& M = meas[size_t(ci)];
            const float kb = brightnessFactor(i);
            // the field: shift (x, y) and how much this frame counts (selection), at the grid points
            std::vector<float> fdx(size_t(FW) * FH), fdy(size_t(FW) * FH), fm(size_t(FW) * FH);
            parallelFor(0, FH, [&](int v) {
                for (int u = 0; u < FW; ++u) {
                    const double px = rx0 + u * cell, py = ry0 + v * cell;
                    const double eps = 1e-3;
                    double sw = eps, swx = 0, swy = 0, sall = eps, ssel = eps * selG[size_t(ci)];
                    if (nAP > 0) {
                        const int gx = int(std::floor((px - rx0 - S / 2.0) / apStep)), gy = int(std::floor((py - ry0 - S / 2.0) / apStep));
                        for (int yy = gy - 1; yy <= gy + 2; ++yy)
                            for (int xx = gx - 1; xx <= gx + 2; ++xx) {
                                if (xx < 0 || yy < 0 || xx >= apGW || yy >= apGH) continue;
                                const int a = apGrid[size_t(yy) * apGW + xx];
                                if (a < 0) continue;
                                const ApRef& ap = aps[size_t(a)];
                                const double tx = 1 - std::fabs(px - ap.x) / S, ty = 1 - std::fabs(py - ap.y) / S;
                                if (tx <= 0 || ty <= 0) continue;
                                const double wgt = tx * ty;
                                sall += wgt;
                                if (sel[size_t(ci)][size_t(a)]) ssel += wgt;
                                if (M.good[size_t(a)]) {
                                    sw += wgt;
                                    swx += wgt * M.lx[size_t(a)];
                                    swy += wgt * M.ly[size_t(a)];
                                }
                            }
                    }
                    // toward the edge of the points (the sky around a planet) the local shifts and the local
                    // choice of frames fade into the frame's global ones: no seam where the points end (the sum of
                    // the weights is 4 inside the grid, 2 on its last row)
                    const size_t j = size_t(v) * FW + u;
                    const double geom = sall - eps, good = sw - eps;
                    const double fadeShift = std::min(1.0, good / 2.0), fadeSel = std::min(1.0, geom / 2.0);
                    const double lsx = good > 1e-9 ? swx / good : 0.0, lsy = good > 1e-9 ? swy / good : 0.0;
                    fdx[j] = float(M.gx + lsx * fadeShift);
                    fdy[j] = float(M.gy + lsy * fadeShift);
                    const double local = geom > 1e-9 ? (ssel - eps * selG[size_t(ci)]) / geom : 0.0;
                    fm[j] = float(fadeSel * local + (1 - fadeSel) * selG[size_t(ci)]);
                }
            }, 4);
            bool contributed = false;
            std::atomic<bool> any{false};
            parallelFor(0, OH, [&](int Y) {
                bool rowAny = false;
                for (int X = 0; X < OW; ++X) {
                    const double x = (X + 0.5) / scale - 0.5, y = (Y + 0.5) / scale - 0.5;  // within the part
                    const double gu = std::max(0.0, std::min(FW - 1.001, x / cell)), gv = std::max(0.0, std::min(FH - 1.001, y / cell));
                    const int u0 = int(gu), v0 = int(gv);
                    const float fu = float(gu - u0), fv = float(gv - v0);
                    auto lerp = [&](const std::vector<float>& f) {
                        const size_t j = size_t(v0) * FW + u0;
                        return (1 - fu) * (1 - fv) * f[j] + fu * (1 - fv) * f[j + 1] + (1 - fu) * fv * f[j + FW] + fu * fv * f[j + FW + 1];
                    };
                    const float m = lerp(fm);
                    const double sx = rx0 + x + lerp(fdx), sy = ry0 + y + lerp(fdy);
                    // how many frames cover this pixel (whatever their weight here): the edges of a drift
                    if (sx >= 0 && sy >= 0 && sx <= W - 1 && sy <= H - 1) {
                        const size_t o = size_t(Y) * OW + X;
                        if (cover[o] < 65535) ++cover[o];
                    }
                    if (m <= 1e-6f) continue;
                    float v[3];
                    bool ok = true;
                    for (int c = 0; c < ch && ok; ++c) ok = bicubic(F.plane(std::min(c, F.channels - 1)), W, H, sx, sy, v[c]);
                    if (!ok) continue;
                    const size_t o = size_t(Y) * OW + X;
                    for (int c = 0; c < ch; ++c) acc[o * ch + c] += m * kb * v[c];
                    wacc[o] += m;
                    rowAny = true;
                }
                if (rowAny) any = true;
            }, 8);
            contributed = any;
            if (contributed) usedFrames.push_back(i);
        }
        done = int(e);
        if (!report(0.45 + 0.55 * double(done) / std::max<size_t>(1, stackOrder.size()),
                    tr("重ね合わせ中… ") + std::to_string(done) + " / " + std::to_string(stackOrder.size()))) {
            error = tr("中止しました");
            return false;
        }
    }
    if (usedFrames.empty()) { error = tr("重ねられるフレームがありません（位置合わせに失敗しました）"); return false; }

    // 6. the result (the Moon / the Sun: only what the frames cover well)
    int cx0 = 0, cy0 = 0, cx1 = OW - 1, cy1 = OH - 1;
    if (!planet && opts.autoCrop) {
        uint16_t maxC = 0;
        for (uint16_t c : cover) maxC = std::max(maxC, c);
        const uint16_t need = uint16_t(std::max(1, int(0.8 * maxC)));
        // rows and columns where most pixels are covered well
        auto good = [&](int X, int Y) { return cover[size_t(Y) * OW + X] >= need; };
        auto rowOk = [&](int Y) { int n = 0; for (int X = 0; X < OW; ++X) n += good(X, Y); return n > OW / 2; };
        auto colOk = [&](int X) { int n = 0; for (int Y = 0; Y < OH; ++Y) n += good(X, Y); return n > OH / 2; };
        while (cy0 < cy1 && !rowOk(cy0)) ++cy0;
        while (cy1 > cy0 && !rowOk(cy1)) --cy1;
        while (cx0 < cx1 && !colOk(cx0)) ++cx0;
        while (cx1 > cx0 && !colOk(cx1)) --cx1;
    }
    const int ow = cx1 - cx0 + 1, oh = cy1 - cy0 + 1;
    Image res(ow, oh, ch);
    res.meta = anchorImg.meta;
    res.cfa = CFAPattern::None;
    for (int Y = 0; Y < oh; ++Y)
        for (int X = 0; X < ow; ++X) {
            const size_t o = size_t(Y + cy0) * OW + (X + cx0);
            for (int c = 0; c < ch; ++c)
                res.plane(c)[size_t(Y) * ow + X] = wacc[o] > 0 ? acc[o * ch + c] / wacc[o] : 0.0f;
        }
    res.meta.history.push_back("lucky stack " + std::to_string(usedFrames.size()) + " frames");
    out.image = std::move(res);
    out.framesStacked = int(usedFrames.size());
    out.framesCandidates = C;
    out.anchor = anchor;
    out.scale = scale;
    out.roiX = rx0 + int(std::lround(cx0 / scale));
    out.roiY = ry0 + int(std::lround(cy0 / scale));
    out.roiW = int(std::lround(ow / scale));
    out.roiH = int(std::lround(oh / scale));
    for (int a = 0; a < nAP; ++a) {
        AlignmentPoint p;
        p.x = aps[size_t(a)].x - rx0 - cx0 / scale;
        p.y = aps[size_t(a)].y - ry0 - cy0 / scale;
        p.size = S;
        p.frames = apFrames[size_t(a)];
        out.points.push_back(p);
    }
    std::sort(usedFrames.begin(), usedFrames.end());
    out.used = usedFrames;
    double shiftSum = 0;
    long shiftCount = 0;
    for (const Measure& M : meas) {
        shiftSum += M.shiftSum;
        shiftCount += M.shifts;
    }
    out.meanLocalShift = shiftCount > 0 ? shiftSum / double(shiftCount) : 0.0;
    out.message = std::to_string(out.framesStacked) + tr(" フレームを重ねました（使えるフレーム ") + std::to_string(usable) + tr(" 枚の上位 ") +
                  std::to_string(N) + tr(" 枚") + (localSel ? tr("、合わせる点ごとに選択") : "") + tr("、基準 ") + std::to_string(Rn) + tr(" 枚");
    if (nAP > 0) out.message += tr("、合わせる点 ") + std::to_string(nAP) + tr(" 個・局所のずれ 平均 ") + fmt("%.2f", out.meanLocalShift) + " px";
    if (scale > 1) out.message += tr("、") + fmt("%.1f", scale) + tr(" 倍の大きさ");
    out.message += tr("）");
    return true;
}

}  // namespace lucky
}  // namespace astro
