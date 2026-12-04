#include "algo/Align.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "core/Parallel.hpp"

namespace astro {
namespace {

struct Plane {
    int w = 0, h = 0;
    std::vector<float> v;
    float at(int x, int y) const { return v[size_t(y) * w + x]; }
};

// luminance (Bayer: 2x2 cells -> half resolution)
Plane luminance(const Image& img, int& scale) {
    Plane p;
    if (img.isCFA()) {
        scale = 2;
        p.w = img.width / 2;
        p.h = img.height / 2;
        p.v.resize(size_t(p.w) * p.h);
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x)
                p.v[size_t(y) * p.w + x] = 0.25f * (img.at(2 * x, 2 * y) + img.at(2 * x + 1, 2 * y) +
                                                    img.at(2 * x, 2 * y + 1) + img.at(2 * x + 1, 2 * y + 1));
    } else {
        scale = 1;
        p.w = img.width;
        p.h = img.height;
        p.v.resize(size_t(p.w) * p.h);
        for (size_t i = 0; i < p.v.size(); ++i) {
            float s = 0;
            for (int c = 0; c < img.channels; ++c) s += img.plane(c)[i];
            p.v[i] = s / img.channels;
        }
    }
    for (auto& x : p.v)
        if (x != x) x = 0;
    return p;
}

Plane gradient(const Plane& p) {
    Plane g;
    g.w = p.w;
    g.h = p.h;
    g.v.assign(p.v.size(), 0.0f);
    for (int y = 1; y + 1 < p.h; ++y)
        for (int x = 1; x + 1 < p.w; ++x)
            g.v[size_t(y) * p.w + x] = std::fabs(p.at(x + 1, y) - p.at(x - 1, y)) + std::fabs(p.at(x, y + 1) - p.at(x, y - 1));
    return g;
}

Plane half(const Plane& p) {
    Plane h;
    h.w = std::max(1, p.w / 2);
    h.h = std::max(1, p.h / 2);
    h.v.resize(size_t(h.w) * h.h);
    for (int y = 0; y < h.h; ++y)
        for (int x = 0; x < h.w; ++x) {
            const int x0 = std::min(p.w - 1, 2 * x), y0 = std::min(p.h - 1, 2 * y);
            const int x1 = std::min(p.w - 1, x0 + 1), y1 = std::min(p.h - 1, y0 + 1);
            h.v[size_t(y) * h.w + x] = 0.25f * (p.at(x0, y0) + p.at(x1, y0) + p.at(x0, y1) + p.at(x1, y1));
        }
    return h;
}

// mean absolute difference over the overlap (sub-sampled)
double cost(const Plane& a, const Plane& b, int sx, int sy, int step) {
    const int x0 = std::max(1, 1 - sx), x1 = std::min(a.w - 1, b.w - 1 - sx);
    const int y0 = std::max(1, 1 - sy), y1 = std::min(a.h - 1, b.h - 1 - sy);
    if (x1 - x0 < a.w / 3 || y1 - y0 < a.h / 3) return std::numeric_limits<double>::max();
    double s = 0;
    size_t n = 0;
    for (int y = y0; y < y1; y += step)
        for (int x = x0; x < x1; x += step) {
            s += std::fabs(a.at(x, y) - b.at(x + sx, y + sy));
            ++n;
        }
    return n ? s / n : std::numeric_limits<double>::max();
}

}  // namespace

