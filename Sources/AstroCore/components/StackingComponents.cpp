// Step 3: star registration and stacking (composite)
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>

#include "algo/Combine.hpp"
#include "algo/FrameStack.hpp"
#include "algo/Registration.hpp"
#include "algo/StarDetect.hpp"
#include "algo/Warp.hpp"
#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

std::string fx(double v, int prec) {
    std::ostringstream os;
    os << std::fixed << std::setprecision(prec) << v;
    return os.str();
}

// ---------------------------------------------------------------------------
// 位置合わせ（星）
// ---------------------------------------------------------------------------
class RegisterStars : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        auto& lights = ctx.list(FrameRole::Light);
        if (lights.empty()) { ctx.warn(tr("位置合わせするライトフレームがありません")); return; }

        StarDetectParams sp;
        sp.sigma = params.getFloat("sigma");
        sp.maxStars = params.getInt("maxStars");
        const std::string m = params.get("model");
        const TransformModel model = m == "similarity" ? TransformModel::Similarity
                                   : m == "affine" ? TransformModel::Affine
                                                   : TransformModel::Rigid;
        const double tol = params.getFloat("tolerance");

        std::vector<StarField> fields(lights.size());
        {
            Progress::SubRange sr(*ctx.progress, 0.0, 0.7);
            ctx.loadFramesParallel(lights, [&](int, FrameRef& f, ImagePtr img) {
                const size_t idx = static_cast<size_t>(&f - lights.data());
                StarField sf = detectStars(*img, sp);
                f.quality.stars = static_cast<int>(sf.stars.size());
                f.quality.fwhm = sf.medianFwhm;
                f.quality.roundness = sf.medianRoundness;
                f.quality.background = sf.background;
                f.quality.noise = sf.noise;
                fields[idx] = std::move(sf);
            }, tr("星の検出"));
        }

        // ---- reference frame
        std::vector<int> idx;
        for (size_t i = 0; i < lights.size(); ++i)
            if (lights[i].enabled) idx.push_back(static_cast<int>(i));
        int ref = -1;
        if (params.get("reference") == "first") {
            ref = idx.empty() ? -1 : idx.front();
        } else {
            int maxStars = 0;
            for (int i : idx) maxStars = std::max(maxStars, lights[i].quality.stars);
            for (int i : idx) {
                const auto& q = lights[i].quality;
                if (q.stars < 0.7 * maxStars || q.stars < 3) continue;
                if (ref < 0 || q.fwhm < lights[ref].quality.fwhm) ref = i;
            }
        }
        if (ref < 0 || lights[ref].quality.stars < 3)
            throw ProcessError(tr("基準フレームに星が見つかりません（検出しきい値を下げてください）"));
        ctx.referenceFrame = ref;

        // ---- match every frame to the reference
        std::vector<std::string> failure(lights.size());
        {
            Progress::SubRange sr(*ctx.progress, 0.7, 0.95);
            std::atomic<int> done{0};
            parallelFor(0, static_cast<int>(idx.size()), [&](int k) {
                const int i = idx[k];
                FrameRef& f = lights[i];
                f.reg = FrameRegistration();
                if (i == ref) {
                    f.reg.valid = true;
                    f.reg.inliers = f.quality.stars;
                } else {
                    MatchResult r = matchStars(fields[ref], fields[i], model, tol);
                    f.reg.valid = r.ok;
                    f.reg.refToFrame = r.transform;
                    f.reg.inliers = r.inliers;
                    f.reg.rms = r.rms;
                    if (!r.ok) failure[i] = r.message;
                }
                const int d = ++done;
                if (d % 8 == 0) ctx.progress->report(double(d) / idx.size(), tr("位置合わせ ") + std::to_string(d) + "/" +
                                                                               std::to_string(idx.size()));
            });
        }

        // ---- quality filters
        int failed = 0, excluded = 0;
        std::vector<std::string> status(lights.size());
        const double minRatio = params.getFloat("minStarRatio") / 100.0;
        for (int i : idx) {
            FrameRef& f = lights[i];
            if (!f.reg.valid) {
                f.enabled = false;
                status[i] = tr("失敗: ") + failure[i];
                ctx.warn(tr("位置合わせできません: ") + f.displayName() + tr("（") + failure[i] + tr("）"));
                ++failed;
            } else if (f.quality.stars < minRatio * lights[ref].quality.stars) {
                f.enabled = false;
                status[i] = tr("除外: 星が少ない（雲・結露など）");
                ctx.warn(tr("星が少ないため除外: ") + f.displayName() + tr("（") + std::to_string(f.quality.stars) + tr(" 個）"));
                ++excluded;
            }
        }
        const double worstPct = params.getFloat("rejectWorstFwhm");
        if (worstPct > 0) {
            std::vector<int> ok;
            for (int i : idx)
                if (lights[i].enabled && i != ref) ok.push_back(i);
            std::sort(ok.begin(), ok.end(), [&](int a, int b) { return lights[a].quality.fwhm > lights[b].quality.fwhm; });
            const size_t drop = static_cast<size_t>(std::floor(ok.size() * worstPct / 100.0));
            for (size_t k = 0; k < drop; ++k) {
                lights[ok[k]].enabled = false;
                status[ok[k]] = tr("除外: 星像が大きい（FWHM ") + fx(lights[ok[k]].quality.fwhm, 2) + tr("）");
                ++excluded;
            }
        }

        int good = 0;
        double maxRot = 0, maxShift = 0;
        const FrameRef& rf = lights[ref];
        const double cx = rf.header.width / 2.0, cy = rf.header.height / 2.0;
        for (int i : idx)
            if (lights[i].enabled && lights[i].reg.valid) {
                ++good;
                double u, v;
                lights[i].reg.refToFrame.apply(cx, cy, u, v);
                maxShift = std::max(maxShift, std::hypot(u - cx, v - cy));
                maxRot = std::max(maxRot, std::fabs(lights[i].reg.refToFrame.rotationDeg()));
            }
        ctx.info(tr("基準フレーム: ") + rf.displayName() + tr("（星 ") + std::to_string(rf.quality.stars) + tr(" 個、FWHM ") +
                 fx(rf.quality.fwhm, 2) + tr(" px）"));
        ctx.info(tr("位置合わせ: ") + std::to_string(good) + tr(" 枚成功") +
                 (failed ? tr("  失敗 ") + std::to_string(failed) + tr(" 枚") : std::string()) +
                 (excluded ? tr("  除外 ") + std::to_string(excluded) + tr(" 枚") : std::string()) + tr("  最大回転 ") +
                 fx(maxRot, 2) + tr("°  最大移動 ") + fx(maxShift, 1) + " px");

        if (params.getBool("report") && !ctx.outputDir.empty()) writeReport(ctx, lights, idx, ref, status);
    }

    void plannedOutputs(const std::vector<std::string>&, std::vector<std::string>& out) const override {
        if (params.getBool("report")) out.push_back("registration.csv");
    }

