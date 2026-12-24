// Step 2: color development (debayer, white balance, camera color matrix)
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <sstream>

#include "algo/Demosaic.hpp"
#include "core/FileUtil.hpp"
#include "core/FrameMeasures.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "io/TiffIO.hpp"
#include "pipeline/Component.hpp"
#include "render/Preview.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

std::string f3(double v) {
    std::ostringstream os;
    os.precision(3);
    os << std::fixed << v;
    return os.str();
}

// ---------------------------------------------------------------------------
// カラー現像（デベイヤー）
// ---------------------------------------------------------------------------
class Debayer : public Component {
public:
    using Component::Component;

    void prepare(ProcessContext&) override {
        const std::string m = params.get("method");
        method_ = m == "superpixel" ? DemosaicMethod::SuperPixel
                : m == "bilinear" ? DemosaicMethod::Bilinear
                                  : DemosaicMethod::RCD;
        warned_ = false;
    }

    void apply(Image& img, ProcessContext& ctx) override {
        // a RAW opened as it is still has the black level of the sensor in it
        subtractBlackLevel(img);
        if (!img.isCFA()) {
            if (!warned_.exchange(true))
                ctx.info(tr("カラー現像: ベイヤー配列ではない画像はそのまま通します（") +
                         std::string(img.channels == 3 ? "RGB" : tr("モノクロ")) + tr("）"));
            return;
        }
        Image rgb = demosaic(img, method_);
        rgb.meta.history.push_back(std::string("debayer ") + params.get("method") + " (" + cfaName(img.cfa) + ")");
        img = std::move(rgb);
    }

private:
    DemosaicMethod method_ = DemosaicMethod::RCD;
    std::atomic<bool> warned_{false};
};

// ---------------------------------------------------------------------------
// ホワイトバランス（ベイヤー・RGBどちらにも適用可）
// ---------------------------------------------------------------------------
class WhiteBalance : public Component {
public:
    using Component::Component;

    void prepare(ProcessContext&) override { logged_ = false; }

    void apply(Image& img, ProcessContext& ctx) override {
        const std::string mode = params.get("mode");
        double gain[3] = {1, 1, 1};
        if (img.groupCount() >= 3) subtractBlackLevel(img);  // the gains must not colour the black
        if (mode == "camera") {
            const float* m = img.meta.camMul;
            if (m[0] == 1.0f && m[1] == 1.0f && m[2] == 1.0f) {
                if (!logged_.exchange(true)) ctx.warn(tr("撮影時のホワイトバランス情報がありません（FITSなど）。補正しません"));
                return;
            }
            for (int c = 0; c < 3; ++c) gain[c] = m[c] / m[1];
        } else if (mode == "median") {
            // equalize the channel medians (background) to green
            const ImageStats st = *frameMeasure<ImageStats>(img, "stats 1e6", [](const Image& ref) { return computeStats(ref, 1000000); });
            if (st.groups < 3) return;
            for (int c = 0; c < 3; ++c) gain[c] = st.g[c].median > 0 ? st.g[1].median / st.g[c].median : 1.0;
        } else {
            gain[0] = params.getFloat("red");
            gain[1] = params.getFloat("green");
            gain[2] = params.getFloat("blue");
        }
        if (img.groupCount() < 3) {
            if (!logged_.exchange(true)) ctx.info(tr("ホワイトバランス: モノクロ画像のためスキップします"));
            return;
        }
        parallelFor(0, img.height * img.channels, [&](int idx) {
            const int c = idx / img.height, y = idx % img.height;
            float* r = img.row(y, c);
            for (int x = 0; x < img.width; ++x) r[x] = static_cast<float>(r[x] * gain[img.groupOf(x, y, c)]);
        }, 8);
        if (mode == "camera") for (float& v : img.meta.camMul) v = 1.0f;  // applied once
        std::string line = "WB " + mode + " R " + f3(gain[0]) + " G " + f3(gain[1]) + " B " + f3(gain[2]);
        img.meta.history.push_back(line);
        if (!logged_.exchange(true)) ctx.info(tr("ホワイトバランス: R×") + f3(gain[0]) + " G×" + f3(gain[1]) + " B×" + f3(gain[2]));
    }

private:
    std::atomic<bool> logged_{false};
};

// ---------------------------------------------------------------------------
// カラーマトリクス（カメラRGB → sRGBリニア）
// ---------------------------------------------------------------------------
class CameraMatrix : public Component {
public:
    using Component::Component;

    void prepare(ProcessContext&) override { logged_ = false; }

