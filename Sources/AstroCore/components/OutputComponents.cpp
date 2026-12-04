// Output components (write FITS)
#include "core/FileUtil.hpp"
#include "io/FitsIO.hpp"
#include "pipeline/Component.hpp"

namespace astro {
namespace {

int bitpixOf(const ParamSet& p) { return p.get("bitDepth") == "16" ? 16 : -32; }

std::vector<ParamOption> bitDepthOptions() { return {{"32f", "32bit 浮動小数点"}, {"16", "16bit 整数"}}; }

// folder (numbered as a whole) or, without a folder, every file is numbered
std::string outputFile(ProcessContext& ctx, const std::string& folder, const std::string& file) {
    if (folder.empty()) return ctx.outputPath(file, false);
    return joinPath(ctx.outputPath(folder, true), file);
}

std::string fitsName(std::string name, const char* def) {
    if (name.empty()) name = def;
    const std::string e = lowerExtension(name);
    if (e != "fits" && e != "fit") name += ".fits";
    return name;
}

class SaveFrames : public Component {
public:
    using Component::Component;
    void run(ProcessContext& ctx) override {
        auto& lights = ctx.list(FrameRole::Light);
        if (lights.empty()) { ctx.warn("保存するライトフレームがありません"); return; }
        const std::string folder = params.get("folder");
        const std::string prefix = params.get("prefix");
        const int bitpix = bitpixOf(params);
        std::string dir = ctx.outputDir;
        size_t n = 0;
        for (size_t i = 0; i < lights.size(); ++i) {
            FrameRef& f = lights[i];
            if (!f.enabled) continue;
            ctx.progress->throwIfCancelled();
            ctx.progress->report(double(i) / lights.size(), "保存 " + f.displayName());
            ImagePtr img = ctx.loadFrame(f);
            std::string err;
            const std::string path = outputFile(ctx, folder, prefix + fileStem(f.sourcePath) + ".fits");
            dir = pathToUtf8(u8path(path).parent_path());
            if (!writeFits(path, *img, bitpix, err)) throw ProcessError(err);
            ++n;
        }
        ctx.info(std::to_string(n) + " 枚を保存しました: " + dir);
    }

    void plannedOutputs(const std::vector<std::string>& lights, std::vector<std::string>& out) const override {
        const std::string folder = params.get("folder");
        if (!folder.empty()) { out.push_back(folder + "/"); return; }
        for (const auto& l : lights) out.push_back(params.get("prefix") + fileStem(l) + ".fits");
    }
};

class SaveMasters : public Component {
public:
    using Component::Component;
    void run(ProcessContext& ctx) override {
        const std::string folder = params.get("folder");
        const int bitpix = bitpixOf(params);
        int n = 0;
        for (FrameRole r : {FrameRole::Bias, FrameRole::DarkFlat, FrameRole::Dark, FrameRole::Flat}) {
            ImagePtr m = ctx.master(r);
            if (!m) continue;
            std::string err;
            const std::string path = outputFile(ctx, folder, std::string("master_") + roleKey(r) + ".fits");
            if (!writeFits(path, *m, bitpix, err)) throw ProcessError(err);
            ctx.info("保存: " + path);
            ++n;
        }
        if (n == 0) ctx.info("保存するマスターがありません");
    }

    void plannedOutputs(const std::vector<std::string>&, std::vector<std::string>& out) const override {
        const std::string folder = params.get("folder");
        if (!folder.empty()) { out.push_back(folder + "/"); return; }
        for (const char* k : {"bias", "darkflats", "darks", "flats"}) out.push_back(std::string("master_") + k + ".fits");
    }
};

class SaveImage : public Component {
public:
    using Component::Component;
    void run(ProcessContext& ctx) override {
        if (!ctx.result) { ctx.warn("保存する画像がありません（スタック前の段階です）"); return; }
        std::string err;
        const std::string path = ctx.outputPath(fitsName(params.get("fileName"), "result.fits"), false);
        if (!writeFits(path, *ctx.result, bitpixOf(params), err)) throw ProcessError(err);
        ctx.info("保存: " + path);
    }

    void plannedOutputs(const std::vector<std::string>&, std::vector<std::string>& out) const override {
        out.push_back(fitsName(params.get("fileName"), "result.fits"));
    }
};

}  // namespace

void registerOutputComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "output.save_frames";
        i.name = "フレーム保存";
        i.category = "出力";
        i.description = "現在のライトフレーム（キャリブレーション済みなど）をFITSで出力フォルダに保存します。";
        i.params = {
            paramString("folder", "サブフォルダ", "calibrated"),
            paramString("prefix", "ファイル名の接頭辞", "cal_"),
            paramEnum("bitDepth", "ビット深度", bitDepthOptions(), "32f"),
        };
        registerComponent<SaveFrames>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "output.save_masters";
        i.name = "マスター保存";
        i.category = "出力";
        i.description = "作成したマスターバイアス／ダークフラット／ダーク／フラットをFITSで保存します。";
        i.params = {
            paramString("folder", "サブフォルダ", "masters"),
            paramEnum("bitDepth", "ビット深度", bitDepthOptions(), "32f"),
        };
        registerComponent<SaveMasters>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "output.save_image";
        i.name = "画像保存";
        i.category = "出力";
        i.description = "スタック後（または単一画像読み込み後）の画像をFITSで保存します。";
        i.params = {
            paramString("fileName", "ファイル名", "result.fits"),
            paramEnum("bitDepth", "ビット深度", bitDepthOptions(), "32f"),
        };
        registerComponent<SaveImage>(r, i);
    }
}

}  // namespace astro
