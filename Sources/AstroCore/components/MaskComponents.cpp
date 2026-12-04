// Selection masks: the processes after "選択マスク" only act where the mask is set,
// until "マスク解除" (or another mask) is reached.
#include <algorithm>
#include <cmath>
#include <sstream>

#include "algo/Brush.hpp"
#include "components/ShapeMask.hpp"
#include "components/FrameStars.hpp"
#include "algo/Filters.hpp"
#include "algo/StarDetect.hpp"
#include "algo/ToneCurve.hpp"
#include "core/Parallel.hpp"
#include "pipeline/Component.hpp"
#include "pipeline/Json.hpp"

namespace astro {
namespace {

inline float smoothstep(float a, float b, float x) {
    if (b <= a) return x >= b ? 1.0f : 0.0f;
    const float t = std::min(1.0f, std::max(0.0f, (x - a) / (b - a)));
    return t * t * (3 - 2 * t);
}

class MaskCreate : public Component {
public:
    using Component::Component;
    bool isMaskOperation() const override { return true; }
    int contextMargin() const override { return static_cast<int>(3 * params.getFloat("blur")) + 64; }

    void apply(Image& img, ProcessContext& ctx) override {
        auto mask = std::make_shared<Image>(img.width, img.height, 1);
        float* m = mask->plane(0);
        const std::string type = params.get("type");
        const double scale = img.meta.previewScale;
        std::vector<float> L = luminancePlane(img);
        if (img.isCFA()) {  // Bayer: luminance of the 2x2 cell
            for (int y = 0; y + 1 < img.height; y += 2)
                for (int x = 0; x + 1 < img.width; x += 2) {
                    const float v = 0.25f * (img.at(x, y) + img.at(x + 1, y) + img.at(x, y + 1) + img.at(x + 1, y + 1));
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) L[static_cast<size_t>(y + dy) * img.width + x + dx] = v;
                }
        }

        if (type == "range") {
            const float lo = static_cast<float>(params.getFloat("low")), hi = static_cast<float>(params.getFloat("high"));
            const float f = static_cast<float>(params.getFloat("softness"));
            for (size_t i = 0; i < L.size(); ++i)
                m[i] = smoothstep(lo - f, lo + f, L[i]) * (1.0f - smoothstep(hi - f, hi + f, L[i]));
        } else {
            // stars: discs sized by FWHM and brightness (the stars of the whole frame: a preview or a
            // detail crop shows the mask the full image gets)
            StarDetectParams sp;
            sp.sigma = params.getFloat("sigma");
            sp.maxStars = params.getInt("maxStars");
            sp.minRoundness = 0.2;
            const StarField field = frameStars(img, sp);
            const double k = params.getFloat("size");
            const double minR = 1.0 * frameScale(img);  // at least one pixel of the full image
            double maxPeak = 1e-9;
            for (const Star& s : field.stars) maxPeak = std::max(maxPeak, s.peak);
            for (const Star& s : field.stars) {
                const double r = std::max(minR, k * s.fwhm * (0.7 + 0.8 * std::sqrt(std::max(0.0, s.peak / maxPeak))));
                const int x0 = std::max(0, static_cast<int>(s.x - r - 2)), x1 = std::min(img.width - 1, static_cast<int>(s.x + r + 2));
                const int y0 = std::max(0, static_cast<int>(s.y - r - 2)), y1 = std::min(img.height - 1, static_cast<int>(s.y + r + 2));
                for (int y = y0; y <= y1; ++y)
                    for (int x = x0; x <= x1; ++x) {
                        const double d = std::hypot(x - s.x, y - s.y);
                        const float v = static_cast<float>(std::min(1.0, std::max(0.0, r + 0.5 - d)));
                        float& t = m[static_cast<size_t>(y) * img.width + x];
                        t = std::max(t, v);
                    }
            }
            if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
                ctx.info("星マスク: " + std::to_string(field.stars.size()) + " 個の星");
        }
        const double blur = params.getFloat("blur") * scale;
        if (blur > 0.05) {
            std::vector<float> b(mask->planeSize());
            gaussianBlurPlane(m, b.data(), img.width, img.height, blur);
            std::copy(b.begin(), b.end(), m);
        }
        const bool invert = params.getBool("invert");
        const float strength = static_cast<float>(params.getFloat("strength"));
        for (size_t i = 0; i < mask->planeSize(); ++i) {
            float v = std::min(1.0f, std::max(0.0f, m[i]));
            if (invert) v = 1 - v;
            m[i] = v * strength;
        }
        ctx.mask = mask;
    }
};

// ---------------------------------------------------------------------------
// 範囲マスク（円形・楕円、矩形）、線形グラデーション、ブラシ（マウスで塗る）
// Coordinates are fractions of the whole frame (x / width, y / height), so the same mask is drawn
// on the full image, the downscaled preview and the zoomed detail crops (meta.fullWidth / originX).
// Brush strokes: "+r,feather,strength:x y;x y;...|-r,...:..." (+ paint, - erase; r: fraction of the
// shorter side of the frame).
// ---------------------------------------------------------------------------
}  // namespace

