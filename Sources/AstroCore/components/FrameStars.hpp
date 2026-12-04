// Stars of the whole frame for processes that work around stars (star masks, star sharpening,
// deconvolution …): a preview or a detail crop gets the stars found on the full image (in its own
// pixels), so that it shows what the full image will get. The full image detects them itself.
#pragma once

#include <cstdio>
#include <string>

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

}  // namespace astro
