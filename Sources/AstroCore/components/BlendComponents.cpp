// 演算・ブレンド: スナップショット, イメージブレンド (描画モード), ピクセル演算
//
// The "other" image of a blend / pixel math is a snapshot (taken earlier in the sequence or in the
// history of the workspace) or a file. It is sampled in frame coordinates, so the downscaled
// preview and the zoomed detail crops see the matching part of it.
#include <algorithm>
#include <memory>
#include <cmath>
#include <map>
#include <mutex>
#include <sstream>

#include "algo/PixelMath.hpp"
#include "components/Blend.hpp"
#include "core/FrameMeasures.hpp"
#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "core/Snapshots.hpp"
#include "core/Stats.hpp"
#include "io/ImageIO.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

inline float lum3(float r, float g, float b) { return 0.2126f * r + 0.7152f * g + 0.0722f * b; }

// files used as the other image are kept (previews ask for them again and again)
std::shared_ptr<const Image> loadCached(const std::string& path) {
    static std::mutex m;
    static std::map<std::string, std::pair<long long, std::shared_ptr<const Image>>> cache;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(u8path(path), ec);
    const long long stamp = ec ? 0 : static_cast<long long>(t.time_since_epoch().count());
    {
        std::lock_guard<std::mutex> g(m);
        auto it = cache.find(path);
        if (it != cache.end() && it->second.first == stamp) return it->second.second;
    }
    std::string err;
    ImagePtr img = loadImage(path, err);
    if (!img) throw ProcessError(tr("画像を読み込めません: ") + err);
    if (img->isCFA()) throw ProcessError(tr("ベイヤー画像はブレンドに使えません（カラー現像した画像を指定してください）"));
    std::shared_ptr<const Image> c = img;
    std::lock_guard<std::mutex> g(m);
    if (cache.size() > 3) cache.clear();
    cache[path] = {stamp, c};
    return c;
}

// the other image: snapshot or file (nullptr: none)
std::shared_ptr<const Image> otherImage(const ParamSet& params, ProcessContext& ctx) {
    const std::string src = params.get("source");
    if (src == "snapshot") {
        const std::string name = params.get("snapshot");
        if (name.empty()) throw ProcessError(tr("使うスナップショットの名前を指定してください"));
        auto it = ctx.snapshots.find(name);
        if (it != ctx.snapshots.end() && it->second) return it->second;
        if (auto s = findSnapshot(name)) return s;
        throw ProcessError(tr("スナップショット「") + name + tr("」がありません（この処理より前に「スナップショット」を置いてください）"));
    }
    if (src == "file") {
        const std::string path = params.get("path");
        if (path.empty()) throw ProcessError(tr("重ねる画像ファイルを指定してください"));
        return loadCached(path);
    }
    return nullptr;
}

// samples the other image at the frame position of a pixel of img
struct OtherSampler {
    const Image& o;
    double fw, fh, ox, oy;
    bool sameGrid;
    // ownFrame: other covers exactly img (layers), whatever part of a frame img is
    OtherSampler(const Image& other, const Image& img, bool ownFrame = false) : o(other) {
        const bool crop = !ownFrame && img.meta.fullWidth > 0;
        fw = crop ? img.meta.fullWidth : img.width;
        fh = crop ? img.meta.fullHeight : img.height;
        ox = crop ? img.meta.originX : 0;
        oy = crop ? img.meta.originY : 0;
        sameGrid = std::fabs(fw - o.width) < 0.5 && std::fabs(fh - o.height) < 0.5;
    }
    float plane(int c, int x, int y) const {
        const float* p = o.plane(std::min(c, o.channels - 1));
        if (sameGrid) {
            const int sx = static_cast<int>(ox) + x, sy = static_cast<int>(oy) + y;
            if (sx < 0 || sy < 0 || sx >= o.width || sy >= o.height) return 0.0f;
            return p[size_t(sy) * o.width + sx];
        }
        const double u = (ox + x + 0.5) / fw * o.width - 0.5, v = (oy + y + 0.5) / fh * o.height - 0.5;
        const int x0 = std::min(o.width - 1, std::max(0, static_cast<int>(std::floor(u))));
        const int y0 = std::min(o.height - 1, std::max(0, static_cast<int>(std::floor(v))));
        const int x1 = std::min(o.width - 1, x0 + 1), y1 = std::min(o.height - 1, y0 + 1);
        const double fx = std::min(1.0, std::max(0.0, u - x0)), fy = std::min(1.0, std::max(0.0, v - y0));
        const double a = p[size_t(y0) * o.width + x0] * (1 - fx) + p[size_t(y0) * o.width + x1] * fx;
        const double b = p[size_t(y1) * o.width + x0] * (1 - fx) + p[size_t(y1) * o.width + x1] * fx;
        return static_cast<float>(a * (1 - fy) + b * fy);
    }
    // value for channel c of an image with `channels` channels
    float at(int c, int x, int y, int channels) const {
        if (o.channels >= 3 && channels == 1) return lum3(plane(0, x, y), plane(1, x, y), plane(2, x, y));
        return plane(o.channels >= 3 ? c : 0, x, y);
    }
};

