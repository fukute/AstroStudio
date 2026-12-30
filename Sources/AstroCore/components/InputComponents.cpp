// File input components
#include <algorithm>
#include <cmath>
#include <sstream>

#include "algo/Demosaic.hpp"
#include "algo/Resample.hpp"
#include "core/FileUtil.hpp"
#include "io/ImageIO.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

std::string fmt1(double v) {
    std::ostringstream os;
    os.precision(1);
    os << std::fixed << v;
    return os.str();
}

double medianExposure(const std::vector<FrameRef>& l) {
    std::vector<double> v;
    for (const auto& f : l) v.push_back(f.header.meta.exposure);
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

double meanTemperature(const std::vector<FrameRef>& l, int& count) {
    double s = 0;
    count = 0;
    for (const auto& f : l)
        if (std::isfinite(f.header.meta.temperature)) { s += f.header.meta.temperature; ++count; }
    return count ? s / count : NAN;
}

// ---------------------------------------------------------------------------
// ファイル読み込み（ライト / ダーク / フラット / バイアス / ダークフラット）
// ---------------------------------------------------------------------------
// 複数ファイルの合成: photos of other sizes (upright and across, HEIC and RAW, another lens …) are brought to the
// size of the first one when they are loaded: scaled to cover it, the rest cut off evenly
class FileInput : public Component {
public:
    using Component::Component;

    // (called for every frame as it is loaded, on any thread)
    void apply(Image& img, ProcessContext&) override {
        if (img.width == W_ && img.height == H_ && img.channels == C_ && !img.isCFA()) return;
        if (img.isCFA()) {
            const ImageMeta meta = img.meta;
            subtractBlackLevel(img);
            Image rgb = demosaic(img, DemosaicMethod::Bilinear);
            rgb.meta = img.meta;
            img = std::move(rgb);
        }
        if (img.channels != C_) {
            Image out(img.width, img.height, C_);
            out.meta = img.meta;
            for (int y = 0; y < img.height; ++y)
                for (int x = 0; x < img.width; ++x) {
                    float mean = 0;
                    for (int c = 0; c < img.channels; ++c) mean += img.at(x, y, c) / float(img.channels);
                    for (int c = 0; c < C_; ++c) out.at(x, y, c) = img.channels == 1 ? img.at(x, y, 0) : mean;
                }
            img = std::move(out);
        }
        if (img.width == W_ && img.height == H_) return;
        // the part with the shape of the first file, from the middle
        const double k = std::min(double(img.width) / W_, double(img.height) / H_);
        const int cw = std::clamp(int(std::lround(W_ * k)), 1, img.width);
        const int ch = std::clamp(int(std::lround(H_ * k)), 1, img.height);
        const int x0 = (img.width - cw) / 2, y0 = (img.height - ch) / 2;
        Image cut(cw, ch, C_);
        for (int c = 0; c < C_; ++c)
            for (int y = 0; y < ch; ++y) {
                const float* s = img.plane(c) + size_t(y + y0) * img.width + x0;
                std::copy(s, s + cw, cut.plane(c) + size_t(y) * cw);
            }
        Image out(W_, H_, C_);
        out.meta = img.meta;
        resamplePlanes(cut.plane(0), cw, ch, C_, out.plane(0), W_, H_);
        img = std::move(out);
    }

    void run(ProcessContext& ctx) override {
        const bool check = params.getBool("check");
        size_t totalFiles = 0;
        for (int r = 0; r < kRoleCount; ++r) totalFiles += params.getList(roleKey(FrameRole(r))).size();
        size_t done = 0;

        for (int r = 0; r < kRoleCount; ++r) {
            const FrameRole role = static_cast<FrameRole>(r);
            auto& list = ctx.list(role);
            list.clear();
            for (const auto& path : params.getList(roleKey(role))) {
                ctx.progress->throwIfCancelled();
                FrameRef f;
                f.role = role;
                f.sourcePath = path;
                std::string err;
                if (!loadImageHeader(path, f.header, err)) throw ProcessError(fileName(path) + ": " + err);
                list.push_back(std::move(f));
                ctx.progress->report(double(++done) / std::max<size_t>(1, totalFiles), tr("ヘッダー読み込み ") + fileName(path));
            }
            if (!list.empty()) {
                const auto& h = list.front().header;
                std::ostringstream os;
                os << roleLabel(role) << ": " << list.size() << tr(" 枚  ") << h.width << "x" << h.height
                   << (h.channels == 3 ? " RGB" : (h.cfa != CFAPattern::None ? std::string(" ") + cfaName(h.cfa) : " Mono"))
                   << "  " << h.meta.camera;
                if (h.meta.exposure > 0) os << "  " << h.meta.exposure << "s";
                if (h.meta.iso > 0) os << "  ISO" << h.meta.iso;
                if (std::isfinite(h.meta.gain)) os << "  Gain" << h.meta.gain;
                ctx.info(os.str());
            }
        }

        auto& lights = ctx.list(FrameRole::Light);
        if (lights.empty()) ctx.warn(tr("ライトフレームが指定されていません"));
        if (params.getBool("fit") && lights.size() > 1) {
            const ImageHeader& a = lights.front().header;
            int other = 0;
            bool raw = false, developed = false;
            for (const auto& f : lights) {
                const ImageHeader& h = f.header;
                (h.cfa != CFAPattern::None ? raw : developed) = true;
                if (h.width != a.width || h.height != a.height || h.channels != a.channels || (h.cfa != a.cfa)) ++other;
            }
            if (other > 0) {
                W_ = a.width;
                H_ = a.height;
                C_ = a.cfa != CFAPattern::None ? 3 : a.channels;
                ctx.deferred.push_back(this);
                ctx.warn(tr("大きさの違う画像を、最初の画像の大きさに合わせました（中央を残して拡大・縮小）: ") + std::to_string(other) + tr(" 枚"));
                if (raw && developed) ctx.warn(tr("RAW と現像済みの画像（JPEG・HEIC など）が混ざっています。明るさがそろわないことがあります"));
                return;
            }
        }
        if (!check) return;

        // Geometry must match inside each group and against the lights
        const FrameRef* ref = lights.empty() ? nullptr : &lights.front();
        for (int r = 0; r < kRoleCount; ++r) {
            const FrameRole role = static_cast<FrameRole>(r);
            const auto& list = ctx.list(role);
            if (list.empty()) continue;
            const FrameRef& first = ref ? *ref : list.front();
            for (const auto& f : list) {
                const auto& a = f.header;
                const auto& b = first.header;
                if (a.width != b.width || a.height != b.height || a.channels != b.channels)
                    throw ProcessError(std::string(roleLabel(role)) + tr(" のサイズが一致しません: ") + f.displayName() + " (" +
                                       std::to_string(a.width) + "x" + std::to_string(a.height) + ")");
                if (a.cfa != b.cfa)
                    ctx.warn(std::string(roleLabel(role)) + tr(" のベイヤー配列が異なります: ") + f.displayName() + " (" +
                             cfaName(a.cfa) + " / " + cfaName(b.cfa) + ")");
            }
        }

        // Exposure / temperature / ISO consistency (dark vs light, darkflat vs flat)
        auto compare = [&](FrameRole a, FrameRole b) {
            const auto& la = ctx.list(a);
            const auto& lb = ctx.list(b);
            if (la.empty() || lb.empty()) return;
            double ea = medianExposure(la), eb = medianExposure(lb);
            if (ea > 0 && eb > 0 && std::fabs(ea - eb) / eb > 0.02)
                ctx.warn(std::string(roleLabel(a)) + tr(" の露出時間 (") + fmt1(ea) + tr("s) が ") + roleLabel(b) + " (" + fmt1(eb) +
                         tr("s) と異なります"));
            int ca, cb;
            double ta = meanTemperature(la, ca), tb = meanTemperature(lb, cb);
            if (ca && cb && std::fabs(ta - tb) > 3.0)
                ctx.warn(std::string(roleLabel(a)) + tr(" の温度 (") + fmt1(ta) + tr("℃) が ") + roleLabel(b) + " (" + fmt1(tb) +
                         tr("℃) と 3℃以上違います"));
            double ia = la.front().header.meta.iso, ib = lb.front().header.meta.iso;
            if (ia > 0 && ib > 0 && ia != ib)
                ctx.warn(std::string(roleLabel(a)) + tr(" のISO (") + fmt1(ia) + tr(") が ") + roleLabel(b) + " (" + fmt1(ib) + tr(") と異なります"));
            double ga = la.front().header.meta.gain, gb = lb.front().header.meta.gain;
            if (std::isfinite(ga) && std::isfinite(gb) && ga != gb)
                ctx.warn(std::string(roleLabel(a)) + tr(" のゲインが ") + roleLabel(b) + tr(" と異なります"));
        };
        compare(FrameRole::Dark, FrameRole::Light);
        compare(FrameRole::DarkFlat, FrameRole::Flat);
    }

private:
    int W_ = 0, H_ = 0, C_ = 0;  // "fit": the size of the first file
};

// ---------------------------------------------------------------------------
// 単一画像の読み込み（スタック済み画像の後処理用）
// ---------------------------------------------------------------------------
class SingleImageInput : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        const std::string path = params.get("path");
        if (path.empty()) throw ProcessError(tr("画像ファイルが指定されていません"));
        std::string err;
        ImagePtr img = loadImage(path, err);
        if (!img) throw ProcessError(err);
        if (params.getBool("subtractBlack") && img->isCFA()) subtractBlackLevel(*img);  // and records it
        const std::string tone = params.get("tone");
        if (tone == "linear") img->meta.displayReferred = false;
        else if (tone == "stretched") img->meta.displayReferred = true;
        ctx.result = img;
        ctx.imageStage = true;
        ctx.info(tr("画像: ") + fileName(path) + "  " + std::to_string(img->width) + "x" + std::to_string(img->height) +
                 (img->isCFA() ? std::string(" ") + cfaName(img->cfa) : std::string(img->channels == 3 ? " RGB" : " Mono")) +
                 "  " + img->meta.sourceFormat);
        ctx.info(img->meta.displayReferred
                     ? std::string(tr("階調処理済みの画像として扱います（表示は値のまま）")) +
                           (tone == "auto" ? tr("。リニアの場合は「階調」を「リニア」にしてください") : "")
                     : std::string(tr("リニア画像として扱います（表示は引き伸ばし）")) +
                           (tone == "auto" && img->meta.sourceFormat == "TIFF" ? tr("。現像済みの写真の場合は「階調」を「階調処理済み」にしてください") : ""));
    }
};

}  // namespace

void registerInputComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "input.files";
        i.name = tr("ファイル読み込み");
        i.category = ASTRO_TR_KEY("入力");
        i.description = tr("ライト・ダーク・フラット・バイアス・ダークフラットの各フレームを指定します。"
                        "カメラRAW（各社）・DNG・FITS・TIFF・JPEG・PNG に対応（JPEG・PNG は現像せずそのまま）。");
        i.kind = ComponentKind::Context;
        i.params = {
            paramFileList("lights", tr("ライト")),
            paramFileList("darks", tr("ダーク")),
            paramFileList("flats", tr("フラット")),
            paramFileList("bias", tr("バイアス")),
            paramFileList("darkflats", tr("ダークフラット")),
            paramBool("check", tr("整合性チェック"), true, tr("サイズ・露出時間・温度・ISOの不一致を確認します")),
            paramBool("fit", tr("大きさの違う画像を最初の画像に合わせる"), false,
                      tr("写真の合成用。中央を残して拡大・縮小します。位置を合わせて重ねる天体写真ではオフのままにします")),
        };
        registerComponent<FileInput>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "input.image";
        i.name = tr("単一画像読み込み");
        i.category = ASTRO_TR_KEY("入力");
        i.description = tr("スタック済みなどの1枚の画像を読み込み、以降の処理を画像に対して行います。"
                        "FITS・TIFF（8/16/32bit、無圧縮・LZW・ZIP）・カメラRAW・DNGに対応。");
        i.kind = ComponentKind::Context;
        i.params = {
            paramFile("path", tr("画像ファイル")),
            paramEnum("tone", tr("階調"),
                      {{"auto", tr("自動判定")}, {"linear", tr("リニア（スタック直後など）")},
                       {"stretched", tr("階調処理済み（現像・仕上げ済み）")}},
                      "auto", tr("表示と、TIFF保存の「自動」の扱いが変わります。8bit TIFFや背景が明るい画像は階調処理済みと判定します")),
            paramBool("subtractBlack", tr("RAWの黒レベルを引く"), true, tr("カメラRAWを直接読み込む場合に必要（FITS・TIFFでは影響なし）")),
        };
        registerComponent<SingleImageInput>(r, i);
    }
}

}  // namespace astro
