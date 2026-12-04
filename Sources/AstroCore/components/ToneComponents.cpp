// Tone (gradation) components: levels, tone curve, pinpoint tone curve,
// digital development (DDP), auto stretch. Every instance has its own
// parameters, so the same process can be inserted several times.
#include <algorithm>
#include <cmath>
#include <functional>
#include <sstream>

#include "algo/Filters.hpp"
#include "algo/ToneCurve.hpp"
#include "core/FrameMeasures.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "pipeline/Component.hpp"
#include "render/Preview.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

std::vector<ParamOption> colorModeOptions() {
    return {{"rgb", tr("R・G・Bそれぞれ")}, {"luminance", tr("輝度に適用（色相を保つ）")}};
}

void sampleCurve(int n, float* out, const std::function<double(double)>& f) {
    for (int i = 0; i < n; ++i) out[i] = static_cast<float>(f(n > 1 ? double(i) / (n - 1) : 0.0));
}

// ---------------------------------------------------------------------------
// レベル調整（黒点・中間調・白点、RGB一括＋色ごと）
// ---------------------------------------------------------------------------
struct LevelSet {
    double b = 0, m = 0.5, w = 1;
    double operator()(double x) const {
        const double t = (x - b) / std::max(1e-9, w - b);
        return mtf(m, std::min(1.0, std::max(0.0, t)));
    }
    bool identity() const { return b == 0 && m == 0.5 && w == 1; }
};

class Levels : public Component {
public:
    using Component::Component;

    void prepare(ProcessContext&) override { load(); }

    void apply(Image& img, ProcessContext&) override {
        load();
        const bool perChannel = !ch_[0].identity() || !ch_[1].identity() || !ch_[2].identity();
        applyTone(img, false, [&](int c, float v) {
            double x = v;
            if (perChannel && c >= 0) x = ch_[c](x);
            return static_cast<float>(master_(x));
        });
        img.meta.history.push_back("levels");
        // a midtone change is a (non-linear) stretch; black / white points alone keep the data linear
        for (const LevelSet* l : {&master_, &ch_[0], &ch_[1], &ch_[2]})
            if (std::fabs(l->m - 0.5) > 1e-4) img.meta.displayReferred = true;
    }

    bool transferCurve(int channel, int n, float* out) const override {
        const_cast<Levels*>(this)->load();
        const LevelSet& s = channel <= 0 ? master_ : ch_[std::min(2, channel - 1)];
        sampleCurve(n, out, [&](double x) { return s(x); });
        return true;
    }

private:
    void load() {
        auto get = [&](const char* suffix) {
            LevelSet s;
            s.b = params.getFloat(std::string("black") + suffix);
            s.m = params.getFloat(std::string("mid") + suffix);
            s.w = params.getFloat(std::string("white") + suffix);
            if (s.w <= s.b) s.w = s.b + 1e-4;
            return s;
        };
        master_ = get("");
        ch_[0] = get("R");
        ch_[1] = get("G");
        ch_[2] = get("B");
    }
    LevelSet master_, ch_[3];
};

// ---------------------------------------------------------------------------
// トーンカーブ（RGB一括＋色ごと、制御点で指定）
// ---------------------------------------------------------------------------
class ToneCurves : public Component {
public:
    using Component::Component;

    void prepare(ProcessContext&) override { load(); }

    void apply(Image& img, ProcessContext&) override {
        load();
        const bool perChannel = !ch_[0].isIdentity() || !ch_[1].isIdentity() || !ch_[2].isIdentity();
        if (!perChannel && master_.isIdentity()) return;  // a straight line: nothing to do
        const bool keepColor = params.get("colorMode") == "luminance";
        if (perChannel)
            applyTone(img, false, [&](int c, float v) { return c >= 0 ? ch_[c].lut(v) : v; });
        if (!master_.isIdentity() || !keepColor)
            applyTone(img, keepColor, [&](int, float v) { return master_.lut(v); });
        img.meta.history.push_back("tone curve " + master_.toString());
        if (!master_.isIdentity() || perChannel) img.meta.displayReferred = true;
    }

