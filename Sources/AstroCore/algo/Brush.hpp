// Brush strokes painted with the mouse (masks, スマート補修).
// Text form: "+r,feather,strength:x y;x y;...|-r,...:..." (+ paint, - erase). Positions are
// fractions of the frame width / height, r is a fraction of the shorter side of the frame, so the
// same strokes are drawn on the full image, the downscaled preview and the detail crops.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "core/Image.hpp"

namespace astro {

// the whole frame an image belongs to (crops: meta.fullWidth / originX)
struct MaskFrame {
    double W, H, ox, oy, S;
    explicit MaskFrame(const Image& img);
};

struct BrushStroke {
    bool erase = false;
    double radius = 0.02, feather = 0.5, strength = 1.0;
    std::vector<std::pair<double, double>> pts;
};

std::vector<BrushStroke> parseStrokes(const std::string& text);

// paints (or erases) one stroke into m (one value per pixel of img)
void paintStroke(float* m, const Image& img, const MaskFrame& f, const BrushStroke& s);

// all strokes into a new plane (0 = untouched)
std::vector<float> renderStrokes(const Image& img, const std::string& strokes);

float smoothstepf(float a, float b, float x);

}  // namespace astro
