#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/Image.hpp"

namespace astro {

struct GroupStats {
    double mean = 0, median = 0, stddev = 0, mad = 0, min = 0, max = 0;
    size_t count = 0;
    // robust sigma estimate (1.4826 * MAD)
    double sigma() const { return 1.4826 * mad; }
};

struct ImageStats {
    int groups = 0;          // 3 for CFA (R,G,B), else number of planes
    GroupStats g[3];

    // as numbers (time-lapse: smoothed over the frames, FrameMeasures.hpp)
    void toNumbers(std::vector<double>& out) const {
        out.push_back(groups);
        for (const GroupStats& s : g)
            out.insert(out.end(), {s.mean, s.median, s.stddev, s.mad, s.min, s.max, double(s.count)});
    }
    static bool fromNumbers(const std::vector<double>& in, ImageStats& v) {
        if (in.size() != 22) return false;
        for (double x : in)
            if (!std::isfinite(x)) return false;
        v.groups = int(std::lround(in[0]));
        for (int k = 0; k < 3; ++k) {
            const double* p = &in[size_t(1 + 7 * k)];
            v.g[k] = GroupStats{p[0], p[1], p[2], p[3], p[4], p[5], size_t(std::max(0.0, std::round(p[6])))};
        }
        return v.groups >= 0 && v.groups <= 3;
    }
};

// Median of a vector (reorders the vector). Returns 0 for empty input.
float medianInPlace(std::vector<float>& v);

// Statistics per group. Median/MAD are estimated from at most
// maxSamplesPerGroup evenly spaced samples (exact for smaller images).
ImageStats computeStats(const Image& img, size_t maxSamplesPerGroup = 4000000);

}  // namespace astro