std::shared_ptr<Image> renderShapeMask(const Image& img, const ParamSet& params) {
    auto mask = std::make_shared<Image>(img.width, img.height, 1);
    float* m = mask->plane(0);
    const MaskFrame f(img);
    const std::string shape = params.get("shape");
    const double feather = std::min(1.0, std::max(0.0, params.getFloat("feather") / 100.0));
    const bool invert = params.getBool("invert");
    const int w = img.width, h = img.height;
    if (shape != "brush") {
        const double cx = params.getFloat("cx") * f.W, cy = params.getFloat("cy") * f.H;
        const double a = std::max(0.5, params.getFloat("rx") * f.W), b = std::max(0.5, params.getFloat("ry") * f.H);
        const double th = params.getFloat("angle") * 3.14159265358979323846 / 180.0, cs = std::cos(th), sn = std::sin(th);
        const double x1 = params.getFloat("x1") * f.W, y1 = params.getFloat("y1") * f.H;
        const double x2 = params.getFloat("x2") * f.W, y2 = params.getFloat("y2") * f.H;
        const double gx = x2 - x1, gy = y2 - y1, g2 = std::max(1e-9, gx * gx + gy * gy);
        parallelFor(0, h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const double px = f.ox + x + 0.5, py = f.oy + y + 0.5;
                double v;
                if (shape == "linear") {
                    const double t = ((px - x1) * gx + (py - y1) * gy) / g2;
                    v = 1.0 - smoothstep(0.0f, 1.0f, static_cast<float>(t));
                } else {
                    const double dx = px - cx, dy = py - cy;
                    const double lx = dx * cs + dy * sn, ly = -dx * sn + dy * cs;
                    if (shape == "rect") {
                        const double d = std::min(a - std::fabs(lx), b - std::fabs(ly));  // inside distance (px)
                        const double fw = feather * std::min(a, b);
                        v = fw > 0.5 ? smoothstep(0.0f, static_cast<float>(fw), static_cast<float>(d))
                                     : smoothstep(-0.5f, 0.5f, static_cast<float>(d));
                    } else {  // ellipse
                        const double r = std::hypot(lx / a, ly / b);
                        const double edge = 1.0 / std::max(1.0, std::min(a, b));  // about one pixel
                        const double in = std::max(0.0, 1.0 - std::max(feather, edge));
                        v = 1.0 - smoothstep(static_cast<float>(in), 1.0f, static_cast<float>(r));
                    }
                }
                if (invert) v = 1.0 - v;
                m[size_t(y) * w + x] = static_cast<float>(v);
            }
        }, 16);
    } else {
        std::fill(m, m + mask->planeSize(), invert ? 1.0f : 0.0f);
    }
    for (const BrushStroke& s : parseStrokes(params.get("strokes"))) paintStroke(m, img, f, s);
    const float amount = static_cast<float>(std::min(1.0, std::max(0.0, params.getFloat("amount") / 100.0)));
    for (size_t i = 0; i < mask->planeSize(); ++i) m[i] = std::min(1.0f, std::max(0.0f, m[i])) * amount;
return mask;
}

namespace {

class MaskShape : public Component {
public:
    using Component::Component;
    bool isMaskOperation() const override { return true; }
    int contextMargin() const override { return 0; }
    void apply(Image& img, ProcessContext& ctx) override { ctx.mask = renderShapeMask(img, params); }
};


class MaskClear : public Component {
public:
    using Component::Component;
    bool isMaskOperation() const override { return true; }
    void apply(Image&, ProcessContext& ctx) override { ctx.mask.reset(); }
};

}  // namespace

void registerMaskComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "mask.create";
        i.name = "選択マスク";
        i.category = "マスク";
        i.description = "これ以降の処理を、マスクの部分だけに適用します（「マスク解除」まで、または次のマスクまで）。"
                        "星マスク（星だけ）、反転で星以外、明るさの範囲で選択できます。調整ウィンドウでは選択部分が赤く表示されます。";
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramEnum("type", "種類", {{"stars", "星マスク"}, {"range", "明るさの範囲"}}, "stars"),
            paramBool("invert", "反転（星以外／範囲外を選択）", false),
            paramFloat("sigma", "星の検出しきい値 (σ)", 4.0, 1.5, 50.0),
            paramFloat("size", "星マスクの大きさ（FWHM比）", 1.5, 0.3, 6.0),
            paramInt("maxStars", "星の数（最大）", 3000, 10, 50000),
            paramFloat("low", "範囲：下限", 0.1, 0.0, 1.0),
            paramFloat("high", "範囲：上限", 1.0, 0.0, 1.0),
            paramFloat("softness", "範囲：境界のなめらかさ", 0.05, 0.0, 0.5),
            paramFloat("blur", "ぼかし (px)", 2.0, 0.0, 50.0),
            paramFloat("strength", "強さ", 1.0, 0.0, 1.0),
        };
        registerComponent<MaskCreate>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "mask.shape";
        i.name = "範囲マスク（円形・矩形・グラデーション・ブラシ）";
        i.category = "マスク";
        i.description = "これ以降の処理を、指定した範囲だけに適用します。円形・楕円、矩形（境界のぼかし付き）、線形グラデーション"
                        "（始点で 100%、終点で 0%）、ブラシ（マウスで塗る・消す）。位置と大きさは画像全体に対する割合です。";
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramEnum("shape", "形", {{"ellipse", "円形・楕円"}, {"rect", "矩形"}, {"linear", "線形グラデーション"},
                                      {"brush", "ブラシ（塗る）"}}, "ellipse"),
            paramFloat("cx", "中心 X（幅に対する割合）", 0.5, -1.0, 2.0),
            paramFloat("cy", "中心 Y（高さに対する割合）", 0.5, -1.0, 2.0),
            paramFloat("rx", "横の半径（幅に対する割合）", 0.25, 0.001, 2.0),
            paramFloat("ry", "縦の半径（高さに対する割合）", 0.25, 0.001, 2.0),
            paramFloat("angle", "回転（度）", 0.0, -180.0, 180.0),
            paramFloat("feather", "境界のぼかし (%)", 30.0, 0.0, 100.0),
            paramFloat("x1", "グラデーション始点 X", 0.5, -1.0, 2.0),
            paramFloat("y1", "グラデーション始点 Y", 0.3, -1.0, 2.0),
            paramFloat("x2", "グラデーション終点 X", 0.5, -1.0, 2.0),
            paramFloat("y2", "グラデーション終点 Y", 0.7, -1.0, 2.0),
            paramString("strokes", "ブラシの描画", ""),
            paramFloat("brushSize", "ブラシの大きさ（短辺に対する %）", 4.0, 0.1, 50.0),
            paramFloat("brushFeather", "ブラシのぼかし (%)", 50.0, 0.0, 100.0),
            paramFloat("brushFlow", "ブラシの強さ (%)", 100.0, 1.0, 100.0),
            paramBool("invert", "反転（範囲の外側に適用）", false),
            paramFloat("amount", "マスクの強さ (%)", 100.0, 0.0, 100.0),
        };
        registerComponent<MaskShape>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "mask.clear";
        i.name = "マスク解除";
        i.category = "マスク";
        i.description = "選択マスクを解除し、これ以降の処理を画像全体に適用します。";
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        registerComponent<MaskClear>(r, i);
    }
}

std::shared_ptr<Image> renderShapeMaskJson(const Image& img, const std::string& json) {
    auto c = Registry::instance().create("mask.shape");
    if (!c) throw ProcessError("マスクの処理がありません");
    Json root;
    std::string err;
    if (!json.empty()) {
        if (!Json::parse(json, root, err)) throw ProcessError("マスクの指定が読めません: " + err);
        for (const auto& m : root.members()) c->params.set(m.first, m.second.toText());
    }
    return renderShapeMask(img, c->params);
}

}  // namespace astro
