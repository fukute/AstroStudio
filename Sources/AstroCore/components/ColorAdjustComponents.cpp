// Color adjustments: hue correction, Lab color, matrix color correction,
// background neutralization, SCNR, star based color calibration, noise reduction.
#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

#include "algo/ColorSpace.hpp"
#include "algo/Filters.hpp"
#include "algo/StarDetect.hpp"
#include "algo/ToneCurve.hpp"
#include "algo/Wavelet.hpp"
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

void requireRGB(const Image& img, const char* what) {
    if (img.channels == 3) return;
    if (img.isCFA()) throw ProcessError(std::string(what) + tr("はRGB画像に適用します（「カラー現像」の後に配置してください）"));
    throw ProcessError(std::string(what) + tr("はカラー（RGB）画像の処理です。モノクロ画像には使えません"));
}

template <class F>
void forEachRGB(Image& img, F&& f) {
    float* R = img.plane(0);
    float* G = img.plane(1);
    float* B = img.plane(2);
    const size_t n = img.planeSize();
    parallelFor(0, img.height, [&](int y) {
        const size_t a = static_cast<size_t>(y) * img.width, e = std::min(n, a + img.width);
        for (size_t i = a; i < e; ++i) f(R[i], G[i], B[i]);
    }, 16);
}

// ---------------------------------------------------------------------------
// 色相補正: 指定した色相の範囲だけ、色相・彩度・明るさを変える
// ---------------------------------------------------------------------------
class HueCorrection : public Component {
public:
    using Component::Component;
    void apply(Image& img, ProcessContext&) override {
        requireRGB(img, tr("色相補正"));
        const float center = static_cast<float>(params.getFloat("hue"));
        const float half = static_cast<float>(params.getFloat("range")) / 2;
        const float shift = static_cast<float>(params.getFloat("shift"));
        const float sat = static_cast<float>(params.getFloat("saturation"));
        const float light = static_cast<float>(params.getFloat("lightness"));
        forEachRGB(img, [&](float& r, float& g, float& b) {
            float h, s, v;
            rgbToHsv(std::max(0.0f, r), std::max(0.0f, g), std::max(0.0f, b), h, s, v);
            const float d = hueDistance(h, center);
            if (d >= half || s < 1e-4f) return;
            const float w = 0.5f * (1 + std::cos(3.14159265f * d / half)) * std::min(1.0f, s / 0.08f);
            h += w * shift;
            s = std::min(1.0f, s * (1 + w * (sat - 1)));
            v = v * (1 + w * (light - 1));
            hsvToRgb(h, s, v, r, g, b);
        });
        img.meta.history.push_back("hue correction");
    }
};

// ---------------------------------------------------------------------------
// Lab 色彩調整: 全体の彩度と、色相ごとの彩度（赤・黄・緑・シアン・青・マゼンタ）
// ---------------------------------------------------------------------------
class LabAdjust : public Component {
public:
    using Component::Component;
    void apply(Image& img, ProcessContext&) override {
        requireRGB(img, tr("Lab色彩調整"));
        static const float centers[6] = {30, 90, 150, 210, 270, 330};  // Lab hue angles of the sectors
        static const char* keys[6] = {"red", "yellow", "green", "cyan", "blue", "magenta"};
        float gain[6];
        for (int k = 0; k < 6; ++k) gain[k] = static_cast<float>(params.getFloat(keys[k]));
        const float chroma = static_cast<float>(params.getFloat("chroma"));
        const float lightness = static_cast<float>(params.getFloat("lightness"));
        forEachRGB(img, [&](float& r, float& g, float& b) {
            float L, A, B;
            rgbToLab(r, g, b, L, A, B);
            float h = std::atan2(B, A) * 57.2957795f;
            if (h < 0) h += 360;
            // periodic linear interpolation between the sector gains
            int k0 = 5;
            for (int k = 0; k < 6; ++k)
                if (h >= centers[k]) k0 = k;
            const int k1 = (k0 + 1) % 6;
            float span = centers[k1] - centers[k0];
            if (span <= 0) span += 360;
            float t = h - centers[k0];
            if (t < 0) t += 360;
            const float sector = gain[k0] + (gain[k1] - gain[k0]) * (t / span);
            const float c = chroma * sector;
            A *= c;
            B *= c;
            L = 50 + (L - 50) * lightness;
            labToRgb(L, A, B, r, g, b);
        });
        img.meta.history.push_back("Lab color adjustment");
    }
};

