// Group 3 tone processes: Arcsinh stretch, masked stretch, local histogram equalization (LHE),
// HDR compression of large-scale structures.
#include <algorithm>
#include <cmath>
#include <sstream>

#include "algo/Filters.hpp"
#include "algo/ToneCurve.hpp"
#include "algo/ToneCurveImpl.hpp"
#include "core/FrameMeasures.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "pipeline/Component.hpp"
#include "render/Preview.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

// black point from the statistics of the whole frame (same rule as digital development; previews and
// detail crops: from the full image, whose noise decides it)
double autoBlack(const Image& img) {
    return *frameMeasure<double>(img, "autoblack", [](const Image& ref) {
        const ImageStats st = computeStats(ref, 1000000);
        double black = 1e9;
        for (int g = 0; g < st.groups; ++g) black = std::min(black, st.g[g].median - 2.8 * st.g[g].sigma());
        return std::max(-0.1, black);
    });
}

double blackPoint(const ParamSet& p, const Image& img) {
    return p.get("blackMode") == "auto" ? autoBlack(img) : p.getFloat("black");
}

// keep the hue when a value goes above 1 (scale all three channels down)
inline void limitRGB(float& r, float& g, float& b) {
    const float m = std::max(r, std::max(g, b));
    if (m > 1.0f) { r /= m; g /= m; b /= m; }
    r = std::max(0.0f, r); g = std::max(0.0f, g); b = std::max(0.0f, b);
}

// Applies y = f(x) either to the luminance (keeping the color ratios) or to each value
template <class F>
void applyLuminanceTone(Image& img, bool keepColor, F&& f) {
    const size_t n = img.planeSize();
    if (keepColor && img.channels == 3) {
        float* R = img.plane(0);
        float* G = img.plane(1);
        float* B = img.plane(2);
        parallelFor(0, img.height, [&](int y) {
            const size_t a = size_t(y) * img.width, e = std::min(n, a + img.width);
            for (size_t i = a; i < e; ++i) {
                const float L = luminance(R[i], G[i], B[i]);
                const float Ln = f(L);
                if (L > 1e-7f) {
                    const float k = Ln / L;
                    R[i] *= k; G[i] *= k; B[i] *= k;
                    limitRGB(R[i], G[i], B[i]);
                } else {
                    R[i] = G[i] = B[i] = std::max(0.0f, std::min(1.0f, Ln));
                }
            }
        }, 16);
        return;
    }
    for (int c = 0; c < img.channels; ++c) {
        float* p = img.plane(c);
        parallelFor(0, img.height, [&](int y) {
            const size_t a = size_t(y) * img.width, e = std::min(n, a + img.width);
            for (size_t i = a; i < e; ++i) p[i] = std::max(0.0f, std::min(1.0f, f(p[i])));
        }, 16);
    }
}

std::vector<ParamSpec> blackParams() {
    return {paramEnum("blackMode", tr("黒点"), {{"auto", tr("自動（背景から）")}, {"manual", tr("指定")}}, "auto"),
            paramFloat("black", tr("黒点（指定）"), 0.0, -0.1, 0.5)};
}

