// Template implementation (included from ToneCurve.hpp)
#pragma once
#include <algorithm>
#include <cmath>

#include "core/Parallel.hpp"

namespace astro {

template <class F>
void applyTone(Image& img, bool preserveColor, F&& f) {
    const size_t n = img.planeSize();
    if (preserveColor && img.channels == 3) {
        float* R = img.plane(0);
        float* G = img.plane(1);
        float* B = img.plane(2);
        parallelFor(0, img.height, [&](int y) {
            const size_t a = static_cast<size_t>(y) * img.width, e = std::min(n, a + img.width);
            for (size_t i = a; i < e; ++i) {
                const float Y = luminance(R[i], G[i], B[i]);
                const float Yn = f(-1, Y);  // -1: luminance / master only
                if (Y > 1e-7f) {
                    const float k = Yn / Y;
                    R[i] = std::min(1.0f, R[i] * k);
                    G[i] = std::min(1.0f, G[i] * k);
                    B[i] = std::min(1.0f, B[i] * k);
                } else {
                    R[i] = G[i] = B[i] = std::max(0.0f, Yn);
                }
            }
        }, 16);
        return;
    }
    for (int c = 0; c < img.channels; ++c) {
        float* p = img.plane(c);
        const int ch = img.channels == 3 ? c : -1;  // Bayer: color of the pixel, mono: -1
        parallelFor(0, img.height, [&](int y) {
            const size_t a = static_cast<size_t>(y) * img.width, e = std::min(n, a + img.width);
            for (size_t i = a; i < e; ++i) {
                int cc = ch;
                if (cc < 0 && img.isCFA()) cc = cfaColorAt(img.cfa, static_cast<int>(i - a), y);  // mono: -1
                p[i] = f(cc, p[i]);
            }
        }, 16);
    }
}

}  // namespace astro
