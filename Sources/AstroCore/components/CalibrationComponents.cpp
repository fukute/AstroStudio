// Calibration transforms applied to every light frame (Bayer data kept as is)
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <sstream>

#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

void checkGeometry(const Image& img, const Image& master, const char* what) {
    if (!img.sameGeometry(master))
        throw ProcessError(std::string(what) + tr(" とライトのサイズが一致しません: ") + img.meta.sourcePath + " (" +
                           std::to_string(img.width) + "x" + std::to_string(img.height) + " / " +
                           std::to_string(master.width) + "x" + std::to_string(master.height) + ")");
    if (img.isCFA() && master.isCFA() && img.cfa != master.cfa)
        throw ProcessError(std::string(what) + tr(" とライトのベイヤー配列が一致しません"));
}

// ---------------------------------------------------------------------------
// ダーク減算
// ---------------------------------------------------------------------------
class DarkSubtract : public Component {
public:
    using Component::Component;
    bool deferrable() const override { return true; }

    void prepare(ProcessContext& ctx) override {
        dark_ = ctx.master(FrameRole::Dark);
        bias_ = ctx.master(FrameRole::Bias);
        scale_ = static_cast<float>(params.getFloat("scale"));
        pedestal_ = static_cast<float>(params.getFloat("pedestal") / 65535.0);
        mode_ = Mode::None;

        if (dark_) {
            if (ctx.darkIncludesBias) {
                mode_ = Mode::Dark;
                if (std::fabs(scale_ - 1.0f) > 1e-4f)
                    ctx.warn(tr("バイアスを含むダークに係数をかけています。正確なスケーリングにはマスターダーク作成で"
                             "「バイアスを引いて保持」を有効にしてください"));
            } else {
                mode_ = Mode::BiasPlusDark;
                if (!bias_) throw ProcessError(tr("バイアスを引いたダークですが、マスターバイアスがありません"));
            }
        } else {
            const std::string fb = params.get("fallback");
            if ((fb == "auto" || fb == "bias") && bias_) mode_ = Mode::Bias;
            else if (fb == "auto" || fb == "black") mode_ = Mode::Black;
            if (mode_ == Mode::None) {
                ctx.warn(tr("マスターダークがないため、ダーク減算をスキップします"));
                active = false;
                return;
            }
            ctx.warn(mode_ == Mode::Bias ? tr("マスターダークがないため、マスターバイアスを引きます")
                                         : tr("マスターダークがないため、RAWの黒レベルを引きます"));
        }
    }

    void apply(Image& img, ProcessContext&) override {
        if (mode_ == Mode::Dark || mode_ == Mode::BiasPlusDark) checkGeometry(img, *dark_, tr("マスターダーク"));
        if (mode_ == Mode::Bias || mode_ == Mode::BiasPlusDark) checkGeometry(img, *bias_, tr("マスターバイアス"));
        const float k = scale_, ped = pedestal_;
        const Mode mode = mode_;
        const Image* D = dark_.get();
        const Image* B = bias_.get();
        parallelFor(0, img.height * img.channels, [&](int idx) {
            const int c = idx / img.height, y = idx % img.height;
            float* r = img.row(y, c);
            const float* d = D ? D->row(y, c) : nullptr;
            const float* b = B ? B->row(y, c) : nullptr;
            switch (mode) {
                case Mode::Dark:
                    for (int x = 0; x < img.width; ++x) r[x] = r[x] - k * d[x] + ped;
                    break;
                case Mode::BiasPlusDark:
                    for (int x = 0; x < img.width; ++x) r[x] = r[x] - b[x] - k * d[x] + ped;
                    break;
                case Mode::Bias:
                    for (int x = 0; x < img.width; ++x) r[x] = r[x] - b[x] + ped;
                    break;
                case Mode::Black:
                    for (int x = 0; x < img.width; ++x) r[x] = r[x] - img.meta.blackLevel[img.groupOf(x, y, c)] + ped;
                    break;
                case Mode::None:
                    break;
            }
        }, 8);
        img.meta.history.push_back(mode == Mode::Black ? "black level subtracted" : "dark subtracted");
        // black level is no longer present in the data (the saturation level is lower by it)
        float* bl = img.meta.blackLevel;
        img.meta.whiteLevel = std::max(1e-6f, img.meta.whiteLevel - (bl[0] + bl[1] + bl[2]) / 3.0f);
        for (int k = 0; k < 3; ++k) bl[k] = 0.0f;
    }

private:
    enum class Mode { None, Dark, BiasPlusDark, Bias, Black };
    Mode mode_ = Mode::None;
    ImagePtr dark_, bias_;
    float scale_ = 1.0f, pedestal_ = 0.0f;
};

// ---------------------------------------------------------------------------
// フラット補正
// ---------------------------------------------------------------------------
class FlatDivide : public Component {
public:
    using Component::Component;
    bool deferrable() const override { return true; }