// ---------------------------------------------------------------------------
// マトリクス色彩補正: 輝度を保つ彩度マトリクス、または任意の 3x3
// ---------------------------------------------------------------------------
class MatrixColor : public Component {
public:
    using Component::Component;
    void apply(Image& img, ProcessContext&) override {
        requireRGB(img, tr("マトリクス色彩補正"));
        double M[3][3];
        if (params.get("mode") == "custom") {
            static const char* k[3][3] = {{"m11", "m12", "m13"}, {"m21", "m22", "m23"}, {"m31", "m32", "m33"}};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) M[r][c] = params.getFloat(k[r][c]);
        } else {
            const double s = params.getFloat("saturation");
            const double l[3] = {0.2126, 0.7152, 0.0722};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) M[r][c] = (r == c ? s : 0.0) + (1 - s) * l[c];
        }
        forEachRGB(img, [&](float& r, float& g, float& b) {
            const double R = r, G = g, B = b;
            r = static_cast<float>(M[0][0] * R + M[0][1] * G + M[0][2] * B);
            g = static_cast<float>(M[1][0] * R + M[1][1] * G + M[1][2] * B);
            b = static_cast<float>(M[2][0] * R + M[2][1] * G + M[2][2] * B);
        });
        img.meta.history.push_back("matrix color correction");
    }
};

// background level of each channel: median of the darkest pixels (by luminance)
std::array<double, 3> backgroundLevels(const Image& img, double percentile) {
    std::vector<float> L = luminancePlane(img);
    std::vector<float> sorted;
    const size_t step = std::max<size_t>(1, L.size() / 1000000);
    for (size_t i = 0; i < L.size(); i += step)
        if (L[i] == L[i]) sorted.push_back(L[i]);
    std::array<double, 3> bg = {0, 0, 0};
    if (sorted.empty()) return bg;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<long>((sorted.size() - 1) * percentile),
                     sorted.end());
    const float limit = sorted[static_cast<size_t>((sorted.size() - 1) * percentile)];
    for (int c = 0; c < img.channels && c < 3; ++c) {
        std::vector<float> v;
        const float* p = img.plane(c);
        for (size_t i = 0; i < L.size(); i += step)
            if (L[i] <= limit && p[i] == p[i]) v.push_back(p[i]);
        bg[c] = medianInPlace(v);
    }
    return bg;
}

// ---------------------------------------------------------------------------
// 背景ニュートラル化: 背景の R・G・B を同じ明るさにそろえる（加算）
// ---------------------------------------------------------------------------
class BackgroundNeutralization : public Component {
public:
    using Component::Component;
    void apply(Image& img, ProcessContext& ctx) override {
        requireRGB(img, tr("背景ニュートラル化"));
        const double pct = params.getFloat("percentile") / 100.0;
        const auto bg = *frameMeasure<std::array<double, 3>>(img, "bgneutral " + params.get("percentile"),
                                                             [pct](const Image& ref) { return backgroundLevels(ref, pct); });
        const std::string t = params.get("target");
        const double target = t == "green" ? bg[1] : t == "min" ? std::min(bg[0], std::min(bg[1], bg[2]))
                                                                  : (bg[0] + bg[1] + bg[2]) / 3;
        for (int c = 0; c < 3; ++c) {
            const float off = static_cast<float>(target - bg[c]);
            float* p = img.plane(c);
            for (size_t i = 0; i < img.planeSize(); ++i) p[i] += off;
        }
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("背景ニュートラル化: 背景 R ") + f3(bg[0]) + " G " + f3(bg[1]) + " B " + f3(bg[2]) + " → " + f3(target));
        img.meta.history.push_back("background neutralization");
    }
};

// ---------------------------------------------------------------------------
// SCNR: 緑かぶり（グリーンノイズ）の除去
// ---------------------------------------------------------------------------
class SCNR : public Component {
public:
    using Component::Component;
    void apply(Image& img, ProcessContext&) override {
        requireRGB(img, "SCNR");
        const bool maxNeutral = params.get("method") == "max";
        const float amount = static_cast<float>(params.getFloat("amount"));
        const bool keepL = params.getBool("preserveLightness");
        forEachRGB(img, [&](float& r, float& g, float& b) {
            const float n = maxNeutral ? std::max(r, b) : 0.5f * (r + b);
            const float g2 = g * (1 - amount) + std::min(g, n) * amount;
            if (keepL) {
                const float y0 = luminance(r, g, b), y1 = luminance(r, g2, b);
                g = g2;
                if (y1 > 1e-7f) {
                    const float k = y0 / y1;
                    r *= k; g *= k; b *= k;
                }
            } else {
                g = g2;
            }
        });
        img.meta.history.push_back("SCNR");
    }
};

// ---------------------------------------------------------------------------
// カラーキャリブレーション（星）: 平均的な星が白になるように R・G・B の倍率を決める
// ---------------------------------------------------------------------------
// what the stars of a frame say: R / B factors and the background (in light)
struct StarCalibration {
    std::array<double, 3> bg = {0, 0, 0};
    double kR = 1, kB = 1;
    size_t used = 0, saturated = 0;

