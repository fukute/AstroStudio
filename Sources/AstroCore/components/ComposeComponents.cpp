// Multi-frame composites (after "ファイル読み込み"): 比較明・比較暗・加算・加算平均・加重平均,
// 動体除去, モーション合成, 被写界深度合成（フォーカススタッキング）, 超解像合成（ドリズル）.
// The frames can be used as they are, aligned with the result of "位置合わせ（星）", or aligned by
// an automatic translation (landscape, macro).
#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <sstream>

#include "algo/Align.hpp"
#include "algo/Combine.hpp"
#include "algo/Filters.hpp"
#include "algo/FrameStack.hpp"
#include "algo/Warp.hpp"
#include "algo/Wavelet.hpp"
#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "components/ShapeMask.hpp"
#include "io/ImageIO.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

ParamSpec alignParam(const std::string& def = "none") {
    return paramEnum("align", tr("位置合わせ"),
                     {{"none", tr("しない（固定撮影）")}, {"stars", tr("「位置合わせ（星）」の結果を使う")},
                      {"shift", tr("平行移動を自動で求める（風景・マクロ）")}},
                     def);
}

// Frames to compose and how they map onto the reference frame
struct ComposeSet {
    std::vector<FrameRef*> use;
    FrameRef* ref = nullptr;
    ImagePtr refImg;
    int W = 0, H = 0, C = 1;
    CFAPattern cfa = CFAPattern::None;
    std::string align;
};

ComposeSet gather(ProcessContext& ctx, std::string align, const char* what) {
    ComposeSet s;
    auto& lights = ctx.list(FrameRole::Light);
    for (auto& f : lights)
        if (f.enabled) s.use.push_back(&f);
    if (s.use.empty()) throw ProcessError(std::string(what) + tr(": 合成するファイルがありません（「ファイル読み込み」のライトに指定します）"));
    if (align == "stars") {
        bool any = false;
        for (auto* f : s.use) any |= f->reg.valid;
        if (!any) {
            ctx.warn(std::string(what) + tr(": 「位置合わせ（星）」の結果がないため位置合わせせずに合成します"));
            align = "none";
        } else {
            std::vector<FrameRef*> ok;
            for (auto* f : s.use)
                if (f->reg.valid) ok.push_back(f);
            s.use = ok;
        }
    }
    s.align = align;
    s.ref = (align == "stars" && ctx.referenceFrame >= 0 && lights[size_t(ctx.referenceFrame)].enabled)
                ? &lights[size_t(ctx.referenceFrame)] : s.use.front();
    s.refImg = std::make_shared<Image>(*ctx.loadFrame(*s.ref));
    s.W = s.refImg->width;
    s.H = s.refImg->height;
    s.C = s.refImg->channels;
    s.cfa = s.refImg->cfa;
    return s;
}

// reference -> frame transform of one frame
Transform2D frameTransform(const ComposeSet& s, FrameRef& f, const Image& img, ProcessContext& ctx) {
    if (s.align == "stars") return f.reg.valid ? f.reg.refToFrame : Transform2D();
    if (s.align == "shift" && &f != s.ref) {
        double dx = 0, dy = 0;
        if (!estimateShift(*s.refImg, img, dx, dy)) {
            ctx.warn(tr("位置合わせ: ") + f.displayName() + tr(" のずれを求められませんでした（そのまま合成します）"));
            return Transform2D();
        }
        return translation(dx, dy);
    }
    return Transform2D();
}

// Loads every frame (in parallel), aligns it to the reference and calls fn(k, image).
// fn may be called from several threads at the same time.
template <class F>
void forEachAligned(ProcessContext& ctx, ComposeSet& s, const std::string& label, F&& fn) {
    auto& lights = ctx.list(FrameRole::Light);
    std::vector<char> saved(lights.size());
    std::vector<int> order(lights.size(), -1);
    for (size_t i = 0; i < lights.size(); ++i) saved[i] = lights[i].enabled;
    for (size_t i = 0; i < lights.size(); ++i) lights[i].enabled = 0;
    for (size_t k = 0; k < s.use.size(); ++k) {
        const size_t i = size_t(s.use[k] - lights.data());
        lights[i].enabled = 1;
        order[i] = int(k);
    }
    const WarpKernel kernel = s.cfa != CFAPattern::None ? WarpKernel::CFADemosaic : WarpKernel::Bicubic;
    try {
        ctx.loadFramesParallel(lights, [&](int, FrameRef& f, ImagePtr img) {
            if (img->width != s.W || img->height != s.H || img->channels != s.C)
                throw ProcessError(f.displayName() + tr(": 画像の大きさ・形式が基準のファイルと違います"));
            const Transform2D t = frameTransform(s, f, *img, ctx);
            ImagePtr use = img;
            if (!t.isIdentity()) use = std::make_shared<Image>(warpImage(*img, t, s.W, s.H, kernel));
            else if (img.use_count() > 1 || img == f.cached) use = std::make_shared<Image>(*img);
            fn(order[size_t(&f - lights.data())], *use);
            ctx.releaseFrameCache(f);
        }, label);
    } catch (...) {
        for (size_t i = 0; i < lights.size(); ++i) lights[i].enabled = saved[i];
        throw;
    }
    for (size_t i = 0; i < lights.size(); ++i) lights[i].enabled = saved[i];
}

