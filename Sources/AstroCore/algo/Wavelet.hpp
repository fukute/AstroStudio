// Starlet (a trous B3-spline) wavelet transform of one plane
#pragma once

#include <vector>

namespace astro {

// layers[0..n-1] = detail scales 1, 2, 4 ... px; residual = smooth remainder.
// sum(layers) + residual == input.
void starletDecompose(const float* src, int w, int h, int nLayers, std::vector<std::vector<float>>& layers,
                      std::vector<float>& residual);

// One smoothing step of the transform (B3 kernel dilated by `step` = 1, 2, 4 ...).
// Layer j = c_j - c_{j+1}; processing layer by layer needs only a few planes of memory.
void starletSmooth(const std::vector<float>& in, std::vector<float>& out, int w, int h, int step);

// Noise std of white noise of sigma 1 in each starlet layer (B3 spline)
double starletNoiseFactor(int layer);

// Robust noise sigma of the image estimated from the first layer (MAD)
double starletNoiseSigma(const std::vector<float>& layer0);

}  // namespace astro
