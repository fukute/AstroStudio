#include "algo/Wavelet.hpp"

#include <algorithm>
#include <cmath>

#include "core/Parallel.hpp"
#include "core/Stats.hpp"

namespace astro {
namespace {

inline int mirror(int i, int n) {
    if (n == 1) return 0;
    while (i < 0 || i >= n) i = i < 0 ? -i : 2 * (n - 1) - i;
    return i;
}

// one smoothing step with the B3 kernel [1 4 6 4 1]/16 dilated by `step`
void b3Smooth(const std::vector<float>& in, std::vector<float>& out, int w, int h, int step) {
    static const float k[5] = {1 / 16.f, 4 / 16.f, 6 / 16.f, 4 / 16.f, 1 / 16.f};
    std::vector<float> tmp(in.size());
    parallelFor(0, h, [&](int y) {
        const float* r = in.data() + static_cast<size_t>(y) * w;
        float* d = tmp.data() + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            float s = 0;
            for (int t = -2; t <= 2; ++t) s += k[t + 2] * r[mirror(x + t * step, w)];
            d[x] = s;
        }
    }, 16);
    out.resize(in.size());
    parallelFor(0, h, [&](int y) {
        float* d = out.data() + static_cast<size_t>(y) * w;
        const float* rows[5];
        for (int t = -2; t <= 2; ++t) rows[t + 2] = tmp.data() + static_cast<size_t>(mirror(y + t * step, h)) * w;
        for (int x = 0; x < w; ++x)
            d[x] = k[0] * rows[0][x] + k[1] * rows[1][x] + k[2] * rows[2][x] + k[3] * rows[3][x] + k[4] * rows[4][x];
    }, 16);
}

}  // namespace

void starletSmooth(const std::vector<float>& in, std::vector<float>& out, int w, int h, int step) {
    b3Smooth(in, out, w, h, step);
}

void starletDecompose(const float* src, int w, int h, int nLayers, std::vector<std::vector<float>>& layers,
                      std::vector<float>& residual) {
    const size_t n = static_cast<size_t>(w) * h;
    std::vector<float> c(src, src + n), next;
    layers.assign(static_cast<size_t>(nLayers), {});
    for (int j = 0; j < nLayers; ++j) {
        b3Smooth(c, next, w, h, 1 << j);
        layers[j].resize(n);
        for (size_t i = 0; i < n; ++i) layers[j][i] = c[i] - next[i];
        c.swap(next);
    }
    residual.swap(c);
}

double starletNoiseFactor(int layer) {
    static const double f[] = {0.889, 0.200, 0.086, 0.041, 0.020, 0.010, 0.005};
    return f[std::min(6, std::max(0, layer))];
}

double starletNoiseSigma(const std::vector<float>& layer0) {
    std::vector<float> s;
    const size_t step = std::max<size_t>(1, layer0.size() / 1000000);
    for (size_t i = 0; i < layer0.size(); i += step) s.push_back(std::fabs(layer0[i]));
    const double mad = medianInPlace(s);
    return 1.4826 * mad / starletNoiseFactor(0);
}

}  // namespace astro
