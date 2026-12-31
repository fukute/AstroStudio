// 基本補正 (photo development style adjustments) and レンズ補正.
//  ホワイトバランス（色温度・色かぶり）, 彩度・自然彩度, 霞の除去, 明瞭度, 露出・コントラスト,
//  ハイライト・シャドウ・白レベル・黒レベル, レンズ補正（歪曲・周辺光量）, 色収差（倍率色収差・フリンジ）
//
// Color temperature, exposure and vignetting work on light (linear values): stretched images
// (meta.displayReferred) are converted from sRGB to linear and back. The other adjustments work
// on the values as they are displayed.
#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

#include "algo/ColorSpace.hpp"
#include "algo/Filters.hpp"
#include "algo/ToneCurve.hpp"
#include "algo/SeenColour.hpp"
#include "components/DevelopMath.hpp"
#include "core/FrameMeasures.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

std::string f3(double v) {
    std::ostringstream os;
    os.precision(3);
    os << std::fixed << v;
    return os.str();
}

inline void limitRGB(float& r, float& g, float& b) {
    const float m = std::max(r, std::max(g, b));
    if (m > 1.0f) { r /= m; g /= m; b /= m; }
}

// value -> light and back (only for stretched images)
struct LightSpace {
    bool convert;
    float toLight(float v) const { return convert ? srgbToLinear(v) : v; }
    float fromLight(float v) const { return convert ? linearToSrgb(v) : v; }
};

template <class F>
void forEachRGBRow(Image& img, F&& f) {
    float* R = img.plane(0);
    float* G = img.plane(1);
    float* B = img.plane(2);
    parallelFor(0, img.height, [&](int y) {
        const size_t a = size_t(y) * img.width, e = a + img.width;
        for (size_t i = a; i < e; ++i) f(R[i], G[i], B[i]);
    }, 16);
}

void requireRGB(const Image& img, const std::string& what) {
    if (img.channels == 3) return;
    if (img.isCFA()) throw ProcessError(what + tr("はRGB画像に適用します（「カラー現像」の後に配置してください）"));
    throw ProcessError(what + tr("はカラー（RGB）画像の処理です。モノクロ画像には使えません"));
}

// ---------------------------------------------------------------------------
// ホワイトバランス: 色温度（撮影時の光の色）と色かぶり（緑〜マゼンタ）
// ---------------------------------------------------------------------------

// linear sRGB of a black body at T kelvin (CIE xy by Kim et al., luminance 1)
std::array<double, 3> blackBodyRGB(double T) {
    T = std::min(25000.0, std::max(1667.0, T));
    const double t = 1e3 / T, t2 = t * t, t3 = t2 * t;
    const double x = T <= 4000 ? -0.2661239 * t3 - 0.2343589 * t2 + 0.8776956 * t + 0.179910
                               : -3.0258469 * t3 + 2.1070379 * t2 + 0.2226347 * t + 0.240390;
    const double x2 = x * x, x3 = x2 * x;
    const double y = T <= 2222 ? -1.1063814 * x3 - 1.34811020 * x2 + 2.18555832 * x - 0.20219683
                   : T <= 4000 ? -0.9549476 * x3 - 1.37418593 * x2 + 2.09137015 * x - 0.16748867
                               : 3.0817580 * x3 - 5.87338670 * x2 + 3.75112997 * x - 0.37001483;
    const double X = x / y, Y = 1.0, Z = (1 - x - y) / y;
    return {3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z, -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z,
            0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z};
}

class WhiteBalanceAdjust : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }

    std::array<double, 3> gains() const { return whiteBalanceGains(params.getFloat("temperature"), params.getFloat("tint")); }

    void apply(Image& img, ProcessContext& ctx) override {
        const auto g = gains();
        if (std::fabs(g[0] - 1) < 1e-6 && std::fabs(g[1] - 1) < 1e-6 && std::fabs(g[2] - 1) < 1e-6) return;  // neutral
        const LightSpace ls{img.meta.displayReferred};
        if (img.isCFA()) {
            parallelFor(0, img.height, [&](int y) {
                for (int x = 0; x < img.width; ++x) {
                    float& v = img.at(x, y);
                    v = static_cast<float>(v * g[cfaColorAt(img.cfa, x, y)]);
                }
            }, 16);
        } else {
            requireRGB(img, tr("ホワイトバランス"));
            const float gr = float(g[0]), gg = float(g[1]), gb = float(g[2]);
            forEachRGBRow(img, [&](float& r, float& gn, float& b) {
                r = ls.fromLight(ls.toLight(r) * gr);
                gn = ls.fromLight(ls.toLight(gn) * gg);
                b = ls.fromLight(ls.toLight(b) * gb);
            });
        }
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("ホワイトバランス: ") + f3(params.getFloat("temperature")) + tr(" K  倍率 R ") + f3(g[0]) + " G " + f3(g[1]) +
                     " B " + f3(g[2]));
        img.meta.history.push_back("white balance " + params.get("temperature") + "K tint " + params.get("tint"));
    }
};

