// Demosaicing (debayer) of a Bayer mosaic into RGB planes.
// Works on linear, unclipped astro data (values may be slightly negative
// after calibration, or above 1.0 after flat division).
#pragma once

#include <functional>

#include "core/Image.hpp"

namespace astro {

enum class DemosaicMethod : int {
    SuperPixel = 0,  // 2x2 cell -> 1 RGB pixel (half size, no interpolation)
    Bilinear = 1,    // average of same-colored neighbours in 3x3
    RCD = 2,         // Ratio Corrected Demosaicing (L. Sanz Rodriguez), as used by RawTherapee / Siril
};

// Returns an RGB image (3 planes). Metadata is copied; cfa becomes None.
// RCD of a large image is done in bands of rows (less memory at a time, the same result).
Image demosaic(const Image& cfa, DemosaicMethod method);

// RCD's value shift for an image (it works on values >= 0): the same for the whole image and its pieces
float rcdShift(const Image& cfa);

// RCD of the part [x0, x1) x [y0, y1) of a Bayer image: the colour planes of a piece that holds that part and
// a margin around it (wider than RCD's reach), with the whole image's shift, so that inside the part the
// pixels are those of RCD of the whole image. ox, oy: where the piece starts in the image (even: the pattern
// stays). Only the piece's memory is needed (RCD of a whole 36 MP frame: about 2 GB).
Image rcdPiece(const Image& cfa, int x0, int y0, int x1, int y1, float shift, int& ox, int& oy);

// The colour planes of rows [y0, y1) of the demosaiced W x H Bayer image, which need not exist as a whole: `row`
// writes one of its rows. The result holds these rows (and a margin around them), its row 0 is row oy of the
// demosaiced image; inside [y0, y1) the pixels are those of demosaic of the whole image. SuperPixel: rows of the
// half-size image. shift: rcdShift of the whole image (RCD only).
Image demosaicRows(int W, int H, CFAPattern cfa, DemosaicMethod method, float shift, int y0, int y1,
                   const std::function<void(int y, float* dst)>& row, int& oy);

// RCD of the whole image at once (as before the bands; for the tests)
Image demosaicRCDWhole(const Image& cfa);

}  // namespace astro
