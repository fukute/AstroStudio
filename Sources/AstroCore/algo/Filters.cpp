#include "algo/Filters.hpp"

#include <algorithm>
#include <cmath>

#include "algo/Resample.hpp"
#include "algo/ToneCurve.hpp"
#include "core/Parallel.hpp"
#include "gpu/Gpu.hpp"

namespace astro {

static inline int mirror(int i, int n) {
    if (n == 1) return 0;
    while (i < 0 || i >= n) i = i < 0 ? -i - 1 : 2 * n - i - 1;
    return i;
}

namespace {

// One "extended box" pass (Gwosdek et al. 2011): a box of radius r plus the weight alpha on the
// two next taps, so that the variance is exactly s2. Rows (horizontal) or columns, mirrored borders.
constexpr int kBoxRows = 4;  // rows of a horizontal box pass side by side (outside the lambda: MSVC)

void boxPass(const float* src, float* dst, int w, int h, int r, double alpha, bool horizontal) {
    const double inv = 1.0 / (2 * r + 1 + 2 * alpha);
    if (horizontal) {
        // Four rows at a time: each running sum waits for the one before it (one addition per pixel), four of
        // them go side by side. The same additions in the same order as one row at a time (the same result).
        parallelFor(0, (h + kBoxRows - 1) / kBoxRows, [&](int g) {
            const int y0 = g * kBoxRows, rows = std::min(kBoxRows, h - y0);
            const float* s[kBoxRows];
            float* d[kBoxRows];
            double acc[kBoxRows];
            for (int j = 0; j < kBoxRows; ++j) {
                const int y = y0 + std::min(j, rows - 1);  // (the last group: a row again, written twice the same)
                s[j] = src + static_cast<size_t>(y) * w;
                d[j] = dst + static_cast<size_t>(y) * w;
                acc[j] = 0;
                for (int i = -r; i <= r; ++i) acc[j] += s[j][mirror(i, w)];
            }
            auto edge = [&](int x) {
                const int lo = mirror(x - r - 1, w), hi = mirror(x + r + 1, w), out = mirror(x - r, w);
                for (int j = 0; j < kBoxRows; ++j) {
                    d[j][x] = static_cast<float>((acc[j] + alpha * (s[j][lo] + s[j][hi])) * inv);
                    acc[j] += s[j][hi] - s[j][out];
                }
            };
            const int x0 = std::min(w, r + 1), x1 = std::max(x0, w - r - 1);  // [x0, x1): no mirroring
            for (int x = 0; x < x0; ++x) edge(x);
            for (int x = x0; x < x1; ++x)
                for (int j = 0; j < kBoxRows; ++j) {
                    const float* t = s[j];
                    d[j][x] = static_cast<float>((acc[j] + alpha * (t[x - r - 1] + t[x + r + 1])) * inv);
                    acc[j] += t[x + r + 1] - t[x - r];
                }
            for (int x = x1; x < w; ++x) edge(x);
        }, 4);
    } else {
        const int chunk = 256;
        const int chunks = (w + chunk - 1) / chunk;
        parallelFor(0, chunks, [&](int c) {
            const int x0 = c * chunk, x1 = std::min(w, x0 + chunk);
            std::vector<double> acc(static_cast<size_t>(x1 - x0), 0.0);
            for (int i = -r; i <= r; ++i) {
                const float* s = src + static_cast<size_t>(mirror(i, h)) * w;
                for (int x = x0; x < x1; ++x) acc[x - x0] += s[x];
            }
            for (int y = 0; y < h; ++y) {
                float* d = dst + static_cast<size_t>(y) * w;
                const float* add = src + static_cast<size_t>(mirror(y + r + 1, h)) * w;
                const float* sub = src + static_cast<size_t>(mirror(y - r, h)) * w;
                const float* lo = src + static_cast<size_t>(mirror(y - r - 1, h)) * w;
                for (int x = x0; x < x1; ++x) {
                    d[x] = static_cast<float>((acc[x - x0] + alpha * (lo[x] + add[x])) * inv);
                    acc[x - x0] += add[x] - sub[x];
                }
            }
        }, 1);
    }
}

// Gaussian approximated by three extended box filters (constant time per pixel for large sigma)
void boxGaussian(const float* src, float* dst, int w, int h, double sigma) {
    const int n = 3;
    const double s2 = sigma * sigma / n;  // variance of one pass
    const int r = static_cast<int>(std::floor(0.5 * std::sqrt(12.0 * s2 + 1.0) - 0.5));
    const double alpha = (2 * r + 1) * (s2 - r * (r + 1) / 3.0) / (2.0 * ((r + 1.0) * (r + 1.0) - s2));
    const size_t total = static_cast<size_t>(w) * h;
    // the first pass reads src, the last writes dst (no copies; src is read only by the first pass, so it may be dst)
    Scratch a(total), b(total);
    for (int i = 0; i < n; ++i) {
        boxPass(i == 0 ? src : a.data(), b.data(), w, h, r, alpha, true);
        boxPass(b.data(), i == n - 1 ? dst : a.data(), w, h, r, alpha, false);
    }
}

}  // namespace

WideBlur wideBlur(int w, int h, double sigma) {
    WideBlur b;
    const int k = std::min(16, int(sigma / 3.0));
    if (k < 2 || w < 16 * k || h < 16 * k) return b;
    b.w = (w + k - 1) / k;
    b.h = (h + k - 1) / k;
    // the averages of k x k pixels are a blur themselves: (k^2 - 1) / 12
    b.sigma = std::sqrt(sigma * sigma - (double(k) * k - 1) / 12.0) / k;
    return b;
}

void gaussianBlurPlane(const float* src, float* dst, int w, int h, double sigma) {
    const size_t n = static_cast<size_t>(w) * h;
    if (sigma < 0.05) { std::copy(src, src + n, dst); return; }
    // GPU (Metal) for large planes when it is on (the same filters)
    if (n >= (size_t(1) << 18) && gpu::enabled() && gpu::gaussianBlurPlane(src, dst, w, h, sigma)) return;
    // wide: on a smaller picture (the result has no detail finer than its pixels), then back to the size
    if (const WideBlur b = wideBlur(w, h, sigma)) {
        Scratch small(size_t(b.w) * b.h), blurred(size_t(b.w) * b.h);
        gpu::CPUOnly here;  // (the device had its chance)
        resamplePlanes(src, w, h, 1, small.data(), b.w, b.h);
        gaussianBlurPlane(small.data(), blurred.data(), b.w, b.h, b.sigma);
        resamplePlanes(blurred.data(), b.w, b.h, 1, dst, w, h);
        return;
    }
    // large radii: repeated box filters (much faster than the direct convolution)
    if (sigma >= 6.0 && w > 8 && h > 8) { boxGaussian(src, dst, w, h, sigma); return; }
    const int r = std::max(1, static_cast<int>(std::ceil(3.0 * sigma)));
    std::vector<float> k(2 * r + 1);
    double sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[i + r] = static_cast<float>(std::exp(-0.5 * i * i / (sigma * sigma)));
    for (auto& v : k) v = static_cast<float>(v / sum);
    Scratch tmp(n);
    parallelFor(0, h, [&](int y) {
        const float* s = src + static_cast<size_t>(y) * w;
        float* d = tmp.data() + static_cast<size_t>(y) * w;
        auto edge = [&](int x) {
            float acc = 0;
            for (int i = -r; i <= r; ++i) acc += k[i + r] * s[mirror(x + i, w)];
            d[x] = acc;
        };
        const int x0 = std::min(w, r), x1 = std::max(x0, w - r);  // [x0, x1): no mirroring
        for (int x = 0; x < x0; ++x) edge(x);
        // tap by tap over a stretch of pixels: the same additions in the same order as pixel by pixel, many side by side
        constexpr int kStretch = 256;
        for (int a = x0; a < x1; a += kStretch) {
            const int n1 = std::min(kStretch, x1 - a);
            float acc[kStretch] = {0};
            for (int i = -r; i <= r; ++i) {
                const float kk = k[i + r];
                const float* t = s + a + i;
                for (int j = 0; j < n1; ++j) acc[j] += kk * t[j];
            }
            std::copy(acc, acc + n1, d + a);
        }
        for (int x = x1; x < w; ++x) edge(x);
    }, 16);
    parallelFor(0, h, [&](int y) {
        float* d = dst + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) d[x] = 0;
        for (int i = -r; i <= r; ++i) {
            const float* s = tmp.data() + static_cast<size_t>(mirror(y + i, h)) * w;
            const float kk = k[i + r];
            for (int x = 0; x < w; ++x) d[x] += kk * s[x];
        }
    }, 16);
}