// ---------------------------------------------------------------------------
// スナップショット: keeps the image as it is now (under a name) for a later blend / pixel math
// ---------------------------------------------------------------------------
class Snapshot : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }
    void apply(Image& img, ProcessContext& ctx) override {
        const std::string name = params.get("name");
        if (name.empty()) throw ProcessError(tr("スナップショットの名前を指定してください"));
        ctx.snapshots[name] = std::make_shared<Image>(img);
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0) ctx.info(tr("スナップショット「") + name + tr("」を保存しました"));
    }
};

// ---------------------------------------------------------------------------
// イメージブレンド
// ---------------------------------------------------------------------------
}  // namespace

namespace {
float softLightD(float b) { return b <= 0.25f ? ((16 * b - 12) * b + 4) * b : std::sqrt(std::max(0.0f, b)); }

float blendValue(const std::string& mode, float b, float s) {
    const float bc = std::min(1.0f, std::max(0.0f, b)), sc = std::min(1.0f, std::max(0.0f, s));
    if (mode == "normal") return s;
    if (mode == "multiply") return b * s;
    if (mode == "screen") return 1 - (1 - bc) * (1 - sc);
    if (mode == "overlay") return bc < 0.5f ? 2 * bc * sc : 1 - 2 * (1 - bc) * (1 - sc);
    if (mode == "hardlight") return sc < 0.5f ? 2 * bc * sc : 1 - 2 * (1 - bc) * (1 - sc);
    if (mode == "softlight")
        return sc <= 0.5f ? bc - (1 - 2 * sc) * bc * (1 - bc) : bc + (2 * sc - 1) * (softLightD(bc) - bc);
    if (mode == "darken") return std::min(b, s);
    if (mode == "lighten") return std::max(b, s);
    if (mode == "add") return b + s;
    if (mode == "subtract") return b - s;
    if (mode == "difference") return std::fabs(b - s);
    if (mode == "divide") return s > 1e-6f ? b / s : 1.0f;
    if (mode == "dodge") return sc >= 1 ? 1.0f : std::min(1.0f, bc / (1 - sc));
    if (mode == "burn") return sc <= 0 ? 0.0f : 1 - std::min(1.0f, (1 - bc) / sc);
    if (mode == "average") return 0.5f * (b + s);
    return s;
}

}  // namespace

void blendImage(Image& img, const Image& other, const std::string& mode, double opacity, bool ownFrame, const Image* mask) {
    if (img.isCFA() || other.isCFA()) throw ProcessError(tr("ベイヤー画像にはブレンドできません（カラー現像の後に配置してください）"));
    {
        const OtherSampler os(other, img, ownFrame);
        std::unique_ptr<OtherSampler> ms;  // the mask belongs to `other` (sampled the same way)
        if (mask && !mask->empty()) ms = std::make_unique<OtherSampler>(*mask, img, ownFrame);
        const float op = static_cast<float>(std::min(1.0, std::max(0.0, opacity)));
        const int w = img.width, h = img.height, n = img.channels;
        const bool perPixel = mode == "luminosity" || mode == "color";
        parallelFor(0, h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                float b[3], s[3], f[3];
                for (int c = 0; c < n && c < 3; ++c) {
                    b[c] = img.at(x, y, c);
                    s[c] = os.at(c, x, y, n);
                }
                if (perPixel && n >= 3) {
                    const float lb = lum3(b[0], b[1], b[2]), ls = lum3(s[0], s[1], s[2]);
                    for (int c = 0; c < 3; ++c) f[c] = mode == "luminosity" ? b[c] + (ls - lb) : s[c] + (lb - ls);
                } else if (perPixel) {
                    f[0] = mode == "luminosity" ? s[0] : b[0];
                } else {
                    for (int c = 0; c < n && c < 3; ++c) f[c] = blendValue(mode, b[c], s[c]);
                }
                const float k = ms ? op * std::min(1.0f, std::max(0.0f, ms->plane(0, x, y))) : op;
                for (int c = 0; c < n && c < 3; ++c) img.at(x, y, c) = std::max(0.0f, b[c] + k * (f[c] - b[c]));
            }
        }, 16);
    }
}