    bool transferCurve(int channel, int n, float* out) const override {
        const_cast<ToneCurves*>(this)->load();
        const ToneCurve& c = channel <= 0 ? master_ : ch_[std::min(2, channel - 1)];
        sampleCurve(n, out, [&](double x) { return c.eval(x); });
        return true;
    }

private:
    void load() {
        master_ = ToneCurve::parse(params.get("curve"));
        ch_[0] = ToneCurve::parse(params.get("curveR"));
        ch_[1] = ToneCurve::parse(params.get("curveG"));
        ch_[2] = ToneCurve::parse(params.get("curveB"));
    }
    ToneCurve master_, ch_[3];
};

// ---------------------------------------------------------------------------
// ピンポイント・トーンカーブ：指定した階調の付近だけを引き伸ばす
//   slope(x) = 1 + D * exp(-(x - p)^2 / (2 w^2)),  T(x) = ∫0..x slope / ∫0..1 slope
// ---------------------------------------------------------------------------
class PinpointCurve : public Component {
public:
    using Component::Component;

    void apply(Image& img, ProcessContext&) override {
        const auto lut = table();
        const bool keepColor = params.get("colorMode") == "luminance";
        applyTone(img, keepColor, [&](int, float v) { return lookup(lut, v); });
        std::ostringstream os;
        os << "pinpoint curve point " << params.get("point") << " strength " << params.get("strength");
        img.meta.history.push_back(os.str());
        if (params.getFloat("strength") > 0) img.meta.displayReferred = true;
    }

    bool transferCurve(int, int n, float* out) const override {
        sampleCurve(n, out, [&](double x) { return eval(x); });
        return true;
    }

private:
    double eval(double x) const {
        const double p = params.getFloat("point"), D = params.getFloat("strength");
        const double w = std::max(1e-4, params.getFloat("width"));
        const double k = D * w * std::sqrt(M_PI_2_());
        auto F = [&](double t) {
            return t + k * (std::erf((t - p) / (w * std::sqrt(2.0))) - std::erf(-p / (w * std::sqrt(2.0))));
        };
        x = std::min(1.0, std::max(0.0, x));
        return F(x) / F(1.0);
    }
    static double M_PI_2_() { return 1.5707963267948966; }
    std::vector<float> table() const {
        std::vector<float> t(4097);
        for (size_t i = 0; i < t.size(); ++i) t[i] = static_cast<float>(eval(i / 4096.0));
        return t;
    }
    static float lookup(const std::vector<float>& t, float v) {
        if (!(v > 0)) return t.front();
        if (v >= 1) return t.back();
        const float f = v * 4096.0f;
        const int i = static_cast<int>(f);
        return t[i] + (t[i + 1] - t[i]) * (f - i);
    }
};

