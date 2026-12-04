#pragma once

#include <string>

#include "core/Image.hpp"

namespace astro {

struct ImageHeader {
    int width = 0, height = 0, channels = 1;
    CFAPattern cfa = CFAPattern::None;
    ImageMeta meta;
};

// FITS primary HDU reader / writer (no external dependency).
//  - BITPIX 8, 16, 32, 64, -32, -64 with BZERO/BSCALE
//  - NAXIS = 2 (mono / Bayer) or NAXIS = 3 with NAXIS3 = 1 or 3 (RGB planes)
//  - Keywords: BAYERPAT/COLORTYP, XBAYROFF/YBAYROFF, ROWORDER, EXPTIME/EXPOSURE,
//    ISOSPEED, GAIN, CCD-TEMP, DATE-OBS, INSTRUME, FILTER, IMAGETYP, STACKCNT
// Data is stored in file row order. The Bayer pattern refers to that order
// (this matches N.I.N.A., SharpCap, ASIAIR, APT...). ROWORDER is kept in meta.
bool readFitsHeader(const std::string& path, ImageHeader& out, std::string& error);
bool readFits(const std::string& path, Image& out, std::string& error);

// bitpix: -32 / -64 (float, values as they are, full scale = 1), 8 (0..255), 16 (unsigned via
// BZERO = 32768, full scale 65535), 32 (unsigned via BZERO = 2^31, full scale 4294967295)
bool writeFits(const std::string& path, const Image& img, int bitpix, std::string& error);

}  // namespace astro
