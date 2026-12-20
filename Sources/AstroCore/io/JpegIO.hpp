// JPEG and PNG: read as they are, without development (the values of the file, 0..1; displayed as they are).
// The picture is turned upright by its EXIF orientation; the camera, exposure, ISO and date come from EXIF.
#pragma once

#include <string>

#include "core/Image.hpp"
#include "io/ImageIO.hpp"

namespace astro {

bool isJpegLikeExtension(const std::string& ext);  // jpg, jpeg, jpe, png
bool readJpegLike(const std::string& path, Image& out, std::string& error);
bool readJpegLikeHeader(const std::string& path, ImageHeader& out, std::string& error);

}  // namespace astro
