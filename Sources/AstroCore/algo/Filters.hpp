// Basic spatial filters (reused by many components)
#pragma once

#include <vector>

#include "core/Image.hpp"

namespace astro {

// Separable Gaussian blur of one plane (sigma in pixels; edges are mirrored)
void gaussianBlurPlane(const float* src, float* dst, int w, int h, double sigma);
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

}  // namespace astro
