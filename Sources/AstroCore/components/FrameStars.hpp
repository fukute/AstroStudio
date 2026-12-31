// Stars of the whole frame for processes that work around stars (star masks, star sharpening,
// deconvolution …): a preview or a detail crop gets the stars found on the full image (in its own
// pixels), so that it shows what the full image will get. The full image detects them itself.
#pragma once

#include <cstdio>
#include <string>
#include <vector>

#include "algo/StarDetect.hpp"
#include "core/FrameMeasures.hpp"

namespace astro {

// All stars of the frame (also those outside a crop: global values such as the brightest peaks stay
// the same), positions and FWHM in pixels of img.
inline StarField frameStars(const Image& img, const StarDetectParams& p) {
    if (img.meta.frame) {
        if (auto full = img.meta.frame->full()) {
            char key[200];
            std::snprintf(key, sizeof key, "stars %.6g %d %.6g %.6g %.6g %.6g", p.sigma, p.maxStars, p.minFwhm, p.maxFwhm,
                          p.minRoundness, p.saturation);
            auto f = img.meta.frame->get<StarField>(key, [&](const Image& F) { return detectStars(F, p); });
            if (f) {
                const FrameMapping m = frameMapping(img, *full);
                const double s = m.scale();
                StarField out = *f;
                for (Star& st : out.stars) {
                    st.x = m.toX(st.x);
                    st.y = m.toY(st.y);
                    st.fwhm *= s;
                }
                out.medianFwhm *= s;
                out.width = img.width;
                out.height = img.height;
                return out;
            }
        }
    }
    return detectStars(img, p);
}

// pixels of img per pixel of the full frame (previews < 1)
inline double frameScale(const Image& img) { return img.meta.fullWidth > 0 ? 1.0 : img.meta.previewScale; }

// Star enhance (filter.star_enhance), the part around the stars: the same on the CPU and on the GPU
// (SharpenComponents.cpp)
struct StarEnhanceShape {
    double ref = 1.0;       // stars this bright (90th percentile of the peaks) are not changed
    double fwhm = 2.0;      // the median FWHM
    int openR = 3;          // the opening that takes the stars away (keeps the sky up to the edges)
    double bgRadius = 2.0;  // the wide blur of the local background
};
StarEnhanceShape starEnhanceShape(const StarField& field, double size);
// The gain of each pixel of img (its size and description: the ground): 0 outside the stars, on the
// ground and around "stars" on the edge of the ground or of lit trees, less for those in a glow. smoothL: the
// mean of the colours smoothed by a Gaussian of 1 px, openL: its opening (radius shape.openR). skipped: the stars on an edge.
std::vector<float> starEnhanceGain(const StarField& field, const StarEnhanceShape& shape, const std::vector<float>& smoothL,
                                   const std::vector<float>& openL, const Image& img, double amount, double size, int& skipped);

}  // namespace astro