// luminance at full size (Bayer: the 2x2 cell average for each of its pixels)
std::vector<float> lumaPlane(const Image& img) {
    if (img.isCFA()) {
        std::vector<float> L(img.planeSize());
        for (int y = 0; y + 1 < img.height; y += 2)
            for (int x = 0; x + 1 < img.width; x += 2) {
                const float v = 0.25f * (img.at(x, y) + img.at(x + 1, y) + img.at(x, y + 1) + img.at(x + 1, y + 1));
                L[size_t(y) * img.width + x] = L[size_t(y) * img.width + x + 1] = v;
                L[size_t(y + 1) * img.width + x] = L[size_t(y + 1) * img.width + x + 1] = v;
            }
        return L;
    }
    if (img.channels >= 3) return luminancePlane(img);
    return std::vector<float>(img.plane(0), img.plane(0) + img.planeSize());
}

void finishResult(ProcessContext& ctx, ComposeSet& s, Image out, const std::string& what, const std::string& history) {
    out.meta = s.refImg->meta;
    out.meta.stackCount = int(s.use.size());
    out.meta.imageType = "COMPOSITE";
    out.meta.sourcePath.clear();
    out.meta.history.push_back(history);
    out.meta.displayReferred = s.refImg->meta.displayReferred;
    std::ostringstream os;
    os << what << ": " << s.use.size() << tr(" 枚  ") << out.width << "x" << out.height
       << (out.isCFA() ? std::string(" ") + cfaName(out.cfa) : std::string(out.channels == 3 ? " RGB" : " Mono"));
    ctx.info(os.str());
    ctx.result = std::make_shared<Image>(std::move(out));
    ctx.imageStage = true;
}

std::vector<double> parseWeights(const std::string& text) {
    std::vector<double> w;
    std::string cur;
    for (char c : text + ",") {
        if (c == ',' || c == ' ' || c == '\n' || c == ';') {
            if (!cur.empty()) {
                try { w.push_back(std::stod(cur)); } catch (...) { w.push_back(1.0); }
                cur.clear();
            }
        } else {
            cur += c;
        }
    }
    return w;
}

