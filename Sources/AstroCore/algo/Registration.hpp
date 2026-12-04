// Star based registration: triangle pattern matching + RANSAC + least squares.
#pragma once

#include <string>

#include "algo/StarDetect.hpp"

namespace astro {

// Maps reference-frame coordinates (x, y) to frame coordinates (u, v):
//   u = a*x + b*y + c,  v = d*x + e*y + f
// The stacker samples each frame at T(x, y) for every output pixel (x, y).
struct Transform2D {
    double a = 1, b = 0, c = 0, d = 0, e = 1, f = 0;
    void apply(double x, double y, double& u, double& v) const {
        u = a * x + b * y + c;
        v = d * x + e * y + f;
    }
    Transform2D inverse() const;
    double rotationDeg() const;  // rotation of the frame relative to the reference
    double scale() const;
    bool isIdentity() const { return a == 1 && b == 0 && c == 0 && d == 0 && e == 1 && f == 0; }
};

enum class TransformModel : int {
    Rigid = 0,       // rotation + translation (same optics, field rotation / drift)
    Similarity = 1,  // + uniform scale
    Affine = 2,      // + shear / non-uniform scale
};

struct MatchResult {
    bool ok = false;
    Transform2D transform;   // reference -> frame
    int inliers = 0;
    double rms = 0;          // residual (pixels)
    std::string message;
};

// tolerance: maximum residual of a matched star in pixels (full resolution); count: the brightest stars of each
// list used for the pattern (more: slower, but finds fields that overlap only partly)
MatchResult matchStars(const StarField& ref, const StarField& frame, TransformModel model, double tolerance = 2.5,
                       int count = 40);

// Least squares fit frame = T(ref) for point pairs (exposed for tests)
bool fitTransform(const std::vector<std::pair<Star, Star>>& pairs, TransformModel model, Transform2D& out);

}  // namespace astro