Image gaussianBlur(const Image& img, double sigma) {
    Image out = img;
    if (img.isCFA()) {
        // blur each color sub-lattice separately (G uses both G positions of the 2x2 cell)
        const int cw = img.width / 2, ch = img.height / 2;
        std::vector<float> sub(static_cast<size_t>(cw) * ch), res(sub.size());
        for (int dy = 0; dy < 2; ++dy)
            for (int dx = 0; dx < 2; ++dx) {
                for (int y = 0; y < ch; ++y)
                    for (int x = 0; x < cw; ++x) sub[static_cast<size_t>(y) * cw + x] = img.at(2 * x + dx, 2 * y + dy);
                gaussianBlurPlane(sub.data(), res.data(), cw, ch, sigma / 2.0);
                for (int y = 0; y < ch; ++y)
                    for (int x = 0; x < cw; ++x) out.at(2 * x + dx, 2 * y + dy) = res[static_cast<size_t>(y) * cw + x];
            }
        return out;
    }
    for (int c = 0; c < img.channels; ++c) gaussianBlurPlane(img.plane(c), out.plane(c), img.width, img.height, sigma);
    return out;
}

std::vector<float> luminancePlane(const Image& img) {
    std::vector<float> L(img.planeSize());
    if (img.channels >= 3) {
        const float *R = img.plane(0), *G = img.plane(1), *B = img.plane(2);
        for (size_t i = 0; i < L.size(); ++i) L[i] = luminance(R[i], G[i], B[i]);
    } else {
        std::copy(img.plane(0), img.plane(0) + L.size(), L.begin());
    }
    return L;
}

