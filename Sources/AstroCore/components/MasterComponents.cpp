// Master frame creation: bias, dark-flat, dark, flat
#include <algorithm>
#include <atomic>
#include <iomanip>
#include <cmath>
#include <sstream>

#include "algo/Combine.hpp"
#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

std::vector<ParamSpec> combineParams(const std::string& defMethod) {
    return {
        paramEnum("method", tr("合成方法"),
                  {{"average", tr("平均")}, {"median", tr("中央値")}, {"sigma", tr("シグマクリップ平均")},
                   {"winsorized", tr("ウィンザライズド・シグマクリップ")}},
                  defMethod, tr("複数枚のフレームを1枚のマスターにまとめる方法")),
        paramFloat("sigmaLow", tr("シグマ下限"), 3.0, 0.5, 10.0),
        paramFloat("sigmaHigh", tr("シグマ上限"), 3.0, 0.5, 10.0),
        paramInt("iterations", tr("反復回数"), 5, 1, 20),
    };
}

CombineParams readCombine(const ParamSet& p) {
    CombineParams c;
    const std::string m = p.get("method");
    c.method = m == "average" ? CombineMethod::Average
             : m == "median" ? CombineMethod::Median
             : m == "winsorized" ? CombineMethod::WinsorizedSigma
                                 : CombineMethod::SigmaClip;
    c.sigmaLow = static_cast<float>(p.getFloat("sigmaLow"));
    c.sigmaHigh = static_cast<float>(p.getFloat("sigmaHigh"));
    c.maxIterations = p.getInt("iterations");
    return c;
}

std::string statsLine(const Image& img, bool adu = true) {
    ImageStats st = computeStats(img, 1000000);
    std::ostringstream os;
    os.precision(5);
    static const char* names[3] = {"R", "G", "B"};
    for (int g = 0; g < st.groups; ++g) {
        if (g) os << "  ";
        const double k = adu ? 65535.0 : 1.0;
        os << (img.isCFA() ? names[g] : (st.groups == 1 ? "L" : names[g])) << tr(" 中央値 ") << st.g[g].median * k
           << " σ " << st.g[g].sigma() * k;
    }
    if (adu) os << " (ADU)";
    return os.str();
}

std::string fmtGB(size_t bytes) {
    std::ostringstream os;
    if (bytes < (size_t(1) << 30)) os << (bytes >> 20) << " MB";
    else os << std::fixed << std::setprecision(1) << bytes / double(size_t(1) << 30) << " GB";
    return os.str();
}

// Streams the frames of a role into a FrameStack (parallel decoding, memory first,
// overflow to temporary files) and combines them strip by strip.
ImagePtr buildMaster(ProcessContext& ctx, FrameRole role, const CombineParams& cp, ImagePtr offset) {
    auto& list = ctx.list(role);
    const ImageHeader& h = list.front().header;
    const size_t frameBytes = static_cast<size_t>(h.width) * h.height * h.channels * sizeof(float);
    const size_t budget = ctx.stackBudget(frameBytes);
    int n = 0;
    for (const auto& f : list) n += f.enabled ? 1 : 0;

    FrameStack stack(h.width, h.height, h.channels, h.cfa, budget,
                     joinPath(ctx.workDir, std::string("stack_") + roleKey(role)));
    stack.reserve(n);
    stack.setOffset(offset);
    stack.setComputeMedians(cp.normalization != CombineNormalization::None);
    {
        Progress::SubRange sr(*ctx.progress, 0.0, 0.45);
        ctx.loadFramesParallel(list, [&](int k, FrameRef&, ImagePtr img) { stack.put(k, std::move(img)); }, roleLabel(role));
    }

    const int mem = stack.countOf(FrameStack::Kind::MemU16) + stack.countOf(FrameStack::Kind::MemF32);
    const int disk = n - mem;
    std::ostringstream os;
    os << "  " << n << tr(" 枚: メモリ ") << mem << tr(" 枚 (") << fmtGB(stack.memoryUsed()) << ")";
    if (disk > 0) os << tr("  一時ファイル ") << disk << tr(" 枚 (") << fmtGB(stack.diskBytes()) << ")";
    if (stack.countOf(FrameStack::Kind::MemU16) + stack.countOf(FrameStack::Kind::DiskU16) > 0) os << tr("  16bit保持");
    ctx.info(os.str());

    CombineReport rep;
    ImagePtr out;
    {
        Progress::SubRange sr(*ctx.progress, 0.45, 1.0);
        out = std::make_shared<Image>(combineFrameStack(stack, cp, ctx.progress, &rep));
    }
    out->meta.imageType = std::string("MASTER ") + roleKey(role);
    std::ostringstream r;
    r << tr("マスター") << roleLabel(role) << tr(" 作成: ") << n << tr(" 枚");
    if (rep.samples > 0 && (rep.rejectedLow + rep.rejectedHigh) > 0)
        r << tr("  除外 ") << std::fixed << std::setprecision(3) << 100.0 * (rep.rejectedLow + rep.rejectedHigh) / rep.samples
          << "%";
    ctx.info(r.str());
    return out;
}

