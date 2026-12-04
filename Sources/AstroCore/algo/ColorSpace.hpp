// Color space helpers for color adjustments (values are display-referred 0..1)
#pragma once

#include <algorithm>
#include <cmath>

namespace astro {

inline float srgbToLinear(float v) {
    v = std::min(1.0f, std::max(0.0f, v));
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
inline float linearToSrgb(float v) {
    v = std::max(0.0f, v);
    return v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
}

// sRGB (D65) <-> CIE L*a*b*
inline void rgbToLab(float r, float g, float b, float& L, float& A, float& B) {
    const float R = srgbToLinear(r), G = srgbToLinear(g), Bl = srgbToLinear(b);
    float X = (0.4124564f * R + 0.3575761f * G + 0.1804375f * Bl) / 0.95047f;
    float Y = (0.2126729f * R + 0.7151522f * G + 0.0721750f * Bl);
    float Z = (0.0193339f * R + 0.1191920f * G + 0.9503041f * Bl) / 1.08883f;
    auto f = [](float t) { return t > 0.008856f ? std::cbrt(t) : 7.787f * t + 16.0f / 116.0f; };
    const float fx = f(X), fy = f(Y), fz = f(Z);
    L = 116 * fy - 16;
    A = 500 * (fx - fy);
    B = 200 * (fy - fz);
}
inline void labToRgb(float L, float A, float B, float& r, float& g, float& b) {
    const float fy = (L + 16) / 116, fx = fy + A / 500, fz = fy - B / 200;
    auto fi = [](float t) { return t * t * t > 0.008856f ? t * t * t : (t - 16.0f / 116.0f) / 7.787f; };
    const float X = fi(fx) * 0.95047f, Y = fi(fy), Z = fi(fz) * 1.08883f;
    const float R = 3.2404542f * X - 1.5371385f * Y - 0.4985314f * Z;
    const float G = -0.9692660f * X + 1.8760108f * Y + 0.0415560f * Z;
    const float Bl = 0.0556434f * X - 0.2040259f * Y + 1.0572252f * Z;
    r = linearToSrgb(R);
    g = linearToSrgb(G);
    b = linearToSrgb(Bl);
}

// RGB <-> HSV (h in degrees)
inline void rgbToHsv(float r, float g, float b, float& h, float& s, float& v) {
    const float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b)), d = mx - mn;
    v = mx;
    s = mx > 1e-9f ? d / mx : 0;
    if (d <= 1e-9f) { h = 0; return; }
    if (mx == r) h = 60 * std::fmod((g - b) / d + 6, 6.0f);
    else if (mx == g) h = 60 * ((b - r) / d + 2);
    else h = 60 * ((r - g) / d + 4);
}
inline void hsvToRgb(float h, float s, float v, float& r, float& g, float& b) {
    h = std::fmod(std::fmod(h, 360.0f) + 360.0f, 360.0f);
    const float c = v * s, x = c * (1 - std::fabs(std::fmod(h / 60, 2.0f) - 1)), m = v - c;
    float rr, gg, bb;
    if (h < 60) { rr = c; gg = x; bb = 0; }
    else if (h < 120) { rr = x; gg = c; bb = 0; }
    else if (h < 180) { rr = 0; gg = c; bb = x; }
    else if (h < 240) { rr = 0; gg = x; bb = c; }
    else if (h < 300) { rr = x; gg = 0; bb = c; }
    else { rr = c; gg = 0; bb = x; }
    r = rr + m; g = gg + m; b = bb + m;
}

inline float hueDistance(float a, float b) {
    float d = std::fabs(std::fmod(a - b, 360.0f));
    return d > 180 ? 360 - d : d;
}

}  // namespace astro
