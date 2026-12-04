// 補修: スマート補修 (paint over a defect, it is filled from the surroundings) and
// ピクセルマッピング (map of defective sensor pixels / columns, made from a dark / flat frame, a map
// file or clicks, and repaired from the neighbouring pixels of the same color).
#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

#include "algo/Brush.hpp"
#include "algo/Inpaint.hpp"
#include "components/RepairMap.hpp"
#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "io/ImageIO.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {

// ---------------------------------------------------------------------------
// pixel map
// ---------------------------------------------------------------------------
namespace {

long long fileStamp(const std::string& path) {
    if (path.empty()) return 0;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(u8path(path), ec);
    return ec ? -1 : static_cast<long long>(t.time_since_epoch().count());
}

// median of the 8 neighbours of the same color (step 2 for Bayer images)
float ringMedianSame(const Image& img, int c, int x, int y, int step) {
    float v[8];
    int n = 0;
    for (int dy = -step; dy <= step; dy += step)
        for (int dx = -step; dx <= step; dx += step) {
            if (!dx && !dy) continue;
            const int xx = x + dx, yy = y + dy;
            if (xx < 0 || yy < 0 || xx >= img.width || yy >= img.height) continue;
            const float a = img.at(xx, yy, c);
            if (std::isfinite(a)) v[n++] = a;
        }
    if (!n) return img.at(x, y, c);
    std::nth_element(v, v + n / 2, v + n);
    return v[n / 2];
}

double robustSigma(std::vector<float> v) {
    if (v.empty()) return 0;
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    const float med = v[v.size() / 2];
    for (auto& a : v) a = std::fabs(a - med);
    std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
    return 1.4826 * v[v.size() / 2];
}

// residual of every pixel against its same-color neighbours (luminance of RGB frames)
std::vector<float> residual(const Image& D, bool ratio) {
    const int step = D.isCFA() ? 2 : 1;
    std::vector<float> r(D.planeSize());
    parallelFor(0, D.height, [&](int y) {
        for (int x = 0; x < D.width; ++x) {
            double s = 0, m = 0;
            for (int c = 0; c < std::min(D.channels, 3); ++c) {
                s += D.at(x, y, c);
                m += ringMedianSame(D, c, x, y, step);
            }
            r[size_t(y) * D.width + x] = static_cast<float>(ratio ? (m > 1e-9 ? s / m - 1.0 : 0.0) : (s - m) / D.channels);
        }
    }, 8);
    return r;
}

void addFromResidual(const Image& D, const std::vector<float>& r, double k, bool hot, bool columns, double kc,
                     PixelMap& map) {
    std::vector<float> sample;
    const size_t stride = std::max<size_t>(1, r.size() / 400000);
    for (size_t i = 0; i < r.size(); i += stride)
        if (std::isfinite(r[i])) sample.push_back(r[i]);
    const double sigma = std::max(robustSigma(sample), 1e-7);
    for (int y = 0; y < D.height; ++y)
        for (int x = 0; x < D.width; ++x) {
            const float v = r[size_t(y) * D.width + x];
            if (hot ? v > k * sigma : v < -k * sigma) map.points.push_back({x, y});
        }
    if (!columns) return;
    // columns: the median residual of each column, against the spread of these medians
    std::vector<float> col(D.width);
    for (int x = 0; x < D.width; ++x) {
        std::vector<float> c;
        c.reserve(D.height);
        for (int y = 0; y < D.height; ++y) c.push_back(r[size_t(y) * D.width + x]);
        std::nth_element(c.begin(), c.begin() + long(c.size() / 2), c.end());
        col[x] = c[c.size() / 2];
    }
    const double cs = std::max(robustSigma(col), 1e-7);
    for (int x = 0; x < D.width; ++x)
        if (std::fabs(col[x]) > kc * cs && std::fabs(col[x]) > 0.5 * sigma) map.columns.push_back(x);
}

}  // namespace

bool PixelMap::read(const std::string& path, std::string& err) {
    std::ifstream in(u8path(path));
    if (!in) { err = tr("マップファイルを開けません: ") + path; return false; }
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ls(line);
        std::string kind;
        ls >> kind;
        if (kind == "p") {
            int x, y;
            if (ls >> x >> y) points.push_back({x, y});
        } else if (kind == "c") {
            int x;
            if (ls >> x) columns.push_back(x);
        } else if (kind == "r") {
            int y;
            if (ls >> y) rows.push_back(y);
        } else {
            // plain "x y" lines
            std::istringstream ps(line);
            int x, y;
            if (ps >> x >> y) points.push_back({x, y});
        }
    }
    return true;
}