// ---------------------------------------------------------------------------
// 比較明・比較暗・加算・加算平均・加重平均
// ---------------------------------------------------------------------------
}  // namespace
std::vector<float> composeAreaMask(const ParamSet& params, const Image& like);
namespace {

class BlendCompose : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        const std::string mode = params.get("mode");
        ComposeSet s = gather(ctx, params.get("align"), tr("合成"));
        const size_t n = size_t(s.W) * s.H * s.C;
        const bool minMax = mode == "lighten" || mode == "darken";
        std::vector<float> acc(n, minMax ? (mode == "lighten" ? -std::numeric_limits<float>::infinity()
                                                              : std::numeric_limits<float>::infinity())
                                         : 0.0f);
        std::vector<float> wsum(minMax || mode == "add" ? 0 : n, 0.0f);
        // weights
        std::vector<double> weights(s.use.size(), 1.0);
        if (mode == "weighted") {
            const std::string wm = params.get("weights");
            if (wm == "exposure") {
                for (size_t k = 0; k < s.use.size(); ++k) {
                    const double e = s.use[k]->header.meta.exposure;
                    weights[k] = e > 0 ? e : 1.0;
                }
            } else if (wm == "manual") {
                const std::vector<double> w = parseWeights(params.get("weightList"));
                for (size_t k = 0; k < weights.size() && k < w.size(); ++k) weights[k] = std::max(0.0, w[k]);
            }
        }
        const bool noiseWeights = mode == "weighted" && params.get("weights") == "noise";
        // 合成する範囲（マスク）: outside of it (the landscape) the image comes from the reference
        // file or the average of all files instead of the composite
        const bool useMask = !params.get("areaMask").empty() || !params.get("areaMaskFile").empty();
        const bool outsideMean = useMask && params.get("outside") == "mean";
        std::vector<float> meanAcc(outsideMean ? n : 0, 0.0f), meanCnt(outsideMean ? n : 0, 0.0f);
        std::mutex mu;
        // 加算: the sensor's black level (RAW) is in every frame; it is added only once (the sum keeps
        // the black level of one frame, so that its removal later leaves no pedestal)
        const bool addBlack = mode == "add";
        const float* refBlack = s.refImg->meta.blackLevel;
        forEachAligned(ctx, s, tr("合成"), [&](int k, Image& img) {
            if (addBlack) subtractBlackLevel(img);
            double w = weights[size_t(k)];
            if (noiseWeights) {  // 1 / noise^2 (finest wavelet layer of the luminance)
                std::vector<float> L = lumaPlane(img);
                std::vector<std::vector<float>> layers;
                std::vector<float> res;
                starletDecompose(L.data(), img.width, img.height, 1, layers, res);
                const double sg = starletNoiseSigma(layers[0]);
                w = sg > 0 ? 1.0 / (sg * sg) : 1.0;
            }
            const float wf = static_cast<float>(w);
            std::lock_guard<std::mutex> lock(mu);
            parallelFor(0, s.C * s.H, [&](int row) {
                const size_t a = size_t(row) * s.W, e = a + s.W;
                for (size_t i = a; i < e; ++i) {
                    const float v = img.data[i];
                    if (v != v) continue;
                    if (outsideMean) { meanAcc[i] += v; meanCnt[i] += 1; }
                    if (mode == "lighten") acc[i] = std::max(acc[i], v);
                    else if (mode == "darken") acc[i] = std::min(acc[i], v);
                    else if (mode == "add") acc[i] += v;
                    else { acc[i] += wf * v; wsum[i] += wf; }
                }
            }, 16);
        });
        Image out(s.W, s.H, s.C, s.cfa);
        for (size_t i = 0; i < n; ++i) {
            float v = acc[i];
            if (!wsum.empty()) v = wsum[i] > 0 ? v / wsum[i] : NAN;
            if (std::isinf(v)) v = NAN;
            out.data[i] = v;
        }
        if (addBlack && (refBlack[0] != 0.0f || refBlack[1] != 0.0f || refBlack[2] != 0.0f)) {
            for (int c = 0; c < s.C; ++c)
                for (int y = 0; y < s.H; ++y)
                    for (int x = 0; x < s.W; ++x) {
                        const int g = s.cfa != CFAPattern::None ? cfaColorAt(s.cfa, x, y) : std::min(c, 2);
                        out.at(x, y, c) += refBlack[g];
                    }
        }
        if (useMask) {
            const std::vector<float> m = composeAreaMask(params, *s.refImg);
            const size_t plane = size_t(s.W) * s.H;
            for (int c = 0; c < s.C; ++c)
                for (size_t p = 0; p < plane; ++p) {
                    const size_t i = size_t(c) * plane + p;
                    float fg = outsideMean ? (meanCnt[i] > 0 ? meanAcc[i] / meanCnt[i] : NAN) : s.refImg->data[i];
                    if (outsideMean && addBlack) {  // the frames were summed without their black level
                        const int px = int(p % size_t(s.W)), py = int(p / size_t(s.W));
                        fg += refBlack[s.cfa != CFAPattern::None ? cfaColorAt(s.cfa, px, py) : std::min(c, 2)];
                    }
                    const float v = out.data[i];
                    out.data[i] = v == v ? fg + m[p] * (v - fg) : fg;
                }
            ctx.info(std::string(tr("合成する範囲をマスクで指定（範囲の外は")) + (outsideMean ? tr("全ファイルの平均") : tr("基準のファイル")) + tr("）"));
        }
        static const char* names[][2] = {{"lighten", tr("比較明合成")}, {"darken", tr("比較暗合成")}, {"add", tr("加算合成")},
                                         {"mean", tr("加算平均合成")}, {"weighted", tr("加重平均合成")}};
        std::string name = mode;
        for (auto& p : names)
            if (mode == p[0]) name = p[1];
        finishResult(ctx, s, std::move(out), name, "composite " + mode);
        if (mode == "add") {
            ctx.result->meta.exposure = 0;
            // the sum saturates at N times the light of one frame (above its black level)
            ImageMeta& m = ctx.result->meta;
            const float b = (m.blackLevel[0] + m.blackLevel[1] + m.blackLevel[2]) / 3.0f;
            m.whiteLevel = b + float(s.use.size()) * std::max(1e-6f, m.whiteLevel - b);
        }
        for (auto* f : s.use)
            if (mode == "add") ctx.result->meta.exposure += f->header.meta.exposure;
    }
};

