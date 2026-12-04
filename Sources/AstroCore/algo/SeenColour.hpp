// The colours as they look on the screen. A RAW developed with カラー現像 only still has the
// camera's channel balance (the white balance comes later, or only on the display) and the camera's
// colour space (the colour matrix of the RAW not applied yet). Processes that judge or change colours
// work in the colours as they look and go back (CPU and GPU use the same numbers: float math).
#pragma once

#include <cmath>

#include "core/Image.hpp"

namespace astro {

// black level and camera white balance (not applied yet)
struct Balance {
    bool on = false;
    float black[3] = {0, 0, 0}, gain[3] = {1, 1, 1};
    explicit Balance(const ImageMeta& m) {
        const float* c = m.camMul;
        on = !m.displayReferred && !(c[0] == 1.0f && c[1] == 1.0f && c[2] == 1.0f) && c[1] > 0;
        if (!on) return;
        for (int k = 0; k < 3; ++k) {
            gain[k] = c[k] / c[1];
            black[k] = m.blackLevel[k];
        }
    }
};

// Balance and the colour matrix of the RAW (not applied yet)
struct SeenColour {
    Balance bal;
    bool matrix = false;
    float M[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, Mi[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};

    explicit SeenColour(const ImageMeta& m) : bal(m) {
        if (!m.hasColorMatrix || m.displayReferred) return;
        double a[3][3];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) a[r][c] = m.rgbCam[r][c];
        const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                           a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
        if (std::fabs(det) < 1e-6) return;
        const double inv[9] = {(a[1][1] * a[2][2] - a[1][2] * a[2][1]) / det, (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det,
                               (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det, (a[1][2] * a[2][0] - a[1][0] * a[2][2]) / det,
                               (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det, (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det,
                               (a[1][0] * a[2][1] - a[1][1] * a[2][0]) / det, (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det,
                               (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det};
        for (int k = 0; k < 9; ++k) {
            M[k] = float(a[k / 3][k % 3]);
            Mi[k] = float(inv[k]);
        }
        matrix = true;
    }

    bool active() const { return bal.on || matrix; }

    void to(float* v) const {
        if (bal.on)
            for (int c = 0; c < 3; ++c) v[c] = (v[c] - bal.black[c]) * bal.gain[c];
        if (matrix) {
            const float r = v[0], g = v[1], b = v[2];
            v[0] = M[0] * r + M[1] * g + M[2] * b;
            v[1] = M[3] * r + M[4] * g + M[5] * b;
            v[2] = M[6] * r + M[7] * g + M[8] * b;
        }
    }

    void from(float* v) const {
        if (matrix) {
            const float r = v[0], g = v[1], b = v[2];
            v[0] = Mi[0] * r + Mi[1] * g + Mi[2] * b;
            v[1] = Mi[3] * r + Mi[4] * g + Mi[5] * b;
            v[2] = Mi[6] * r + Mi[7] * g + Mi[8] * b;
        }
        if (bal.on)
            for (int c = 0; c < 3; ++c) v[c] = v[c] / bal.gain[c] + bal.black[c];
    }
};

}  // namespace astro