bool PixelMap::write(const std::string& path, std::string& err) const {
    std::ofstream out(u8path(path));
    if (!out) { err = tr("書き込めません: ") + path; return false; }
    out << "# AstroStudio pixel map (p x y: pixel, c x: column, r y: row; sensor pixel coordinates)\n";
    if (width > 0) out << "# size " << width << " " << height << "\n";
    for (int x : columns) out << "c " << x << "\n";
    for (int y : rows) out << "r " << y << "\n";
    for (const auto& p : points) out << "p " << p.first << " " << p.second << "\n";
    return static_cast<bool>(out);
}

void PixelMap::tidy() {
    std::sort(points.begin(), points.end());
    points.erase(std::unique(points.begin(), points.end()), points.end());
    std::sort(columns.begin(), columns.end());
    columns.erase(std::unique(columns.begin(), columns.end()), columns.end());
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
}

std::shared_ptr<const PixelMap> buildPixelMap(const ParamSet& params) {
    static std::mutex m;
    static std::map<std::string, std::shared_ptr<const PixelMap>> cache;
    const std::string dark = params.get("darkPath"), flat = params.get("flatPath"), file = params.get("mapPath");
    std::ostringstream key;
    key << dark << '|' << fileStamp(dark) << '|' << params.get("hotSigma") << '|' << flat << '|' << fileStamp(flat) << '|'
        << params.get("coldSigma") << '|' << params.get("columns") << '|' << params.get("columnSigma") << '|' << file
        << '|' << fileStamp(file) << '|' << params.get("points");
    {
        std::lock_guard<std::mutex> g(m);
        auto it = cache.find(key.str());
        if (it != cache.end()) return it->second;
    }
    auto map = std::make_shared<PixelMap>();
    std::string err;
    const bool columns = params.getBool("columns");
    if (!dark.empty()) {
        ImagePtr D = loadImage(dark, err);
        if (!D) throw ProcessError(tr("ダーク画像を読み込めません: ") + err);
        map->width = D->width;
        map->height = D->height;
        addFromResidual(*D, residual(*D, false), params.getFloat("hotSigma"), true, columns, params.getFloat("columnSigma"),
                        *map);
    }
    if (!flat.empty()) {
        ImagePtr F = loadImage(flat, err);
        if (!F) throw ProcessError(tr("フラット画像を読み込めません: ") + err);
        map->width = F->width;
        map->height = F->height;
        addFromResidual(*F, residual(*F, true), params.getFloat("coldSigma"), false, columns, params.getFloat("columnSigma"),
                        *map);
    }
    if (!file.empty() && !map->read(file, err)) throw ProcessError(err);
    // points given by hand: "x,y;x,y" (sensor pixel coordinates)
    {
        std::string text = params.get("points");
        for (char& ch : text)
            if (ch == ';' || ch == ',') ch = ' ';
        std::istringstream ps(text);
        int x, y;
        while (ps >> x >> y) map->points.push_back({x, y});
    }
    map->tidy();
    std::lock_guard<std::mutex> g(m);
    if (cache.size() > 6) cache.clear();
    cache[key.str()] = map;
    return map;
}

namespace {

class PixelMapping : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 4; }
    bool deferrable() const override { return true; }

    void apply(Image& img, ProcessContext& ctx) override {
        auto map = buildPixelMap(params);
        const bool full = img.meta.previewScale >= 0.999;
        const bool mark = params.getBool("mark");
        const int step = img.isCFA() ? 2 : 1;
        const int ox = img.meta.fullWidth > 0 ? img.meta.originX : 0;
        const int oy = img.meta.fullWidth > 0 ? img.meta.originY : 0;
        const double scale = img.meta.previewScale > 0 ? img.meta.previewScale : 1.0;
        const int w = img.width, h = img.height;
        size_t fixed = 0;
        // columns (and rows): average of the neighbouring columns of the same color
        auto columnX = [&](int sx) { return full ? sx - ox : static_cast<int>(std::floor((sx + 0.5) * scale)) - ox; };
        const int cstep = full ? step : 1;
        for (int sx : map->columns) {
            const int x = columnX(sx);
            if (x < 0 || x >= w) continue;
            for (int c = 0; c < img.channels; ++c)
                for (int y = 0; y < h; ++y) {
                    double s = 0;
                    int n = 0;
                    if (x - cstep >= 0) { s += img.at(x - cstep, y, c); ++n; }
                    if (x + cstep < w) { s += img.at(x + cstep, y, c); ++n; }
                    if (n) img.at(x, y, c) = mark ? 1.0f : static_cast<float>(s / n);
                }
            ++fixed;
        }
        for (int sy : map->rows) {
            const int y = full ? sy - oy : static_cast<int>(std::floor((sy + 0.5) * scale)) - oy;
            if (y < 0 || y >= h) continue;
            for (int c = 0; c < img.channels; ++c)
                for (int x = 0; x < w; ++x) {
                    double s = 0;
                    int n = 0;
                    if (y - cstep >= 0) { s += img.at(x, y - cstep, c); ++n; }
                    if (y + cstep < h) { s += img.at(x, y + cstep, c); ++n; }
                    if (n) img.at(x, y, c) = mark ? 1.0f : static_cast<float>(s / n);
                }
            ++fixed;
        }
        // single pixels: only at full resolution (in a downscaled preview they are averaged away)
        if (full) {
            for (const auto& p : map->points) {
                const int x = p.first - ox, y = p.second - oy;
                if (x < 0 || y < 0 || x >= w || y >= h) continue;
                for (int c = 0; c < img.channels; ++c) img.at(x, y, c) = mark ? 1.0f : ringMedianSame(img, c, x, y, step);
                ++fixed;
            }
        }
        if (full && img.meta.fullWidth == 0) {
            std::ostringstream os;
            os << tr("ピクセルマッピング: 欠陥画素 ") << map->points.size() << tr(" 個・欠陥列 ") << map->columns.size() << tr(" 本")
               << (map->rows.empty() ? "" : tr("・欠陥行 ") + std::to_string(map->rows.size()) + tr(" 本")) << tr(" を補正");
            ctx.info(os.str());
            if (map->width > 0 && (map->width != w || map->height != h))
                ctx.warn(tr("マップ（") + std::to_string(map->width) + "x" + std::to_string(map->height) +
                         tr("）と画像の大きさが違います。センサーの画素位置で補正しています"));
        }
        img.meta.history.push_back("pixel mapping");
    }
};