// ---------------------------------------------------------------------------
// 彩度・自然彩度: 自然彩度は色の薄い部分ほど強く効き、鮮やかな部分は飽和しにくい
// ---------------------------------------------------------------------------
class VibranceSaturation : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }
    void apply(Image& img, ProcessContext&) override {
        requireRGB(img, tr("彩度・自然彩度"));
        const float sat = static_cast<float>(params.getFloat("saturation") / 100.0);
        const float vib = static_cast<float>(params.getFloat("vibrance") / 100.0);
        if (sat == 0 && vib == 0) return;  // nothing to do
        forEachRGBRow(img, [&](float& r, float& g, float& b) {
            const float L = luminance(r, g, b);
            const float mx = std::max(r, std::max(g, b)), mn = std::min(r, std::min(g, b));
            const float s = mx > 1e-6f ? (mx - mn) / mx : 0.0f;  // current saturation 0..1
            float k = 1.0f + sat;
            k *= 1.0f + vib * (vib > 0 ? (1.0f - s) * (1.0f - s) : 1.0f);
            k = std::max(0.0f, k);
            r = L + (r - L) * k;
            g = L + (g - L) * k;
            b = L + (b - L) * k;
            limitRGB(r, g, b);
            r = std::max(0.0f, r); g = std::max(0.0f, g); b = std::max(0.0f, b);
        });
        img.meta.history.push_back("vibrance / saturation");
    }
};

// ---------------------------------------------------------------------------
// 霞の除去（ダークチャンネル法）: 霞・薄雲・光害で白っぽくなった画像のコントラストと色を戻す
// ---------------------------------------------------------------------------
void minFilter(const std::vector<float>& in, std::vector<float>& out, int w, int h, int r) {
    minFilterPlane(in, out, w, h, r);
}

class Dehaze : public Component {
public:
    using Component::Component;
    // smoothing (radius) + minimum (radius) + transmission blur (2 radius, 3 sigma)
    int contextMargin() const override { return 8 * static_cast<int>(params.getFloat("radius")) + 16; }

    void apply(Image& img, ProcessContext&) override {
        requireRGB(img, tr("霞の除去"));
        const double amount = params.getFloat("amount") / 100.0;
        if (std::fabs(amount) < 1e-4) return;
        const int w = img.width, h = img.height;
        const size_t n = img.planeSize();
        const double radius = params.getFloat("radius");
        float* P[3] = {img.plane(0), img.plane(1), img.plane(2)};
        // in the colours as they look (a RAW developed with カラー現像 only: camera balance, black
        // level and colour space; else the colour of the haze would be subtracted unevenly)
        const SeenColour sc(img.meta);
        seenColours(P, n, sc, true);
        // the colour of the haze: from the whole picture (a preview / detail crop: the full frame)
        double A[3];
        if (!img.meta.frame && &statsImage(img) == &img) {
            // (a time-lapse frame: through the session, recorded / smoothed over the frames)
            const auto a = sessionMeasure<std::array<double, 3>>([&] {
                std::array<double, 3> v{};
                hazeColour(P[0], P[1], P[2], w, h, img.meta.previewScale, radius, v.data());
                return v;
            });
            for (int c = 0; c < 3; ++c) A[c] = (*a)[c];
        } else {
            const auto a = frameMeasure<std::array<double, 3>>(img, "haze " + params.get("radius"), [&](const Image& ref) {
                Image seen = ref;
                float* Q[3] = {seen.plane(0), seen.plane(1), seen.plane(2)};
                seenColours(Q, seen.planeSize(), SeenColour(ref.meta), true);
                std::array<double, 3> v{};
                hazeColour(Q[0], Q[1], Q[2], seen.width, seen.height, ref.meta.previewScale, radius, v.data());
                return v;
            });
            for (int c = 0; c < 3; ++c) A[c] = (*a)[c];
        }
        const float Af[3] = {float(A[0]), float(A[1]), float(A[2])};
        if (amount < 0) {  // add haze
            const float a = static_cast<float>(-amount * 0.6);
            for (int c = 0; c < 3; ++c)
                for (size_t i = 0; i < n; ++i) P[c][i] += a * (Af[c] - P[c][i]);
        } else {
            // dark channel of the smoothed image (noise does not decide the darkest values, so the
            // preview and the full picture agree), then smoothed: the transmission map
            const double sigma = std::max(0.5, radius / 3.0 * img.meta.previewScale);
            const int r = std::max(1, int(std::lround(radius * img.meta.previewScale)));
            std::vector<float> S(n), dark(n), dmin, t(n);
            for (int c = 0; c < 3; ++c) {
                gaussianBlurPlane(P[c], S.data(), w, h, sigma);
                parallelFor(0, h, [&](int y) {
                    for (size_t i = size_t(y) * w, e = i + w; i < e; ++i) dark[i] = c == 0 ? S[i] / Af[0] : std::min(dark[i], S[i] / Af[c]);
                }, 64);
            }
            minFilter(dark, dmin, w, h, r);
            gaussianBlurPlane(dmin.data(), t.data(), w, h, 2.0 * r);
            const float omega = static_cast<float>(0.95 * amount);
            parallelFor(0, 3 * h, [&](int row) {
                const int c = row / h;
                for (size_t i = size_t(row % h) * w, e = i + w; i < e; ++i) {
                    const float tr = std::max(0.15f, 1.0f - omega * t[i]);
                    P[c][i] = std::max(0.0f, (P[c][i] - Af[c]) / tr + Af[c]);
                }
            }, 32);
        }
        seenColours(P, n, sc, false);
        img.meta.history.push_back("dehaze " + params.get("amount"));
    }
};