private:
    void writeReport(ProcessContext& ctx, std::vector<FrameRef>& lights, const std::vector<int>& idx, int ref,
                     const std::vector<std::string>& status) {
        const std::string path = ctx.outputPath("registration.csv", false);
        std::unique_ptr<FILE, int (*)(FILE*)> f(openFile(path, "wb"), &std::fclose);
        if (!f) { ctx.warn(tr("レポートを書けません: ") + path); return; }
        std::fputs("\xEF\xBB\xBF", f.get());  // UTF-8 BOM (Excel)
        std::fputs("file,used,stars,fwhm_px,roundness,background,noise,rotation_deg,dx_px,dy_px,scale,matched,rms_px,status\n", f.get());
        const double cx = lights[ref].header.width / 2.0, cy = lights[ref].header.height / 2.0;
        for (int i : idx) {
            const FrameRef& fr = lights[i];
            double u = cx, v = cy;
            fr.reg.refToFrame.apply(cx, cy, u, v);
            std::ostringstream os;
            os << '"' << fr.displayName() << "\"," << (fr.enabled ? 1 : 0) << ',' << fr.quality.stars << ','
               << fx(fr.quality.fwhm, 3) << ',' << fx(fr.quality.roundness, 3) << ',' << fx(fr.quality.background * 65535, 1)
               << ',' << fx(fr.quality.noise * 65535, 2) << ',' << fx(fr.reg.refToFrame.rotationDeg(), 4) << ','
               << fx(u - cx, 3) << ',' << fx(v - cy, 3) << ',' << fx(fr.reg.refToFrame.scale(), 6) << ','
               << fr.reg.inliers << ',' << fx(fr.reg.rms, 3) << ",\""
               << (i == ref ? std::string(tr("基準")) : (status[i].empty() ? std::string("OK") : status[i])) << "\"\n";
            std::fputs(os.str().c_str(), f.get());
        }
        ctx.info(tr("位置合わせの結果: ") + path);
    }
};

// ---------------------------------------------------------------------------
// スタック（コンポジット）
// ---------------------------------------------------------------------------
struct Rect { int x0, y0, x1, y1; };

