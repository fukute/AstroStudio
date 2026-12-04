// チャンネル合成: RGB / LRGB / narrow band (SAO・HOO …) from separate monochrome images.
// The images are aligned to the first one (stars or translation), their levels can be matched,
// and they are mixed into a color image (ctx.result), like "単一画像読み込み".
#include <algorithm>
#include <cmath>
#include <sstream>

#include "algo/Align.hpp"
#include "algo/Registration.hpp"
#include "algo/StarDetect.hpp"
#include "algo/Warp.hpp"
#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "io/ImageIO.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

struct Channel {
    std::string key, label;
    ImagePtr img;      // one plane
    double median = 0, mad = 0;
};

ImagePtr toMono(const ImagePtr& in, const std::string& label) {
    if (in->isCFA()) throw ProcessError(label + tr(": ベイヤー画像（RAW）は使えません。モノクロ画像（FITS など）を指定してください"));
    if (in->channels == 1) return in;
    auto m = std::make_shared<Image>(in->width, in->height, 1);
    m->meta = in->meta;
    const float* r = in->plane(0);
    const float* g = in->plane(1);
    const float* b = in->plane(2);
    float* d = m->plane(0);
    for (size_t i = 0; i < m->planeSize(); ++i) d[i] = 0.2126f * r[i] + 0.7152f * g[i] + 0.0722f * b[i];
    return m;
}

void measure(Channel& c) {
    const ImageStats st = computeStats(*c.img, 500000);
    c.median = st.g[0].median;
    c.mad = std::max(st.g[0].mad, 1e-7);
}