// ---------------------------------------------------------------------------
// スマート補修
// ---------------------------------------------------------------------------
class SmartRepair : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 96; }

    void apply(Image& img, ProcessContext& ctx) override {
        if (img.isCFA()) throw ProcessError(tr("ベイヤー画像には使えません（カラー現像の後に配置してください）"));
        const std::string strokes = params.get("strokes");
        const bool noise = params.getBool("noise");
        if (!strokes.empty()) {
            const std::vector<float> w = renderStrokes(img, strokes);
            inpaint(img, w, noise, false);
        } else if (ctx.mask && ctx.mask->width == img.width && ctx.mask->height == img.height) {
            // the area of the selection mask is filled; the mask blends the result in afterwards
            std::vector<float> w(ctx.mask->plane(0), ctx.mask->plane(0) + ctx.mask->planeSize());
            inpaint(img, w, noise, true);
        } else {
            throw ProcessError(tr("補修する部分をブラシで塗ってください（または、マスクの中にこの処理を追加してください）"));
        }
        img.meta.history.push_back("smart repair");
    }
};

}  // namespace

void registerRepairComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "repair.heal";
        i.name = tr("スマート補修");
        i.category = ASTRO_TR_KEY("補修");
        i.description = tr("人工衛星・飛行機の軌跡、ゴミの影、ホットピクセル、残った星などを塗りつぶすと、周りの明るさの変化に"
                        "合わせて埋め、周りと同じ粒状感（ノイズ）を加えます。マスクの中に追加すると、マスクの部分を補修します。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramString("strokes", tr("補修する部分（ブラシ）"), ""),
            paramFloat("brushSize", tr("ブラシの大きさ（短辺に対する %）"), 1.5, 0.1, 30.0),
            paramFloat("brushFeather", tr("ブラシのぼかし (%)"), 30.0, 0.0, 100.0),
            paramBool("noise", tr("周りと同じノイズを加える"), true),
        };
        registerComponent<SmartRepair>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "repair.pixelmap";
        i.name = tr("ピクセルマッピング");
        i.category = ASTRO_TR_KEY("補修");
        i.description = tr("センサーの欠陥画素（ホット・クール）と欠陥列のマップを、ダーク・フラット画像・マップファイル・"
                        "画像のクリックから作り、同じ色の周りの画素で補正します。カラー現像の前（ベイヤーのまま）でも使えます。");
        i.kind = ComponentKind::Transform;
        i.bayer = true;
        i.params = {
            paramFile("darkPath", tr("ダーク画像（明るい欠陥画素を探す）")),
            paramFloat("hotSigma", tr("明るい欠陥のしきい値 (σ)"), 8.0, 2.0, 100.0),
            paramFile("flatPath", tr("フラット画像（暗い欠陥画素を探す）")),
            paramFloat("coldSigma", tr("暗い欠陥のしきい値 (σ)"), 8.0, 2.0, 100.0),
            paramBool("columns", tr("欠陥列（縦の線）も探す"), true),
            paramFloat("columnSigma", tr("欠陥列のしきい値 (σ)"), 6.0, 2.0, 100.0),
            paramFile("mapPath", tr("マップファイル（読み込み）")),
            paramString("points", tr("手で指定した欠陥画素（画像をクリックで追加 x,y;x,y）"), ""),
            paramBool("mark", tr("補正せずに欠陥画素を白く表示（確認用）"), false),
        };
        registerComponent<PixelMapping>(r, i);
    }
}

}  // namespace astro
