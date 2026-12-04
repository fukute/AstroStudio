// Filling holes from their surroundings (スマート補修): the hole is filled smoothly from its
// border (multi-scale membrane / harmonic fill) and the noise of the surroundings is added, so
// that the repaired area does not look smooth.
#pragma once

#include <vector>

#include "core/Image.hpp"

namespace astro {

// weight: one value per pixel (0 = keep, 1 = replace; values in between blend the fill in).
// Pixels with weight > 0.5 are treated as unknown. Noise is drawn from the frame position
// (meta.originX / fullWidth), so previews and crops get the same grain.
// replaceOnly: write the fill without blending (the caller blends with the weight itself).
void inpaint(Image& img, const std::vector<float>& weight, bool addNoise, bool replaceOnly = false);

}  // namespace astro