    void prepare(ProcessContext& ctx) override {
        flat_ = ctx.master(FrameRole::Flat);
        if (!flat_) {
            ctx.warn(tr("マスターフラットがないため、フラット補正をスキップします"));
            active = false;
        }
    }

    void apply(Image& img, ProcessContext&) override {
        checkGeometry(img, *flat_, tr("マスターフラット"));
        subtractBlackLevel(img);  // only the light is divided by the flat, not the sensor's pedestal
        const Image& F = *flat_;
        parallelFor(0, img.height * img.channels, [&](int idx) {
            const int c = idx / img.height, y = idx % img.height;
            float* r = img.row(y, c);
            const float* f = F.row(y, c);
            for (int x = 0; x < img.width; ++x) r[x] /= f[x];
        }, 8);
        img.meta.history.push_back("flat field corrected");
    }

private:
    ImagePtr flat_;
};

// ---------------------------------------------------------------------------
// ホット／クールピクセル除去（CFA対応：同色の近傍画素で置換）
// ---------------------------------------------------------------------------
float ringMedian(const Image& img, int c, int x, int y, int step) {
    float v[8];
    int n = 0;
    for (int dy = -step; dy <= step; dy += step)
        for (int dx = -step; dx <= step; dx += step) {
            if (!dx && !dy) continue;
            int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= img.width || yy >= img.height) continue;
            v[n++] = img.at(xx, yy, c);
        }
    if (n == 0) return img.at(x, y, c);
    std::nth_element(v, v + n / 2, v + n);
    float m = v[n / 2];
    if ((n & 1) == 0) m = 0.5f * (m + *std::max_element(v, v + n / 2));
    return m;
}

class Cosmetic : public Component {
public:
    using Component::Component;
    bool deferrable() const override { return true; }

    void prepare(ProcessContext& ctx) override {
        useMap_ = params.getBool("useDarkMap");
        detect_ = params.getBool("detect");
        hotSigma_ = static_cast<float>(params.getFloat("hotSigma"));
        coldSigma_ = static_cast<float>(params.getFloat("coldSigma"));

        if (useMap_ && !ctx.hotPixelMapValid) {
            ctx.hotPixels.clear();
            ImagePtr dark = ctx.master(FrameRole::Dark);
            if (dark) {
                // Hot pixel = much brighter than its same-colored neighbours. Using the
                // local median (not the global one) keeps amp glow / gradients out of the map.
                const float k = static_cast<float>(params.getFloat("darkSigma"));
                const Image& D = *dark;
                const int step = D.isCFA() ? 2 : 1;
                std::vector<float> resid(D.planeSize());
                parallelFor(0, D.height, [&](int y) {
                    for (int x = 0; x < D.width; ++x)
                        resid[static_cast<size_t>(y) * D.width + x] = D.at(x, y) - ringMedian(D, 0, x, y, step);
                }, 16);
                Image R(D.width, D.height, 1, D.cfa);
                R.data = resid;
                ImageStats st = computeStats(R, 2000000);
                for (int y = 0; y < D.height; ++y)
                    for (int x = 0; x < D.width; ++x) {
                        int g = D.groupOf(x, y, 0);
                        double sigma = std::max(st.g[g].sigma(), 0.5 / 65535.0);
                        if (R.at(x, y) > st.g[g].median + k * sigma)
                            ctx.hotPixels.push_back(static_cast<uint32_t>(static_cast<size_t>(y) * D.width + x));
                    }
                ctx.hotPixelMapValid = true;
                const double pct = 100.0 * ctx.hotPixels.size() / D.planeSize();
                std::ostringstream os;
                os.precision(3);
                os << tr("マスターダークからホットピクセル ") << ctx.hotPixels.size() << tr(" 個 (") << pct << tr("%) を検出");
                ctx.info(os.str());
                if (pct > 1.0) ctx.warn(tr("ホットピクセルが多すぎます。ダークのシグマ値を大きくしてください"));
            } else {
                ctx.info(tr("マスターダークがないため、ホットピクセルマップは使用しません"));
            }
        }
        if (!(useMap_ && ctx.hotPixelMapValid) && !detect_) active = false;
    }