// ---------------------------------------------------------------------------
// Arcsinh ストレッチ: y = asinh(β x) / asinh(β). 色を保ったまま強く引き伸ばせる（星の色が残る）
// ---------------------------------------------------------------------------
class ArcsinhStretch : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }

    void apply(Image& img, ProcessContext& ctx) override {
        const double black = blackPoint(params, img);
        const double beta = std::max(1e-3, params.getFloat("stretch"));
        const double norm = 1.0 / std::asinh(beta), scale = 1.0 / std::max(1e-6, 1.0 - black);
        applyLuminanceTone(img, params.get("colorMode") == "luminance", [&](float x) {
            const double t = std::max(0.0, (x - black) * scale);
            return static_cast<float>(std::asinh(beta * t) * norm);
        });
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0) {
            std::ostringstream os;
            os.precision(4);
            os << tr("Arcsinh ストレッチ: 強さ ") << beta << tr("  黒点 ") << black;
            ctx.info(os.str());
        }
        img.meta.displayReferred = true;
        img.meta.history.push_back("arcsinh stretch");
    }

    bool transferCurveFor(const Image* input, int, int n, float* out) const override {
        const double black = input ? blackPoint(params, *input) : params.getFloat("black");
        const double beta = std::max(1e-3, params.getFloat("stretch"));
        const double norm = 1.0 / std::asinh(beta), scale = 1.0 / std::max(1e-6, 1.0 - black);
        for (int k = 0; k < n; ++k) {
            const double x = double(k) / (n - 1);
            out[k] = static_cast<float>(std::min(1.0, std::asinh(beta * std::max(0.0, (x - black) * scale)) * norm));
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// マスクストレッチ: 画像自身をマスクにして少しずつ引き伸ばす（明るい星は引き伸ばされにくく、
// 星が肥大しない）。 x' = x·x + mtf(m, x)·(1 − x) を繰り返す
// ---------------------------------------------------------------------------
class MaskedStretch : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }

    // midtones balance of each iteration, from the background of the whole frame
    std::vector<double> schedule(const Image& img, double black) const {
        std::ostringstream key;
        key.precision(9);
        key << "masked " << black << " " << params.get("target") << " " << params.get("iterations");
        return *frameMeasure<std::vector<double>>(img, key.str(), [&](const Image& ref) { return scheduleOf(ref, black); });
    }

    std::vector<double> scheduleOf(const Image& ref, double black) const {
        std::vector<float> L;
        if (ref.channels == 3) {
            const std::vector<float> lum = luminancePlane(ref);
            const size_t step = std::max<size_t>(1, lum.size() / 300000);
            for (size_t i = 0; i < lum.size(); i += step) L.push_back(lum[i]);
        } else {
            const size_t step = std::max<size_t>(1, ref.data.size() / 300000);
            for (size_t i = 0; i < ref.data.size(); i += step) L.push_back(ref.data[i]);
        }
        const double scale = 1.0 / std::max(1e-6, 1.0 - black);
        for (auto& v : L) v = static_cast<float>(std::max(0.0, std::min(1.0, (v - black) * scale)));
        double b = std::max(1e-5, double(medianInPlace(L)));
        const double target = params.getFloat("target");
        const int n = std::max(1, params.getInt("iterations"));
        std::vector<double> ms;
        for (int k = 0; k < n; ++k) {
            const double t = b + (target - b) / (n - k);  // move a part of the way each time
            if (t <= b || b >= 0.999) { ms.push_back(0.5); continue; }
            const double q = std::min(0.999, (t - b * b) / (1.0 - b));
            double m = b * (q - 1.0) / (2.0 * q * b - q - b);  // mtf(m, b) = q
            m = std::min(0.5, std::max(1e-6, m));
            ms.push_back(m);
            b = b * b + mtf(m, b) * (1.0 - b);
        }
        return ms;
    }

    static double step(double x, double m) { return x * x + mtf(m, x) * (1.0 - x); }

    void apply(Image& img, ProcessContext& ctx) override {
        const double black = blackPoint(params, img);
        const std::vector<double> ms = schedule(img, black);
        const double scale = 1.0 / std::max(1e-6, 1.0 - black);
        applyLuminanceTone(img, params.get("colorMode") == "luminance", [&](float v) {
            double x = std::max(0.0, std::min(1.0, (v - black) * scale));
            for (double m : ms) x = step(x, m);
            return static_cast<float>(x);
        });
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0) {
            std::ostringstream os;
            os.precision(3);
            os << tr("マスクストレッチ: ") << ms.size() << tr(" 回  背景の目標 ") << params.getFloat("target");
            ctx.info(os.str());
        }
        img.meta.displayReferred = true;
        img.meta.history.push_back("masked stretch");
    }

    bool transferCurveFor(const Image* input, int, int n, float* out) const override {
        if (!input) return false;
        const double black = blackPoint(params, *input);
        const std::vector<double> ms = schedule(*input, black);
        const double scale = 1.0 / std::max(1e-6, 1.0 - black);
        for (int k = 0; k < n; ++k) {
            double x = std::max(0.0, std::min(1.0, (double(k) / (n - 1) - black) * scale));
            for (double m : ms) x = step(x, m);
            out[k] = static_cast<float>(x);
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// 局所ヒストグラム平坦化（CLAHE）: 画像を区画に分け、区画ごとのヒストグラムで明るさを割り振る。
// 区画の境目は4つの区画の変換を補間してなめらかにつなぐ。区画は画像全体の座標に固定。
// ---------------------------------------------------------------------------
// the equalization of every tile of a plane (tiles of `ts` pixels from the frame origin)
struct LheMaps {
    double ts = 1;
    int tx0 = 0, ty0 = 0, ntx = 1, nty = 1;
    static constexpr int bins = 256;
    std::vector<float> maps;

    float lookup(int ti, int tj, float v) const {
        ti = std::min(ntx - 1, std::max(0, ti));
        tj = std::min(nty - 1, std::max(0, tj));
        const float* map = &maps[(size_t(tj) * ntx + ti) * bins];
        const float p = std::min(float(bins - 1), std::max(0.0f, v * bins - 0.5f));
        const int b0 = int(p);
        const int b1 = std::min(bins - 1, b0 + 1);
        const float f = p - b0;
        return map[b0] + (map[b1] - map[b0]) * f;
    }
};

// L: the plane (w x h) whose top left pixel is (ox, oy) of the frame, in pixels of the same scale as ts
LheMaps buildLheMaps(const std::vector<float>& L, int w, int h, double ts, int ox, int oy, double limit) {
    LheMaps m;
    m.ts = ts;
    m.tx0 = int(std::floor(ox / ts));
    const int tx1 = int(std::floor((ox + w - 1) / ts));
    m.ty0 = int(std::floor(oy / ts));
    const int ty1 = int(std::floor((oy + h - 1) / ts));
    m.ntx = tx1 - m.tx0 + 1;
    m.nty = ty1 - m.ty0 + 1;
    constexpr int bins = LheMaps::bins;
    m.maps.assign(size_t(m.ntx) * m.nty * bins, 0.0f);
    parallelFor(0, m.nty, [&](int j) {
        std::vector<double> hist(bins);
        for (int i = 0; i < m.ntx; ++i) {
            std::fill(hist.begin(), hist.end(), 0.0);
            const int xa = std::max(0, int(std::ceil((m.tx0 + i) * ts - ox)));
            const int xb = std::min(w, int(std::ceil((m.tx0 + i + 1) * ts - ox)));
            const int ya = std::max(0, int(std::ceil((m.ty0 + j) * ts - oy)));
            const int yb = std::min(h, int(std::ceil((m.ty0 + j + 1) * ts - oy)));
            double count = 0;
            for (int y = ya; y < yb; ++y)
                for (int x = xa; x < xb; ++x) {
                    const float v = L[size_t(y) * w + x];
                    if (v != v) continue;
                    const int b = std::min(bins - 1, std::max(0, int(v * bins)));
                    hist[b] += 1;
                    count += 1;
                }
            float* map = &m.maps[(size_t(j) * m.ntx + i) * bins];
            if (count <= 0) {
                for (int b = 0; b < bins; ++b) map[b] = (b + 0.5f) / bins;
                continue;
            }
            // contrast limit: clip the histogram and spread the excess evenly
            const double clip = std::max(1.0, limit * count / bins);
            double excess = 0;
            for (double& c : hist)
                if (c > clip) { excess += c - clip; c = clip; }
            const double add = excess / bins;
            double cdf = 0;
            for (int b = 0; b < bins; ++b) {
                const double c = hist[b] + add;
                map[b] = static_cast<float>((cdf + 0.5 * c) / count);  // centre of the bin
                cdf += c;
            }
        }
    }, 1);
    return m;
}

class LocalHistogramEqualization : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 4 * static_cast<int>(params.getFloat("radius")) + 16; }

    void apply(Image& img, ProcessContext&) override {
        const double amount = params.getFloat("amount");
        if (amount <= 0) return;
        const double limit = params.getFloat("limit");
        const bool keepColor = params.get("colorMode") == "luminance" && img.channels == 3;
        const int w = img.width, h = img.height;
        // previews and detail crops use the tiles of the full frame (its histograms: noise and all), so
        // that they show what the full image gets
        std::shared_ptr<const Image> full = img.meta.frame ? img.meta.frame->full() : nullptr;
        if (full && (full->channels != img.channels || full->isCFA() != img.isCFA())) full = nullptr;
        // pixel centre (x + 0.5) of img in frame pixels: (x + 0.5) * A + off (of the scale the tiles are in)
        double A = 1, offX = 0, offY = 0;
        const double radius = params.getFloat("radius");
        double ts;
        if (full) {
            const FrameMapping fm = frameMapping(img, *full);
            A = 1.0 / std::max(1e-9, fm.sx);
            offX = fm.ox;
            offY = fm.oy;
            ts = std::max(8.0, 2.0 * radius);
        } else {
            ts = std::max(8.0, 2.0 * radius * img.meta.previewScale);  // tile size in pixels of img
            offX = img.meta.fullWidth > 0 ? img.meta.originX : 0;
            offY = img.meta.fullWidth > 0 ? img.meta.originY : 0;
        }
        const int planes = keepColor ? 1 : img.channels;
        for (int pl = 0; pl < planes; ++pl) {
            std::vector<float> L = keepColor ? luminancePlane(img) : std::vector<float>(img.plane(pl), img.plane(pl) + img.planeSize());
            std::shared_ptr<const LheMaps> maps;
            if (full) {
                std::ostringstream key;
                key << "lhe " << radius << " " << limit << " " << (keepColor ? -1 : pl);
                maps = frameMeasure<LheMaps>(img, key.str(), [&](const Image& F) {
                    std::vector<float> FL = keepColor ? luminancePlane(F) : std::vector<float>(F.plane(pl), F.plane(pl) + F.planeSize());
                    return buildLheMaps(FL, F.width, F.height, ts, 0, 0, limit);
                });
            } else {
                maps = std::make_shared<const LheMaps>(buildLheMaps(L, w, h, ts, int(offX), int(offY), limit));
            }
            const LheMaps& M = *maps;
            std::vector<float> outL(L.size());
            parallelFor(0, h, [&](int y) {
                const double fy = ((y + 0.5) * A + offY) / M.ts - 0.5 - M.ty0;
                const int j0 = int(std::floor(fy));
                const float wy = static_cast<float>(fy - j0);
                for (int x = 0; x < w; ++x) {
                    const float v = L[size_t(y) * w + x];
                    if (v != v) { outL[size_t(y) * w + x] = v; continue; }
                    const double fx = ((x + 0.5) * A + offX) / M.ts - 0.5 - M.tx0;
                    const int i0 = int(std::floor(fx));
                    const float wx = static_cast<float>(fx - i0);
                    const float a = M.lookup(i0, j0, v) * (1 - wx) + M.lookup(i0 + 1, j0, v) * wx;
                    const float b = M.lookup(i0, j0 + 1, v) * (1 - wx) + M.lookup(i0 + 1, j0 + 1, v) * wx;
                    const float eq = a * (1 - wy) + b * wy;
                    outL[size_t(y) * w + x] = static_cast<float>(v + amount * (eq - v));
                }
            }, 8);
            if (keepColor) {
                float* R = img.plane(0);
                float* G = img.plane(1);
                float* B = img.plane(2);
                for (size_t i = 0; i < L.size(); ++i) {
                    if (L[i] > 1e-7f) {
                        const float k = outL[i] / L[i];
                        R[i] *= k; G[i] *= k; B[i] *= k;
                        limitRGB(R[i], G[i], B[i]);
                    } else {
                        R[i] = G[i] = B[i] = std::max(0.0f, outL[i]);
                    }
                }
            } else {
                float* p = img.plane(pl);
                for (size_t i = 0; i < L.size(); ++i) p[i] = std::max(0.0f, std::min(1.0f, outL[i]));
            }
        }
        img.meta.history.push_back("local histogram equalization");
    }
};

