#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/Image.hpp"
#include "io/FitsIO.hpp"
#include "render/Preview.hpp"

namespace astro {

// Baseline TIFF writer (uncompressed, little endian, 8 or 16 bit, gray or RGB).
// Values are clamped to [0..1]; pass a stretch to get a viewable image, or the look of a camera RAW (look:
// the same as the display's "自動" for a single RAW; stretch is not used then).
// RGB files carry an sRGB ICC profile (the values are shown as sRGB in AstroStudio as well).
bool writeTiff(const std::string& path, const Image& img, int bitsPerSample, const StretchParams* stretch,
               std::string& error, const CameraLook* look = nullptr);

// Baseline TIFF reader: 8/16/32 bit integer or 16/32/64 bit float, gray / RGB(A), strips or tiles,
// uncompressed, LZW, Deflate (with zlib) or PackBits, predictors 2 and 3. Values: full scale = 1.
// meta.displayReferred is guessed (8 bit or bright background = already stretched).
bool readTiffHeader(const std::string& path, ImageHeader& out, std::string& error);
bool readTiff(const std::string& path, Image& out, std::string& error);
bool tiffLooksStretched(const Image& img, int bits);

// Minimal sRGB ICC profile (v2, matrix / TRC)
std::vector<uint8_t> srgbIccProfile();

}  // namespace astro