// ---------------------------------------------------------------------------
// 明瞭度: 中間調の局所コントラスト（大きめの輪郭）を強める・弱める
// ---------------------------------------------------------------------------
class Clarity : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 4 * static_cast<int>(params.getFloat("radius")) + 16; }

    void apply(Image& img, ProcessContext&) override {
        const double amount = params.getFloat("amount") / 100.0;
        if (std::fabs(amount) < 1e-4) return;
        const int w = img.width, h = img.height;
        const double radius = std::max(1.0, params.getFloat("radius") * img.meta.previewScale);
        std::vector<float> L = img.channels == 3 ? luminancePlane(img) : std::vector<float>(img.plane(0), img.plane(0) + img.planeSize());
        std::vector<float> B(L.size());
        gaussianBlurPlane(L.data(), B.data(), w, h, radius);
        std::vector<float> delta(L.size());
        for (size_t i = 0; i < L.size(); ++i) {
            const float l = std::min(1.0f, std::max(0.0f, L[i]));
            const float mid = 4.0f * l * (1.0f - l);  // strongest in the midtones
            delta[i] = static_cast<float>(amount * 1.2) * mid * (L[i] - B[i]);
        }
        for (int c = 0; c < img.channels; ++c) {
            float* p = img.plane(c);
            for (size_t i = 0; i < L.size(); ++i) p[i] = std::max(0.0f, p[i] + delta[i]);
        }
        img.meta.history.push_back("clarity " + params.get("amount"));
    }
};

// ---------------------------------------------------------------------------
// 露出・コントラスト
// ---------------------------------------------------------------------------
class ExposureContrast : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }

    float contrast(float x, float k) const {
        // monotone S curve around the middle: x - k sin(2 pi x) / (2 pi), |k| <= 1
        const float c = std::min(1.0f, std::max(0.0f, x));
        return x + (-k * std::sin(6.2831853f * c) / 6.2831853f);
    }

    void apply(Image& img, ProcessContext&) override {
        const float mul = static_cast<float>(std::pow(2.0, params.getFloat("exposure")));
        const float k = static_cast<float>(params.getFloat("contrast") / 100.0);
        if (mul == 1.0f && k == 0.0f) return;  // nothing to do
        const LightSpace ls{img.meta.displayReferred};
        for (int c = 0; c < img.channels; ++c) {
            float* p = img.plane(c);
            parallelFor(0, img.height, [&](int y) {
                for (size_t i = size_t(y) * img.width, e = i + img.width; i < e; ++i) {
                    float v = ls.fromLight(ls.toLight(p[i]) * mul);
                    if (k != 0) v = contrast(v, k);
                    p[i] = std::max(0.0f, v);
                }
            }, 16);
        }
        img.meta.history.push_back("exposure " + params.get("exposure") + " EV contrast " + params.get("contrast"));
    }

    bool curve(bool stretched, int n, float* out) const {
        const float mul = static_cast<float>(std::pow(2.0, params.getFloat("exposure")));
        const float k = static_cast<float>(params.getFloat("contrast") / 100.0);
        const LightSpace ls{stretched};
        for (int i = 0; i < n; ++i) {
            const float x = float(i) / (n - 1);
            out[i] = std::min(1.0f, std::max(0.0f, contrast(ls.fromLight(ls.toLight(x) * mul), k)));
        }
        return true;
    }
    bool transferCurve(int, int n, float* out) const override { return curve(false, n, out); }
    bool transferCurveFor(const Image* input, int, int n, float* out) const override {
        return curve(input && input->meta.displayReferred, n, out);
    }
};