class ChannelCombine : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        const std::string mode = params.get("mode");
        std::vector<std::pair<std::string, std::string>> wanted;
        if (mode == "narrow") wanted = {{"fileHa", "Hα"}, {"fileOIII", "OIII"}, {"fileSII", "SII"}};
        else wanted = {{"fileR", "R"}, {"fileG", "G"}, {"fileB", "B"}};
        if (mode == "lrgb") wanted.insert(wanted.begin(), std::make_pair(std::string("fileL"), std::string("L")));
        std::vector<Channel> ch;
        for (const auto& w : wanted) {
            const std::string path = params.get(w.first);
            if (path.empty()) continue;
            std::string err;
            ImagePtr img = loadImage(path, err);
            if (!img) throw ProcessError(w.second + ": " + err);
            Channel c;
            c.key = w.first;
            c.label = w.second;
            c.img = toMono(img, w.second);
            ch.push_back(std::move(c));
            ctx.info(w.second + ": " + fileName(path) + "  " + std::to_string(img->width) + "x" + std::to_string(img->height));
        }
        if (ch.empty()) throw ProcessError(tr("合成する画像を指定してください"));
        if (mode == "lrgb" && params.get("fileL").empty()) ctx.warn(tr("L の画像がないため RGB 合成として処理します"));

        // ---- align to the first image
        const Image& ref = *ch[0].img;
        const std::string align = params.get("align");
        StarField refStars;
        if (align == "stars") refStars = detectStars(ref, StarDetectParams{});
        for (size_t k = 1; k < ch.size(); ++k) {
            Image& img = *ch[k].img;
            Transform2D t;
            bool ok = true;
            if (align == "stars") {
                const StarField fs = detectStars(img, StarDetectParams{});
                const MatchResult mr = matchStars(refStars, fs, TransformModel::Similarity);
                ok = mr.ok;
                t = mr.transform;
                if (ok) {
                    std::ostringstream os;
                    os.precision(3);
                    os << ch[k].label << tr(": 星 ") << mr.inliers << tr(" 個で位置合わせ（ずれ ") << t.c << ", " << t.f
                       << tr(" px、回転 ") << t.rotationDeg() << tr("°）");
                    ctx.info(os.str());
                } else {
                    ctx.warn(ch[k].label + tr(": 星で位置合わせできません（") + mr.message + tr("）。平行移動で合わせます"));
                }
            }
            if (align == "translation" || (align == "stars" && !ok)) {
                double dx = 0, dy = 0;
                ok = estimateShift(ref, img, dx, dy);
                t = translation(dx, dy);
                if (!ok) ctx.warn(ch[k].label + tr(": 位置合わせできませんでした（そのまま重ねます）"));
            }
            const bool needWarp = !t.isIdentity() || img.width != ref.width || img.height != ref.height;
            if (align == "none" && (img.width != ref.width || img.height != ref.height))
                throw ProcessError(ch[k].label + tr(" の大きさが ") + ch[0].label + tr(" と違います（位置合わせを使ってください）"));
            if (needWarp) {
                auto warped = std::make_shared<Image>(warpImage(img, t, ref.width, ref.height, WarpKernel::Bicubic));
                warped->meta = img.meta;
                // outside the frame: the background level
                Channel tmp;
                tmp.img = ch[k].img;
                measure(tmp);
                for (auto& v : warped->data)
                    if (!std::isfinite(v)) v = static_cast<float>(tmp.median);
                ch[k].img = warped;
            }
        }
        for (auto& c : ch) measure(c);

        // ---- levels
        const std::string norm = params.get("normalize");
        if (norm != "none") {
            double minMed = 1e30;
            for (const auto& c : ch) minMed = std::min(minMed, c.median);
            const Channel& r0 = ch[0];
            for (size_t k = 0; k < ch.size(); ++k) {
                if (mode == "lrgb" && ch[k].key == "fileL") continue;  // L is fitted to the color later
                const double a = norm == "scale" ? r0.mad / ch[k].mad : 1.0;
                const double b = norm == "scale" ? r0.median - a * ch[k].median : minMed - ch[k].median;
                for (auto& v : ch[k].img->data) v = static_cast<float>(a * v + b);
                measure(ch[k]);
            }
        }

        // ---- mix
        auto plane = [&](const std::string& key) -> const float* {
            for (const auto& c : ch)
                if (c.key == key) return c.img->plane(0);
            return nullptr;
        };
        const int w = ref.width, h = ref.height;
        auto out = std::make_shared<Image>(w, h, 3);
        out->meta = ref.meta;
        bool stretched = true;
        for (const auto& c : ch) stretched = stretched && c.img->meta.displayReferred;
        out->meta.displayReferred = stretched;
        double mix[3][3] = {};  // [output][input]
        std::vector<const float*> in;
        if (mode == "narrow") {
            in = {plane("fileHa"), plane("fileOIII"), plane("fileSII")};
            const std::string pal = params.get("palette");
            // inputs: 0 Hα, 1 OIII, 2 SII
            if (pal == "sho") { mix[0][2] = 1; mix[1][0] = 1; mix[2][1] = 1; }
            else if (pal == "hos") { mix[0][0] = 1; mix[1][1] = 1; mix[2][2] = 1; }
            else if (pal == "hso") { mix[0][0] = 1; mix[1][2] = 1; mix[2][1] = 1; }
            else if (pal == "hoo") { mix[0][0] = 1; mix[1][1] = 1; mix[2][1] = 1; }
            else {
                const char* names[3][3] = {{"rH", "rO", "rS"}, {"gH", "gO", "gS"}, {"bH", "bO", "bS"}};
                for (int o = 0; o < 3; ++o)
                    for (int i = 0; i < 3; ++i) mix[o][i] = params.getFloat(std::string("mix_") + names[o][i]) / 100.0;
            }
            static const char* lab[3] = {"Hα", "OIII", "SII"};
            for (int i = 0; i < 3; ++i) {
                bool used = false;
                for (int o = 0; o < 3; ++o) used = used || mix[o][i] != 0;
                if (used && !in[i]) ctx.warn(std::string(lab[i]) + tr(" の画像がありません（0 として合成します）"));
            }
        } else {
            in = {plane("fileR"), plane("fileG"), plane("fileB")};
            mix[0][0] = mix[1][1] = mix[2][2] = 1;
            static const char* lab[3] = {"R", "G", "B"};
            for (int i = 0; i < 3; ++i)
                if (!in[i]) ctx.warn(std::string(lab[i]) + tr(" の画像がありません（0 として合成します）"));
        }
        const double gain[3] = {params.getFloat("weightR") / 100.0, params.getFloat("weightG") / 100.0,
                                params.getFloat("weightB") / 100.0};
        parallelFor(0, h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                for (int o = 0; o < 3; ++o) {
                    double s = 0;
                    for (int k = 0; k < 3; ++k)
                        if (in[k] && mix[o][k] != 0) s += mix[o][k] * in[k][i];
                    out->plane(o)[i] = static_cast<float>(s * gain[o]);
                }
            }
        }, 16);

        // ---- LRGB: the luminance comes from L
        const float* L = mode == "lrgb" ? plane("fileL") : nullptr;
        if (L) {
            const double wl = std::min(1.0, std::max(0.0, params.getFloat("lWeight") / 100.0));
            Image lum(w, h, 1);
            for (size_t i = 0; i < lum.planeSize(); ++i)
                lum.data[i] = 0.2126f * out->plane(0)[i] + 0.7152f * out->plane(1)[i] + 0.0722f * out->plane(2)[i];
            const ImageStats sl = computeStats(lum, 500000);
            Channel lc;
            for (const auto& c : ch)
                if (c.key == "fileL") lc = c;
            // L fitted to the scale of the color luminance (median / spread)
            const double a = std::max(sl.g[0].mad, 1e-7) / lc.mad, b = sl.g[0].median - a * lc.median;
            parallelFor(0, h, [&](int y) {
                for (int x = 0; x < w; ++x) {
                    const size_t i = size_t(y) * w + x;
                    const double l0 = lum.data[i];
                    const double l1 = l0 + wl * (a * L[i] + b - l0);
                    if (l0 > 1e-5) {
                        const double k = std::min(50.0, std::max(0.0, l1 / l0));
                        for (int o = 0; o < 3; ++o) out->plane(o)[i] = static_cast<float>(out->plane(o)[i] * k);
                    } else {
                        for (int o = 0; o < 3; ++o) out->plane(o)[i] = static_cast<float>(out->plane(o)[i] + (l1 - l0));
                    }
                }
            }, 16);
        }
        out->meta.history.push_back("channel combination " + mode);
        ctx.result = out;
        ctx.imageStage = true;
        ctx.info(tr("チャンネル合成: ") + std::to_string(w) + "x" + std::to_string(h) + tr(" RGB（") + std::to_string(ch.size()) +
                 tr(" 枚から）"));
    }
};

}  // namespace