    // as numbers (time-lapse: smoothed over the frames, FrameMeasures.hpp)
    void toNumbers(std::vector<double>& out) const {
        out.insert(out.end(), {bg[0], bg[1], bg[2], kR, kB, double(used), double(saturated)});
    }
    static bool fromNumbers(const std::vector<double>& in, StarCalibration& v) {
        if (in.size() != 7) return false;
        for (double x : in)
            if (!std::isfinite(x)) return false;
        v.bg = {in[0], in[1], in[2]};
        v.kR = in[3];
        v.kB = in[4];
        v.used = size_t(std::max(0.0, std::round(in[5])));
        v.saturated = size_t(std::max(0.0, std::round(in[6])));
        return true;
    }
};

StarCalibration measureStars(const Image& ref, double sigma, double sat, bool disp) {
    StarCalibration out;
    auto light = [disp](float v) { return disp ? srgbToLinear(v) : v; };
    out.bg = backgroundLevels(ref, 0.4);
    for (double& v : out.bg) v = light(float(v));
    StarDetectParams sp;
    sp.sigma = sigma;
    sp.maxStars = 3000;  // many: the brightest are often saturated (above all when stretched)
    const StarField field = detectStars(ref, sp);
    std::vector<float> rg, bgr;
    for (const Star& s : field.stars) {
        const double rad = std::max(2.0, 1.5 * s.fwhm);
        double flux[3] = {0, 0, 0};
        bool saturated = false;
        const int x0 = static_cast<int>(s.x - rad - 4), x1 = static_cast<int>(s.x + rad + 4);
        const int y0 = static_cast<int>(s.y - rad - 4), y1 = static_cast<int>(s.y + rad + 4);
        if (x0 < 0 || y0 < 0 || x1 >= ref.width || y1 >= ref.height) continue;
        for (int c = 0; c < 3 && !saturated; ++c) {
            std::vector<float> ring;
            double sum = 0;
            int n = 0;
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const double d = std::hypot(x - s.x, y - s.y);
                    const float v = ref.at(x, y, c);
                    if (d <= rad) {
                        if (v >= sat) saturated = true;
                        sum += light(v);
                        ++n;
                    } else if (d >= rad + 1.5) {
                        ring.push_back(light(v));
                    }
                }
            const double local = medianInPlace(ring);
            flux[c] = sum - n * local;
        }
        if (saturated) { ++out.saturated; continue; }
        if (flux[0] <= 0 || flux[1] <= 0 || flux[2] <= 0) continue;
        rg.push_back(static_cast<float>(flux[0] / flux[1]));
        bgr.push_back(static_cast<float>(flux[2] / flux[1]));
    }
    out.used = rg.size();
    if (rg.size() >= 5) {
        out.kR = 1.0 / medianInPlace(rg);
        out.kB = 1.0 / medianInPlace(bgr);
    }
    return out;
}

class StarColorCalibration : public Component {
public:
    using Component::Component;
    void apply(Image& img, ProcessContext& ctx) override {
        requireRGB(img, tr("カラーキャリブレーション"));
        // colours of stars are measured in the light (linear): a stretched picture is converted back
        // (pixel by pixel where measured; medians convert exactly). Measured on the whole frame (a preview
        // or detail crop: on the full image, whose stars are not under-sampled)
        const bool disp = img.meta.displayReferred;
        auto light = [disp](float v) { return disp ? srgbToLinear(v) : v; };
        const double sigma = params.getFloat("sigma"), sat = params.getFloat("saturation");
        const auto cal = frameMeasure<StarCalibration>(
            img, "starcal " + params.get("sigma") + " " + params.get("saturation") + (disp ? " d" : " l"),
            [&](const Image& ref) { return measureStars(ref, sigma, sat, disp); });
        if (cal->used < 5) {
            std::string why = tr("カラーキャリブレーション: 使える星が少ないため補正しません（") + std::to_string(cal->used) + tr(" 個");
            if (cal->saturated > 0)
                why += tr("。") + std::to_string(cal->saturated) + tr(" 個は飽和: 「飽和とみなす明るさ」を上げるか、引き伸ばす前に使ってください");
            ctx.warn(why + tr("）"));
            return;
        }
        const double kR = cal->kR, kB = cal->kB;
        const auto& bg = cal->bg;
        const float k[3] = {float(kR), 1.0f, float(kB)};
        const bool neutral = params.getBool("neutralizeBackground");
        const double bgTarget = (bg[0] * kR + bg[1] + bg[2] * kB) / 3;
        for (int c = 0; c < 3; ++c) {
            float* p = img.plane(c);
            const float b = float(bg[c]), t = float(bgTarget), kc = k[c];
            parallelFor(0, img.height, [&](int y) {
                for (size_t i = size_t(y) * img.width, e = i + img.width; i < e; ++i) {
                    float v = light(p[i]);
                    v = neutral ? (v - b) * kc + t : v * kc;
                    p[i] = disp ? linearToSrgb(std::max(0.0f, v)) : v;
                }
            }, 16);
        }
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("カラーキャリブレーション: 星 ") + std::to_string(cal->used) + tr(" 個  R×") + f3(kR) + "  B×" + f3(kB) +
                     (disp ? tr("（引き伸ばした後の画像: 光の量に戻して計算。正確にはリニアの段階で）") : ""));
        img.meta.history.push_back("star color calibration");
    }
};