// ---------------------------------------------------------------------------
// HDR 圧縮: 大きな構造（銀河の中心部・明るい星雲）の明るさの幅を縮め、細かい構造は残す。
//   B = 大きな構造（ぼかし）、 L' = L · (max(B, T) / T)^(−強さ)
// ---------------------------------------------------------------------------
class HdrCompression : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 6 * static_cast<int>(params.getFloat("radius")) + 16; }

    double threshold(const Image& img) const {
        if (params.get("thresholdMode") == "manual") return std::max(1e-4, params.getFloat("threshold"));
        return *frameMeasure<double>(img, "hdr70", [](const Image& ref) {
            std::vector<float> L = ref.channels == 3 ? luminancePlane(ref) : ref.data;
            std::vector<float> s;
            const size_t step = std::max<size_t>(1, L.size() / 300000);
            for (size_t i = 0; i < L.size(); i += step)
                if (L[i] == L[i]) s.push_back(L[i]);
            if (s.empty()) return 1e-4;
            std::nth_element(s.begin(), s.begin() + long(s.size() * 0.7), s.end());
            return std::max(1e-4, double(s[size_t(s.size() * 0.7)]));  // 70 %: above the background
        });
    }

    void apply(Image& img, ProcessContext& ctx) override {
        const double amount = params.getFloat("amount");
        if (amount <= 0) return;
        const double radius = std::max(0.5, params.getFloat("radius") * img.meta.previewScale);
        const double T = threshold(img);
        const bool keepColor = params.get("colorMode") == "luminance" && img.channels == 3;
        const int planes = keepColor ? 1 : img.channels;
        const int w = img.width, h = img.height;
        for (int pl = 0; pl < planes; ++pl) {
            std::vector<float> L = keepColor ? luminancePlane(img) : std::vector<float>(img.plane(pl), img.plane(pl) + img.planeSize());
            // large-scale structures, with bright stars clipped first (less dark halos around stars)
            std::vector<float> B0(L.size()), clipped(L.size()), B(L.size());
            gaussianBlurPlane(L.data(), B0.data(), w, h, radius);
            for (size_t i = 0; i < L.size(); ++i) clipped[i] = std::min(L[i], 1.5f * B0[i] + 0.02f);
            gaussianBlurPlane(clipped.data(), B.data(), w, h, radius);
            std::vector<float> k(L.size());
            parallelFor(0, h, [&](int y) {
                const size_t a = size_t(y) * w, e = a + w;
                for (size_t i = a; i < e; ++i)
                    k[i] = B[i] > T ? static_cast<float>(std::exp(-amount * std::log(B[i] / T))) : 1.0f;
            }, 16);
            if (keepColor) {
                float* R = img.plane(0);
                float* G = img.plane(1);
                float* Bp = img.plane(2);
                for (size_t i = 0; i < L.size(); ++i) {
                    R[i] *= k[i]; G[i] *= k[i]; Bp[i] *= k[i];
                    limitRGB(R[i], G[i], Bp[i]);
                }
            } else {
                float* p = img.plane(pl);
                for (size_t i = 0; i < L.size(); ++i) p[i] = std::max(0.0f, std::min(1.0f, p[i] * k[i]));
            }
        }
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0) {
            std::ostringstream os;
            os.precision(3);
            os << tr("HDR 圧縮: 圧縮を始める明るさ ") << T << tr("  強さ ") << amount;
            ctx.info(os.str());
        }
        img.meta.history.push_back("HDR compression");
    }
};

}  // namespace

void registerStretchComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "tone.arcsinh";
        i.name = tr("Arcsinh ストレッチ");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("y = asinh(β·x) / asinh(β) で引き伸ばします。明るさ（輝度）に適用して R・G・B の比率を保つので、"
                        "強く引き伸ばしても星や星雲の色が白く飛びにくくなります（リニア画像に使用）。");
        i.kind = ComponentKind::Transform;
        i.params = blackParams();
        i.params.insert(i.params.begin(), paramFloat("stretch", tr("引き伸ばしの強さ (β)"), 30, 1, 1000));
        i.params.push_back(paramEnum("colorMode", tr("適用"), {{"luminance", tr("明るさ（色を保つ）")}, {"rgb", tr("R・G・B それぞれ")}},
                                     "luminance"));
        registerComponent<ArcsinhStretch>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "tone.masked_stretch";
        i.name = tr("マスクストレッチ");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("画像自身をマスクにして、少しずつ何度も引き伸ばします。明るい部分ほど引き伸ばされにくいので、"
                        "背景や淡い星雲を持ち上げても星が肥大しにくくなります（リニア画像に使用）。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("target", tr("背景の明るさ（仕上がり）"), 0.125, 0.02, 0.5),
            paramInt("iterations", tr("繰り返し回数"), 30, 3, 200),
        };
        for (auto& p : blackParams()) i.params.push_back(p);
        i.params.push_back(paramEnum("colorMode", tr("適用"), {{"luminance", tr("明るさ（色を保つ）")}, {"rgb", tr("R・G・B それぞれ")}},
                                     "luminance"));
        registerComponent<MaskedStretch>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "tone.lhe";
        i.name = tr("局所ヒストグラム平坦化（LHE）");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("画像を区画に分けて区画ごとに明るさを割り振り直し、淡い構造のコントラストを強調します"
                        "（ストレッチ後の画像に使用）。強調しすぎを防ぐためにコントラストの上限を設けます。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("radius", tr("区画の大きさ（半径 px）"), 128, 16, 2048),
            paramFloat("limit", tr("コントラストの上限"), 2.0, 1.0, 8.0),
            paramFloat("amount", tr("強さ"), 0.5, 0.0, 1.0),
            paramEnum("colorMode", tr("適用"), {{"luminance", tr("明るさ（色を保つ）")}, {"rgb", tr("R・G・B それぞれ")}}, "luminance"),
        };
        registerComponent<LocalHistogramEqualization>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "tone.hdr";
        i.name = tr("HDR 圧縮");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("銀河の中心部や明るい星雲など、大きな構造の明るさの幅を縮めて、明るい部分の細部を見えるようにします。"
                        "細かい構造は残ります（ストレッチ後の画像に使用。後でトーンカーブで明るさを整えます）。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("radius", tr("大きな構造とみなす大きさ (px)"), 64, 4, 1024),
            paramFloat("amount", tr("圧縮の強さ"), 0.5, 0.0, 1.0),
            paramEnum("thresholdMode", tr("圧縮を始める明るさ"), {{"auto", tr("自動（背景より明るい部分）")}, {"manual", tr("指定")}}, "auto"),
            paramFloat("threshold", tr("圧縮を始める明るさ（指定）"), 0.3, 0.01, 1.0),
            paramEnum("colorMode", tr("適用"), {{"luminance", tr("明るさ（色を保つ）")}, {"rgb", tr("R・G・B それぞれ")}}, "luminance"),
        };
        registerComponent<HdrCompression>(r, i);
    }
}

}  // namespace astro
