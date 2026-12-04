// Demosaicing (debayer) of a Bayer mosaic into RGB planes.
// Works on linear, unclipped astro data (values may be slightly negative
// after calibration, or above 1.0 after flat division).
#pragma once

#include "core/Image.hpp"

namespace astro {

enum class DemosaicMethod : int {
    SuperPixel = 0,  // 2x2 cell -> 1 RGB pixel (half size, no interpolation)
    Bilinear = 1,    // average of same-colored neighbours in 3x3
    RCD = 2,         // Ratio Corrected Demosaicing (L. Sanz Rodriguez), as used by RawTherapee / Siril
};

// Returns an RGB image (3 planes). Metadata is copied; cfa becomes None.
Image demosaic(const Image& cfa, DemosaicMethod method);

}  // namespace astro