// ---------------------------------------------------------------------------
// 輝度・カラーノイズ低減: 輝度(Y)と色差(Cb, Cr)に分け、ウェーブレットで別々にノイズを抑える
// ---------------------------------------------------------------------------
// Shrinking of the starlet layers, one layer at a time (memory: 3 extra planes). garrote (brightness):
// small coefficients (noise) go, large ones (stars, structure) stay almost as they are; soft
// thresholding (colour) takes the threshold off everything (strong, the colour of stars is kept by
// `keep`). `keep` (optional, 0..1 per pixel): how much is kept as it is there.
// sigma0 >= 0: the noise of the plane (else measured on its finest layer)
void waveletDenoise(std::vector<float>& plane, int w, int h, int layers, double k, double amount,
                    const std::vector<float>* keep = nullptr, bool garrote = true, double sigma0 = -1) {
    if (amount <= 0 || layers <= 0) return;
    const size_t n = plane.size();
    std::vector<float> c(plane), next, out(n, 0.0f);
    double sigma = -1;
    for (int j = 0; j < layers; ++j) {
        starletSmooth(c, next, w, h, 1 << j);
        if (j == 0) {
            if (sigma0 >= 0) {
                sigma = sigma0;
            } else {
                std::vector<float> d0(n);
                for (size_t i = 0; i < n; ++i) d0[i] = c[i] - next[i];
                sigma = starletNoiseSigma(d0);
            }
        }
        const float t = static_cast<float>(k * sigma * starletNoiseFactor(j));
        const float a = static_cast<float>(amount);
        parallelFor(0, h, [&](int y) {
            const size_t b = static_cast<size_t>(y) * w, e = b + w;
            for (size_t i = b; i < e; ++i) {
                const float v = c[i] - next[i];
                const float av = std::fabs(v);
                const float shrink = (av <= t ? av : (garrote ? t * t / av : t)) * (v < 0 ? -1.0f : 1.0f);
                const float ai = keep ? a * (1.0f - (*keep)[i]) : a;
                out[i] += v - ai * shrink;
            }
        }, 16);
        c.swap(next);
    }
    for (size_t i = 0; i < n; ++i) plane[i] = out[i] + c[i];
}

// Where the brightness has real structure (stars, details of a nebula): the largest wavelet
// coefficient of the first layers in units of the noise, as 0 (noise) .. 1 (clearly structure).
// The colour there belongs to the object (a star's colour) and is kept by the colour noise reduction.
std::vector<float> structureMap(const std::vector<float>& Y, int w, int h, int layers, double sigma0 = -1,
                                float from = 5.0f, float span = 4.0f, double reach = 1.5) {
    const size_t n = Y.size();
    std::vector<float> c(Y), next, S(n, 0.0f);
    double sigma = sigma0;
    for (int j = 0; j < layers; ++j) {
        starletSmooth(c, next, w, h, 1 << j);
        if (j == 0 && sigma0 < 0) {
            std::vector<float> d0(n);
            for (size_t i = 0; i < n; ++i) d0[i] = c[i] - next[i];
            sigma = starletNoiseSigma(d0);
        }
        const float unit = static_cast<float>(std::max(1e-12, sigma * starletNoiseFactor(j)));
        for (size_t i = 0; i < n; ++i) S[i] = std::max(S[i], std::fabs(c[i] - next[i]) / unit);
        c.swap(next);
    }
    std::vector<float> m(n), out(n);
    for (size_t i = 0; i < n; ++i) m[i] = std::min(1.0f, std::max(0.0f, (S[i] - from) / span));
    gaussianBlurPlane(m.data(), out.data(), w, h, reach);  // a star's colour reaches into its rim
    for (size_t i = 0; i < n; ++i) out[i] = std::min(1.0f, std::max(m[i], 1.5f * out[i]));
    return out;
}

