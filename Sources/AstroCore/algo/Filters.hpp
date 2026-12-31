// Basic spatial filters (reused by many components)
#pragma once

#include <vector>

#include "core/Image.hpp"

namespace astro {

// Separable Gaussian blur of one plane (sigma in pixels; edges are mirrored)
void gaussianBlurPlane(const float* src, float* dst, int w, int h, double sigma);
// A wide blur is done on a smaller picture of w x h pixels with this sigma (false: at the full size). The same on the
// GPU (blurPlane).
struct WideBlur {
    int w = 0, h = 0;
    double sigma = 0;
    explicit operator bool() const { return w > 0; }
};
WideBlur wideBlur(int w, int h, double sigma);
// Gaussian blur of all planes of an image (Bayer images: same-color pixels only)
Image gaussianBlur(const Image& img, double sigma);
// Luminance plane (RGB -> Rec.709 Y, mono -> copy)
std::vector<float> luminancePlane(const Image& img);

// minimum / maximum over the (2r+1) x (2r+1) square around each pixel (edges repeated), O(1) per pixel
void minFilterPlane(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r);
void maxFilterPlane(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r);
// opening (minimum, then maximum, over the square): takes away what is smaller than the square (stars) and keeps
// larger shapes up to their edges
void openingPlane(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r);
// the opening of the plane smoothed by a Gaussian of 1 px, made at half the size (the same on the GPU)
void smoothOpeningPlane(const float* in, std::vector<float>& out, int w, int h, int r);
// (1 px at the full size: the averages of 2 x 2 pixels and this at half the size)
constexpr double kHalfSigma = 0.4330127;

}  // namespace astro