// median / clipped mean over all frames (FrameStack, memory or temporary files)
Image combineAll(ProcessContext& ctx, ComposeSet& s, CombineMethod method, const std::string& label) {
    const size_t frameBytes = s.refImg->byteSize();
    FrameStack stack(s.W, s.H, s.C, s.cfa, ctx.stackBudget(frameBytes), joinPath(ctx.workDir, "compose"));
    stack.reserve(int(s.use.size()));
    stack.setAllowU16(true);
    stack.setHalfFloat(true);
    {
        Progress::SubRange sr(*ctx.progress, 0.0, 0.5);
        forEachAligned(ctx, s, label, [&](int k, Image& img) { stack.put(k, std::make_shared<Image>(std::move(img))); });
    }
    CombineParams cp;
    cp.method = method;
    cp.sigmaLow = 3.0f;
    cp.sigmaHigh = 2.5f;
    Progress::SubRange sr(*ctx.progress, 0.5, 0.95);
    return combineFrameStack(stack, cp, ctx.progress, nullptr, size_t(512) << 20, nullptr);
}

// ---------------------------------------------------------------------------
// 動体除去: 写っている位置が変わるもの（人・車・飛行機・雲）を中央値などで取り除く
// ---------------------------------------------------------------------------
class RemoveMoving : public Component {
public:
    using Component::Component;
    void run(ProcessContext& ctx) override {
        ComposeSet s = gather(ctx, params.get("align"), tr("動体除去"));
        if (s.use.size() < 3) ctx.warn(tr("動体除去: 3枚以上で効果があります（多いほど確実）"));
        const CombineMethod m = params.get("method") == "sigma" ? CombineMethod::SigmaClip : CombineMethod::Median;
        Image out = combineAll(ctx, s, m, tr("動体除去"));
        finishResult(ctx, s, std::move(out), tr("動体除去"), "moving object removal");
    }
};

// ---------------------------------------------------------------------------
// モーション合成: 背景（中央値）に、各フレームで動いている部分を順に重ねる
// ---------------------------------------------------------------------------
class MotionCompose : public Component {
public:
    using Component::Component;
    void run(ProcessContext& ctx) override {
        ComposeSet s = gather(ctx, params.get("align"), tr("モーション合成"));
        Image bg = combineAll(ctx, s, CombineMethod::Median, tr("背景の作成"));
        for (auto& v : bg.data)
            if (v != v) v = 0;
        const std::vector<float> Lbg = lumaPlane(bg);
        Image out = bg;
        const double sens = params.getFloat("sensitivity");
        const double feather = params.getFloat("feather");
        const bool brighter = params.get("order") == "brighter";
        // sequential (the order matters): later frames are put on top
        const WarpKernel kernel = s.cfa != CFAPattern::None ? WarpKernel::CFADemosaic : WarpKernel::Bicubic;
        Progress::SubRange sr(*ctx.progress, 0.5, 1.0);
        for (size_t k = 0; k < s.use.size(); ++k) {
            ctx.progress->throwIfCancelled();
            ctx.progress->report(double(k) / s.use.size(), tr("モーション合成 ") + std::to_string(k + 1) + "/" + std::to_string(s.use.size()));
            FrameRef& f = *s.use[k];
            ImagePtr img = std::make_shared<Image>(*ctx.loadFrame(f));
            const Transform2D t = frameTransform(s, f, *img, ctx);
            if (!t.isIdentity()) img = std::make_shared<Image>(warpImage(*img, t, s.W, s.H, kernel));
            const std::vector<float> L = lumaPlane(*img);
            std::vector<float> diff(L.size());
            for (size_t i = 0; i < L.size(); ++i) diff[i] = L[i] == L[i] ? L[i] - Lbg[i] : 0.0f;
            std::vector<float> ad;
            for (size_t i = 0; i < diff.size(); i += 7) ad.push_back(std::fabs(diff[i]));
            const double noise = std::max(1e-6, 1.4826 * medianInPlace(ad));
            const float t0 = float(sens * noise), t1 = float(2 * sens * noise);
            std::vector<float> m(L.size());
            for (size_t i = 0; i < L.size(); ++i) {
                const float d = brighter ? diff[i] : std::fabs(diff[i]);
                m[i] = d <= t0 ? 0.0f : d >= t1 ? 1.0f : (d - t0) / (t1 - t0);
            }
            if (feather > 0.05) {
                std::vector<float> b(m.size());
                gaussianBlurPlane(m.data(), b.data(), s.W, s.H, feather);
                for (size_t i = 0; i < m.size(); ++i) m[i] = std::min(1.0f, b[i] * 1.5f);
            }
            for (int c = 0; c < s.C; ++c) {
                float* o = out.plane(c);
                const float* p = img->plane(c);
                for (size_t i = 0; i < m.size(); ++i)
                    if (m[i] > 0 && p[i] == p[i]) o[i] += m[i] * (p[i] - o[i]);
            }
            ctx.releaseFrameCache(f);
        }
        finishResult(ctx, s, std::move(out), tr("モーション合成"), "motion composite");
    }
};

