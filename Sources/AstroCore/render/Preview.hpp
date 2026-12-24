#pragma once

#include <algorithm>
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
    Automatic = 3,    // stretched data (meta.displayReferred): Linear; a single camera RAW: Camera; else AutoLinked
    Camera = 4,       // the look of the camera / Preview / Photos (CameraLook)
};

// A single camera RAW (or its frames on the way through the processes), not stacked and not tone mapped: shown
// by Automatic the way the camera, Preview and Photos show it (an astronomical stretch makes the sky a grey veil)
bool isCameraRaw(const Image& img);

// The look of a camera RAW (PreviewStretch::Camera): the black level off, the saturation at 1, the camera's
// colours (its white balance and colour matrix when they are not applied yet and shown:
// setPreviewCameraWhiteBalance), then a camera's tone curve (a toe for the shadows, a grey card of 12 % at 18 %,
// a soft shoulder) and the sRGB curve — about what the camera, Preview and Photos do. From the image's own
// levels, so a result keeps the look of its source.
struct CameraLook {
    float black[3] = {0, 0, 0};
    float gain[3] = {1, 1, 1};
    float scale = 1.0f;     // 1 / (saturation - black)
    float clip = 1e30f;     // highlights clipped equally after the white balance (they stay white)
    bool matrix = false;
    float M[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

    explicit CameraLook(const Image& img);
    // a sample of colour c, linear: black 0, the saturation 1
    float sample(int c, float v) const { return std::min((v - black[c]) * scale * gain[c], clip); }
    void mix(float* v) const {
        if (!matrix) return;
        const float r = v[0], g = v[1], b = v[2];
        for (int k = 0; k < 3; ++k) v[k] = M[k][0] * r + M[k][1] * g + M[k][2] * b;
    }
    // linear (as sample) -> display 0..1
    static double tone(double x);
    // the three colours of pixel (x, y) for the display (Bayer: its 2x2 cell)
    void pixel(const Image& img, int x, int y, float out[3]) const;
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
    bool camera = false;  // CameraLook of the image rendered (the numbers above are not used)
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
