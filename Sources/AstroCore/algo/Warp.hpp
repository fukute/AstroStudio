// Geometric resampling of a frame into the reference frame.
#pragma once

#include "algo/Registration.hpp"
#include "core/Image.hpp"

namespace astro {

enum class WarpKernel : int {
    CFA = 0,        // Bayer: interpolate only from pixels of the same color (fast, slightly soft)
    Bilinear = 1,   // RGB / mono
    Bicubic = 2,    // RGB / mono (Catmull-Rom)
    CFADemosaic = 3 // Bayer: RCD-demosaic the frame, sample the needed color bicubically,
                    // and write it back as a Bayer mosaic (sharp; output stays Bayer)
};

// For every output pixel (x, y) of an outW x outH image, samples `in` at
// refToFrame(x, y). Pixels that fall outside the frame are NaN (= no data).
// CFA kernel: the output keeps the Bayer pattern of `in`.
Image warpImage(const Image& in, const Transform2D& refToFrame, int outW, int outH, WarpKernel kernel);

}  // namespace astro