class NoiseReduction : public Component {
public:
    using Component::Component;
    int contextMargin() const override {
        const int layers = std::max(params.getInt("lumaLayers"), params.getInt("chromaLayers"));
        return 4 * (1 << std::min(10, layers)) + 8;  // support of the coarsest wavelet layer
    }
    void apply(Image& img, ProcessContext&) override {
        const int w = img.width, h = img.height;
        const int lLayers = params.getInt("lumaLayers"), cLayers = params.getInt("chromaLayers");
        const double lAmount = params.getFloat("luma"), cAmount = params.getFloat("chroma");
        const double lK = params.getFloat("lumaThreshold"), cK = params.getFloat("chromaThreshold");
        // the noise of the planes: a detail crop (full resolution) takes the one of the whole frame (a
        // preview has less noise and measures its own)
        std::array<double, 3> sig = {-1, -1, -1};
        if (img.meta.fullWidth > 0 && img.meta.frame) {
            sig = *frameMeasure<std::array<double, 3>>(img, "noise planes", [](const Image& F) {
                auto finest = [&](const std::vector<float>& p) {
                    std::vector<float> nx;
                    starletSmooth(p, nx, F.width, F.height, 1);
                    std::vector<float> d0(p.size());
                    for (size_t i = 0; i < p.size(); ++i) d0[i] = p[i] - nx[i];
                    return starletNoiseSigma(d0);
                };
                std::array<double, 3> out = {-1, -1, -1};
                const size_t m = F.planeSize();
                if (F.channels < 3) {
                    for (int c = 0; c < F.channels && c < 3; ++c) out[c] = finest(std::vector<float>(F.plane(c), F.plane(c) + m));
                    return out;
                }
                std::vector<float> Y(m), Cb(m), Cr(m);
                for (size_t i = 0; i < m; ++i) {
                    Y[i] = luminance(F.plane(0)[i], F.plane(1)[i], F.plane(2)[i]);
                    Cb[i] = F.plane(2)[i] - Y[i];
                    Cr[i] = F.plane(0)[i] - Y[i];
                }
                out[0] = finest(Y);
                out[1] = finest(Cb);
                out[2] = finest(Cr);
                return out;
            });
        }
        if (img.channels < 3) {
            for (int c = 0; c < img.channels; ++c) {
                std::vector<float> p(img.plane(c), img.plane(c) + img.planeSize());
                waveletDenoise(p, w, h, lLayers, lK, lAmount, nullptr, true, sig[std::min(c, 2)]);
                std::copy(p.begin(), p.end(), img.plane(c));
            }
            img.meta.history.push_back("noise reduction");
            return;
        }
        const size_t n = img.planeSize();
        float* R = img.plane(0);
        float* G = img.plane(1);
        float* B = img.plane(2);
        std::vector<float> Y(n), Cb(n), Cr(n);
        for (size_t i = 0; i < n; ++i) {
            Y[i] = luminance(R[i], G[i], B[i]);
            Cb[i] = B[i] - Y[i];
            Cr[i] = R[i] - Y[i];
        }
        // stars and details keep their colour (judged on the brightness before its noise reduction)
        std::vector<float> keep;
        if (params.getBool("keepColours")) keep = structureMap(Y, w, h, std::min(cLayers, 4), sig[0]);
        waveletDenoise(Y, w, h, lLayers, lK, lAmount, nullptr, true, sig[0]);
        // the noise level of each chroma plane is estimated from its own finest layer
        waveletDenoise(Cb, w, h, cLayers, cK, cAmount, keep.empty() ? nullptr : &keep, false, sig[1]);
        waveletDenoise(Cr, w, h, cLayers, cK, cAmount, keep.empty() ? nullptr : &keep, false, sig[2]);
        for (size_t i = 0; i < n; ++i) {
            R[i] = Y[i] + Cr[i];
            B[i] = Y[i] + Cb[i];
            G[i] = (Y[i] - 0.2126f * R[i] - 0.0722f * B[i]) / 0.7152f;
        }
        img.meta.history.push_back("luminance / chroma noise reduction");
    }
};

// ---------------------------------------------------------------------------
// ノイズ低減（基本補正）: the simple one for finished pictures. Noise is not the same everywhere there: stretching
// makes the shadows noisier than the highlights. So it is measured for each brightness, and the wavelet layers
// are held back by the noise of the place.
// ---------------------------------------------------------------------------
constexpr int kNoiseBins = 24;  // brightness (0…1 in square root steps)

inline float noiseBin(float v) { return std::sqrt(std::min(1.0f, std::max(0.0f, v))) * (kNoiseBins - 1); }

struct NoiseByBrightness {
    std::array<std::array<float, kNoiseBins>, 3> s{};  // of the finest wavelet layer's plane: Y, Cb, Cr
    float at(int plane, float bin) const {
        const int i = std::min(kNoiseBins - 2, int(bin));
        const float f = bin - i;
        return s[plane][i] * (1 - f) + s[plane][i + 1] * f;
    }
};

