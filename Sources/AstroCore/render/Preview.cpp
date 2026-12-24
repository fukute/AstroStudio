#include "render/Preview.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

#include "core/Parallel.hpp"
#include "core/Stats.hpp"

namespace astro {
namespace {

std::atomic<bool> gCameraWB{true};

// RAW not developed yet: shown with the colours of the camera (only the display; the data is
// unchanged): the white balance of the camera (blown highlights stay white) and its colour matrix
// (camera colours -> sRGB, the saturation the camera / Finder / Preview show).
struct DisplayWB {
    bool on = false;
    bool wb = false;
    bool matrix = false;
    float gain[3] = {1, 1, 1};
    float black[3] = {0, 0, 0};
    float clip = 0;
    float M[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

    explicit DisplayWB(const Image& img) {
        if (!gCameraWB.load() || img.meta.displayReferred || !(img.isCFA() || img.channels >= 3)) return;
        const float* m = img.meta.camMul;
        wb = !(m[0] == 1.0f && m[1] == 1.0f && m[2] == 1.0f) && m[1] > 0;
        matrix = img.meta.hasColorMatrix;
        on = wb || matrix;
        if (matrix)
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) M[r][c] = img.meta.rgbCam[r][c];
        if (!wb) return;
        float gmin = 1e9f, bmean = 0;
        for (int c = 0; c < 3; ++c) {
            gain[c] = m[c] / m[1];
            black[c] = img.meta.blackLevel[c];
            gmin = std::min(gmin, gain[c]);
            bmean += black[c] / 3;
        }
        const float white = img.meta.whiteLevel > 0 ? img.meta.whiteLevel : 1.0f;
        clip = (white - bmean) * 0.995f * gmin;
    }

    // one sample of colour c (white balance, highlights)
    float apply(int c, float v) const {
        if (!wb) return v;
        return std::min((v - black[c]) * gain[c], clip) + black[c];
    }

    // the three colours of a pixel (colour matrix; its rows add up to 1: the black stays black)
    void finish(float* v) const {
        if (!matrix) return;
        const float r = v[0], g = v[1], b = v[2];
        for (int k = 0; k < 3; ++k) v[k] = M[k][0] * r + M[k][1] * g + M[k][2] * b;
    }
};

// linear -> camera look, as a table over sqrt(x / kToneRange) (fine in the shadows, where the sRGB curve is steep)
constexpr int kToneSize = 4096;
constexpr double kToneRange = 2.0;

double cameraToneExact(double x) {
    if (!(x > 0)) return 0;
    // a camera's tone curve, in linear light: about x^1.5 (the toe: a night sky stays dark and deep, as Preview
    // shows it, instead of a grey veil), a grey card (12 % of the saturation, as cameras expose it) at 18 %
    // (the camera's JPEG), then a soft shoulder (the highlights roll off instead of clipping)
    double g = 4.33 * std::pow(x, 1.5);
    constexpr double k = 0.6;
    if (g > k) {
        const double t = (g - k) / (1 - k);
        g = k + (1 - k) * t / (1 + t);
    }
    const double y = g <= 0.0031308 ? 12.92 * g : 1.055 * std::pow(g, 1 / 2.4) - 0.055;  // sRGB
    return std::min(1.0, std::max(0.0, y));
}

const std::vector<float>& toneTable() {
    static const std::vector<float> t = [] {
        std::vector<float> v(kToneSize + 1);
        for (int i = 0; i <= kToneSize; ++i) {
            const double u = double(i) / kToneSize;
            v[size_t(i)] = float(cameraToneExact(u * u * kToneRange));
        }
        return v;
    }();
    return t;
}

bool useSuperPixel(const Image& img, const PreviewOptions& opt) {
    return img.isCFA() && opt.color == PreviewColor::SuperPixel;
}

void gridSize(const Image& img, const PreviewOptions& opt, int& gw, int& gh) {
    if (useSuperPixel(img, opt)) { gw = img.width / 2; gh = img.height / 2; }
    else { gw = img.width; gh = img.height; }
}

int factorFor(int gw, int gh, int maxDim) {
    maxDim = std::max(16, maxDim);
    int m = std::max(gw, gh);
    return std::max(1, (m + maxDim - 1) / maxDim);
}

}  // namespace

bool isCameraRaw(const Image& img) {
    const ImageMeta& m = img.meta;
    return !m.displayReferred && m.stackCount <= 1 && (m.sourceFormat == "RAW" || m.sourceFormat == "DNG") &&
           (img.isCFA() || img.channels >= 3);
}

CameraLook::CameraLook(const Image& img) {
    const ImageMeta& m = img.meta;
    float bmean = 0;
    for (int c = 0; c < 3; ++c) {
        black[c] = m.blackLevel[c];
        bmean += black[c] / 3;
    }
    const float white = m.whiteLevel > 0 ? m.whiteLevel : 1.0f;
    scale = 1.0f / std::max(1e-6f, white - bmean);
    if (!previewCameraWhiteBalance() || m.displayReferred) return;
    const float* cm = m.camMul;
    if (!(cm[0] == 1.0f && cm[1] == 1.0f && cm[2] == 1.0f) && cm[1] > 0) {
        float gmin = 1e9f;
        for (int c = 0; c < 3; ++c) {
            gain[c] = cm[c] / cm[1];
            gmin = std::min(gmin, gain[c]);
        }
        clip = 0.995f * gmin;
    }
    if (m.hasColorMatrix) {
        matrix = true;
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) M[r][c] = m.rgbCam[r][c];
    }
}