// ---------------------------------------------------------------------------
// ハイライト・シャドウ・白レベル・黒レベル（明るい部分・暗い部分を周囲に合わせて調整）
// ---------------------------------------------------------------------------
class ToneRegions : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 4 * static_cast<int>(params.getFloat("radius")) + 16; }

    void apply(Image& img, ProcessContext&) override {
        const float hi = static_cast<float>(params.getFloat("highlights") / 100.0);
        const float sh = static_cast<float>(params.getFloat("shadows") / 100.0);
        const float wl = static_cast<float>(params.getFloat("whites") / 100.0);
        const float bl = static_cast<float>(params.getFloat("blacks") / 100.0);
        if (hi == 0 && sh == 0 && wl == 0 && bl == 0) return;  // nothing to do
        // end points: whites + / blacks + brighten, - darken
        const float black = -0.06f * bl, white = 1.0f - 0.2f * wl;
        const float span = std::max(0.05f, white - black);
        const int w = img.width, h = img.height;
        std::vector<float> L = img.channels == 3 ? luminancePlane(img) : std::vector<float>(img.plane(0), img.plane(0) + img.planeSize());
        std::vector<float> base(L.size());
        // local brightness: highlights / shadows follow the surroundings (keeps local contrast)
        const double radius = std::max(1.0, params.getFloat("radius") * img.meta.previewScale);
        if (hi != 0 || sh != 0) gaussianBlurPlane(L.data(), base.data(), w, h, radius);
        std::vector<float> outL(L.size());
        parallelFor(0, h, [&](int y) {
            for (size_t i = size_t(y) * w, e = i + w; i < e; ++i) {
                const float l = std::max(0.0f, L[i]);
                float out = (l - black) / span;
                if (hi != 0 || sh != 0) {
                    const float b = std::min(1.0f, std::max(0.0f, (base[i] - black) / span));
                    const float ws = (1 - b) * (1 - b), wh = b * b;
                    if (sh > 0) out += sh * 0.35f * ws * std::max(0.0f, 1 - out) * std::min(1.0f, out * 6 + 0.1f);
                    else out *= 1 + sh * 0.6f * ws;
                    if (hi < 0) out -= -hi * 0.6f * wh * out * 0.8f;
                    else out += hi * 0.5f * wh * std::max(0.0f, 1 - out);
                }
                outL[i] = std::max(0.0f, out);
            }
        }, 16);
        parallelFor(0, h, [&](int y) {
            const size_t a = size_t(y) * w, e = a + w;
            for (int c = 0; c < img.channels; ++c) {
                float* p = img.plane(c);
                for (size_t i = a; i < e; ++i) p[i] = L[i] > 1e-7f ? p[i] * (outL[i] / L[i]) : outL[i];
            }
            if (img.channels == 3) {
                float* R = img.plane(0);
                float* G = img.plane(1);
                float* B = img.plane(2);
                for (size_t i = a; i < e; ++i) limitRGB(R[i], G[i], B[i]);
            }
        }, 16);
        img.meta.history.push_back("highlights / shadows / whites / blacks");
    }
};

// ---------------------------------------------------------------------------
// レンズ補正: 歪曲収差（たる型・糸巻き型）と周辺光量
// ---------------------------------------------------------------------------

// Catmull-Rom sample of one plane at (x, y); outside: edge values
float sampleCubic(const float* p, int w, int h, double x, double y) {
    const int xi = int(std::floor(x)), yi = int(std::floor(y));
    const double fx = x - xi, fy = y - yi;
    auto wts = [](double t, double* k) {
        const double t2 = t * t, t3 = t2 * t;
        k[0] = -0.5 * t3 + t2 - 0.5 * t;
        k[1] = 1.5 * t3 - 2.5 * t2 + 1;
        k[2] = -1.5 * t3 + 2 * t2 + 0.5 * t;
        k[3] = 0.5 * t3 - 0.5 * t2;
    };
    double kx[4], ky[4];
    wts(fx, kx);
    wts(fy, ky);
    double s = 0;
    for (int j = 0; j < 4; ++j) {
        const int yy = std::min(h - 1, std::max(0, yi - 1 + j));
        double row = 0;
        for (int i = 0; i < 4; ++i) {
            const int xx = std::min(w - 1, std::max(0, xi - 1 + i));
            row += kx[i] * p[size_t(yy) * w + xx];
        }
        s += ky[j] * row;
    }
    return static_cast<float>(s);
}

// frame geometry of an image (full frame size in this image's pixels, origin of the image in it)
struct FrameGeom {
    double W, H, ox, oy, cx, cy, R;
};
FrameGeom frameGeom(const Image& img) {
    FrameGeom g;
    const bool crop = img.meta.fullWidth > 0;
    g.W = crop ? img.meta.fullWidth : img.width;
    g.H = crop ? img.meta.fullHeight : img.height;
    g.ox = crop ? img.meta.originX : 0;
    g.oy = crop ? img.meta.originY : 0;
    g.cx = g.W / 2.0;
    g.cy = g.H / 2.0;
    g.R = 0.5 * std::hypot(g.W, g.H);  // half diagonal = radius 1
    return g;
}

class LensCorrection : public Component {
public:
    using Component::Component;
    int contextMargin() const override {
        return static_cast<int>(std::fabs(k1()) * 5000.0 * 1.1) + 24;
    }
    double k1() const { return -params.getFloat("distortion") / 100.0 * 0.12; }