    void apply(Image& img, ProcessContext& ctx) override {
        if (img.channels != 3) {
            throw ProcessError(img.isCFA() ? tr("カラーマトリクスはRGB画像に適用します（「カラー現像」の後に配置してください）")
                                           : tr("カラーマトリクスはカラー（RGB）画像の処理です。モノクロ画像には使えません"));
        }
        if (!img.meta.hasColorMatrix) {
            if (!logged_.exchange(true)) ctx.warn(tr("カメラのカラーマトリクス情報がありません。スキップします"));
            return;
        }
        subtractBlackLevel(img);  // the matrix mixes the colours: their black levels too
        const double s = params.getFloat("strength");
        double M[3][3];
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c) M[r][c] = (r == c ? 1.0 - s : 0.0) + s * img.meta.rgbCam[r][c];
        const size_t n = img.planeSize();
        float* R = img.plane(0);
        float* G = img.plane(1);
        float* B = img.plane(2);
        parallelFor(0, img.height, [&](int y) {
            const size_t a = static_cast<size_t>(y) * img.width, b = a + img.width;
            for (size_t i = a; i < b && i < n; ++i) {
                const double r = R[i], g = G[i], bl = B[i];
                R[i] = static_cast<float>(M[0][0] * r + M[0][1] * g + M[0][2] * bl);
                G[i] = static_cast<float>(M[1][0] * r + M[1][1] * g + M[1][2] * bl);
                B[i] = static_cast<float>(M[2][0] * r + M[2][1] * g + M[2][2] * bl);
            }
        }, 16);
        img.meta.hasColorMatrix = false;  // applied once
        img.meta.history.push_back("camera color matrix applied (strength " + f3(s) + ")");
        if (!logged_.exchange(true)) {
            std::ostringstream os;
            os << tr("カラーマトリクス適用（強さ ") << f3(s) << tr("）");
            ctx.info(os.str());
        }
    }

private:
    std::atomic<bool> logged_{false};
};

// ---------------------------------------------------------------------------
// TIFF 保存（結果画像、またはスタック前なら各フレーム）
// ---------------------------------------------------------------------------
class SaveTiff : public Component {
public:
    using Component::Component;

    void run(ProcessContext& ctx) override {
        if (ctx.outputDir.empty()) throw ProcessError(tr("出力フォルダが設定されていません"));
        const int bits = params.get("bitDepth") == "8" ? 8 : 16;
        const std::string st = params.get("stretch");
        bool noted = false;
        auto save = [&](const Image& img, const std::string& path) {
            StretchParams sp;
            const StretchParams* p = nullptr;
            // 自動: a single camera RAW (frames saved before stacking) with the camera's look, as the display's 自動
            std::unique_ptr<CameraLook> look;
            if (st == "auto" && resolveStretch(img, PreviewStretch::Automatic) == PreviewStretch::Camera)
                look = std::make_unique<CameraLook>(img);
            const bool stretch = !look && (st == "auto" ? !img.meta.displayReferred : st != "none");
            if (stretch) {
                sp = computeAutoStretch(img, st != "unlinked");
                p = &sp;
            }
            if (!noted) {
                noted = true;
                if (look)
                    ctx.info(tr("TIFF: RAW のためカメラの仕上がりに近い見え方で保存します（プレビューの「自動」表示と同じ）"));
                else if (stretch && img.meta.displayReferred)
                    ctx.warn(tr("TIFF: 階調処理済みの画像をさらにオートストレッチして保存します（プレビューより明るくなります）"));
                else if (!stretch && !img.meta.displayReferred)
                    ctx.warn(tr("TIFF: リニア画像をそのまま保存します（暗く見えます。トーン処理を入れるか「自動」にしてください）"));
                else if (stretch)
                    ctx.info(tr("TIFF: リニア画像のためオートストレッチして保存します（プレビューの「自動」表示と同じ）"));
                else
                    ctx.info(tr("TIFF: 階調処理した値をそのまま保存します（プレビューの「自動」表示と同じ）"));
            }
            std::string err;
            if (!writeTiff(path, img, bits, p, err, look.get())) throw ProcessError(err);
        };
        if (ctx.result) {
            const std::string path = ctx.outputPath(tiffName(), false);
            save(*ctx.result, path);
            ctx.info(tr("保存: ") + path);
            return;
        }
        auto& lights = ctx.list(FrameRole::Light);
        if (lights.empty()) { ctx.warn(tr("保存する画像がありません")); return; }
        const std::string folder = params.get("folder");
        const std::string dir = folder.empty() ? ctx.outputDir : ctx.outputPath(folder, true);
        size_t n = 0;
        for (size_t i = 0; i < lights.size(); ++i) {
            if (!lights[i].enabled) continue;
            ctx.progress->throwIfCancelled();
            ctx.progress->report(double(i) / lights.size(), tr("TIFF保存 ") + lights[i].displayName());
            ImagePtr img = ctx.loadFrame(lights[i]);
            const std::string file = fileStem(lights[i].sourcePath) + ".tif";
            save(*img, folder.empty() ? ctx.outputPath(file, false) : joinPath(dir, file));
            ++n;
        }
        ctx.info(std::to_string(n) + tr(" 枚をTIFFで保存しました: ") + dir);
    }

