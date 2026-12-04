// Star detection for registration and frame quality.
#pragma once

#include <vector>

#include "core/Image.hpp"

namespace astro {

struct Star {
    double x = 0, y = 0;   // centroid in full-resolution pixel coordinates (pixel centers at integers)
    double flux = 0;       // background-subtracted sum
    double peak = 0;       // background-subtracted peak
    double fwhm = 0;       // full-resolution pixels
    double roundness = 1;  // minor/major axis (1 = round)
};

struct StarDetectParams {
    double sigma = 5.0;        // detection threshold above background (noise sigmas)
    int maxStars = 500;        // keep the brightest N
    double minFwhm = 0.8;      // reject hot pixels / cosmic rays (luminance pixels)
    double maxFwhm = 20.0;
    double minRoundness = 0.4; // reject trails / blends
    double saturation = 0.95;  // peaks above this (linear data) are flagged, still usable for matching
};

struct StarField {
    std::vector<Star> stars;   // sorted by flux, brightest first
    double background = 0;     // median background (luminance)
    double noise = 0;          // background noise sigma
    double medianFwhm = 0;
    double medianRoundness = 0;
    int width = 0, height = 0; // full-resolution frame size
};

// Luminance used for detection: 2x2 binned for Bayer data (no debayer needed),
// channel average for RGB, the image itself for mono. `scale` receives the
// factor between luminance and full-resolution coordinates.
Image detectionLuminance(const Image& img, int& scale);

StarField detectStars(const Image& img, const StarDetectParams& p);

}  // namespace astro