double CameraLook::tone(double x) {
    if (!(x > 0)) return 0;
    const std::vector<float>& t = toneTable();
    const double u = std::sqrt(std::min(1.0, x / kToneRange)) * kToneSize;
    const int i = std::min(kToneSize - 1, int(u));
    const double f = u - i;
    return t[size_t(i)] + (t[size_t(i) + 1] - t[size_t(i)]) * f;
}

void CameraLook::pixel(const Image& img, int x, int y, float out[3]) const {
    if (img.isCFA()) {
        const int cx = x & ~1, cy = y & ~1;
        float sum[3] = {0, 0, 0};
        int cnt[3] = {0, 0, 0};
        for (int dy = 0; dy < 2; ++dy)
            for (int dx = 0; dx < 2; ++dx) {
                const int xx = std::min(img.width - 1, cx + dx), yy = std::min(img.height - 1, cy + dy);
                const int c = cfaColorAt(img.cfa, xx, yy);
                sum[c] += sample(c, img.at(xx, yy));
                ++cnt[c];
            }
        for (int c = 0; c < 3; ++c) out[c] = cnt[c] ? sum[c] / cnt[c] : 0.0f;
        mix(out);
    } else if (img.channels >= 3) {
        for (int c = 0; c < 3; ++c) out[c] = sample(c, img.at(x, y, c));
        mix(out);
    } else {
        out[0] = out[1] = out[2] = sample(0, img.at(x, y));
    }
    for (int c = 0; c < 3; ++c)
        if (out[c] != out[c]) out[c] = 0;
}

void previewSize(const Image& img, const PreviewOptions& opt, int& w, int& h) {
    int gw, gh;
    gridSize(img, opt, gw, gh);
    int f = factorFor(gw, gh, opt.maxDim);
    w = std::max(1, gw / f);
    h = std::max(1, gh / f);
}