    // which one is written depends on the sequence (result image or frames): both are listed
    void plannedOutputs(const std::vector<std::string>&, std::vector<std::string>& out) const override {
        out.push_back(tiffName());
        if (!params.get("folder").empty()) out.push_back(params.get("folder") + "/");
    }

private:
    std::string tiffName() const {
        std::string name = params.get("fileName");
        if (name.empty()) name = "result.tif";
        const std::string ext = lowerExtension(name);
        if (ext != "tif" && ext != "tiff") name += ".tif";
        return name;
    }
};

}  // namespace

void registerColorComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "color.debayer";
        i.name = tr("カラー現像（デベイヤー）");
        i.category = ASTRO_TR_KEY("現像");
        i.description = tr("ベイヤー配列の画像をRGBカラー画像に変換します。スタック後の画像にも、"
                        "スタック前の各フレームにも使えます。値はクリップせずリニアのまま保持します。");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramEnum("method", tr("方式"),
                      {{"rcd", tr("RCD（推奨・星像がきれい）")},
                       {"bilinear", tr("バイリニア（高速）")},
                       {"superpixel", tr("スーパーピクセル（1/2サイズ・補間なし）")}},
                      "rcd"),
        };
        registerComponent<Debayer>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.white_balance";
        i.name = tr("ホワイトバランス");
        i.category = ASTRO_TR_KEY("現像");
        i.description = tr("R・G・Bの感度差を補正します。デベイヤーの前（ベイヤーのまま）でも後でも使えます。"
                        "背景の光害カブリの除去は後処理で行います。");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramEnum("mode", tr("方式"),
                      {{"camera", tr("撮影時の設定（RAWのメタデータ）")},
                       {"median", tr("自動（各色の中央値を揃える）")},
                       {"manual", tr("手動")}},
                      "camera"),
            paramFloat("red", tr("R 倍率（手動）"), 2.0, 0.05, 20.0),
            paramFloat("green", tr("G 倍率（手動）"), 1.0, 0.05, 20.0),
            paramFloat("blue", tr("B 倍率（手動）"), 1.5, 0.05, 20.0),
        };
        registerComponent<WhiteBalance>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.camera_matrix";
        i.name = tr("カラーマトリクス（カメラ→sRGB）");
        i.category = ASTRO_TR_KEY("現像");
        i.description = tr("RAWに記録されたカメラ固有の色変換を適用し、色を正しい色空間（sRGBリニア）に変換します。"
                        "ホワイトバランスの後に配置します。強さを下げるとノイズの増加を抑えられます。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("strength", tr("強さ"), 1.0, 0.0, 1.0, tr("0 = 適用しない、1 = カメラの値どおり")),
        };
        registerComponent<CameraMatrix>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "output.save_tiff";
        i.name = tr("TIFF保存");
        i.category = ASTRO_TR_KEY("出力");
        i.description = tr("結果画像（スタック前なら各フレーム）をTIFFで保存します。"
                        "オートストレッチを選ぶと、ほかのアプリでそのまま見られる明るさで保存します。");
        i.params = {
            paramString("fileName", tr("ファイル名（結果画像）"), "result.tif"),
            paramString("folder", tr("サブフォルダ（各フレーム）"), "tiff"),
            paramEnum("bitDepth", tr("ビット深度"), {{"16", "16bit"}, {"8", "8bit"}}, "16"),
            paramEnum("stretch", tr("明るさ"),
                      {{"auto", tr("自動（リニア画像だけ引き伸ばす：プレビューの「自動」と同じ）")},
                       {"none", tr("そのまま（階調処理した値）")}, {"linked", tr("オートストレッチ（色を保つ）")},
                       {"unlinked", tr("オートストレッチ（色ごと）")}},
                      "auto"),
        };
        registerComponent<SaveTiff>(r, i);
    }
}

}  // namespace astro