// ---------------------------------------------------------------------------
// 被写界深度合成（フォーカススタッキング）: 各画素でピントの合ったフレームを選ぶ
// ---------------------------------------------------------------------------
class FocusStack : public Component {
public:
    using Component::Component;

    // local sharpness: squared Laplacian, smoothed
    static std::vector<float> focusMeasure(const Image& img, double radius) {
        const std::vector<float> L = lumaPlane(img);
        const int w = img.width, h = img.height;
        const int st = img.isCFA() ? 2 : 1;  // Bayer: neighbouring cells
        std::vector<float> lap(L.size(), 0.0f), out(L.size());
        parallelFor(st, h - st, [&](int y) {
            for (int x = st; x < w - st; ++x) {
                const size_t i = size_t(y) * w + x;
                const float v = 4 * L[i] - L[i - st] - L[i + st] - L[i - size_t(st) * w] - L[i + size_t(st) * w];
                lap[i] = v == v ? v * v : 0.0f;
            }
        }, 16);
        gaussianBlurPlane(lap.data(), out.data(), w, h, radius);
        return out;
    }

    void run(ProcessContext& ctx) override {
        ComposeSet s = gather(ctx, params.get("align"), tr("被写界深度合成"));
        const double radius = params.getFloat("detail");
        const double smooth = params.getFloat("smooth");
        const double power = params.getFloat("sharpness");
        // scale of the measure from the reference frame (so that weights stay in float range)
        double mref;
        {
            std::vector<float> m = focusMeasure(*s.refImg, radius);
            std::vector<float> smp;
            for (size_t i = 0; i < m.size(); i += 13) smp.push_back(m[i]);
            std::nth_element(smp.begin(), smp.begin() + long(smp.size() * 0.9), smp.end());
            mref = std::max(1e-12, double(smp[size_t(smp.size() * 0.9)]));
        }
        const size_t n = size_t(s.W) * s.H;
        std::vector<float> acc(n * s.C, 0.0f), wsum(n, 0.0f), plain(n * s.C, 0.0f), cnt(n, 0.0f);
        std::mutex mu;
        forEachAligned(ctx, s, tr("被写界深度合成"), [&](int, Image& img) {
            std::vector<float> m = focusMeasure(img, radius), w(n), ws(n);
            for (size_t i = 0; i < n; ++i)
                w[i] = static_cast<float>(std::pow(std::min(1e6, double(m[i]) / mref) + 1e-6, power));
            if (smooth > 0.05) gaussianBlurPlane(w.data(), ws.data(), s.W, s.H, smooth);
            else ws = w;
            std::lock_guard<std::mutex> lock(mu);
            for (int c = 0; c < s.C; ++c) {
                const float* p = img.plane(c);
                float* a = acc.data() + size_t(c) * n;
                float* pl = plain.data() + size_t(c) * n;
                for (size_t i = 0; i < n; ++i)
                    if (p[i] == p[i]) { a[i] += ws[i] * p[i]; pl[i] += p[i]; }
            }
            for (size_t i = 0; i < n; ++i) {
                if (img.plane(0)[i] == img.plane(0)[i]) { wsum[i] += ws[i]; cnt[i] += 1; }
            }
        });
        Image out(s.W, s.H, s.C, s.cfa);
        for (int c = 0; c < s.C; ++c)
            for (size_t i = 0; i < n; ++i) {
                const size_t j = size_t(c) * n + i;
                out.data[j] = wsum[i] > 1e-30f ? acc[j] / wsum[i] : (cnt[i] > 0 ? plain[j] / cnt[i] : NAN);
            }
        finishResult(ctx, s, std::move(out), tr("被写界深度合成"), "focus stacking");
    }
};