bool renderPreview(const Image& img, const PreviewOptions& opt, uint8_t* rgba, int w, int h) {
    if (img.empty() || !rgba) return false;
    const PreviewStretch stretch = resolveStretch(img, opt.stretch);
    int ew, eh;
    previewSize(img, opt, ew, eh);
    if (ew != w || eh != h) return false;

    int gw, gh;
    gridSize(img, opt, gw, gh);
    const int f = factorFor(gw, gh, opt.maxDim);
    const bool sp = useSuperPixel(img, opt);
    if (stretch == PreviewStretch::Camera) {
        // the camera's look (grid cells of the super pixel / mosaic as in the stretched display)
        const CameraLook look(img);
        const int step = sp ? 2 : 1;
        parallelFor(0, h, [&](int oy) {
            for (int ox = 0; ox < w; ++ox) {
                double acc[3] = {0, 0, 0};
                int n = 0;
                for (int by = 0; by < f; ++by) {
                    const int gy = oy * f + by;
                    if (gy >= gh) break;
                    for (int bx = 0; bx < f; ++bx) {
                        const int gx = ox * f + bx;
                        if (gx >= gw) break;
                        float rgb[3];
                        if (sp || !img.isCFA()) {
                            look.pixel(img, gx * step, gy * step, rgb);
                        } else {
                            const float v = look.sample(cfaColorAt(img.cfa, gx, gy), img.at(gx, gy));
                            rgb[0] = rgb[1] = rgb[2] = v;
                        }
                        for (int c = 0; c < 3; ++c) acc[c] += rgb[c];
                        ++n;
                    }
                }
                uint8_t* d = rgba + (static_cast<size_t>(oy) * w + ox) * 4;
                for (int c = 0; c < 3; ++c)
                    d[c] = static_cast<uint8_t>(std::lround(CameraLook::tone(n ? acc[c] / n : 0.0) * 255.0));
                d[3] = 255;
            }
        }, 8);
        return true;
    }
    const DisplayWB wb(img);
    std::vector<float> buf(static_cast<size_t>(w) * h * 3);

    parallelFor(0, h, [&](int oy) {
        for (int ox = 0; ox < w; ++ox) {
            double acc[3] = {0, 0, 0};
            int n = 0;
            for (int by = 0; by < f; ++by) {
                int gy = oy * f + by;
                if (gy >= gh) break;
                for (int bx = 0; bx < f; ++bx) {
                    int gx = ox * f + bx;
                    if (gx >= gw) break;
                    if (sp) {
                        int x = gx * 2, y = gy * 2;
                        double rgb[3] = {0, 0, 0};
                        int cnt[3] = {0, 0, 0};
                        for (int dy = 0; dy < 2; ++dy)
                            for (int dx = 0; dx < 2; ++dx) {
                                int c = cfaColorAt(img.cfa, x + dx, y + dy);
                                rgb[c] += wb.apply(c, img.at(x + dx, y + dy));
                                ++cnt[c];
                            }
                        for (int c = 0; c < 3; ++c) acc[c] += cnt[c] ? rgb[c] / cnt[c] : 0.0;
                    } else if (img.channels >= 3) {
                        for (int c = 0; c < 3; ++c) acc[c] += wb.apply(c, img.at(gx, gy, c));
                    } else {
                        float v = img.at(gx, gy);
                        acc[0] += v; acc[1] += v; acc[2] += v;
                    }
                    ++n;
                }
            }
            float* d = &buf[(static_cast<size_t>(oy) * w + ox) * 3];
            for (int c = 0; c < 3; ++c) d[c] = n ? static_cast<float>(acc[c] / n) : 0.0f;
            if (img.isCFA() ? sp : img.channels >= 3) wb.finish(d);
        }
    }, 8);

    // Stretch parameters per channel
    double c0[3] = {0, 0, 0}, mid[3] = {0.5, 0.5, 0.5};
    double scale[3] = {1, 1, 1};
    if (stretch != PreviewStretch::Linear) {
        double med[3], mad[3], mx[3] = {1.0, 1.0, 1.0};
        std::vector<float> tmp(static_cast<size_t>(w) * h);
        for (int c = 0; c < 3; ++c) {
            for (size_t i = 0; i < tmp.size(); ++i) {
                tmp[i] = buf[i * 3 + c];
                if (tmp[i] > mx[c]) mx[c] = tmp[i];
            }
            med[c] = medianInPlace(tmp);
            for (size_t i = 0; i < tmp.size(); ++i) tmp[i] = std::fabs(buf[i * 3 + c] - static_cast<float>(med[c]));
            mad[c] = medianInPlace(tmp);
        }
        if (stretch == PreviewStretch::AutoLinked) {
            double m = (med[0] + med[1] + med[2]) / 3.0, a = (mad[0] + mad[1] + mad[2]) / 3.0;
            for (int c = 0; c < 3; ++c) { med[c] = m; mad[c] = a; }
        }
        for (int c = 0; c < 3; ++c) {
            double sigma = 1.4826 * mad[c];
            if (sigma <= 0) sigma = 1e-6;
            double lo = med[c] - 2.8 * sigma;
            // allow a negative black point for calibrated data (values < 0)
            c0[c] = lo;
            double hi = stretch == PreviewStretch::AutoLinked ? std::max(mx[0], std::max(mx[1], mx[2])) : mx[c];
            scale[c] = 1.0 / std::max(1e-9, hi - c0[c]);
            double mn = (med[c] - c0[c]) * scale[c];
            mid[c] = mtf(0.25, std::min(1.0, std::max(1e-6, mn)));
        }
    }

    parallelFor(0, h, [&](int y) {
        for (int x = 0; x < w; ++x) {
            const float* s = &buf[(static_cast<size_t>(y) * w + x) * 3];
            uint8_t* d = rgba + (static_cast<size_t>(y) * w + x) * 4;
            for (int c = 0; c < 3; ++c) {
                double v;
                if (stretch == PreviewStretch::Linear) v = s[c];
                else v = mtf(mid[c], (s[c] - c0[c]) * scale[c]);
                v = std::min(1.0, std::max(0.0, v));
                d[c] = static_cast<uint8_t>(std::lround(v * 255.0));
            }
            d[3] = 255;
        }
    }, 16);
    return true;
}