    void apply(Image& img, ProcessContext& ctx) override {
        const int step = img.isCFA() ? 2 : 1;
        size_t fixedMap = 0, fixedHot = 0, fixedCold = 0;

        if (useMap_ && ctx.hotPixelMapValid && img.planeSize() > 0) {
            for (int c = 0; c < img.channels; ++c)
                for (uint32_t idx : ctx.hotPixels) {
                    if (idx >= img.planeSize()) continue;
                    int x = static_cast<int>(idx % img.width), y = static_cast<int>(idx / img.width);
                    img.at(x, y, c) = ringMedian(img, c, x, y, step);
                    ++fixedMap;
                }
        }

        if (detect_) {
            ImageStats st = computeStats(img, 1000000);
            for (int c = 0; c < img.channels; ++c) {
                // pass 1: local median of same-colored neighbours
                std::vector<float> med(img.planeSize());
                parallelFor(0, img.height, [&](int y) {
                    for (int x = 0; x < img.width; ++x) med[static_cast<size_t>(y) * img.width + x] = ringMedian(img, c, x, y, step);
                }, 16);
                // pass 2: decide (isolated outliers only, so star cores survive)
                std::vector<uint32_t> hot, cold;
                std::mutex mtx;
                parallelFor(0, img.height, [&](int y) {
                    std::vector<uint32_t> lh, lc;
                    for (int x = 0; x < img.width; ++x) {
                        const size_t i = static_cast<size_t>(y) * img.width + x;
                        const int g = img.groupOf(x, y, c);
                        const double sigma = std::max(st.g[g].sigma(), 0.5 / 65535.0);
                        const float v = img.at(x, y, c);
                        const float ex = v - med[i];
                        if (hotSigma_ > 0 && ex > hotSigma_ * sigma) {
                            float maxNb = -1e30f;
                            for (int dy = -1; dy <= 1; ++dy)
                                for (int dx = -1; dx <= 1; ++dx) {
                                    if (!dx && !dy) continue;
                                    int xx = x + dx, yy = y + dy;
                                    if (xx < 0 || yy < 0 || xx >= img.width || yy >= img.height) continue;
                                    size_t j = static_cast<size_t>(yy) * img.width + xx;
                                    maxNb = std::max(maxNb, img.at(xx, yy, c) - med[j]);
                                }
                            if (maxNb < 0.3f * ex) lh.push_back(static_cast<uint32_t>(i));
                        } else if (coldSigma_ > 0 && -ex > coldSigma_ * sigma) {
                            lc.push_back(static_cast<uint32_t>(i));
                        }
                    }
                    std::lock_guard<std::mutex> lock(mtx);
                    hot.insert(hot.end(), lh.begin(), lh.end());
                    cold.insert(cold.end(), lc.begin(), lc.end());
                }, 16);
                float* p = img.plane(c);
                for (uint32_t i : hot) p[i] = med[i];
                for (uint32_t i : cold) p[i] = med[i];
                fixedHot += hot.size();
                fixedCold += cold.size();
            }
        }
        std::ostringstream os;
        os << "cosmetic: map " << fixedMap << " hot " << fixedHot << " cold " << fixedCold;
        img.meta.history.push_back(os.str());
    }

private:
    bool useMap_ = true, detect_ = false;
    float hotSigma_ = 8.0f, coldSigma_ = 0.0f;
};

}  // namespace

void registerCalibrationComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "calib.dark";
        i.name = tr("ダーク減算");
        i.category = ASTRO_TR_KEY("キャリブレーション");
        i.description = tr("ライトからマスターダークを引き、熱ノイズ・アンプグロー・ホットピクセルを抑えます。"
                        "ベイヤー配列のまま処理します。");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramFloat("scale", tr("ダーク係数"), 1.0, 0.0, 3.0, tr("通常は 1.0")),
            paramFloat("pedestal", tr("ペデスタル (ADU)"), 0.0, 0.0, 5000.0, tr("減算後に加える一定値（負値の回避用）")),
            paramEnum("fallback", tr("ダークがない場合"),
                      {{"auto", tr("自動（バイアス→黒レベル）")}, {"bias", tr("バイアスを引く")},
                       {"black", tr("黒レベルを引く")}, {"none", tr("何もしない")}},
                      "auto"),
        };
        registerComponent<DarkSubtract>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "calib.flat";
        i.name = tr("フラット補正");
        i.category = ASTRO_TR_KEY("キャリブレーション");
        i.description = tr("正規化したマスターフラットで割り、周辺減光やゴミの影を補正します。");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        registerComponent<FlatDivide>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "calib.cosmetic";
        i.name = tr("ホット/クールピクセル除去");
        i.category = ASTRO_TR_KEY("キャリブレーション");
        i.description = tr("マスターダークから作ったホットピクセルマップと、各フレームでの孤立点検出で欠陥画素を"
                        "同色の近傍画素から補間します。");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramBool("useDarkMap", tr("マスターダークのマップを使う"), true),
            paramFloat("darkSigma", tr("マップのしきい値 (σ)"), 5.0, 1.0, 50.0),
            paramBool("detect", tr("各フレームで孤立点を検出"), false),
            paramFloat("hotSigma", tr("ホット検出 (σ)"), 8.0, 0.0, 100.0, tr("0 で無効")),
            paramFloat("coldSigma", tr("クール検出 (σ)"), 0.0, 0.0, 100.0, tr("0 で無効")),
        };
        registerComponent<Cosmetic>(r, i);
    }
}

}  // namespace astro
