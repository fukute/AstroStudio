// Separable resampling with precomputed taps: area average when shrinking (evened out, so that
// the noise is the same everywhere), Catmull-Rom when enlarging. NaN samples are left out (the weights of the others are renormalized).
// Used by the time-lapse resize (CPU) and by the GPU kernels (the same taps).
#pragma once

#include <cstddef>
#include <vector>

namespace astro {

struct ResampleTaps {
    std::vector<int> offset;   // m + 1: taps of output i are offset[i] .. offset[i + 1] - 1
    std::vector<int> index;    // input sample of each tap
    std::vector<float> weight;
};

// n input samples -> m output samples
ResampleTaps resampleTaps(int n, int m);

// planar float image (channels x h x w) -> (channels x outH x outW)
void resamplePlanes(const float* src, int w, int h, int channels, float* dst, int outW, int outH);

// the two passes for single rows (resamplePlanes with the rows of the input coming piece by piece):
// one row across, from the taps of the width
void resampleRow(const float* src, float* dst, int outW, const ResampleTaps& tx);
// row y of the result from the rows already resampled across: row(k) is input row k (outW samples).
// weights: outW samples of working space
template <class Rows>
void resampleColumn(float* dst, int outW, int y, const ResampleTaps& ty, float* weights, Rows&& row) {
    for (int x = 0; x < outW; ++x) dst[x] = weights[x] = 0.0f;
    for (int k = ty.offset[size_t(y)]; k < ty.offset[size_t(y) + 1]; ++k) {
        const float wk = ty.weight[size_t(k)];
        const float* s = row(ty.index[size_t(k)]);
        for (int x = 0; x < outW; ++x) {
            const float v = s[x];
            if (v != v) continue;
            dst[x] += wk * v;
            weights[x] += wk;
        }
    }
    for (int x = 0; x < outW; ++x) dst[x] = weights[x] != 0 ? dst[x] / weights[x] : 0.0f;
}

}  // namespace astro
