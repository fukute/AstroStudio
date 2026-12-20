#pragma once

#include <string>
#include <vector>

#include "core/Image.hpp"
#include "io/FitsIO.hpp"

namespace astro {

bool isFitsExtension(const std::string& ext);
bool isTiffExtension(const std::string& ext);
// All file extensions accepted by loadImage (lower case, no dot)
const std::vector<std::string>& supportedExtensions();

// Dispatch by extension: FITS / TIFF -> built-in readers, JPEG / PNG -> as they are (JpegIO), everything else -> LibRaw.
ImagePtr loadImage(const std::string& path, std::string& error);
bool loadImageHeader(const std::string& path, ImageHeader& out, std::string& error);

}  // namespace astro
