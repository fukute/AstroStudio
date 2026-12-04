// Calculations of the develop adjustments shared with the GPU pipeline (gpu/GpuOps.cpp), so both
// use exactly the same numbers.
#pragma once

#include <array>
#include <cstddef>

namespace astro {

// ホワイトバランス（色温度・色かぶり）: gains of R, G, B (brightness kept)
std::array<double, 3> whiteBalanceGains(double temperature, double tint);

struct SeenColour;

// planes R G B (n values) to the colours as they look (to) or back
void seenColours(float* const* planes, size_t n, const SeenColour& sc, bool to);

// 霞の除去: the colour of the haze (airlight) of planes in the colours as they look: the most
// veiled places (brightest of the smoothed dark channel). scale: pixels per pixel of the photo,
// radius: the radius of the process in pixels of the photo
void hazeColour(const float* r, const float* g, const float* b, int w, int h, double scale, double radius, double A[3]);

}  // namespace astro