// bright: the smoothed brightness that says which bin a pixel belongs to
void measureNoise(const std::vector<float>& plane, const std::vector<float>& bright, int w, int h,
                  std::array<float, kNoiseBins>& out) {
    std::vector<float> smooth;
    starletSmooth(plane, smooth, w, h, 1);
    std::array<std::vector<float>, kNoiseBins> d;
    const size_t n = plane.size(), step = std::max<size_t>(1, n / 2000000) | 1;
    for (size_t i = 0; i < n; i += step) {
        const float v = plane[i] - smooth[i];
        if (v == v && bright[i] < 0.995f) d[size_t(noiseBin(bright[i]) + 0.5f)].push_back(std::fabs(v));
    }
    std::array<size_t, kNoiseBins> count{};
    for (int b = 0; b < kNoiseBins; ++b) {
        count[b] = d[b].size();
        out[b] = count[b] >= 200 ? float(1.4826 * medianInPlace(d[b]) / starletNoiseFactor(0)) : -1.0f;
    }
    // bins with few pixels: from their neighbours
    int last = -1;
    for (int b = 0; b < kNoiseBins; ++b) {
        if (out[b] < 0) continue;
        for (int k = last + 1; k < b; ++k)
            out[k] = last < 0 ? out[b] : out[last] + (out[b] - out[last]) * float(k - last) / float(b - last);
        last = b;
    }
    for (int k = last + 1; k < kNoiseBins; ++k) out[k] = last < 0 ? 0.0f : out[last];
    // the texture of a bright object must not count as noise: no bin far above the typical one of its neighbours
    const std::array<float, kNoiseBins> raw = out;
    for (int b = 0; b < kNoiseBins; ++b) {
        std::vector<float> near;
        for (int k = std::max(0, b - 2); k <= std::min(kNoiseBins - 1, b + 2); ++k) near.push_back(raw[k]);
        out[b] = std::min(raw[b], float(1.5 * medianInPlace(near)));
    }
}

void denoiseByBrightness(std::vector<float>& plane, const std::vector<float>& bins, const NoiseByBrightness& noise, int which,
                         int w, int h, int layers, float k, float amount, const std::vector<float>* keep) {
    if (amount <= 0) return;
    std::vector<float> c(plane), next, out(plane.size(), 0.0f);
    for (int j = 0; j < layers; ++j) {
        starletSmooth(c, next, w, h, 1 << j);
        const float unit = k * float(starletNoiseFactor(j));
        parallelFor(0, h, [&](int y) {
            for (size_t i = size_t(y) * w, e = i + w; i < e; ++i) {
                const float v = c[i] - next[i], av = std::fabs(v), t = unit * noise.at(which, bins[i]);
                const float shrink = av <= t ? v : t * t / v;
                out[i] += v - amount * (keep ? 1.0f - (*keep)[i] : 1.0f) * shrink;
            }
        }, 16);
        c.swap(next);
    }
    for (size_t i = 0; i < plane.size(); ++i) plane[i] = out[i] + c[i];
}