namespace {

class ImageBlend : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }

    void apply(Image& img, ProcessContext& ctx) override {
        auto other = otherImage(params, ctx);
        if (!other) throw ProcessError(tr("重ねる画像（スナップショットまたはファイル）を指定してください"));
        blendImage(img, *other, params.get("mode"), params.getFloat("opacity") / 100.0);
        img.meta.history.push_back("image blend " + params.get("mode") + " " + params.get("opacity") + "%");
    }
};

// ---------------------------------------------------------------------------
// ピクセル演算
// ---------------------------------------------------------------------------
class PixelMath : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }

    // works on a RAW mosaic too (t = the value of each pixel, its own colour; r g b l = t there)
    void apply(Image& img, ProcessContext& ctx) override {
        const int n = img.channels;
        const bool cfa = img.isCFA();
        std::vector<std::unique_ptr<PixelExpression>> ex(n);
        const bool separate = params.getBool("separate") && n >= 3;
        try {
            for (int c = 0; c < n; ++c) {
                std::string text = separate ? params.get(c == 0 ? "exprR" : c == 1 ? "exprG" : "exprB") : params.get("expr");
                if (text.empty()) text = "t";
                ex[c] = std::make_unique<PixelExpression>(text);
            }
        } catch (const std::exception& e) {
            throw ProcessError(e.what());
        }
        bool needsOther = false;
        for (const auto& e : ex)
            for (PixelVar v : {PV_S, PV_SR, PV_SG, PV_SB, PV_SL}) needsOther = needsOther || e->uses(v);
        std::shared_ptr<const Image> other = otherImage(params, ctx);
        if (needsOther && !other) throw ProcessError(tr("式で s（もう1枚の画像）を使うときは、スナップショットかファイルを指定してください"));
        // statistics of the whole frame (previews / detail crops: of the full image)
        const ImageStats st = *frameMeasure<ImageStats>(img, "stats 3e5", [](const Image& ref) { return computeStats(ref, 300000); });
        const bool crop = img.meta.fullWidth > 0;
        const double fw = crop ? img.meta.fullWidth : img.width, fh = crop ? img.meta.fullHeight : img.height;
        const double ox = crop ? img.meta.originX : 0, oy = crop ? img.meta.originY : 0;
        const int w = img.width, h = img.height;
        Image out(w, h, n, img.cfa);
        out.meta = img.meta;
        std::unique_ptr<OtherSampler> os;
        if (other) os = std::make_unique<OtherSampler>(*other, img);
        parallelFor(0, h, [&](int y) {
            double v[PV_COUNT] = {};
            v[PV_W] = fw;
            v[PV_H] = fh;
            for (int x = 0; x < w; ++x) {
                const float r = img.at(x, y, 0), g = img.at(x, y, n >= 3 ? 1 : 0), b = img.at(x, y, n >= 3 ? 2 : 0);
                v[PV_R] = r; v[PV_G] = g; v[PV_B] = b;
                v[PV_L] = n >= 3 ? lum3(r, g, b) : r;
                v[PV_X] = (ox + x + 0.5) / fw;
                v[PV_Y] = (oy + y + 0.5) / fh;
                if (os) {
                    const float sr = os->plane(0, x, y);
                    const float sg = other->channels >= 3 ? os->plane(1, x, y) : sr;
                    const float sb = other->channels >= 3 ? os->plane(2, x, y) : sr;
                    v[PV_SR] = sr; v[PV_SG] = sg; v[PV_SB] = sb;
                    v[PV_SL] = other->channels >= 3 ? lum3(sr, sg, sb) : sr;
                }
                for (int c = 0; c < n; ++c) {
                    const int gi = std::min(cfa ? img.groupOf(x, y, c) : c, st.groups - 1);
                    v[PV_T] = img.at(x, y, c);
                    v[PV_C] = c;
                    v[PV_S] = os ? (n >= 3 ? (c == 0 ? v[PV_SR] : c == 1 ? v[PV_SG] : v[PV_SB]) : v[PV_SL]) : 0.0;
                    v[PV_MED] = st.g[gi].median;
                    v[PV_MAD] = st.g[gi].mad;
                    v[PV_MEAN] = st.g[gi].mean;
                    const double res = ex[c]->eval(v);
                    // no data (NaN, e.g. the border of an aligned image) stays no data
                    out.at(x, y, c) = std::isfinite(res) ? static_cast<float>(res) : (std::isnan(v[PV_T]) ? NAN : 0.0f);
                }
            }
        }, 8);
        const std::string range = params.get("range");
        if (range == "clamp") {
            for (auto& val : out.data) val = std::min(1.0f, std::max(0.0f, val));
        } else if (range == "rescale") {
            float mn = 1e30f, mx = -1e30f;
            for (float val : out.data) { mn = std::min(mn, val); mx = std::max(mx, val); }
            const float k = mx > mn ? 1.0f / (mx - mn) : 1.0f;
            for (auto& val : out.data) val = (val - mn) * k;
        }
        out.meta.history.push_back("pixel math");
        img = std::move(out);
    }
};

