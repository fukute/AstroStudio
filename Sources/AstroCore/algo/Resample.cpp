#include "algo/Resample.hpp"

#include <algorithm>
#include <cmath>

#include "core/Parallel.hpp"
#include "gpu/Gpu.hpp"

namespace astro {

namespace {

// Shrinking by a little (4144 -> 3840 pixels): some output pixels lie on one input pixel, some half way between two,
// and that place moves on slowly over the picture. The noise of the first is kept and of the second averaged: a
// lattice of grainy and smooth squares every 13 pixels over a dark sky (stronger still after a sharpening). So every
// output pixel averages as much as the one that averages the most: the weights w are smoothed by (a, 1 - 2a, a)
// until the sum of their squares (the noise that is left) is the same everywhere.
void evenNoise(ResampleTaps& t, int n) {
    const int m = int(t.offset.size()) - 1;
    std::vector<double> power(static_cast<size_t>(std::max(0, m)));
    double least = 1e30, most = 0;
    for (int i = 0; i < m; ++i) {
        double s = 0, q = 0;
        for (int k = t.offset[size_t(i)]; k < t.offset[size_t(i) + 1]; ++k) {
            s += t.weight[size_t(k)];
            q += double(t.weight[size_t(k)]) * t.weight[size_t(k)];
        }
        power[size_t(i)] = q / (s * s);
        least = std::min(least, power[size_t(i)]);
        most = std::max(most, power[size_t(i)]);
    }
    if (m < 1 || most - least < 0.01 * least) return;  // (a whole factor, or very much smaller: even already)
    ResampleTaps o;
    o.offset.reserve(size_t(m) + 1);
    std::vector<double> w, v;
    for (int i = 0; i < m; ++i) {
        const int k0 = t.offset[size_t(i)], c = t.offset[size_t(i) + 1] - k0;
        double s = 0;
        w.assign(size_t(c) + 2, 0.0);
        for (int k = 0; k < c; ++k) s += w[size_t(k) + 1] = t.weight[size_t(k0 + k)];
        for (double& x : w) x /= s;
        auto smoothed = [&](double a) {
            v.assign(w.size(), 0.0);
            double q = 0;
            for (size_t k = 0; k < w.size(); ++k) {
                v[k] = (1 - 2 * a) * w[k] + a * ((k > 0 ? w[k - 1] : 0.0) + (k + 1 < w.size() ? w[k + 1] : 0.0));
                q += v[k] * v[k];
            }
            return q;
        };
        double lo = 0, hi = 0.25;
        for (int step = 0; step < 24; ++step) {
            const double a = 0.5 * (lo + hi);
            (smoothed(a) > least ? lo : hi) = a;
        }
        smoothed(hi < 1e-6 ? 0.0 : hi);
        o.offset.push_back(int(o.index.size()));
        const int first = t.index[size_t(k0)] - 1;  // (the taps of a shrink follow each other)
        for (size_t k = 0; k < v.size(); ++k) {
            if (v[k] < 1e-7) continue;
            o.index.push_back(std::min(n - 1, std::max(0, first + int(k))));
            o.weight.push_back(float(v[k]));
        }
    }
    o.offset.push_back(int(o.index.size()));
    t = std::move(o);
}

}  // namespace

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
    if (s > 1.0) evenNoise(t, n);
    return t;
}

void resampleRow(const float* s, float* d, int outW, const ResampleTaps& tx) {
    for (int x = 0; x < outW; ++x) {
        float acc = 0, ws = 0;
        for (int k = tx.offset[size_t(x)]; k < tx.offset[size_t(x) + 1]; ++k) {
            const float v = s[tx.index[size_t(k)]];
            if (v != v) continue;
            acc += tx.weight[size_t(k)] * v;
            ws += tx.weight[size_t(k)];
        }
        d[x] = ws != 0 ? acc / ws : 0.0f;
    }
}

void resamplePlanes(const float* src, int w, int h, int channels, float* dst, int outW, int outH) {
    const ResampleTaps tx = resampleTaps(w, outW), ty = resampleTaps(h, outH);
    if (size_t(outW) * outH * channels >= (size_t(1) << 18) && gpu::enabled() &&
        gpu::resample(src, w, h, channels, dst, outW, outH, tx, ty))
        return;
    // rows: contiguous reads
    Scratch tmp(size_t(outW) * h * channels);
    parallelFor(0, channels * h, [&](int row) {
        resampleRow(src + size_t(row) * w, tmp.data() + size_t(row) * outW, outW, tx);
    }, 8);
    // columns: whole rows are combined (no strided reads)
    parallelFor(0, channels * outH, [&](int row) {
        const int c = row / outH, y = row % outH;
        std::vector<float> ws(size_t(outW), 0.0f);
        resampleColumn(dst + size_t(row) * outW, outW, y, ty, ws.data(),
                       [&](int k) { return tmp.data() + (size_t(c) * h + k) * outW; });
    }, 4);
}

}  // namespace astro