void registerChannelComponents(Registry& r) {
    ComponentInfo i;
    i.id = "input.channels";
    i.name = tr("チャンネル合成（RGB・LRGB・ナローバンド）");
    i.category = ASTRO_TR_KEY("入力");
    i.description = tr("別々に撮ったモノクロ画像から、RGB 合成・LRGB 合成（L で輝度を置き換え）・ナローバンド合成（SAO＝SII/Hα/OIII "
                    "のハッブルパレット、HOO など、自由な配合も可）でカラー画像を作ります。最初の画像に星で位置合わせします。");
    i.kind = ComponentKind::Context;
    i.params = {
        paramEnum("mode", tr("合成の種類"), {{"rgb", tr("RGB 合成")}, {"lrgb", tr("LRGB 合成")}, {"narrow", tr("ナローバンド（SAO・HOO など）")}},
                  "rgb"),
        paramFile("fileL", tr("L（輝度）")),
        paramFile("fileR", "R"),
        paramFile("fileG", "G"),
        paramFile("fileB", "B"),
        paramFile("fileHa", "Hα"),
        paramFile("fileOIII", "OIII"),
        paramFile("fileSII", "SII"),
        paramEnum("palette", tr("パレット"),
                  {{"sho", tr("SHO（ハッブル：R=SII G=Hα B=OIII）")}, {"hoo", tr("HOO（R=Hα G,B=OIII）")},
                   {"hos", tr("HOS（R=Hα G=OIII B=SII）")}, {"hso", tr("HSO（R=Hα G=SII B=OIII）")}, {"custom", tr("自由に配合")}},
                  "sho"),
        paramFloat("mix_rH", "R ← Hα (%)", 0, 0, 200),
        paramFloat("mix_rO", "R ← OIII (%)", 0, 0, 200),
        paramFloat("mix_rS", "R ← SII (%)", 100, 0, 200),
        paramFloat("mix_gH", "G ← Hα (%)", 100, 0, 200),
        paramFloat("mix_gO", "G ← OIII (%)", 0, 0, 200),
        paramFloat("mix_gS", "G ← SII (%)", 0, 0, 200),
        paramFloat("mix_bH", "B ← Hα (%)", 0, 0, 200),
        paramFloat("mix_bO", "B ← OIII (%)", 100, 0, 200),
        paramFloat("mix_bS", "B ← SII (%)", 0, 0, 200),
        paramFloat("weightR", tr("R の強さ (%)"), 100, 0, 400),
        paramFloat("weightG", tr("G の強さ (%)"), 100, 0, 400),
        paramFloat("weightB", tr("B の強さ (%)"), 100, 0, 400),
        paramFloat("lWeight", tr("L の効き (%)"), 100, 0, 100),
        paramEnum("normalize", tr("明るさをそろえる"),
                  {{"none", tr("そろえない")}, {"background", tr("背景の明るさ")}, {"scale", tr("背景と明るさの幅（線形フィット）")}},
                  "background"),
        paramEnum("align", tr("位置合わせ"), {{"stars", tr("星で合わせる")}, {"translation", tr("平行移動")}, {"none", tr("しない")}}, "stars"),
    };
    registerComponent<ChannelCombine>(r, i);
}

}  // namespace astro
