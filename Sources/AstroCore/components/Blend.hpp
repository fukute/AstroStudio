// Blending of two images (イメージブレンド, the layers of the workspace)
#pragma once

#include <string>

#include "core/Image.hpp"

namespace astro {

// img = blend of img (below) and other (above) with a blend mode (normal, lighten, darken, screen,
// multiply, add …; the modes of イメージブレンド) and an opacity 0..1. other is sampled in frame
// coordinates (another size is scaled to fit; ownFrame: other covers exactly img, also when img is
// a part of a frame, e.g. a detail tile). mask (optional, one plane 0..1, in the pixels of other):
// where other is blended (レイヤーマスク). Throws ProcessError for Bayer images.
void blendImage(Image& img, const Image& other, const std::string& mode, double opacity, bool ownFrame = false,
                const Image* mask = nullptr);

}  // namespace astro
