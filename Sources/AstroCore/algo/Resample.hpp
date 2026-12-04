// Separable resampling with precomputed taps: area average when shrinking, Catmull-Rom when
// enlarging. NaN samples are left out (the weights of the others are renormalized).
// Used by the time-lapse resize (CPU) and by the GPU kernels (the same taps).
#pragma once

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

}  // namespace astro