double StretchParams::apply(int c, double v) const { return mtf(mid[c], (v - c0[c]) * scale[c]); }

StretchParams computeAutoStretch(const Image& img, bool linked, double target, double clip) {
    StretchParams p;
    ImageStats st = computeStats(img, 1000000);
    const int n = std::max(1, std::min(3, st.groups));
    double med[3], mad[3], mx[3];
    for (int c = 0; c < 3; ++c) {
        const GroupStats& g = st.g[std::min(c, n - 1)];
        med[c] = g.median;
        mad[c] = g.mad;
        mx[c] = std::max(1.0, g.max);
    }
    if (linked) {
        double m = (med[0] + med[1] + med[2]) / 3.0, a = (mad[0] + mad[1] + mad[2]) / 3.0;
        double h = std::max(mx[0], std::max(mx[1], mx[2]));
        for (int c = 0; c < 3; ++c) { med[c] = m; mad[c] = a; mx[c] = h; }
    }
    for (int c = 0; c < 3; ++c) {
        double sigma = std::max(1e-6, 1.4826 * mad[c]);
        p.c0[c] = med[c] - clip * sigma;
        p.scale[c] = 1.0 / std::max(1e-9, mx[c] - p.c0[c]);
        p.mid[c] = mtf(target, std::min(1.0, std::max(1e-6, (med[c] - p.c0[c]) * p.scale[c])));
    }
    return p;
}

namespace {

// RGB value of a pixel for display (Bayer: color of its 2x2 cell in super pixel mode)
inline void displayPixel(const Image& img, bool sp, int x, int y, float out[3], const DisplayWB& wb) {
    if (sp) {
        const int cx = x & ~1, cy = y & ~1;
        float sum[3] = {0, 0, 0};
        int cnt[3] = {0, 0, 0};
        for (int dy = 0; dy < 2; ++dy)
            for (int dx = 0; dx < 2; ++dx) {
                const int xx = std::min(img.width - 1, cx + dx), yy = std::min(img.height - 1, cy + dy);
                const int c = cfaColorAt(img.cfa, xx, yy);
                sum[c] += wb.apply(c, img.at(xx, yy));
                ++cnt[c];
            }
        for (int c = 0; c < 3; ++c) out[c] = cnt[c] ? sum[c] / cnt[c] : 0.0f;
        wb.finish(out);
    } else if (img.channels >= 3) {
        for (int c = 0; c < 3; ++c) out[c] = wb.apply(c, img.at(x, y, c));
        wb.finish(out);
    } else {
        out[0] = out[1] = out[2] = img.at(x, y);
    }
    for (int c = 0; c < 3; ++c)
        if (out[c] != out[c]) out[c] = 0;
}

}  // namespace

void setPreviewCameraWhiteBalance(bool on) { gCameraWB = on; }
bool previewCameraWhiteBalance() { return gCameraWB.load(); }
bool previewUsesCameraWhiteBalance(const Image& img) { return DisplayWB(img).on; }

PreviewStretch resolveStretch(const Image& img, PreviewStretch s) {
    if (s != PreviewStretch::Automatic) return s;
    if (img.meta.displayReferred) return PreviewStretch::Linear;
    return isCameraRaw(img) ? PreviewStretch::Camera : PreviewStretch::AutoLinked;
}