// Lucas-Kanade refinement of a translation on the luminance planes: img(x + d) ~ ref(x)
bool refineShift(const Plane& r, const Plane& im, double& dx, double& dy) {
    auto sample = [&](double x, double y) -> double {
        const int x0 = int(std::floor(x)), y0 = int(std::floor(y));
        if (x0 < 0 || y0 < 0 || x0 + 1 >= im.w || y0 + 1 >= im.h) return NAN;
        const double fx = x - x0, fy = y - y0;
        return (1 - fx) * (1 - fy) * im.at(x0, y0) + fx * (1 - fy) * im.at(x0 + 1, y0) +
               (1 - fx) * fy * im.at(x0, y0 + 1) + fx * fy * im.at(x0 + 1, y0 + 1);
    };
    const double sx0 = dx, sy0 = dy;
    const int step = std::max(1, int(std::sqrt(double(r.w) * r.h / 400000.0)));
    for (int it = 0; it < 8; ++it) {
        double sr = 0, si = 0;
        size_t n = 0;
        for (int y = 2; y < r.h - 2; y += step)
            for (int x = 2; x < r.w - 2; x += step) {
                const double v = sample(x + dx, y + dy);
                if (v != v) continue;
                sr += r.at(x, y);
                si += v;
                ++n;
            }
        if (n < 100) return false;
        const double mr = sr / n, mi = si / n;  // brightness offset between the frames
        double h11 = 0, h12 = 0, h22 = 0, b1 = 0, b2 = 0;
        for (int y = 2; y < r.h - 2; y += step)
            for (int x = 2; x < r.w - 2; x += step) {
                const double v = sample(x + dx, y + dy);
                if (v != v) continue;
                const double gx = 0.5 * (r.at(x + 1, y) - r.at(x - 1, y));
                const double gy = 0.5 * (r.at(x, y + 1) - r.at(x, y - 1));
                const double e = (r.at(x, y) - mr) - (v - mi);
                h11 += gx * gx; h12 += gx * gy; h22 += gy * gy;
                b1 += gx * e; b2 += gy * e;
            }
        const double det = h11 * h22 - h12 * h12;
        if (det <= 1e-20) return false;
        const double ddx = (h22 * b1 - h12 * b2) / det, ddy = (h11 * b2 - h12 * b1) / det;
        // ref(x) ~ img(x + d + delta) ~ img(x + d) + grad * delta  =>  delta solves H delta = sum(grad * e)
        dx += ddx;
        dy += ddy;
        if (std::fabs(dx - sx0) > 1.5 || std::fabs(dy - sy0) > 1.5) return false;
        if (std::fabs(ddx) < 1e-3 && std::fabs(ddy) < 1e-3) break;
    }
    return true;
}

bool estimateShift(const Image& ref, const Image& img, double& dx, double& dy, int maxShift, int coarsest) {
    dx = dy = 0;
    if (ref.width != img.width || ref.height != img.height || ref.isCFA() != img.isCFA()) return false;
    int scale = 1;
    const Plane lumRef = luminance(ref, scale), lumImg = luminance(img, scale);
    std::vector<Plane> A{gradient(lumRef)}, B{gradient(lumImg)};
    while (std::max(A.back().w, A.back().h) > std::max(32, coarsest)) {
        A.push_back(half(A.back()));
        B.push_back(half(B.back()));
    }
    const int levels = static_cast<int>(A.size());
    // coarsest level: exhaustive search
    const int R = std::max(2, int(std::ceil(double(maxShift) / scale / (1 << (levels - 1)))) + 1);
    int bx = 0, by = 0;
    double best = std::numeric_limits<double>::max();
    {
        const Plane& a = A.back();
        const Plane& b = B.back();
        std::vector<double> costs(size_t(2 * R + 1) * (2 * R + 1));
        parallelFor(-R, R + 1, [&](int sy) {
            for (int sx = -R; sx <= R; ++sx) costs[size_t(sy + R) * (2 * R + 1) + (sx + R)] = cost(a, b, sx, sy, 1);
        }, 1);
        for (int sy = -R; sy <= R; ++sy)
            for (int sx = -R; sx <= R; ++sx) {
                const double c = costs[size_t(sy + R) * (2 * R + 1) + (sx + R)];
                if (c < best) { best = c; bx = sx; by = sy; }
            }
    }
    // refine on the finer levels
    for (int l = levels - 2; l >= 0; --l) {
        bx *= 2;
        by *= 2;
        const Plane& a = A[size_t(l)];
        const Plane& b = B[size_t(l)];
        const int step = l == 0 ? 2 : 1;
        best = std::numeric_limits<double>::max();
        int nbx = bx, nby = by;
        for (int sy = by - 2; sy <= by + 2; ++sy)
            for (int sx = bx - 2; sx <= bx + 2; ++sx) {
                const double c = cost(a, b, sx, sy, step);
                if (c < best) { best = c; nbx = sx; nby = sy; }
            }
        bx = nbx;
        by = nby;
    }
    if (best == std::numeric_limits<double>::max()) return false;
    // sub-pixel: parabola through the costs around the minimum
    const Plane& a = A[0];
    const Plane& b = B[0];
    auto para = [](double cm, double c0, double cp) {
        const double den = cm - 2 * c0 + cp;
        return den > 1e-12 ? std::max(-0.5, std::min(0.5, 0.5 * (cm - cp) / den)) : 0.0;
    };
    const double c0 = cost(a, b, bx, by, 1);
    const double fx = para(cost(a, b, bx - 1, by, 1), c0, cost(a, b, bx + 1, by, 1));
    const double fy = para(cost(a, b, bx, by - 1, 1), c0, cost(a, b, bx, by + 1, 1));
    double sx = bx + fx, sy = by + fy;
    // precise sub-pixel shift (Lucas-Kanade); keeps the block matching result if it does not converge
    double lx = sx, ly = sy;
    if (refineShift(lumRef, lumImg, lx, ly)) { sx = lx; sy = ly; }
    dx = sx * scale;
    dy = sy * scale;
    return true;
}

}  // namespace astro