class SimpleNoiseReduction : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 4 * (1 << 6) + 8; }
    void apply(Image& img, ProcessContext&) override {
        if (img.isCFA()) throw ProcessError(tr("ノイズ低減は「カラー現像」の後に配置してください"));
        const float luma = float(std::min(100.0, std::max(0.0, params.getFloat("luma"))) / 100);
        const float chroma = float(std::min(100.0, std::max(0.0, params.getFloat("chroma"))) / 100);
        const float detail = float(std::min(100.0, std::max(0.0, params.getFloat("detail"))) / 100);
        if (luma <= 0 && (chroma <= 0 || img.channels < 3)) return;
        const bool rgb = img.channels >= 3;
        auto split = [rgb](const Image& F, std::vector<float>* p) {
            const size_t n = F.planeSize();
            if (!rgb) {
                p[0].assign(F.plane(0), F.plane(0) + n);
                return;
            }
            for (int c = 0; c < 3; ++c) p[c].resize(n);
            const float *R = F.plane(0), *G = F.plane(1), *B = F.plane(2);
            for (size_t i = 0; i < n; ++i) {
                p[0][i] = luminance(R[i], G[i], B[i]);
                p[1][i] = B[i] - p[0][i];
                p[2][i] = R[i] - p[0][i];
            }
        };
        const int planes = rgb ? 3 : 1;
        auto measure = [&](const Image& F) {
            NoiseByBrightness m;
            std::vector<float> p[3], bright(F.planeSize());
            split(F, p);
            gaussianBlurPlane(p[0].data(), bright.data(), F.width, F.height, 2.0);
            for (int c = 0; c < planes; ++c) measureNoise(p[c], bright, F.width, F.height, m.s[c]);
            return m;
        };
        // a detail crop: the noise of the whole frame; a preview (less noise) and the full image: their own
        NoiseByBrightness noise;
        if (img.meta.fullWidth > 0 && img.meta.frame) noise = *frameMeasure<NoiseByBrightness>(img, "noise by brightness", measure);
        else noise = measure(img);

        std::vector<float> p[3], bins(img.planeSize());
        split(img, p);
        gaussianBlurPlane(p[0].data(), bins.data(), img.width, img.height, 2.0);
        for (float& v : bins) v = noiseBin(v);
        // stars, lines and edges (well above the noise) keep their brightness and their colour
        std::vector<float> keep, keepLuma;
        {
            std::vector<float> scaled(p[0].size());
            for (size_t i = 0; i < scaled.size(); ++i) scaled[i] = p[0][i] / std::max(1e-6f, noise.at(0, bins[i]));
            if (rgb && chroma > 0) keep = structureMap(scaled, img.width, img.height, 3, 1.0);
            if (luma > 0 && detail > 0) {
                keepLuma = structureMap(scaled, img.width, img.height, 3, 1.0, 6.0f - 4.0f * detail, 1.5f, 0.7);
                for (float& v : keepLuma) v *= std::min(1.0f, 1.8f * detail);
            }
        }
        // strength: how far the noise goes, and how much counts as noise; details: less counts as noise
        const float k = (1.5f + 3.0f * luma) * (1.5f - detail);
        denoiseByBrightness(p[0], bins, noise, 0, img.width, img.height, 4, k, std::min(1.0f, 1.6f * luma),
                            keepLuma.empty() ? nullptr : &keepLuma);
        if (rgb)
            for (int c = 1; c < 3; ++c)
                denoiseByBrightness(p[c], bins, noise, c, img.width, img.height, 6, 2.0f + 4.0f * chroma,
                                    std::min(1.0f, 1.6f * chroma), &keep);
        const size_t n = img.planeSize();
        if (!rgb) {
            std::copy(p[0].begin(), p[0].end(), img.plane(0));
        } else {
            float *R = img.plane(0), *G = img.plane(1), *B = img.plane(2);
            for (size_t i = 0; i < n; ++i) {
                R[i] = p[0][i] + p[2][i];
                B[i] = p[0][i] + p[1][i];
                G[i] = (p[0][i] - 0.2126f * R[i] - 0.0722f * B[i]) / 0.7152f;
            }
        }
        img.meta.history.push_back("noise reduction (by brightness)");
    }
};

}  // namespace

void registerNoiseAdjustment(Registry& r) {
    ComponentInfo i;
    i.id = "adjust.noise";
    i.name = tr("ノイズ低減");
    i.category = ASTRO_TR_KEY("基本補正");
    i.description = tr("ざらつき（輝度ノイズ）と色むら（カラーノイズ）を抑えます。ノイズの量を明るさごとに測るので、"
                    "引き伸ばして暗部が荒れた画像にも使えます。星や細部は残ります。");
    i.kind = ComponentKind::Transform;
    i.params = {
        paramFloat("luma", tr("輝度ノイズ"), 40, 0, 100),
        paramFloat("detail", tr("細部を残す"), 50, 0, 100, tr("大きいほど細かい模様や暗い星を残します（ノイズも残りやすくなります）")),
        paramFloat("chroma", tr("カラーノイズ"), 50, 0, 100),
    };
    registerComponent<SimpleNoiseReduction>(r, i);
}

void registerColorAdjustComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "filter.noise";
        i.name = tr("輝度・カラーノイズ低減");
        i.category = ASTRO_TR_KEY("ノイズ・フィルタ");
        i.description = tr("輝度とカラー（色差）に分け、それぞれウェーブレットで細かい構造のノイズを抑えます。"
                        "エッジ（星・星雲の構造）は残ります。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("luma", tr("輝度ノイズ低減の強さ"), 0.6, 0.0, 1.0),
            paramFloat("lumaThreshold", tr("輝度：しきい値（ノイズの σ 倍）"), 3.0, 0.5, 10.0),
            paramInt("lumaLayers", tr("輝度：対象とする細かさ（層数）"), 3, 1, 6),
            paramFloat("chroma", tr("カラーノイズ低減の強さ"), 0.9, 0.0, 1.0),
            paramFloat("chromaThreshold", tr("カラー：しきい値（ノイズの σ 倍）"), 4.0, 0.5, 15.0),
            paramInt("chromaLayers", tr("カラー：対象とする細かさ（層数）"), 5, 1, 7),
            paramBool("keepColours", tr("星・細部の色を保つ"), true),
        };
        registerComponent<NoiseReduction>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.bg_neutral";
        i.name = tr("背景ニュートラル化");
        i.category = ASTRO_TR_KEY("カラー");
        i.description = tr("背景（暗い部分）の R・G・B が同じ明るさになるように、色ごとに一定値を足し引きします"
                        "（光害などの背景の色かぶりの除去）。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("percentile", tr("背景とみなす暗い画素 (%)"), 40, 5, 90),
            paramEnum("target", tr("そろえる明るさ"), {{"mean", tr("3色の平均")}, {"green", tr("G に合わせる")}, {"min", tr("最も暗い色に合わせる")}},
                      "mean"),
        };
        registerComponent<BackgroundNeutralization>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.star_calibration";
        i.name = tr("カラーキャリブレーション（星）");
        i.category = ASTRO_TR_KEY("カラー");
        i.description = tr("画像中の多数の星の色を測り、平均的な星が白になるように R・B の倍率を決めます。"
                        "背景も同時にニュートラルにできます（リニア画像に使用）。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("sigma", tr("星の検出しきい値 (σ)"), 8.0, 3.0, 100.0),
            paramFloat("saturation", tr("飽和とみなす明るさ"), 0.9, 0.1, 1.0),
            paramBool("neutralizeBackground", tr("背景もニュートラルにする"), true),
        };
        registerComponent<StarColorCalibration>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.scnr";
        i.name = tr("SCNR（グリーン除去）");
        i.category = ASTRO_TR_KEY("カラー");
        i.description = tr("天体写真に出やすい不自然な緑色（グリーンかぶり・ノイズ）を取り除きます。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramEnum("method", tr("方式"), {{"average", tr("平均（R・Bの平均まで下げる）")}, {"max", tr("最大（R・Bの大きい方まで）")}}, "average"),
            paramFloat("amount", tr("強さ"), 1.0, 0.0, 1.0),
            paramBool("preserveLightness", tr("明るさを保つ"), true),
        };
        registerComponent<SCNR>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.hue";
        i.name = tr("色相補正");
        i.category = ASTRO_TR_KEY("カラー");
        i.description = tr("指定した色相（例：赤 0°、黄 60°、緑 120°、シアン 180°、青 240°、マゼンタ 300°）の範囲だけ、"
                        "色相をずらしたり、彩度・明るさを変えたりします。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("hue", tr("対象の色相 (°)"), 0, 0, 360),
            paramFloat("range", tr("範囲の幅 (°)"), 60, 5, 360),
            paramFloat("shift", tr("色相のずらし (°)"), 0, -180, 180),
            paramFloat("saturation", tr("彩度（倍）"), 1.3, 0.0, 4.0),
            paramFloat("lightness", tr("明るさ（倍）"), 1.0, 0.0, 3.0),
        };
        registerComponent<HueCorrection>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.lab";
        i.name = tr("Lab 色彩調整");
        i.category = ASTRO_TR_KEY("カラー");
        i.description = tr("CIE Lab 色空間で彩度を調整します。全体の彩度に加えて、赤・黄・緑・シアン・青・マゼンタの"
                        "色相ごとに強弱を付けられます（ストレッチ後の画像に使用）。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("chroma", tr("全体の彩度（倍）"), 1.2, 0.0, 4.0),
            paramFloat("lightness", tr("明るさのコントラスト（倍）"), 1.0, 0.2, 3.0),
            paramFloat("red", tr("赤"), 1.0, 0.0, 4.0),
            paramFloat("yellow", tr("黄"), 1.0, 0.0, 4.0),
            paramFloat("green", tr("緑"), 1.0, 0.0, 4.0),
            paramFloat("cyan", tr("シアン"), 1.0, 0.0, 4.0),
            paramFloat("blue", tr("青"), 1.0, 0.0, 4.0),
            paramFloat("magenta", tr("マゼンタ"), 1.0, 0.0, 4.0),
        };
        registerComponent<LabAdjust>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.matrix";
        i.name = tr("マトリクス色彩補正");
        i.category = ASTRO_TR_KEY("カラー");
        i.description = tr("3×3 の行列で色を変換します。「彩度」は明るさを保ったまま鮮やかさを調整し、"
                        "「カスタム」は行列を直接指定します。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramEnum("mode", tr("方式"), {{"saturation", tr("彩度（明るさを保つ）")}, {"custom", tr("カスタム行列")}}, "saturation"),
            paramFloat("saturation", tr("彩度（倍）"), 1.3, 0.0, 4.0),
            paramFloat("m11", "R ← R", 1, -4, 4), paramFloat("m12", "R ← G", 0, -4, 4), paramFloat("m13", "R ← B", 0, -4, 4),
            paramFloat("m21", "G ← R", 0, -4, 4), paramFloat("m22", "G ← G", 1, -4, 4), paramFloat("m23", "G ← B", 0, -4, 4),
            paramFloat("m31", "B ← R", 0, -4, 4), paramFloat("m32", "B ← G", 0, -4, 4), paramFloat("m33", "B ← B", 1, -4, 4),
        };
        registerComponent<MatrixColor>(r, i);
    }
}

}  // namespace astro