    void apply(Image& img, ProcessContext&) override {
        const double k = k1();
        const double vig = params.getFloat("vignetting") / 100.0;
        const double mid = params.getFloat("midpoint") / 100.0;
        if (std::fabs(k) > 1e-6 && img.isCFA())
            throw ProcessError(tr("レンズ補正（歪曲）はカラー現像の後に適用します"));
        const FrameGeom g = frameGeom(img);
        // pincushion correction pulls the corners in: zoom so that the frame stays filled
        const double zoom = (params.getBool("fill") && k > 0) ? 1.0 / (1.0 + k) : 1.0;
        const LightSpace ls{img.meta.displayReferred};
        const int w = img.width, h = img.height;
        Image src = img;
        parallelFor(0, h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const double fx = g.ox + x + 0.5 - g.cx, fy = g.oy + y + 0.5 - g.cy;  // from the centre (frame px)
                const double r = std::hypot(fx, fy) / g.R;
                double sx = x, sy = y;
                if (std::fabs(k) > 1e-6) {
                    const double rz = r * zoom;
                    const double s = zoom * (1 + k * rz * rz);
                    sx = g.cx + fx * s - g.ox - 0.5;
                    sy = g.cy + fy * s - g.oy - 0.5;
                }
                // vignetting: brighten (+) / darken (-) towards the corners
                double gain = 1;
                if (std::fabs(vig) > 1e-6) {
                    const double a = std::min(0.95, mid * 0.8);
                    const double t = std::min(1.0, std::max(0.0, (r - a) / (1 - a)));
                    gain = std::max(0.0, 1 + vig * t * t);
                }
                for (int c = 0; c < img.channels; ++c) {
                    float v = (std::fabs(k) > 1e-6) ? sampleCubic(src.plane(c), w, h, sx, sy) : src.at(x, y, c);
                    if (gain != 1) v = ls.fromLight(float(ls.toLight(v) * gain));
                    img.at(x, y, c) = v;
                }
            }
        }, 8);
        img.meta.history.push_back("lens correction distortion " + params.get("distortion") + " vignetting " +
                                   params.get("vignetting"));
    }
};

// ---------------------------------------------------------------------------
// 色収差: 倍率色収差（R・B の大きさのずれ）の補正と、輪郭の紫・緑のフリンジ除去
// ---------------------------------------------------------------------------
class ChromaticAberration : public Component {
public:
    using Component::Component;
    int contextMargin() const override {
        const double s = std::max(std::fabs(params.getFloat("red")), std::fabs(params.getFloat("blue"))) / 1000.0;
        return static_cast<int>((params.get("mode") == "auto" ? 0.006 : s) * 5000.0) + 24;
    }

    // scale of channel c relative to G (1 + s) that matches G best, on the statistics image
    static double estimateScale(const Image& ref, int c) {
        const FrameGeom g = frameGeom(ref);
        const int w = ref.width, h = ref.height;
        const float* G = ref.plane(1);
        const float* P = ref.plane(c);
        // compare gradients (independent of the color balance)
        auto gradAt = [&](const float* p, double x, double y) {
            const float a = sampleCubic(p, w, h, x + 1, y) - sampleCubic(p, w, h, x - 1, y);
            const float b = sampleCubic(p, w, h, x, y + 1) - sampleCubic(p, w, h, x, y - 1);
            return std::hypot(a, b);
        };
        std::vector<std::pair<int, int>> pts;
        const int step = std::max(2, int(std::sqrt(double(w) * h / 60000.0)));
        for (int y = 2; y < h - 2; y += step)
            for (int x = 2; x < w - 2; x += step) {
                const double r = std::hypot(g.ox + x - g.cx, g.oy + y - g.cy) / g.R;
                if (r > 0.3) pts.push_back({x, y});  // aberration grows with the radius
            }
        // normalize the gain of P to G (gradients)
        double sg = 0, sp = 0;
        for (auto& q : pts) { sg += gradAt(G, q.first, q.second); sp += gradAt(P, q.first, q.second); }
        const double norm = sp > 0 ? sg / sp : 1;
        auto cost = [&](double s) {
            double e = 0;
            for (auto& q : pts) {
                const double fx = g.ox + q.first + 0.5 - g.cx, fy = g.oy + q.second + 0.5 - g.cy;
                const double sx = g.cx + fx * (1 + s) - g.ox - 0.5, sy = g.cy + fy * (1 + s) - g.oy - 0.5;
                e += std::fabs(gradAt(G, q.first, q.second) - norm * gradAt(P, sx, sy));
            }
            return e;
        };
        double best = 0, bc = cost(0);
        for (double s = -0.006; s <= 0.0060001; s += 0.0003) {
            const double c0 = cost(s);
            if (c0 < bc) { bc = c0; best = s; }
        }
        const double cm = cost(best - 0.0003), cp = cost(best + 0.0003);
        const double den = cm - 2 * bc + cp;
        if (den > 1e-12) best += 0.0003 * std::max(-0.5, std::min(0.5, 0.5 * (cm - cp) / den));
        return best;
    }