// ---------------------------------------------------------------------------
// 超解像合成（ドリズル）: わずかにずれた多数のフレームを細かい格子に落とし込む。
// ベイヤー画像は色ごとに落とし込み、補間なしで RGB にする（ベイヤー・ドリズル）
// ---------------------------------------------------------------------------
class SuperResolution : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        std::string align = params.get("align");
        if (align == "none") align = "shift";
        ComposeSet s = gather(ctx, align, tr("超解像合成"));
        if (s.use.size() < 4) ctx.warn(tr("超解像合成: 少しずつずれたフレームが多いほど細部が出ます（4枚以上を推奨）"));
        const double scale = std::max(1.0, params.getFloat("scale"));
        const double pf = std::min(1.0, std::max(0.1, params.getFloat("pixfrac")));
        // area of the reference frame to compose
        double frac = 1.0;
        const std::string area = params.get("area");
        if (area == "center50") frac = 0.5;
        else if (area == "center25") frac = 0.25;
        const double rx0 = s.W * (1 - frac) / 2, ry0 = s.H * (1 - frac) / 2;
        const int Wo = int(std::lround(s.W * frac * scale)), Ho = int(std::lround(s.H * frac * scale));
        const bool bayer = s.cfa != CFAPattern::None;
        const int Co = bayer ? 3 : s.C;
        const int Cw = bayer ? 3 : 1;  // weight planes
        const size_t no = size_t(Wo) * Ho;
        const size_t need = no * (Co + Cw) * sizeof(float) + s.refImg->byteSize() * 2;
        if (need > ctx.memoryBudget)
            throw ProcessError(tr("超解像合成: 必要なメモリ（") + std::to_string(need >> 20) + tr(" MB）が上限（") +
                               std::to_string(ctx.memoryBudget >> 20) + tr(" MB）を超えます。範囲を中央に絞るか倍率を下げてください"));
        std::vector<float> val(no * Co, 0.0f), wt(no * Cw, 0.0f);
        std::mutex mu;
        const double hs = 0.5 / scale, hd = 0.5 * pf;  // half sizes: output pixel / drop (frame pixels)
        auto& lights = ctx.list(FrameRole::Light);
        std::vector<char> saved(lights.size());
        for (size_t i = 0; i < lights.size(); ++i) { saved[i] = lights[i].enabled; lights[i].enabled = 0; }
        for (auto* f : s.use) f->enabled = 1;
        try {
            ctx.loadFramesParallel(lights, [&](int, FrameRef& f, ImagePtr img) {
                if (img->width != s.W || img->height != s.H || img->channels != s.C)
                    throw ProcessError(f.displayName() + tr(": 画像の大きさ・形式が基準のファイルと違います"));
                const Transform2D t = frameTransform(s, f, *img, ctx);
                const double ts = std::max(0.2, t.scale());
                std::lock_guard<std::mutex> lock(mu);
                parallelFor(0, Ho, [&](int oy) {
                    for (int ox = 0; ox < Wo; ++ox) {
                        // centre of the output pixel in reference / frame coordinates
                        const double xr = rx0 + (ox + 0.5) / scale - 0.5, yr = ry0 + (oy + 0.5) / scale - 0.5;
                        double u, v;
                        t.apply(xr, yr, u, v);
                        const double h = hs * ts;
                        const int i0 = int(std::floor(u - h - hd + 0.5)), i1 = int(std::floor(u + h + hd + 0.5));
                        const int j0 = int(std::floor(v - h - hd + 0.5)), j1 = int(std::floor(v + h + hd + 0.5));
                        for (int j = std::max(0, j0); j <= std::min(s.H - 1, j1); ++j) {
                            const double oyv = std::min(v + h, j + hd) - std::max(v - h, j - hd);
                            if (oyv <= 0) continue;
                            for (int i = std::max(0, i0); i <= std::min(s.W - 1, i1); ++i) {
                                const double oxv = std::min(u + h, i + hd) - std::max(u - h, i - hd);
                                if (oxv <= 0) continue;
                                const float a = static_cast<float>(oxv * oyv);
                                const size_t o = size_t(oy) * Wo + ox;
                                if (bayer) {
                                    const int c = cfaColorAt(s.cfa, i, j);
                                    const float pv = img->at(i, j);
                                    if (pv != pv) continue;
                                    val[size_t(c) * no + o] += a * pv;
                                    wt[size_t(c) * no + o] += a;
                                } else {
                                    if (img->at(i, j, 0) != img->at(i, j, 0)) continue;
                                    for (int c = 0; c < s.C; ++c) val[size_t(c) * no + o] += a * img->at(i, j, c);
                                    wt[o] += a;
                                }
                            }
                        }
                    }
                }, 4);
                ctx.releaseFrameCache(f);
            }, tr("超解像合成"));
        } catch (...) {
            for (size_t i = 0; i < lights.size(); ++i) lights[i].enabled = saved[i];
            throw;
        }
        for (size_t i = 0; i < lights.size(); ++i) lights[i].enabled = saved[i];

        Image out(Wo, Ho, Co);
        size_t holes = 0;
        for (int c = 0; c < Co; ++c) {
            const float* w = wt.data() + size_t(bayer ? c : 0) * no;
            float* o = out.plane(c);
            for (size_t i = 0; i < no; ++i) {
                o[i] = w[i] > 1e-6f ? val[size_t(c) * no + i] / w[i] : NAN;
                if (o[i] != o[i]) ++holes;
            }
            // fill pixels that no drop reached from their neighbours
            for (int pass = 0; pass < 8; ++pass) {
                bool any = false;
                std::vector<float> cur(o, o + no);
                for (int y = 0; y < Ho; ++y)
                    for (int x = 0; x < Wo; ++x) {
                        const size_t i = size_t(y) * Wo + x;
                        if (cur[i] == cur[i]) continue;
                        double sum = 0;
                        int k = 0;
                        for (int dy = -1; dy <= 1; ++dy)
                            for (int dx = -1; dx <= 1; ++dx) {
                                const int xx = x + dx, yy = y + dy;
                                if (xx < 0 || yy < 0 || xx >= Wo || yy >= Ho) continue;
                                const float q = cur[size_t(yy) * Wo + xx];
                                if (q == q) { sum += q; ++k; }
                            }
                        if (k > 0) { o[i] = float(sum / k); any = true; }
                    }
                if (!any) break;
            }
        }
        std::ostringstream os;
        os << tr("超解像合成: 倍率 ") << scale << tr("  ドロップ ") << pf << (bayer ? tr("  ベイヤー・ドリズル（色ごと）") : "");
        if (holes) os << tr("  穴埋め ") << holes << tr(" 画素");
        ctx.info(os.str());
        finishResult(ctx, s, std::move(out), tr("超解像合成"), "super resolution (drizzle) x" + std::to_string(scale));
    }
};

}  // namespace

