#pragma once

#include <string>
#include <vector>

#include "core/Image.hpp"
#include "io/FitsIO.hpp"

namespace astro {

// Camera RAW / DNG via LibRaw. The Bayer mosaic is read without demosaicing,
// black level subtraction or white balance (all of that is done later by the
// pipeline). Built only when ASTRO_HAVE_LIBRAW is defined.
bool rawSupportAvailable();
bool readRawHeader(const std::string& path, ImageHeader& out, std::string& error);
bool readRaw(const std::string& path, Image& out, std::string& error);

// seconds of the last readRaw on this thread: waiting for the disk (other files being read),
// reading the file, decoding (LibRaw), conversion; and the size of the file
struct RawLoadTimes {
    double wait = 0, read = 0, unpack = 0, convert = 0;
    double bytes = 0;
    int streams = 1;  // files being read at the same time (allowed)
    bool valid = false;
};
RawLoadTimes& lastRawLoadTimes();

// the preview the camera stored in the RAW file (no decoding of the mosaic: fast, for lists).
// jpeg: data is the JPEG file as it is; otherwise 8 bit RGB, width x height. flip: orientation of the
// photo (LibRaw: 0 none, 3 = 180°, 5 = 90° counter-clockwise, 6 = 90° clockwise); the JPEG itself is
// usually stored unrotated. Of several previews the smallest at least `minSize` pixels (long side) is taken.
struct RawThumbnail {
    bool jpeg = false;
    std::vector<unsigned char> data;
    int width = 0, height = 0;
    int flip = 0;
};
bool readRawThumbnail(const std::string& path, int minSize, RawThumbnail& out, std::string& error);

}  // namespace astro