DisplayStretch computeDisplayStretch(const Image& img, PreviewColor color, PreviewStretch stretch) {
    stretch = resolveStretch(img, stretch);
    DisplayStretch d;
    if (stretch == PreviewStretch::Linear || img.empty()) return d;
    d.linear = false;
    if (stretch == PreviewStretch::Camera) {
        d.camera = true;
        return d;
    }
    // overview samples
    const bool sp = img.isCFA() && color == PreviewColor::SuperPixel;
    const DisplayWB wb(img);
    const int step = std::max(1, std::max(img.width, img.height) / 700);
    std::vector<float> v[3];
    for (int y = 0; y < img.height; y += step)
        for (int x = 0; x < img.width; x += step) {
            float rgb[3];
            displayPixel(img, sp, x, y, rgb, wb);
            for (int c = 0; c < 3; ++c) v[c].push_back(rgb[c]);
        }
    double med[3], mad[3], mx[3];
    for (int c = 0; c < 3; ++c) {
        mx[c] = 1.0;
        for (float a : v[c]) mx[c] = std::max(mx[c], double(a));
        med[c] = medianInPlace(v[c]);
        for (auto& a : v[c]) a = std::fabs(a - static_cast<float>(med[c]));
        mad[c] = medianInPlace(v[c]);
    }
    if (stretch == PreviewStretch::AutoLinked) {
        const double m = (med[0] + med[1] + med[2]) / 3, a = (mad[0] + mad[1] + mad[2]) / 3;
        const double h = std::max(mx[0], std::max(mx[1], mx[2]));
        for (int c = 0; c < 3; ++c) { med[c] = m; mad[c] = a; mx[c] = h; }
    }
    for (int c = 0; c < 3; ++c) {
        const double sigma = std::max(1e-6, 1.4826 * mad[c]);
        d.c0[c] = med[c] - 2.8 * sigma;
        d.scale[c] = 1.0 / std::max(1e-9, mx[c] - d.c0[c]);
        d.mid[c] = mtf(0.25, std::min(1.0, std::max(1e-6, (med[c] - d.c0[c]) * d.scale[c])));
    }
    return d;
}

void renderRegion(const Image& img, PreviewColor color, const DisplayStretch& s, double x, double y, double w,
                  double h, int outW, int outH, uint8_t* rgba) {
    if (img.empty() || outW <= 0 || outH <= 0 || !rgba) return;
    const bool sp = img.isCFA() && color == PreviewColor::SuperPixel;
    const DisplayWB wb(img);
    const CameraLook look(img);
    const double sx = w / outW, sy = h / outH;
    const int nx = sx > 1 ? std::min(4, static_cast<int>(std::ceil(sx))) : 1;
    const int ny = sy > 1 ? std::min(4, static_cast<int>(std::ceil(sy))) : 1;
    parallelFor(0, outH, [&](int oy) {
        for (int ox = 0; ox < outW; ++ox) {
            double acc[3] = {0, 0, 0};
            int n = 0;
            for (int j = 0; j < ny; ++j)
                for (int i = 0; i < nx; ++i) {
                    const int px = static_cast<int>(std::floor(x + (ox + (i + 0.5) / nx) * sx));
                    const int py = static_cast<int>(std::floor(y + (oy + (j + 0.5) / ny) * sy));
                    if (px < 0 || py < 0 || px >= img.width || py >= img.height) continue;
                    float rgb[3];
                    if (s.camera && (sp || !img.isCFA())) {
                        look.pixel(img, px, py, rgb);
                    } else if (s.camera) {  // the mosaic in grey
                        rgb[0] = rgb[1] = rgb[2] = look.sample(cfaColorAt(img.cfa, px, py), img.at(px, py));
                    } else {
                        displayPixel(img, sp, px, py, rgb, wb);
                    }
                    for (int c = 0; c < 3; ++c) acc[c] += rgb[c];
                    ++n;
                }
            uint8_t* d = rgba + (static_cast<size_t>(oy) * outW + ox) * 4;
            if (n == 0) { d[0] = d[1] = d[2] = 0; d[3] = 255; continue; }
            for (int c = 0; c < 3; ++c) {
                double v = acc[c] / n;
                if (s.camera) v = CameraLook::tone(v);
                else if (!s.linear) v = mtf(s.mid[c], (v - s.c0[c]) * s.scale[c]);
                v = std::min(1.0, std::max(0.0, v));
                d[c] = static_cast<uint8_t>(std::lround(v * 255.0));
            }
            d[3] = 255;
        }
    }, 8);
}

}  // namespace astro