std::vector<ParamSpec> otherImageParams() {
    return {
        paramEnum("source", tr("もう1枚の画像（s）"), {{"none", tr("使わない")}, {"snapshot", tr("スナップショット")}, {"file", tr("ファイル")}},
                  "snapshot"),
        paramString("snapshot", tr("スナップショットの名前"), "1"),
        paramFile("path", tr("画像ファイル")),
    };
}

}  // namespace

void registerBlendComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "snapshot.take";
        i.name = tr("スナップショット");
        i.category = ASTRO_TR_KEY("演算・ブレンド");
        i.description = tr("この時点の画像に名前をつけて保存します（画像は変わりません）。あとのイメージブレンドや"
                        "ピクセル演算で、もう1枚の画像として使えます。");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {paramString("name", tr("名前"), "1")};
        registerComponent<Snapshot>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "blend.image";
        i.name = tr("イメージブレンド");
        i.category = ASTRO_TR_KEY("演算・ブレンド");
        i.description = tr("スナップショットまたは画像ファイルを描画モードで重ねます（不透明度・マスクも使えます）。"
                        "星を強調した画像と元の画像の合成、HDR 合成の仕上げなどに。");
        i.kind = ComponentKind::Transform;
        i.params = otherImageParams();
        i.params[0] = paramEnum("source", tr("重ねる画像"), {{"snapshot", tr("スナップショット")}, {"file", tr("ファイル")}}, "snapshot");
        i.params.push_back(paramEnum("mode", tr("描画モード"),
                                     {{"normal", tr("通常")}, {"multiply", tr("乗算")}, {"screen", tr("スクリーン")},
                                      {"overlay", tr("オーバーレイ")}, {"softlight", tr("ソフトライト")},
                                      {"hardlight", tr("ハードライト")}, {"darken", tr("比較（暗）")}, {"lighten", tr("比較（明）")},
                                      {"add", tr("加算")}, {"subtract", tr("減算")}, {"difference", tr("差の絶対値")},
                                      {"divide", tr("除算")}, {"dodge", tr("覆い焼きカラー")}, {"burn", tr("焼き込みカラー")},
                                      {"average", tr("平均")}, {"luminosity", tr("輝度")}, {"color", tr("カラー")}},
                                     "normal"));
        i.params.push_back(paramFloat("opacity", tr("不透明度 (%)"), 100.0, 0.0, 100.0));
        registerComponent<ImageBlend>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "math.pixel";
        i.name = tr("ピクセル演算");
        i.category = ASTRO_TR_KEY("演算・ブレンド");
        i.description = tr("式で画素の値を計算します。t：その色の値、r g b：画素の色、l：輝度、s：もう1枚の画像（sr sg sb sl）、"
                        "x y：位置（0〜1）、med mad mean：画像の統計。関数 abs sqrt exp ln log10 sin cos pow min max "
                        "clamp mix iif mtf smoothstep など、演算子 + - * / ^ < > == && || ? : が使えます。"
                        "例：t*1.5 / max(t, s) / iif(l > 0.8, s, t) / mtf(0.2, t)");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramString("expr", tr("式（全チャンネル）"), "t"),
            paramBool("separate", tr("R・G・B で別々の式を使う"), false),
            paramString("exprR", tr("R の式"), "t"),
            paramString("exprG", tr("G の式"), "t"),
            paramString("exprB", tr("B の式"), "t"),
        };
        for (auto& p : otherImageParams()) i.params.push_back(p);
        i.params[5] = paramEnum("source", tr("もう1枚の画像（s）"),
                                {{"none", tr("使わない")}, {"snapshot", tr("スナップショット")}, {"file", tr("ファイル")}}, "none");
        i.params.push_back(paramEnum("range", tr("結果の範囲"), {{"asis", tr("そのまま")}, {"clamp", tr("0〜1 に切り詰める")},
                                                         {"rescale", tr("0〜1 に引き伸ばす")}}, "asis"));
        registerComponent<PixelMath>(r, i);
    }
}

}  // namespace astro
