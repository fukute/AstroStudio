// Synthetic star fields rendered with a known geometric transform (tests only).
#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

#include "algo/Registration.hpp"
#include "core/Image.hpp"

namespace synth {

struct SkyStar {
    double x, y, flux;
    double col[3];
};

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull + 12345) {}
    uint64_t next() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return s * 2685821657736338717ull; }
    double uni() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
    double gauss() { double a = 0; for (int i = 0; i < 6; ++i) a += uni(); return (a - 3.0) * 1.4142135623730951; }
};

// Stars spread over a region larger than the frame (rotated frames stay filled)
inline std::vector<SkyStar> makeSky(int W, int H, int n, uint64_t seed) {
    Rng r(seed);
    std::vector<SkyStar> s;
    for (int i = 0; i < n; ++i) {
        SkyStar st;
        st.x = -0.15 * W + 1.3 * W * r.uni();
        st.y = -0.15 * H + 1.3 * H * r.uni();
        // brightness distribution: many faint, few bright
        st.flux = 0.4 * std::pow(10.0, -1.6 * r.uni());
        const double t = r.uni();
        st.col[0] = 0.7 + 0.6 * t;
        st.col[1] = 1.0;
        st.col[2] = 1.3 - 0.6 * t;
        s.push_back(st);
    }
    return s;
}

// Adds the stars to `img` (Bayer, RGB or mono). refToFrame maps sky (reference)
// coordinates to frame pixel coordinates. Peak of a star = flux * color.
inline void addStars(astro::Image& img, const std::vector<SkyStar>& sky, const astro::Transform2D& refToFrame,
                     double sigma) {
    const int R = static_cast<int>(std::ceil(4 * sigma));
    for (const SkyStar& s : sky) {
        double u, v;
        refToFrame.apply(s.x, s.y, u, v);
        if (u < -R || v < -R || u > img.width + R || v > img.height + R) continue;
        for (int y = std::max(0, int(v) - R); y <= std::min(img.height - 1, int(v) + R); ++y)
            for (int x = std::max(0, int(u) - R); x <= std::min(img.width - 1, int(u) + R); ++x) {
                const double d2 = (x - u) * (x - u) + (y - v) * (y - v);
                const double g = s.flux * std::exp(-d2 / (2 * sigma * sigma));
                if (img.isCFA()) {
                    img.at(x, y) += static_cast<float>(g * s.col[astro::cfaColorAt(img.cfa, x, y)]);
                } else {
                    for (int c = 0; c < img.channels; ++c)
                        img.at(x, y, c) += static_cast<float>(g * s.col[img.channels == 3 ? c : 1]);
                }
            }
    }
}

inline void addNoise(astro::Image& img, double sigma, uint64_t seed) {
    Rng r(seed);
    for (auto& v : img.data) v += static_cast<float>(sigma * r.gauss());
}

// Frame transform from rotation (degrees, about the frame centre) and shift
inline astro::Transform2D frameTransform(int W, int H, double rotDeg, double dx, double dy) {
    const double th = rotDeg * 3.14159265358979323846 / 180.0;
    const double cs = std::cos(th), sn = std::sin(th);
    const double cx = W / 2.0, cy = H / 2.0;
    astro::Transform2D t;
    t.a = cs; t.b = -sn; t.d = sn; t.e = cs;
    t.c = cx - (cs * cx - sn * cy) + dx;
    t.f = cy - (sn * cx + cs * cy) + dy;
    return t;
}

// maximum distance between two transforms over the frame corners
inline double transformError(const astro::Transform2D& a, const astro::Transform2D& b, int W, int H) {
    double m = 0;
    for (double x : {0.0, double(W - 1)})
        for (double y : {0.0, double(H - 1)}) {
            double u1, v1, u2, v2;
            a.apply(x, y, u1, v1);
            b.apply(x, y, u2, v2);
            m = std::max(m, std::hypot(u1 - u2, v1 - v2));
        }
    return m;
}

}  // namespace synth
