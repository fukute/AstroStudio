#include "algo/Resample.hpp"

#include <algorithm>
#include <cmath>

#include "core/Parallel.hpp"
#include "gpu/Gpu.hpp"

namespace astro {

ResampleTaps resampleTaps(int n, int m) {
    ResampleTaps t;
    t.offset.reserve(size_t(m) + 1);
    const double s = double(n) / m;
    for (int i = 0; i < m; ++i) {
        t.offset.push_back(int(t.index.size()));
        if (s >= 1.0) {
            const double a = i * s, b = (i + 1) * s;
            const int k0 = int(std::floor(a)), k1 = std::min(n - 1, int(std::ceil(b)) - 1);
            for (int k = k0; k <= k1; ++k) {
                const double w = std::min(b, double(k + 1)) - std::max(a, double(k));
                if (w <= 0) continue;
                t.index.push_back(k);
                t.weight.push_back(float(w));
            }
        } else {
            const double x = (i + 0.5) * s - 0.5;
            const int xi = int(std::floor(x));
            const double f = x - xi, f2 = f * f, f3 = f2 * f;
            const double w[4] = {-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1, -1.5 * f3 + 2 * f2 + 0.5 * f,
                                 0.5 * f3 - 0.5 * f2};
            for (int k = 0; k < 4; ++k) {
                t.index.push_back(std::min(n - 1, std::max(0, xi - 1 + k)));
                t.weight.push_back(float(w[k]));
            }
        }
    }
    t.offset.push_back(int(t.index.size()));
    return t;
}

void resamplePlanes(const float* src, int w, int h, int channels, float* dst, int outW, int outH) {
    const ResampleTaps tx = resampleTaps(w, outW), ty = resampleTaps(h, outH);
    if (size_t(outW) * outH * channels >= (size_t(1) << 18) && gpu::enabled() &&
        gpu::resample(src, w, h, channels, dst, outW, outH, tx, ty))
        return;
    // rows: contiguous reads
    std::vector<float> tmp(size_t(outW) * h * channels);
    parallelFor(0, channels * h, [&](int row) {
        const float* s = src + size_t(row) * w;
        float* d = tmp.data() + size_t(row) * outW;
        for (int x = 0; x < outW; ++x) {
            float acc = 0, ws = 0;
            for (int k = tx.offset[x]; k < tx.offset[x + 1]; ++k) {
                const float v = s[tx.index[k]];
                if (v != v) continue;
                acc += tx.weight[k] * v;
                ws += tx.weight[k];
            }
            d[x] = ws != 0 ? acc / ws : 0.0f;
        }
    }, 8);
    // columns: whole rows are combined (no strided reads)
    parallelFor(0, channels * outH, [&](int row) {
        const int c = row / outH, y = row % outH;
        float* d = dst + size_t(row) * outW;
        std::vector<float> ws(size_t(outW), 0.0f);
        std::fill(d, d + outW, 0.0f);
        for (int k = ty.offset[y]; k < ty.offset[y + 1]; ++k) {
            const float wk = ty.weight[k];
            const float* s = tmp.data() + (size_t(c) * h + ty.index[k]) * outW;
            for (int x = 0; x < outW; ++x) {
                const float v = s[x];
                if (v != v) continue;
                d[x] += wk * v;
                ws[size_t(x)] += wk;
            }
        }
        for (int x = 0; x < outW; ++x) d[x] = ws[size_t(x)] != 0 ? d[x] / ws[size_t(x)] : 0.0f;
    }, 4);
}

}  // namespace astro
