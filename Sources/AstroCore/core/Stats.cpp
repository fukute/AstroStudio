#include "core/Stats.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace astro {

float medianInPlace(std::vector<float>& v) {
    if (v.empty()) return 0.0f;
    size_t n = v.size();
    size_t mid = n / 2;
    std::nth_element(v.begin(), v.begin() + mid, v.end());
    float m = v[mid];
    if ((n & 1) == 0) {
        float lower = *std::max_element(v.begin(), v.begin() + mid);
        m = 0.5f * (m + lower);
    }
    return m;
}

ImageStats computeStats(const Image& img, size_t maxSamplesPerGroup) {
    ImageStats st;
    st.groups = img.groupCount();
    if (img.empty()) return st;

    double sum[3] = {0, 0, 0}, sum2[3] = {0, 0, 0};
    double mn[3], mx[3];
    size_t cnt[3] = {0, 0, 0};
    for (int i = 0; i < 3; ++i) {
        mn[i] = std::numeric_limits<double>::max();
        mx[i] = -std::numeric_limits<double>::max();
    }

    const size_t perGroup = img.isCFA() ? img.planeSize() / (img.cfa == CFAPattern::None ? 1 : 2) : img.planeSize();
    // sample step in pixels (keeps 2x2 parity intact by stepping rows/cols separately)
    size_t step = 1;
    while (perGroup / (step * step) > maxSamplesPerGroup) ++step;
    std::vector<float> samples[3];

    for (int c = 0; c < img.channels; ++c) {
        for (int y = 0; y < img.height; ++y) {
            const float* r = img.row(y, c);
            const bool sampleRow = ((y / 2) % step) == 0;
            for (int x = 0; x < img.width; ++x) {
                float v = r[x];
                if (!std::isfinite(v)) continue;
                int g = img.groupOf(x, y, c);
                sum[g] += v;
                sum2[g] += static_cast<double>(v) * v;
                if (v < mn[g]) mn[g] = v;
                if (v > mx[g]) mx[g] = v;
                ++cnt[g];
                if (sampleRow && ((x / 2) % step) == 0) samples[g].push_back(v);
            }
        }
    }

    for (int g = 0; g < st.groups; ++g) {
        GroupStats& s = st.g[g];
        s.count = cnt[g];
        if (cnt[g] == 0) continue;
        s.mean = sum[g] / cnt[g];
        double var = sum2[g] / cnt[g] - s.mean * s.mean;
        s.stddev = var > 0 ? std::sqrt(var) : 0.0;
        s.min = mn[g];
        s.max = mx[g];
        s.median = medianInPlace(samples[g]);
        for (auto& v : samples[g]) v = std::fabs(v - static_cast<float>(s.median));
        s.mad = medianInPlace(samples[g]);
    }
    return st;
}

}  // namespace astro
