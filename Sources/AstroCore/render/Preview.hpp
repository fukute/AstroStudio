#pragma once

#include <vector>

#include <cmath>

#include <cstdint>

#include "core/Image.hpp"

namespace astro {

enum class PreviewColor : int {
    Mosaic = 0,      // CFA shown as grayscale mosaic
    SuperPixel = 1,  // quick 2x2 color (half resolution) for CFA, normal for RGB
};

enum class PreviewStretch : int {
    Auto = 0,         // PixInsight STF style, unlinked per channel
    AutoLinked = 1,   // STF with common parameters (keeps color balance)
    Linear = 2,       // 0..1 linear (the values as they are saved)
    Automatic = 3,    // linear data: AutoLinked; stretched data (meta.displayReferred): Linear
};

// Automatic -> the mode actually used for this image
PreviewStretch resolveStretch(const Image& img, PreviewStretch s);

struct PreviewOptions {
    int maxDim = 1600;
    PreviewColor color = PreviewColor::SuperPixel;
    PreviewStretch stretch = PreviewStretch::Auto;
};

// RAW that is not white balanced yet is shown with the white balance of the camera (display only)
void setPreviewCameraWhiteBalance(bool on);
bool previewCameraWhiteBalance();
bool previewUsesCameraWhiteBalance(const Image& img);

void previewSize(const Image& img, const PreviewOptions& opt, int& w, int& h);
// rgba must hold w*h*4 bytes (w,h from previewSize)
bool renderPreview(const Image& img, const PreviewOptions& opt, uint8_t* rgba, int w, int h);

// Display stretch computed once per image (from an overview) so that the overview and
// zoomed-in regions of the same image look identical.
struct DisplayStretch {
    double c0[3] = {0, 0, 0}, scale[3] = {1, 1, 1}, mid[3] = {0.5, 0.5, 0.5};
    bool linear = true;
};
DisplayStretch computeDisplayStretch(const Image& img, PreviewColor color, PreviewStretch stretch);
// Renders the region (x, y, w, h) in image pixel coordinates into outW x outH RGBA.
// Downscaling averages, upscaling shows the pixels (nearest neighbour).
void renderRegion(const Image& img, PreviewColor color, const DisplayStretch& s, double x, double y, double w,
                  double h, int outW, int outH, uint8_t* rgba);

// Auto stretch (STF style) for full-resolution output (e.g. TIFF export)
struct StretchParams {
    double c0[3] = {0, 0, 0}, scale[3] = {1, 1, 1}, mid[3] = {0.5, 0.5, 0.5};
    double apply(int c, double v) const;

    // as numbers (time-lapse: smoothed over the frames, FrameMeasures.hpp)
    void toNumbers(std::vector<double>& out) const {
        for (int c = 0; c < 3; ++c) out.insert(out.end(), {c0[c], scale[c], mid[c]});
    }
    static bool fromNumbers(const std::vector<double>& in, StretchParams& v) {
        if (in.size() != 9) return false;
        for (int c = 0; c < 3; ++c) {
            v.c0[c] = in[size_t(3 * c)];
            v.scale[c] = in[size_t(3 * c + 1)];
            v.mid[c] = in[size_t(3 * c + 2)];
            if (!std::isfinite(v.c0[c]) || !std::isfinite(v.scale[c]) || !(v.mid[c] > 0 && v.mid[c] < 1)) return false;
        }
        return true;
    }
};
StretchParams computeAutoStretch(const Image& img, bool linked, double targetBackground = 0.25,
                                 double shadowClipSigma = 2.8);

// Midtones transfer function (PixInsight definition)
inline double mtf(double m, double x) {
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    if (m == x) return 0.5;
    return ((m - 1.0) * x) / ((2.0 * m - 1.0) * x - m);
}

}  // namespace astro