    void apply(Image& img, ProcessContext& ctx) override {
        requireRGB(img, tr("色収差の補正"));
        const std::string mode = params.get("mode");
        double s[3] = {params.getFloat("red") / 1000.0, 0.0, params.getFloat("blue") / 1000.0};
        if (mode == "off") s[0] = s[2] = 0.0;  // 補正しない (the fringes can still be removed)
        if (mode == "auto") {
            // estimated on the whole frame at full resolution (a preview cannot see sub-pixel shifts)
            const auto est = frameMeasure<std::array<double, 2>>(img, "chromatic", [](const Image& ref) {
                return std::array<double, 2>{estimateScale(ref, 0), estimateScale(ref, 2)};
            });
            s[0] = (*est)[0];
            s[2] = (*est)[1];
            if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
                ctx.info(tr("倍率色収差（自動）: R ") + f3(s[0] * 1000) + " ‰  B " + f3(s[2] * 1000) + " ‰");
        }
        const FrameGeom g = frameGeom(img);
        const int w = img.width, h = img.height;
        for (int c : {0, 2}) {
            if (std::fabs(s[c]) < 1e-7) continue;
            const std::vector<float> src(img.plane(c), img.plane(c) + img.planeSize());
            float* dst = img.plane(c);
            parallelFor(0, h, [&](int y) {
                for (int x = 0; x < w; ++x) {
                    const double fx = g.ox + x + 0.5 - g.cx, fy = g.oy + y + 0.5 - g.cy;
                    dst[size_t(y) * w + x] = sampleCubic(src.data(), w, h, g.cx + fx * (1 + s[c]) - g.ox - 0.5,
                                                         g.cy + fy * (1 + s[c]) - g.oy - 0.5);
                }
            }, 8);
        }
        // fringes: desaturate purple / green next to strong edges
        const float purple = static_cast<float>(params.getFloat("purple") / 100.0);
        const float green = static_cast<float>(params.getFloat("green") / 100.0);
        if (purple > 0 || green > 0) {
            std::vector<float> L = luminancePlane(img), grad(L.size(), 0.0f), edge(L.size());
            for (int y = 1; y < h - 1; ++y)
                for (int x = 1; x < w - 1; ++x) {
                    const size_t i = size_t(y) * w + x;
                    grad[i] = std::hypot(L[i + 1] - L[i - 1], L[i + w] - L[i - w]);
                }
            gaussianBlurPlane(grad.data(), edge.data(), w, h, std::max(1.0, 3.0 * img.meta.previewScale));
            float* R = img.plane(0);
            float* G = img.plane(1);
            float* B = img.plane(2);
            for (size_t i = 0; i < L.size(); ++i) {
                const float e = std::min(1.0f, std::max(0.0f, (edge[i] - 0.01f) / 0.04f));
                if (e <= 0) continue;
                float hh, ss, vv;
                rgbToHsv(std::max(0.0f, R[i]), std::max(0.0f, G[i]), std::max(0.0f, B[i]), hh, ss, vv);
                const float wp = std::max(0.0f, 1.0f - hueDistance(hh, 290.0f) / 45.0f);
                const float wg = std::max(0.0f, 1.0f - hueDistance(hh, 115.0f) / 45.0f);
                const float k = std::min(1.0f, e * (purple * wp + green * wg));
                if (k <= 0) continue;
                const float l = luminance(R[i], G[i], B[i]);
                R[i] += k * (l - R[i]);
                G[i] += k * (l - G[i]);
                B[i] += k * (l - B[i]);
            }
        }
        img.meta.history.push_back("chromatic aberration");
    }
};

// ---------------------------------------------------------------------------
// 表示用の階調: linear light -> sRGB with a soft shoulder for the highlights (a fixed rendering,
// the same for every frame: no automatic stretch that would flicker in a time-lapse)
// ---------------------------------------------------------------------------
class DisplayTransform : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }

    static float shoulder(float x, float k) {
        if (x <= k) return x;
        const float r = 1.0f - k;
        return k + r * (1.0f - std::exp(-(x - k) / r));
    }

    void apply(Image& img, ProcessContext&) override {
        if (img.meta.displayReferred) return;  // already for display
        const float k = static_cast<float>(1.0 - 0.6 * std::min(1.0, std::max(0.0, params.getFloat("shoulder") / 100.0)));
        const float black = static_cast<float>(params.getFloat("black") / 1000.0);
        const int n = img.channels;
        parallelFor(0, img.height, [&](int y) {
            for (int x = 0; x < img.width; ++x) {
                float v[3] = {0, 0, 0};
                float m = 0;
                for (int c = 0; c < n && c < 3; ++c) {
                    v[c] = std::max(0.0f, img.at(x, y, c) - black) / std::max(1e-6f, 1.0f - black);
                    m = std::max(m, v[c]);
                }
                // the brightest channel is compressed, the others keep their ratio (no hue shift)
                const float g = (k < 1.0f && m > k) ? shoulder(m, k) / m : 1.0f;
                for (int c = 0; c < n && c < 3; ++c) img.at(x, y, c) = linearToSrgb(std::min(1.0f, v[c] * g));
            }
        }, 16);
        img.meta.displayReferred = true;
        img.meta.history.push_back("display rendering (sRGB)");
    }

    bool transferCurve(int, int n, float* out) const override {
        const float k = static_cast<float>(1.0 - 0.6 * std::min(1.0, std::max(0.0, params.getFloat("shoulder") / 100.0)));
        for (int i = 0; i < n; ++i) {
            const float x = float(i) / (n - 1);
            out[i] = linearToSrgb(std::min(1.0f, shoulder(x, k)));
        }
        return true;
    }
};

}  // namespace

