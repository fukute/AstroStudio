#include "algo/Inpaint.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/Parallel.hpp"

namespace astro {
namespace {

struct Level {
    int w = 0, h = 0;
    std::vector<float> v;
    std::vector<uint8_t> known;
    std::vector<uint32_t> unknownList;
};

uint64_t mix64(uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// standard normal value for a frame position (same everywhere this position is drawn)
double gaussAt(int64_t x, int64_t y, int c) {
    const uint64_t k = mix64(static_cast<uint64_t>(x) * 0x1F123BB5ull ^ (static_cast<uint64_t>(y) << 21) ^
                             (static_cast<uint64_t>(c) << 58));
    const double u1 = ((k >> 11) + 0.5) * (1.0 / 9007199254740992.0);
    const double u2 = ((mix64(k) >> 11) + 0.5) * (1.0 / 9007199254740992.0);
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(6.283185307179586 * u2);
}

// replaces unknown pixels by the mean of their neighbours (red-black Gauss-Seidel)
void relax(Level& L, int iterations) {
    const int w = L.w, h = L.h;
    for (int it = 0; it < iterations; ++it)
        for (int parity = 0; parity < 2; ++parity)
            for (uint32_t idx : L.unknownList) {
                const int x = static_cast<int>(idx % w), y = static_cast<int>(idx / w);
                if (((x + y) & 1) != parity) continue;
                double s = 0;
                int n = 0;
                if (x > 0) { s += L.v[idx - 1]; ++n; }
                if (x < w - 1) { s += L.v[idx + 1]; ++n; }
                if (y > 0) { s += L.v[idx - w]; ++n; }
                if (y < h - 1) { s += L.v[idx + w]; ++n; }
                if (n) L.v[idx] = static_cast<float>(s / n);
            }
}

void buildUnknownList(Level& L) {
    L.unknownList.clear();
    for (size_t i = 0; i < L.known.size(); ++i)
        if (!L.known[i]) L.unknownList.push_back(static_cast<uint32_t>(i));
}

}  // namespace

void inpaint(Image& img, const std::vector<float>& weight, bool addNoise, bool replaceOnly) {
    const int W = img.width, H = img.height;
    if (weight.size() != img.planeSize() || W == 0 || H == 0) return;
    int x0 = W, x1 = -1, y0 = H, y1 = -1;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (weight[size_t(y) * W + x] > 0.02f) {
                x0 = std::min(x0, x); x1 = std::max(x1, x);
                y0 = std::min(y0, y); y1 = std::max(y1, y);
            }
    if (x1 < 0) return;
    const int margin = 8;
    x0 = std::max(0, x0 - margin); y0 = std::max(0, y0 - margin);
    x1 = std::min(W - 1, x1 + margin); y1 = std::min(H - 1, y1 + margin);
    const int bw = x1 - x0 + 1, bh = y1 - y0 + 1;
    const int64_t ox = img.meta.fullWidth > 0 ? img.meta.originX : 0;
    const int64_t oy = img.meta.fullWidth > 0 ? img.meta.originY : 0;

    parallelFor(0, img.channels, [&](int c) {
        // ---- pyramid
        std::vector<Level> levels(1);
        levels.reserve(16);  // references into the vector stay valid
        Level& L0 = levels[0];
        L0.w = bw; L0.h = bh;
        L0.v.resize(size_t(bw) * bh);
        L0.known.resize(size_t(bw) * bh);
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x) {
                const size_t i = size_t(y) * bw + x;
                const float v = img.at(x0 + x, y0 + y, c);
                const bool hole = weight[size_t(y0 + y) * W + x0 + x] > 0.02f || !std::isfinite(v);
                L0.known[i] = hole ? 0 : 1;
                L0.v[i] = hole ? 0.0f : v;
            }
        while (levels.back().w > 4 && levels.back().h > 4 && levels.size() < 14) {
            const Level& f = levels.back();
            Level g;
            g.w = (f.w + 1) / 2;
            g.h = (f.h + 1) / 2;
            g.v.assign(size_t(g.w) * g.h, 0.0f);
            g.known.assign(size_t(g.w) * g.h, 0);
            for (int y = 0; y < g.h; ++y)
                for (int x = 0; x < g.w; ++x) {
                    double s = 0;
                    int n = 0;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) {
                            const int fx = 2 * x + dx, fy = 2 * y + dy;
                            if (fx >= f.w || fy >= f.h) continue;
                            const size_t fi = size_t(fy) * f.w + fx;
                            if (f.known[fi]) { s += f.v[fi]; ++n; }
                        }
                    if (n) {
                        g.v[size_t(y) * g.w + x] = static_cast<float>(s / n);
                        g.known[size_t(y) * g.w + x] = 1;
                    }
                }
            levels.push_back(std::move(g));
        }
        // ---- coarsest level: start from the mean of the known pixels
        {
            Level& top = levels.back();
            double s = 0;
            size_t n = 0;
            for (size_t i = 0; i < top.v.size(); ++i)
                if (top.known[i]) { s += top.v[i]; ++n; }
            const float mean = n ? static_cast<float>(s / n) : 0.0f;
            for (size_t i = 0; i < top.v.size(); ++i)
                if (!top.known[i]) top.v[i] = mean;
            buildUnknownList(top);
            relax(top, 300);
        }
        // ---- finer levels: start from the coarser solution, then relax
        for (int k = static_cast<int>(levels.size()) - 2; k >= 0; --k) {
            Level& f = levels[k];
            const Level& g = levels[k + 1];
            for (int y = 0; y < f.h; ++y)
                for (int x = 0; x < f.w; ++x) {
                    const size_t i = size_t(y) * f.w + x;
                    if (!f.known[i]) f.v[i] = g.v[size_t(std::min(g.h - 1, y / 2)) * g.w + std::min(g.w - 1, x / 2)];
                }
            buildUnknownList(f);
            relax(f, k == 0 ? 60 : 40);
        }
        // ---- noise of the surroundings
        double sigma = 0;
        if (addNoise) {
            std::vector<float> res;
            for (int y = 1; y < bh - 1; ++y)
                for (int x = 1; x < bw - 1; ++x) {
                    const size_t i = size_t(y) * bw + x;
                    if (!L0.known[i] || !L0.known[i - 1] || !L0.known[i + 1] || !L0.known[i - bw] || !L0.known[i + bw]) continue;
                    res.push_back(std::fabs(L0.v[i] - 0.25f * (L0.v[i - 1] + L0.v[i + 1] + L0.v[i - bw] + L0.v[i + bw])));
                }
            if (res.size() >= 16) {
                std::nth_element(res.begin(), res.begin() + long(res.size() / 2), res.end());
                sigma = 1.4826 * res[res.size() / 2] / std::sqrt(1.25);
            }
        }
        // ---- write back
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x) {
                const size_t i = size_t(y) * bw + x;
                if (L0.known[i]) continue;
                const int ix = x0 + x, iy = y0 + y;
                float f = L0.v[i];
                if (sigma > 0) f += static_cast<float>(sigma * gaussAt(ox + ix, oy + iy, c));
                float& d = img.at(ix, iy, c);
                const float wgt = std::min(1.0f, std::max(0.0f, weight[size_t(iy) * W + ix]));
                if (replaceOnly || !std::isfinite(d)) d = f;
                else d = d + wgt * (f - d);
            }
    }, 1);
}

}  // namespace astro