// ---------------------------------------------------------------------------
// Bias / DarkFlat / Dark : plain combination
// ---------------------------------------------------------------------------
class MasterSimple : public Component {
public:
    MasterSimple(const ComponentInfo& i, FrameRole role) : Component(i), role_(role) {}

    void run(ProcessContext& ctx) override {
        ctx.master(role_).reset();
        if (ctx.list(role_).empty()) {
            ctx.info(std::string(roleLabel(role_)) + tr(" フレームがないためスキップしました"));
            return;
        }
        ImagePtr master = buildMaster(ctx, role_, readCombine(params), nullptr);

        if (role_ == FrameRole::Dark) {
            ctx.darkIncludesBias = true;
            if (params.getBool("subtractBias")) {
                ImagePtr bias = ctx.master(FrameRole::Bias);
                if (!bias) {
                    ctx.warn(tr("マスターバイアスがないため、ダークからバイアスを引きませんでした"));
                } else if (!bias->sameGeometry(*master)) {
                    throw ProcessError(tr("マスターバイアスとダークのサイズが一致しません"));
                } else {
                    for (size_t k = 0; k < master->data.size(); ++k) master->data[k] -= bias->data[k];
                    ctx.darkIncludesBias = false;
                    master->meta.history.push_back("master bias subtracted");
                }
            }
        }
        ctx.info("  " + statsLine(*master));
        ctx.master(role_) = master;
    }

private:
    FrameRole role_;
};

template <FrameRole R>
class MasterOf : public MasterSimple {
public:
    explicit MasterOf(const ComponentInfo& i) : MasterSimple(i, R) {}
};

// ---------------------------------------------------------------------------
// Flat : offset subtraction -> normalized combination -> normalization
// ---------------------------------------------------------------------------
class MasterFlat : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        ctx.master(FrameRole::Flat).reset();
        if (ctx.list(FrameRole::Flat).empty()) {
            ctx.info(tr("フラットフレームがないためスキップしました"));
            return;
        }

        // ---- offset (dark-flat / bias / black level)
        const std::string mode = params.get("offset");
        ImagePtr offset;
        std::string used = tr("なし");
        if (mode == "auto" || mode == "darkflat") {
            offset = ctx.master(FrameRole::DarkFlat);
            if (offset) used = tr("マスターダークフラット");
        }
        if (!offset && (mode == "auto" || mode == "bias")) {
            offset = ctx.master(FrameRole::Bias);
            if (offset) used = tr("マスターバイアス");
        }
        const bool useBlack = !offset && (mode == "auto" || mode == "black");
        if (useBlack) used = tr("黒レベル（メタデータ）");
        if (mode != "none" && !offset && !useBlack)
            ctx.warn(tr("フラットのオフセット（ダークフラット/バイアス）が見つかりません"));
        ctx.info(tr("  フラットから引くオフセット: ") + used);

        if (useBlack) {
            // black level per CFA color as an offset image (subtracted while combining)
            const ImageHeader& h = ctx.list(FrameRole::Flat).front().header;
            auto bl = std::make_shared<Image>(h.width, h.height, h.channels, h.cfa);
            for (int c = 0; c < bl->channels; ++c)
                for (int y = 0; y < bl->height; ++y) {
                    float* r = bl->row(y, c);
                    for (int x = 0; x < bl->width; ++x) r[x] = h.meta.blackLevel[bl->groupOf(x, y, c)];
                }
            offset = bl;
        }

        CombineParams cp = readCombine(params);
        cp.normalization = params.getBool("normalize") ? CombineNormalization::Multiplicative : CombineNormalization::None;
        ImagePtr flat;
        {
            Progress::SubRange sr(*ctx.progress, 0.0, 0.95);
            flat = buildMaster(ctx, FrameRole::Flat, cp, offset);
        }

        // ---- normalize so that the flat is ~1.0
        ImageStats st = computeStats(*flat, 2000000);
        double norm[3] = {1, 1, 1};
        const bool equalize = params.getBool("equalizeCFA");
        if (equalize) {
            for (int g = 0; g < st.groups; ++g) norm[g] = st.g[g].median;
        } else {
            // common factor: the brightest group median keeps color ratios intact
            double m = 0;
            for (int g = 0; g < st.groups; ++g) m = std::max(m, st.g[g].median);
            for (int g = 0; g < 3; ++g) norm[g] = m;
        }
        for (int g = 0; g < 3; ++g)
            if (!(norm[g] > 0)) throw ProcessError(tr("フラットの信号レベルが0以下です（オフセットが大きすぎる可能性）"));

        const float minFlat = static_cast<float>(params.getFloat("minimum"));
        std::atomic<size_t> clipped{0};
        Image& F = *flat;
        parallelFor(0, F.height * F.channels, [&](int idx) {
            int c = idx / F.height, y = idx % F.height;
            float* r = F.row(y, c);
            size_t cnt = 0;
            for (int x = 0; x < F.width; ++x) {
                float v = static_cast<float>(r[x] / norm[F.groupOf(x, y, c)]);
                if (!(v >= minFlat)) { v = 1.0f; ++cnt; }
                r[x] = v;
            }
            clipped += cnt;
        }, 8);
        F.meta.history.push_back(equalize ? "flat normalized per CFA channel" : "flat normalized (common factor)");
        if (clipped > 0)
            ctx.warn(tr("フラットの値が ") + std::to_string(minFlat) + tr(" 未満の画素 ") + std::to_string(clipped.load()) +
                     tr(" 個は補正しません"));
        ctx.info("  " + statsLine(F, false));
        ctx.master(FrameRole::Flat) = flat;
    }
};

}  // namespace

void registerMasterComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "master.bias";
        i.name = tr("マスターバイアス作成");
        i.category = ASTRO_TR_KEY("マスター作成");
        i.description = tr("最短露出で撮影したバイアス（オフセット）フレームを合成します。");
        i.params = combineParams("winsorized");
        registerComponent<MasterOf<FrameRole::Bias>>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "master.darkflat";
        i.name = tr("マスターダークフラット作成");
        i.category = ASTRO_TR_KEY("マスター作成");
        i.description = tr("フラットと同じ露出・設定で遮光して撮影したフレームを合成します。");
        i.params = combineParams("winsorized");
        registerComponent<MasterOf<FrameRole::DarkFlat>>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "master.dark";
        i.name = tr("マスターダーク作成");
        i.category = ASTRO_TR_KEY("マスター作成");
        i.description = tr("ライトと同じ露出・温度・ISO/ゲインで遮光して撮影したダークを合成します。");
        i.params = combineParams("winsorized");
        i.params.push_back(paramBool("subtractBias", tr("バイアスを引いて保持"), false,
                                     tr("ダーク係数（スケーリング）を使う場合に有効にします")));
        registerComponent<MasterOf<FrameRole::Dark>>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "master.flat";
        i.name = tr("マスターフラット作成");
        i.category = ASTRO_TR_KEY("マスター作成");
        i.description = tr("フラットからオフセットを引き、明るさを揃えて合成し、1.0 に正規化します。");
        i.params = combineParams("winsorized");
        i.params.push_back(paramEnum("offset", tr("オフセット"),
                                     {{"auto", tr("自動（ダークフラット→バイアス→黒レベル）")},
                                      {"darkflat", tr("マスターダークフラット")},
                                      {"bias", tr("マスターバイアス")},
                                      {"black", tr("黒レベル（メタデータ）")},
                                      {"none", tr("引かない")}},
                                     "auto"));
        i.params.push_back(paramBool("normalize", tr("各フラットの明るさを揃える"), true));
        i.params.push_back(paramBool("equalizeCFA", tr("CFA色ごとに正規化"), true,
                                     tr("フラット光源の色かぶりを補正に持ち込まないようにします")));
        i.params.push_back(paramFloat("minimum", tr("最小値（これ未満は補正しない）"), 0.05, 0.0, 0.9));
        registerComponent<MasterFlat>(r, i);
    }
}

}  // namespace astro