// 1D running minimum (or maximum) over [i-r, i+r] (van Herk / Gil-Werman, O(1) per sample)
template <class Pick>
static void runningPick(const float* in, float* out, int n, int r, size_t stride, std::vector<float>& g,
                        std::vector<float>& hh, Pick pick) {
    const int win = 2 * r + 1;
    const int m = n + 2 * r;
    g.resize(m);
    hh.resize(m);
    auto val = [&](int i) { return in[size_t(std::min(n - 1, std::max(0, i - r))) * stride]; };
    for (int b = 0; b < m; b += win) {
        const int e = std::min(m, b + win);
        g[b] = val(b);
        for (int i = b + 1; i < e; ++i) g[i] = pick(g[i - 1], val(i));
        hh[e - 1] = val(e - 1);
        for (int i = e - 2; i >= b; --i) hh[i] = pick(hh[i + 1], val(i));
    }
    for (int x = 0; x < n; ++x) out[size_t(x) * stride] = pick(hh[x], g[x + 2 * r]);
}

template <class Pick>
static void squareFilter(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r, Pick pick) {
    Scratch tmp(in.size());
    out.resize(in.size());
    parallelFor(0, h, [&](int y) {
        std::vector<float> g, hh;
        runningPick(in.data() + size_t(y) * w, tmp.data() + size_t(y) * w, w, r, 1, g, hh, pick);
    }, 8);
    // columns: strips of 64 at a time, read row by row (one column at a time reads the memory far apart)
    constexpr int kStrip = 64;
    const int strips = (w + kStrip - 1) / kStrip;
    const int win = 2 * r + 1, m = h + 2 * r;
    parallelFor(0, strips, [&](int sIdx) {
        const int x0 = sIdx * kStrip, cw = std::min(kStrip, w - x0);
        std::vector<float> g(size_t(m) * cw), hh(size_t(m) * cw);
        auto row = [&](int i) { return tmp.data() + size_t(std::min(h - 1, std::max(0, i - r))) * w + x0; };
        for (int b = 0; b < m; b += win) {
            const int e = std::min(m, b + win);
            std::copy(row(b), row(b) + cw, g.data() + size_t(b) * cw);
            for (int i = b + 1; i < e; ++i) {
                const float* v = row(i);
                const float* prev = g.data() + size_t(i - 1) * cw;
                float* cur = g.data() + size_t(i) * cw;
                for (int j = 0; j < cw; ++j) cur[j] = pick(prev[j], v[j]);
            }
            std::copy(row(e - 1), row(e - 1) + cw, hh.data() + size_t(e - 1) * cw);
            for (int i = e - 2; i >= b; --i) {
                const float* v = row(i);
                const float* next = hh.data() + size_t(i + 1) * cw;
                float* cur = hh.data() + size_t(i) * cw;
                for (int j = 0; j < cw; ++j) cur[j] = pick(next[j], v[j]);
            }
        }
        for (int y = 0; y < h; ++y) {
            const float* a = hh.data() + size_t(y) * cw;
            const float* b = g.data() + size_t(y + 2 * r) * cw;
            float* d = out.data() + size_t(y) * w + x0;
            for (int j = 0; j < cw; ++j) d[j] = pick(a[j], b[j]);
        }
    }, 1);
}

void minFilterPlane(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r) {
    squareFilter(in, out, w, h, r, [](float a, float b) { return std::min(a, b); });
}

void maxFilterPlane(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r) {
    squareFilter(in, out, w, h, r, [](float a, float b) { return std::max(a, b); });
}

void smoothOpeningPlane(const float* in, std::vector<float>& out, int w, int h, int r) {
    const int hw = (w + 1) / 2, hh = (h + 1) / 2;
    std::vector<float> small(size_t(hw) * hh), a(small.size());
    gpu::CPUOnly here;
    resamplePlanes(in, w, h, 1, small.data(), hw, hh);
    gaussianBlurPlane(small.data(), a.data(), hw, hh, kHalfSigma);
    openingPlane(a, small, hw, hh, std::max(1, (r + 1) / 2));
    out.resize(size_t(w) * h);
    resamplePlanes(small.data(), hw, hh, 1, out.data(), w, h);
}

void openingPlane(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r) {
    std::vector<float> m;
    minFilterPlane(in, m, w, h, r);
    maxFilterPlane(m, out, w, h, r);
}

}  // namespace astro