// ---------------------------------------------------------------------------
// デジタル現像（DDP）: y = k * x / (blur(x) + a)
//   明るい部分を圧縮しながら暗い部分を持ち上げ、ぼかし画像を分母に使うことで輪郭を強調
// ---------------------------------------------------------------------------
class DigitalDevelopment : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return static_cast<int>(3 * params.getFloat("radius")) + 8; }

    struct Setup {
        double black = 0, scale = 1, a = 0, k = 0;
        // as numbers (time-lapse: smoothed over the frames, FrameMeasures.hpp)
        void toNumbers(std::vector<double>& out) const { out.insert(out.end(), {black, scale, a, k}); }
        static bool fromNumbers(const std::vector<double>& in, Setup& v) {
            if (in.size() != 4) return false;
            for (double x : in)
                if (!std::isfinite(x)) return false;
            v = Setup{in[0], in[1], in[2], in[3]};
            return true;
        }
    };

    // from the statistics of the whole frame (previews / detail crops: those of the full image)
    Setup setupFor(const Image& img) const {
        return *frameMeasure<Setup>(img, "ddp " + params.get("blackMode") + " " + params.get("black") + " " +
                                             params.get("background"),
                                    [&](const Image& ref) { return setup(ref); });
    }

    Setup setup(const Image& img) const {
        const ImageStats st = computeStats(img, 1000000);
        const int groups = st.groups;
        Setup u;
        u.black = params.getFloat("black");
        if (params.get("blackMode") == "auto") {
            u.black = 1e9;
            for (int g = 0; g < groups; ++g) u.black = std::min(u.black, st.g[g].median - 2.8 * st.g[g].sigma());
            u.black = std::max(-0.1, u.black);
        }
        u.scale = 1.0 / std::max(1e-6, 1.0 - u.black);
        double m = 0;  // median after black removal (average of the channel medians)
        for (int g = 0; g < groups; ++g) m += std::max(0.0, (st.g[g].median - u.black) * u.scale);
        m /= std::max(1, groups);
        const double t = params.getFloat("background");
        u.a = (t > m + 1e-6) ? m * (1 - t) / (t - m) : 1e3;
        u.k = 1.0 + u.a;
        return u;
    }

    void apply(Image& img, ProcessContext&) override {
        const Setup u = setupFor(img);
        const double edge = params.getFloat("edge");
        const double radius = params.getFloat("radius") * img.meta.previewScale;
        auto develop = [&](float* p, size_t n, const float* blurred) {
            for (size_t i = 0; i < n; ++i) {
                const double x = std::max(0.0, (p[i] - u.black) * u.scale);
                const double bl = blurred ? std::max(0.0, (blurred[i] - u.black) * u.scale) : x;
                const double mix = (1 - edge) * x + edge * bl;
                p[i] = static_cast<float>(std::min(1.0, u.k * x / (mix + u.a)));
            }
        };
        const bool keepColor = params.get("colorMode") == "luminance" && img.channels == 3;
        if (keepColor) {
            std::vector<float> L = luminancePlane(img), Lb;
            const std::vector<float> orig = L;
            if (radius > 0.05 && edge > 0) {
                Lb.resize(L.size());
                gaussianBlurPlane(L.data(), Lb.data(), img.width, img.height, radius);
            }
            develop(L.data(), L.size(), Lb.empty() ? nullptr : Lb.data());
            for (int c = 0; c < 3; ++c) {
                float* p = img.plane(c);
                for (size_t i = 0; i < L.size(); ++i) {
                    const double y0 = std::max(1e-7, (orig[i] - u.black) * u.scale);
                    p[i] = static_cast<float>(std::min(1.0, std::max(0.0, (p[i] - u.black) * u.scale) * L[i] / y0));
                }
            }
        } else {
            Image blurred;
            if (radius > 0.05 && edge > 0) blurred = gaussianBlur(img, radius);
            for (int c = 0; c < img.channels; ++c)
                develop(img.plane(c), img.planeSize(), blurred.empty() ? nullptr : blurred.plane(c));
        }
        std::ostringstream os;
        os.precision(4);
        os << "digital development black " << u.black << " a " << u.a;
        img.meta.history.push_back(os.str());
        img.meta.displayReferred = true;
    }

    // curve without the blur (exact for flat areas); depends on the input statistics
    bool transferCurveFor(const Image* input, int, int n, float* out) const override {
        if (!input) return false;
        const Setup u = setupFor(*input);
        sampleCurve(n, out, [&](double v) {
            const double x = std::max(0.0, (v - u.black) * u.scale);
            return std::min(1.0, u.k * x / (x + u.a));
        });
        return true;
    }
};

// ---------------------------------------------------------------------------
// オートストレッチ（統計から黒点と中間調を自動設定）
// ---------------------------------------------------------------------------
class AutoStretch : public Component {
public:
    using Component::Component;

    // from the statistics of the whole frame (previews / detail crops: those of the full image)
    StretchParams stretchFor(const Image& img) const {
        return *frameMeasure<StretchParams>(
            img, "stf " + params.get("linked") + " " + params.get("target") + " " + params.get("clip"), [&](const Image& ref) {
                return computeAutoStretch(ref, params.getBool("linked"), params.getFloat("target"), params.getFloat("clip"));
            });
    }

    bool transferCurveFor(const Image* input, int channel, int n, float* out) const override {
        if (!input) return false;
        const StretchParams sp = stretchFor(*input);
        const int c = channel <= 0 ? 1 : channel - 1;
        sampleCurve(n, out, [&](double v) { return std::min(1.0, std::max(0.0, sp.apply(c, v))); });
        return true;
    }