// mask of the area to compose (1 = composite, 0 = keep the landscape), frame size of `like`
std::vector<float> composeAreaMask(const ParamSet& params, const Image& like) {
    const std::string file = params.get("areaMaskFile");
    const size_t n = like.planeSize();
    if (!file.empty()) {
        std::string err;
        ImagePtr m = loadImage(file, err);
        if (!m) throw ProcessError(tr("マスク画像を読み込めません: ") + err);
        std::vector<float> out(n);
        float mx = 0;
        for (float v : m->data) if (v == v) mx = std::max(mx, v);
        const float k = mx > 1.0f ? 1.0f / mx : 1.0f;
        for (int y = 0; y < like.height; ++y)
            for (int x = 0; x < like.width; ++x) {
                const int sx = std::min(m->width - 1, int((x + 0.5) * m->width / like.width));
                const int sy = std::min(m->height - 1, int((y + 0.5) * m->height / like.height));
                double v = 0;
                const int ch = std::min(m->channels, 3);
                for (int c = 0; c < ch; ++c) v += m->at(sx, sy, c);
                out[size_t(y) * like.width + x] = std::min(1.0f, std::max(0.0f, float(v / ch) * k));
            }
        return out;
    }
    auto img = renderShapeMaskJson(like, params.get("areaMask"));
    return std::vector<float>(img->plane(0), img->plane(0) + img->planeSize());
}

void registerComposeComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "compose.blend";
        i.name = tr("比較明・比較暗・加算・平均合成");
        i.category = ASTRO_TR_KEY("合成");
        i.description = tr("「ファイル読み込み」のファイルを1枚に合成します。比較明（星の軌跡・花火）、比較暗、加算、"
                        "加算平均、加重平均（露出時間・ノイズ・指定の重み）から選べます。");
        i.params = {
            paramEnum("mode", tr("合成方法"),
                      {{"lighten", tr("比較明（明るい方）")}, {"darken", tr("比較暗（暗い方）")}, {"add", tr("加算")},
                       {"mean", tr("加算平均")}, {"weighted", tr("加重平均")}},
                      "lighten"),
            paramEnum("weights", tr("重み（加重平均）"),
                      {{"exposure", tr("露出時間")}, {"noise", tr("ノイズの少なさ（1/σ²）")}, {"manual", tr("指定")}}, "exposure"),
            paramString("weightList", tr("重みの指定（ファイル順、カンマ区切り）"), "1,1,1"),
            alignParam(),
            paramString("areaMask", tr("合成する範囲（マスク：調整画面の合成で描画）"), "",
                        tr("空・星の部分だけを合成し、地上（景色）は重ねないときに指定します")),
            paramFile("areaMaskFile", tr("合成する範囲のマスク画像（白 = 合成する）")),
            paramEnum("outside", tr("範囲の外（景色）"), {{"ref", tr("基準のファイル（最初のファイル）")}, {"mean", tr("全ファイルの平均（ノイズが少ない）")}},
                      "mean"),
        };
        registerComponent<BlendCompose>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "compose.remove_moving";
        i.name = tr("動体除去");
        i.category = ASTRO_TR_KEY("合成");
        i.description = tr("同じ場所を撮った複数のファイルから、場所が変わるもの（人・車・飛行機・雲）を取り除いた1枚を作ります。");
        i.params = {
            paramEnum("method", tr("方法"), {{"median", tr("中央値")}, {"sigma", tr("外れ値を除いた平均（ノイズが少ない）")}}, "median"),
            alignParam(),
        };
        registerComponent<RemoveMoving>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "compose.motion";
        i.name = tr("モーション合成");
        i.category = ASTRO_TR_KEY("合成");
        i.description = tr("背景（中央値）に、各ファイルで動いている部分を順に重ねて、動きの連続写真を1枚にします。");
        i.params = {
            paramFloat("sensitivity", tr("動きの検出しきい値（ノイズの倍数）"), 6.0, 1.0, 50.0),
            paramFloat("feather", tr("境界のぼかし (px)"), 2.0, 0.0, 20.0),
            paramEnum("order", tr("重ね方"), {{"later", tr("後のファイルを上に")}, {"brighter", tr("背景より明るい部分だけ（光跡など）")}}, "later"),
            alignParam(),
        };
        registerComponent<MotionCompose>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "compose.focus";
        i.name = tr("被写界深度合成（フォーカススタッキング）");
        i.category = ASTRO_TR_KEY("合成");
        i.description = tr("ピント位置を変えて撮った複数のファイルから、場所ごとにピントの合った部分を選んで1枚にします。");
        i.params = {
            paramFloat("detail", tr("ピントを測る範囲 (px)"), 3.0, 0.5, 20.0),
            paramFloat("smooth", tr("切り替えのなめらかさ (px)"), 6.0, 0.0, 50.0),
            paramFloat("sharpness", tr("選び方の鋭さ"), 4.0, 1.0, 12.0, tr("大きいほど最もピントの合ったファイルだけを使います")),
            alignParam("shift"),
        };
        registerComponent<FocusStack>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "compose.superres";
        i.name = tr("超解像合成（ドリズル）");
        i.category = ASTRO_TR_KEY("合成");
        i.description = tr("少しずつずれて撮れた多数のファイル（ディザリング・手持ち連写）を細かい格子に落とし込み、"
                        "元より高い解像度の1枚を作ります。ベイヤー画像は色ごとに落とし込むので補間（デベイヤー）が不要です。");
        i.params = {
            paramFloat("scale", tr("倍率"), 2.0, 1.0, 4.0),
            paramFloat("pixfrac", tr("ドロップの大きさ（画素比）"), 0.7, 0.1, 1.0, tr("小さいほどシャープ。枚数が少ないと穴があきます")),
            paramEnum("area", tr("範囲"), {{"full", tr("全体")}, {"center50", tr("中央 50%")}, {"center25", tr("中央 25%")}}, "full"),
            paramEnum("align", tr("位置合わせ"),
                      {{"stars", tr("「位置合わせ（星）」の結果を使う")}, {"shift", tr("平行移動を自動で求める（風景・マクロ）")}}, "stars"),
        };
        registerComponent<SuperResolution>(r, i);
    }
}

}  // namespace astro