std::array<double, 3> whiteBalanceGains(double temperature, double tint) {
    // the light was T: neutralize it (relative to daylight 6500 K)
    const auto ref = blackBodyRGB(6500), cur = blackBodyRGB(temperature);
    std::array<double, 3> g;
    for (int c = 0; c < 3; ++c) g[c] = ref[c] / std::max(1e-6, cur[c]);
    g[1] *= std::exp(-tint / 100.0 * 0.3);  // + magenta, - green
    const double L = 0.2126 * g[0] + 0.7152 * g[1] + 0.0722 * g[2];
    for (auto& v : g) v /= L;  // keep the brightness
    return g;
}

void seenColours(float* const* P, size_t n, const SeenColour& sc, bool to) {
    if (!sc.active()) return;
    const size_t chunk = 65536;
    parallelFor(0, int((n + chunk - 1) / chunk), [&](int k) {
        for (size_t i = size_t(k) * chunk, e = std::min(n, i + chunk); i < e; ++i) {
            float v[3] = {P[0][i], P[1][i], P[2][i]};
            if (to) sc.to(v);
            else sc.from(v);
            P[0][i] = v[0];
            P[1][i] = v[1];
            P[2][i] = v[2];
        }
    });
}

void hazeColour(const float* r, const float* g, const float* b, int w, int h, double scale, double radius, double A[3]) {
    // a small copy: the same colour at every resolution (preview, full picture), and fast
    const int f = std::max(1, int(std::ceil(std::max(w, h) / 1200.0)));
    const int sw = std::max(1, w / f), sh = std::max(1, h / f);
    const size_t n = size_t(sw) * sh;
    const float* planes[3] = {r, g, b};
    std::vector<float> q[3], S[3];
    for (int c = 0; c < 3; ++c) {
        q[c].assign(n, 0.0f);
        S[c].assign(n, 0.0f);
    }
    parallelFor(0, sh, [&](int y) {
        for (int x = 0; x < sw; ++x)
            for (int c = 0; c < 3; ++c) {
                double s = 0;
                int k = 0;
                for (int dy = 0; dy < f && y * f + dy < h; ++dy)
                    for (int dx = 0; dx < f && x * f + dx < w; ++dx) {
                        const float v = planes[c][size_t(y * f + dy) * w + x * f + dx];
                        if (v == v) { s += v; ++k; }
                    }
                q[c][size_t(y) * sw + x] = k ? float(s / k) : 0.0f;
            }
    }, 8);
    const double s = scale / f;  // pixels of the copy per pixel of the photo
    const double sigma = std::max(0.5, radius / 3.0 * s);
    const int rr = std::max(1, int(std::lround(radius * s)));
    for (int c = 0; c < 3; ++c) gaussianBlurPlane(q[c].data(), S[c].data(), sw, sh, sigma);
    // the most veiled places: the brightest 0.2 % of the dark channel (stars are removed by the
    // minimum; the brightest pixels themselves would be stars), their mean colour
    std::vector<float> d0(n), dm;
    for (size_t i = 0; i < n; ++i) d0[i] = std::min(S[0][i], std::min(S[1][i], S[2][i]));
    minFilterPlane(d0, dm, sw, sh, rr);
    std::vector<float> v = dm;
    const size_t at = std::min(n - 1, size_t(double(n) * 0.998));
    std::nth_element(v.begin(), v.begin() + long(at), v.end());
    const float thr = v[at];
    double sum[3] = {0, 0, 0};
    size_t cnt = 0;
    for (size_t i = 0; i < n; ++i)
        if (dm[i] >= thr) {
            for (int c = 0; c < 3; ++c) sum[c] += S[c][i];
            ++cnt;
        }
    for (int c = 0; c < 3; ++c) A[c] = std::max(1e-6, cnt ? sum[c] / double(cnt) : 1e-6);
}

void registerDevelopComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "tone.display";
        i.name = tr("表示用の階調（リニア → sRGB）");
        i.category = ASTRO_TR_KEY("基本補正");
        i.description = tr("リニアの画像を、写真と同じ見た目（sRGB）に変換します。ハイライトはなめらかに飽和させ、色相は保ちます。"
                        "自動の引き伸ばしと違い、どの画像にも同じ変換をするので、タイムラプスでちらつきません。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("shoulder", tr("ハイライトのなめらかさ"), 50.0, 0.0, 100.0),
            paramFloat("black", tr("黒レベル（‰）"), 0.0, 0.0, 100.0),
        };
        registerComponent<DisplayTransform>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.white_balance";
        i.name = tr("ホワイトバランス（色温度・色かぶり）");
        i.category = ASTRO_TR_KEY("基本補正");
        i.description = tr("撮影時の光の色温度を指定して色を補正します（6500 K で変化なし。小さくすると青く、大きくすると黄色く）。"
                        "色かぶりは緑（−）〜マゼンタ（＋）の補正です。明るさは保ちます。");
        i.params = {
            paramFloat("temperature", tr("色温度 (K)"), 6500, 2000, 12000),
            paramFloat("tint", tr("色かぶり（緑 − / マゼンタ ＋）"), 0, -100, 100),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<WhiteBalanceAdjust>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.vibrance";
        i.name = tr("彩度・自然彩度");
        i.category = ASTRO_TR_KEY("基本補正");
        i.description = tr("彩度は全体の鮮やかさ、自然彩度は色の薄い部分ほど強く効き、鮮やかな部分は飽和しにくい調整です。");
        i.params = {
            paramFloat("vibrance", tr("自然彩度"), 0, -100, 100),
            paramFloat("saturation", tr("彩度"), 0, -100, 100),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<VibranceSaturation>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.dehaze";
        i.name = tr("霞の除去");
        i.category = ASTRO_TR_KEY("基本補正");
        i.description = tr("霞・薄雲・光害で白っぽくなった部分のコントラストと色を戻します（ダークチャンネル法）。"
                        "マイナスにすると霞を加えます。");
        i.params = {
            paramFloat("amount", tr("量"), 30, -100, 100),
            paramFloat("radius", tr("範囲 (px)"), 15, 2, 100),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<Dehaze>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.clarity";
        i.name = tr("明瞭度");
        i.category = ASTRO_TR_KEY("基本補正");
        i.description = tr("中間調の局所コントラスト（大きめの輪郭）を強めて立体感を出します。マイナスでやわらかくなります。");
        i.params = {
            paramFloat("amount", tr("明瞭度"), 30, -100, 100),
            paramFloat("radius", tr("範囲 (px)"), 40, 2, 300),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<Clarity>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.exposure";
        i.name = tr("露出・コントラスト");
        i.category = ASTRO_TR_KEY("基本補正");
        i.description = tr("露出は光の量（EV、1 で 2 倍）、コントラストは中間を中心にした S 字の調整です。");
        i.params = {
            paramFloat("exposure", tr("露出 (EV)"), 0, -5, 5),
            paramFloat("contrast", tr("コントラスト"), 0, -100, 100),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<ExposureContrast>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.tone";
        i.name = tr("ハイライト・シャドウ・白・黒");
        i.category = ASTRO_TR_KEY("基本補正");
        i.description = tr("ハイライト（明るい部分）・シャドウ（暗い部分）は周囲の明るさに合わせて調整するので、局所的な"
                        "コントラストを保ちます。白レベル・黒レベルは最も明るい・暗い点を動かします。");
        i.params = {
            paramFloat("highlights", tr("ハイライト"), 0, -100, 100),
            paramFloat("shadows", tr("シャドウ"), 0, -100, 100),
            paramFloat("whites", tr("白レベル"), 0, -100, 100),
            paramFloat("blacks", tr("黒レベル"), 0, -100, 100),
            paramFloat("radius", tr("周囲とみなす範囲 (px)"), 30, 2, 300),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<ToneRegions>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.lens";
        i.name = tr("レンズ補正（歪曲・周辺光量）");
        i.category = ASTRO_TR_KEY("レンズ補正");
        i.description = tr("歪曲収差（＋でたる型、−で糸巻き型を補正）と周辺光量（＋で四隅を明るく）を補正します。");
        i.params = {
            paramFloat("distortion", tr("歪曲収差"), 0, -100, 100),
            paramBool("fill", tr("画面いっぱいに拡大（四隅の空白をなくす）"), true),
            paramFloat("vignetting", tr("周辺光量"), 0, -100, 100),
            paramFloat("midpoint", tr("周辺光量の中心からの範囲"), 50, 0, 100),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<LensCorrection>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "adjust.chromatic";
        i.name = tr("色収差の補正");
        i.category = ASTRO_TR_KEY("レンズ補正");
        i.description = tr("倍率色収差（画面の周辺で R・B が G とずれる）を、R・B の大きさを合わせて補正します（自動推定あり）。"
                        "輪郭に出る紫・緑のフリンジも除去できます。");
        i.params = {
            paramEnum("mode", tr("倍率色収差"), {{"auto", tr("自動で推定")}, {"manual", tr("指定")}, {"off", tr("補正しない")}}, "auto"),
            paramFloat("red", tr("R の大きさ（‰）"), 0, -6, 6),
            paramFloat("blue", tr("B の大きさ（‰）"), 0, -6, 6),
            paramFloat("purple", tr("紫のフリンジ除去"), 0, 0, 100),
            paramFloat("green", tr("緑のフリンジ除去"), 0, 0, 100),
        };
        i.kind = ComponentKind::Transform;
        registerComponent<ChromaticAberration>(r, i);
    }
}

}  // namespace astro