    void apply(Image& img, ProcessContext& ctx) override {
        const StretchParams sp = stretchFor(img);
        applyTone(img, false, [&](int c, float v) {
            const int cc = c < 0 ? 1 : c;
            return static_cast<float>(std::min(1.0, std::max(0.0, sp.apply(cc, v))));
        });
        std::ostringstream os;
        os.precision(4);
        os << tr("オートストレッチ: 黒点 ") << sp.c0[1] << tr("  中間調 ") << sp.mid[1];
        if (img.meta.previewScale >= 1.0) ctx.info(os.str());
        img.meta.history.push_back("auto stretch");
        img.meta.displayReferred = true;
    }
};

}  // namespace

void registerToneComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "tone.levels";
        i.name = tr("レベル調整");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("黒点（シャドウ）・中間調・白点（ハイライト）を調整します。RGB一括と、R・G・B個別"
                        "（カラーバランス）の両方を設定できます。中間調 0.5 で変化なし。");
        i.kind = ComponentKind::Transform;
        for (const char* s : {"", "R", "G", "B"}) {
            const std::string lab = *s ? std::string(" ") + s : std::string(" RGB");
            i.params.push_back(paramFloat(std::string("black") + s, tr("黒点") + lab, 0.0, -0.5, 1.0));
            i.params.push_back(paramFloat(std::string("mid") + s, tr("中間調") + lab, 0.5, 0.0005, 0.9995));
            i.params.push_back(paramFloat(std::string("white") + s, tr("白点") + lab, 1.0, 0.0, 2.0));
        }
        registerComponent<Levels>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "tone.curves";
        i.name = tr("トーンカーブ");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("制御点を動かして階調を自由に変えます。RGB一括と、R・G・B個別のカーブを使えます。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramCurve("curve", tr("カーブ RGB")),
            paramCurve("curveR", tr("カーブ R")),
            paramCurve("curveG", tr("カーブ G")),
            paramCurve("curveB", tr("カーブ B")),
            paramEnum("colorMode", tr("RGBカーブの適用"), colorModeOptions(), "rgb"),
        };
        registerComponent<ToneCurves>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "tone.pinpoint";
        i.name = tr("ピンポイント・トーンカーブ");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("指定した明るさ（階調）の付近だけを強く引き伸ばします。星雲の淡い部分の強調に。"
                        "調整ウィンドウではプレビューをクリックすると、その場所の明るさを指定できます。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("point", tr("引き伸ばす階調"), 0.1, 0.0, 1.0),
            paramFloat("strength", tr("強さ"), 8.0, 0.0, 200.0),
            paramFloat("width", tr("幅"), 0.05, 0.002, 0.5),
            paramEnum("colorMode", tr("適用"), colorModeOptions(), "luminance"),
        };
        registerComponent<PinpointCurve>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "tone.ddp";
        i.name = tr("デジタル現像");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("輝度差の大きい天体の階調を圧縮しながら淡い部分を持ち上げます（リニア画像に使用）。"
                        "ぼかし画像を使って輪郭も強調します。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramEnum("blackMode", tr("黒レベル"), {{"auto", tr("自動（背景から）")}, {"manual", tr("手動")}}, "auto"),
            paramFloat("black", tr("黒レベル（手動）"), 0.0, -0.1, 0.9),
            paramFloat("background", tr("背景の明るさ（仕上がり）"), 0.15, 0.01, 0.6),
            paramFloat("radius", tr("ぼかし半径 (px)"), 1.5, 0.0, 30.0),
            paramFloat("edge", tr("輪郭強調"), 1.0, 0.0, 1.0, tr("0 = ぼかしを使わない（単純な双曲線変換）")),
            paramEnum("colorMode", tr("適用"), colorModeOptions(), "rgb"),
        };
        registerComponent<DigitalDevelopment>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "tone.autostretch";
        i.name = tr("オートストレッチ");
        i.category = ASTRO_TR_KEY("階調");
        i.description = tr("画像の統計（背景の中央値とばらつき）から黒点と中間調を自動で決めて引き伸ばします"
                        "（PixInsight の STF 自動ストレッチを画像に適用するのと同じ）。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramBool("linked", tr("RGBを連動（色を保つ）"), true, tr("オフにすると背景の色かぶりも取れます")),
            paramFloat("target", tr("背景の明るさ（仕上がり）"), 0.25, 0.02, 0.6),
            paramFloat("clip", tr("黒点（背景から σ）"), 2.8, 0.0, 10.0),
        };
        registerComponent<AutoStretch>(r, i);
    }
}

}  // namespace astro
