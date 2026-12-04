// Frames for the video encoders at more than 8 bits (the frames are float; 8 bit BGRA would band the
// smooth gradients of a twilight sky). Values as shown: display images as they are, linear images sRGB encoded.
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/Image.hpp"

namespace astro {
namespace video {

// 16 bit ARGB, big-endian ('b64a', kCVPixelFormatType_64ARGB): ProRes 422 / 4444 keep 10 / 12 bits of it
void toARGB64BE(const Image& img, uint8_t* out, size_t strideBytes);

// BT.709 Y'CbCr 4:2:0, 10 bits in the high bits of 16 bit little-endian words, two planes (Y, then CbCr
// interleaved): kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange ('x420') / FullRange ('xf20'), for HEVC Main 10.
// Chroma: the average of each 2x2 block.
void toYUV420P10(const Image& img, uint8_t* y, size_t yStrideBytes, uint8_t* uv, size_t uvStrideBytes, bool fullRange);

// a decoded video frame (8 bit BGRA, as the system's decoder gives it) to 16 bit RGB, interleaved (× 257),
// resampled to outWidth × outHeight with Catmull-Rom (pixels that are not square made square; each direction
// only when its size changes)
void fromBGRA8(const uint8_t* src, int width, int height, size_t strideBytes, int outWidth, int outHeight, uint16_t* out);

}  // namespace video
}  // namespace astro
