// Tone mapping helpers shared by the tone components and the editors.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "core/Image.hpp"

namespace astro {

// Monotone cubic (Fritsch-Carlson) curve through control points in [0,1]^2.
// Text form: "x,y;x,y;..." (points are sorted by x; at least 2 points).
class ToneCurve {
public:
    ToneCurve();  // identity
    static ToneCurve parse(const std::string& text);
    std::string toString() const;
    bool isIdentity() const;
    double eval(double x) const;           // exact spline
    float lut(float x) const;              // fast table lookup (4096 entries)
    const std::vector<float>& table() const { return table_; }  // 4097 values (the GPU uses it)
    const std::vector<std::pair<double, double>>& points() const { return pts_; }

private:
    void build();
    std::vector<std::pair<double, double>> pts_;
    std::vector<double> m_;   // tangents
    std::vector<float> table_;
};

// Rec.709 luminance of linear RGB
inline float luminance(float r, float g, float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }

// Applies f(channel, value) to every sample. channel: 0/1/2 = R/G/B (Bayer:
// color of the pixel), -1 = mono image or luminance. preserveColor: f is
// applied to the luminance and R,G,B are scaled by the same ratio (hue kept).
template <class F>
void applyTone(Image& img, bool preserveColor, F&& f);

// Downscale for previews (area average). Bayer images keep their pattern.
Image downscaleForPreview(const Image& img, int maxDim);

}  // namespace astro

#include "algo/ToneCurveImpl.hpp"