// Largest-ish axis aligned rectangle where every pixel is covered by all frames
Rect commonArea(const std::vector<uint16_t>& cov, int W, int H, int need) {
    Rect r{0, 0, W, H};
    std::vector<int> badRow(H, 0), badCol(W, 0);
    auto bad = [&](int x, int y) { return cov[static_cast<size_t>(y) * W + x] < need; };
    long total = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            if (bad(x, y)) { ++badRow[y]; ++badCol[x]; ++total; }
    while (total > 0 && r.x1 - r.x0 > 2 && r.y1 - r.y0 > 2) {
        const int top = badRow[r.y0], bottom = badRow[r.y1 - 1], left = badCol[r.x0], right = badCol[r.x1 - 1];
        // remove the edge with the largest fraction of uncovered pixels
        const double ft = double(top) / (r.x1 - r.x0), fb = double(bottom) / (r.x1 - r.x0);
        const double fl = double(left) / (r.y1 - r.y0), fr = double(right) / (r.y1 - r.y0);
        const double mx = std::max(std::max(ft, fb), std::max(fl, fr));
        if (mx == ft || mx == fb) {
            const int y = (mx == ft) ? r.y0++ : --r.y1;
            for (int x = r.x0; x < r.x1; ++x)
                if (bad(x, y)) { --badCol[x]; --total; }
        } else {
            const int x = (mx == fl) ? r.x0++ : --r.x1;
            for (int y = r.y0; y < r.y1; ++y)
                if (bad(x, y)) { --badRow[y]; --total; }
        }
    }
    return r;
}

