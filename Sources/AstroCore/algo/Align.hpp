// Translation between two images without stars (landscape, macro, planets): coarse-to-fine
// block matching of gradient images with sub-pixel refinement.
#pragma once

#include "algo/Registration.hpp"
#include "core/Image.hpp"

namespace astro {

// Shift such that img(x + dx, y + dy) ~ ref(x, y). Both images have the same layout.
// Returns false if no reliable match was found. coarsest: the exhaustive search runs on the gradient
// images halved until they are this small (smaller: much faster for large shifts, refined on the way up).
bool estimateShift(const Image& ref, const Image& img, double& dx, double& dy, int maxShift = 128, int coarsest = 360);

// Transform reference -> frame for a pure translation
inline Transform2D translation(double dx, double dy) {
    Transform2D t;
    t.c = dx;
    t.f = dy;
    return t;
}

}  // namespace astro