class StackIntegrate : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        auto& lights = ctx.list(FrameRole::Light);
        std::vector<FrameRef*> use;
        bool anyReg = false;
        for (auto& f : lights) anyReg |= f.reg.valid;
        for (auto& f : lights)
            if (f.enabled && (f.reg.valid || !anyReg)) use.push_back(&f);
        if (use.empty()) throw ProcessError(tr("スタックするライトフレームがありません"));
        if (!anyReg) ctx.warn(tr("位置合わせの結果がないため、位置合わせせずに重ねます（「位置合わせ」を前に追加してください）"));
        const int n = static_cast<int>(use.size());

        // reference geometry = the reference frame as it is now (after per-frame transforms)
        FrameRef& refFrame = (ctx.referenceFrame >= 0 && lights[ctx.referenceFrame].enabled)
                                 ? lights[ctx.referenceFrame] : *use.front();
        ImagePtr refImg = ctx.loadFrame(refFrame);
        const int W = refImg->width, H = refImg->height, C = refImg->channels;
        const CFAPattern cfa = refImg->cfa;
        const size_t frameBytes = refImg->byteSize();

        const std::string k = params.get("kernel");
        const std::string kb = params.get("bayerKernel");
        const WarpKernel kernel = refImg->isCFA() ? (kb == "samecolor" ? WarpKernel::CFA : WarpKernel::CFADemosaic)
                                : k == "bilinear" ? WarpKernel::Bilinear
                                                  : WarpKernel::Bicubic;
        size_t decodedBytes = 0;
        for (auto* f : use)
            if (f->decoded) decodedBytes += f->decoded->size() * sizeof(uint16_t);
        const size_t budget = ctx.stackBudget(frameBytes) + decodedBytes;  // decode caches are released while stacking

        FrameStack stack(W, H, C, cfa, budget, joinPath(ctx.workDir, "stack_lights"));
        stack.reserve(n);
        stack.setAllowU16(true);
        stack.setHalfFloat(params.get("precision") != "float32");
        const std::string norm = params.get("normalization");
        CombineParams cp = combineParams(n);
        cp.normalization = norm == "additive" ? CombineNormalization::Additive
                         : norm == "multiplicative" ? CombineNormalization::Multiplicative
                                                    : CombineNormalization::None;
        stack.setComputeMedians(cp.normalization != CombineNormalization::None);

        // dense index of each used frame
        std::vector<int> slotOf(lights.size(), -1);
        for (int i = 0; i < n; ++i) slotOf[static_cast<size_t>(use[i] - lights.data())] = i;
        refImg.reset();

        {
            Progress::SubRange sr(*ctx.progress, 0.0, 0.5);
            // temporarily disable frames that are not stacked so that the parallel loader skips them
            std::vector<char> saved(lights.size());
            for (size_t i = 0; i < lights.size(); ++i) {
                saved[i] = lights[i].enabled;
                lights[i].enabled = slotOf[i] >= 0;
            }
            try {
                ctx.loadFramesParallel(lights, [&](int, FrameRef& f, ImagePtr img) {
                    const int slot = slotOf[static_cast<size_t>(&f - lights.data())];
                    Transform2D t = f.reg.valid ? f.reg.refToFrame : Transform2D();
                    ImagePtr warped = std::make_shared<Image>(warpImage(*img, t, W, H, kernel));
                    img.reset();
                    stack.put(slot, std::move(warped));
                    ctx.releaseFrameCache(f);
                }, tr("位置合わせ・重ね合わせ"));
            } catch (...) {
                for (size_t i = 0; i < lights.size(); ++i) lights[i].enabled = saved[i];
                throw;
            }
            for (size_t i = 0; i < lights.size(); ++i) lights[i].enabled = saved[i];
        }

        const int mem = n - stack.countOf(FrameStack::Kind::DiskF16) - stack.countOf(FrameStack::Kind::DiskF32) -
                        stack.countOf(FrameStack::Kind::DiskU16);
        {
            std::ostringstream os;
            os << "  " << n << tr(" 枚: メモリ ") << mem << tr(" 枚 (") << (stack.memoryUsed() >> 20) << " MB)";
            if (mem < n) os << tr("  一時ファイル ") << (n - mem) << tr(" 枚 (") << (stack.diskBytes() >> 20) << " MB)";
            os << (stack.countOf(FrameStack::Kind::MemF16) + stack.countOf(FrameStack::Kind::DiskF16) ? tr("  半精度保持") : "");
            ctx.info(os.str());
        }

        CombineReport rep;
        std::vector<uint16_t> coverage;
        Image out;
        {
            Progress::SubRange sr(*ctx.progress, 0.5, 0.97);
            out = combineFrameStack(stack, cp, ctx.progress, &rep, size_t(512) << 20, &coverage);
        }

        // ---- crop to the area covered by all frames
        std::string cropInfo;
        if (params.get("crop") == "common" && n > 1) {
            std::vector<uint16_t> cov0(coverage.begin(), coverage.begin() + static_cast<size_t>(W) * H);
            Rect r = commonArea(cov0, W, H, n);
            if (out.isCFA()) {  // keep the Bayer pattern
                if (r.x0 & 1) ++r.x0;
                if (r.y0 & 1) ++r.y0;
            }
            if (r.x1 - r.x0 < W / 4 || r.y1 - r.y0 < H / 4) {
                ctx.warn(tr("全フレームが重なる範囲が狭いため切り抜きません"));
            } else if (r.x0 > 0 || r.y0 > 0 || r.x1 < W || r.y1 < H) {
                Image c(r.x1 - r.x0, r.y1 - r.y0, out.channels, out.cfa);
                c.meta = out.meta;
                for (int ch = 0; ch < out.channels; ++ch)
                    for (int y = r.y0; y < r.y1; ++y)
                        std::copy(out.row(y, ch) + r.x0, out.row(y, ch) + r.x1, c.row(y - r.y0, ch));
                cropInfo = tr("  切り抜き (") + std::to_string(r.x0) + "," + std::to_string(r.y0) + ") " +
                           std::to_string(c.width) + "x" + std::to_string(c.height);
                out = std::move(c);
            }
        }

        out.meta.stackCount = n;
        out.meta.imageType = "STACK";
        out.meta.sourcePath.clear();
        out.meta.exposure = 0;
        for (auto* f : use) out.meta.exposure += f->header.meta.exposure;
        out.meta.history.push_back("stacked " + std::to_string(n) + " frames, " + params.get("method") + ", " + norm);
        std::ostringstream os;
        os << tr("スタック完了: ") << n << tr(" 枚  ") << out.width << "x" << out.height
           << (out.isCFA() ? std::string(" ") + cfaName(out.cfa) : std::string(out.channels == 3 ? " RGB" : " Mono"));
        if (rep.samples) os << tr("  除外 ") << fx(100.0 * (rep.rejectedLow + rep.rejectedHigh) / rep.samples, 2) << "%";
        os << cropInfo << tr("  総露出 ") << fx(out.meta.exposure / 60.0, 1) << tr(" 分");
        ctx.info(os.str());
        ctx.result = std::make_shared<Image>(std::move(out));
        ctx.imageStage = true;
    }

private:
    CombineParams combineParams(int n) const {
        CombineParams c;
        std::string m = params.get("method");
        if (m == "auto") m = n >= 20 ? "sigma" : "winsorized";
        c.method = m == "average" ? CombineMethod::Average
                 : m == "median" ? CombineMethod::Median
                 : m == "winsorized" ? CombineMethod::WinsorizedSigma
                                     : CombineMethod::SigmaClip;
        c.sigmaLow = static_cast<float>(params.getFloat("sigmaLow"));
        c.sigmaHigh = static_cast<float>(params.getFloat("sigmaHigh"));
        c.maxIterations = params.getInt("iterations");
        return c;
    }
};

}  // namespace

void registerStackingComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "register.stars";
        i.name = tr("位置合わせ（星）");
        i.category = ASTRO_TR_KEY("コンポジット");
        i.description = tr("各フレームの星を検出し、三角形のパターンで基準フレームの星と対応づけて、"
                        "回転・平行移動（必要なら拡大縮小）を求めます。子午線反転（180°回転）にも対応。"
                        "星の数・星像の大きさ（FWHM）で質の悪いフレームを除外できます。");
        i.params = {
            paramEnum("model", tr("変形のモデル"),
                      {{"rigid", tr("回転＋移動（通常）")}, {"similarity", tr("回転＋移動＋拡大縮小")},
                       {"affine", tr("アフィン（歪みを含む）")}},
                      "rigid"),
            paramEnum("reference", tr("基準フレーム"), {{"auto", tr("自動（星像が最も小さいフレーム）")}, {"first", tr("最初のフレーム")}},
                      "auto"),
            paramFloat("sigma", tr("検出しきい値 (σ)"), 5.0, 2.0, 50.0, tr("小さくすると暗い星まで検出します")),
            paramInt("maxStars", tr("使用する星の数（最大）"), 300, 20, 2000),
            paramFloat("tolerance", tr("許容誤差 (px)"), 2.5, 0.5, 10.0),
            paramFloat("minStarRatio", tr("星数の下限（基準比 %）"), 25, 0, 100, tr("雲や結露で星が減ったフレームを除外")),
            paramFloat("rejectWorstFwhm", tr("星像の大きいフレームを除外 (%)"), 0, 0, 90, tr("ピンぼけ・ブレの多いフレームを除外")),
            paramBool("report", tr("結果をCSVで保存"), true, tr("出力フォルダに registration.csv")),
        };
        registerComponent<RegisterStars>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "stack.integrate";
        i.name = tr("スタック（コンポジット）");
        i.category = ASTRO_TR_KEY("コンポジット");
        i.description = tr("位置合わせの結果で各フレームを基準フレームに重ね、外れ値（人工衛星・飛行機・宇宙線）を除外して"
                        "合成します。ベイヤー画像は色を混ぜずにベイヤーのまま合成するので、"
                        "保持メモリはRGBの1/3で、その後の「カラー現像」は1回で済みます。");
        i.params = {
            paramEnum("method", tr("合成方法"),
                      {{"auto", tr("自動（20枚以上はシグマクリップ、未満はウィンザライズド）")},
                       {"sigma", tr("シグマクリップ平均")}, {"winsorized", tr("ウィンザライズド・シグマクリップ")},
                       {"median", tr("中央値")}, {"average", tr("平均")}},
                      "auto"),
            paramFloat("sigmaLow", tr("シグマ下限"), 3.0, 0.5, 10.0),
            paramFloat("sigmaHigh", tr("シグマ上限"), 3.0, 0.5, 10.0),
            paramInt("iterations", tr("反復回数"), 5, 1, 20),
            paramEnum("normalization", tr("明るさの正規化"),
                      {{"additive", tr("背景を揃える（加算）")}, {"multiplicative", tr("比率を揃える（乗算）")}, {"none", tr("しない")}},
                      "additive", tr("薄明や光害で背景の明るさが変わるフレームを揃えます")),
            paramEnum("bayerKernel", tr("補間（ベイヤー画像）"),
                      {{"rcd", tr("RCD補間（高画質）")}, {"samecolor", tr("同色画素の補間（高速・やや柔らかい）")}}, "rcd",
                      tr("どちらも結果はベイヤーのまま（色が混ざらない）")),
            paramEnum("kernel", tr("補間（RGB画像）"), {{"bicubic", tr("バイキュービック")}, {"bilinear", tr("バイリニア")}}, "bicubic"),
            paramEnum("crop", tr("切り抜き"), {{"common", tr("全フレームが重なる範囲")}, {"none", tr("基準フレームの範囲")}}, "common"),
            paramEnum("precision", tr("保持精度"), {{"float16", tr("半精度（メモリ半分・推奨）")}, {"float32", tr("単精度")}},
                      "float16", tr("半精度の誤差は1枚のノイズより十分小さい値です")),
        };
        registerComponent<StackIntegrate>(r, i);
    }
}

}  // namespace astro
