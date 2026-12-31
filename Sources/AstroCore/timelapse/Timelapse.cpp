#include "timelapse/Timelapse.hpp"

#include "core/SystemInfo.hpp"
#include "timelapse/TimelapseDetail.hpp"

#include <algorithm>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <cmath>
#include <map>
#include <random>

#include "algo/ColorSpace.hpp"
#include "algo/Demosaic.hpp"
#include "algo/Filters.hpp"
#include "algo/Resample.hpp"
#include "core/FrameMeasures.hpp"
#include "core/Parallel.hpp"
#include "core/Progress.hpp"
#include "gpu/Gpu.hpp"
#include "pipeline/Component.hpp"
#include "pipeline/Context.hpp"
#include "pipeline/Json.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace tl {
namespace detail {

std::unique_ptr<Component> prepareStep(const std::string& id, const std::vector<std::pair<std::string, std::string>>& params) {
    auto c = Registry::instance().create(id);
    if (!c) throw ProcessError(tr("不明な処理: ") + id);
    for (const auto& kv : params) c->params.set(kv.first, kv.second);
    if (c->info().kind != ComponentKind::Transform) throw ProcessError(c->info().name + tr(" は画像の処理ではありません"));
    Progress quiet;
    ProcessContext ctx;
    ctx.progress = &quiet;
    ctx.imageStage = true;
    c->prepare(ctx);
    if (!c->active || c->isMaskOperation()) return nullptr;
    return c;
}

void runStep(const std::string& id, const std::vector<std::pair<std::string, std::string>>& params, Image& img) {
    auto c = Registry::instance().create(id);
    if (!c) throw ProcessError(tr("不明な処理: ") + id);
    for (const auto& kv : params) c->params.set(kv.first, kv.second);
    if (c->info().kind != ComponentKind::Transform) throw ProcessError(c->info().name + tr(" は画像の処理ではありません"));
    Progress quiet;
    ProcessContext ctx;
    ctx.progress = &quiet;
    ctx.imageStage = true;
    checkBayerInput(*c, img);
    c->prepare(ctx);
    if (c->active && !c->isMaskOperation()) c->apply(img, ctx);
}

RawLevels rawLevels(const Image& in, const RenderOptions& o) {
    RawLevels L;
    const float white = in.meta.whiteLevel > 0 ? in.meta.whiteLevel : 1.0f;
    for (int c = 0; c < 3; ++c) {
        L.black[c] = in.meta.blackLevel[c];
        L.den[c] = std::max(1e-6f, white - L.black[c]);
    }
    const float* m = in.meta.camMul;
    L.cameraWB = o.wb == "camera" && !(m[0] == 1.0f && m[1] == 1.0f && m[2] == 1.0f) && m[1] > 0;
    if (L.cameraWB)
        for (int c = 0; c < 3; ++c) L.gain[c] = float(double(m[c]) / m[1]);
    // blown highlights: where the sensor is full (clipped) every colour stays at the same level, so
    // lights stay white. Without this the red and blue of a clipped pixel are multiplied above the
    // green and the light turns magenta. (Not with the median white balance: it is applied later.)
    L.clip = o.clipHighlights && o.wb != "median";
    const int W = in.width, H = in.height;
    std::vector<float> rowMax(size_t(H), 0.0f), rowMin(size_t(H), 0.0f);
    parallelFor(0, H, [&](int y) {
        float mx = 0, mn = 0;
        const float* r = in.row(y);
        for (int x = 0; x < W; ++x) {
            const int c = cfaColorAt(in.cfa, x, y);
            const float v = (r[x] - L.black[c]) / L.den[c];
            mx = std::max(mx, v);
            mn = std::min(mn, v * L.gain[c]);
        }
        rowMax[size_t(y)] = mx;
        rowMin[size_t(y)] = mn;
    }, 32);
    L.minimum = H > 0 ? *std::min_element(rowMin.begin(), rowMin.end()) : 0.0f;
    if (!L.clip) return L;
    // the level where the sensor is full: 1.0, or a lower level where many pixels pile up
    float sat = 1.0f;
    const float mx = H > 0 ? *std::max_element(rowMax.begin(), rowMax.end()) : 0.0f;
    if (mx > 0.6f && mx < 1.0f) {
        std::vector<size_t> rowNear(size_t(H), 0);
        parallelFor(0, H, [&](int y) {
            size_t n = 0;
            const float* r = in.row(y);
            for (int x = 0; x < W; ++x) {
                const int c = cfaColorAt(in.cfa, x, y);
                n += (r[x] - L.black[c]) / L.den[c] >= mx * 0.998f;
            }
            rowNear[size_t(y)] = n;
        }, 32);
        size_t near = 0;
        for (size_t n : rowNear) near += n;
        if (near > in.data.size() / 200000 + 8) sat = mx;
    }
    sat *= 0.995f;  // a little below: the last values before the clip are noisy
    L.level = sat * std::min(L.gain[0], std::min(L.gain[1], L.gain[2]));
    L.minimum = std::min(L.minimum, L.level);
    return L;
}

bool preResize(int w, int h, const RenderOptions& o, int& outW, int& outH) {
    // smaller first: small renders (analysis / preview) and videos smaller than the frame
    double scale = 1.0;
    int exactW = 0, exactH = 0;  // without rotation: the size whose crop is exactly the video
    if (o.maxDim > 0) scale = std::min(1.0, double(o.maxDim) / std::max(w, h));
    if (o.width > 0 && o.height > 0) {
        double cw = 1, ch = 1, angle = 0;
        for (const auto& kv : o.crop) {
            if (kv.first == "w") cw = std::atof(kv.second.c_str());
            if (kv.first == "h") ch = std::atof(kv.second.c_str());
            if (kv.first == "angle") angle = std::atof(kv.second.c_str());
        }
        // keep a little more than needed when the crop rotates (it resamples once more)
        const double margin = std::fabs(angle) > 1e-6 ? 1.15 : 1.0;
        const double need = margin * std::max(o.width / std::max(1.0, cw * w), o.height / std::max(1.0, ch * h));
        scale = std::min(scale, std::max(need, 0.05));
        if (margin == 1.0 && o.maxDim <= 0 && cw > 0 && ch > 0) {
            exactW = int(std::lround(o.width / cw));
            exactH = int(std::lround(o.height / ch));
            if (exactW > w || exactH > h) exactW = exactH = 0;  // enlarging: at the end
        }
    }
    if (exactW > 0) {
        // one resample only: the crop of this size is the size of the video
        outW = exactW;
        outH = exactH;
        return exactW != w || exactH != h;
    }
    if (scale < 0.999) {
        outW = std::max(1, int(std::lround(w * scale)));
        outH = std::max(1, int(std::lround(h * scale)));
        return true;
    }
    return false;
}

double calmSigma(int photoWidth, int width) {
    const double sigma = 1.7 * width / std::max(1, photoWidth);
    return sigma < 0.35 ? 0.0 : sigma;  // (a small picture: many pixels of the photo in each of its own)
}

void calmColour(Image& img, double sigma) {
    if (sigma <= 0 || img.channels != 3) return;
    const int W = img.width, H = img.height;
    const size_t n = img.planeSize();
    std::vector<float> r(n), g(n), b(n);
    gaussianBlurPlane(img.plane(0), r.data(), W, H, sigma);
    gaussianBlurPlane(img.plane(1), g.data(), W, H, sigma);
    gaussianBlurPlane(img.plane(2), b.data(), W, H, sigma);
    const float* G = img.plane(1);
    parallelFor(0, H, [&](int y) {
        for (size_t i = size_t(y) * W, e = i + W; i < e; ++i) {
            const float gw = g[i], d = G[i] - gw;
            const float t = std::min(1.0f, std::max(0.0f, d / (0.3f * std::max(0.0f, gw) + 0.015f) - 1.0f));
            const float keep = t * t * (3.0f - 2.0f * t);
            for (int c = 0; c < 3; c += 2) {
                float& p = img.plane(c)[i];
                const float w = c == 0 ? r[i] : b[i];
                const float k = std::min(3.0f, std::max(0.0f, (w + kCalmLevel) / std::max(1e-6f, gw + kCalmLevel)));
                const float v = w + k * d;
                p = v + keep * (p - v);
            }
        }
    }, 32);
}

void resizeMeta(ImageMeta& meta, int inW, int inH, int outW, int outH) {
    scalePhotoMap(meta, inW, inH, outW, outH);
    meta.originX = meta.originY = meta.fullWidth = meta.fullHeight = 0;
    meta.statsSource.reset();
    meta.previewScale = meta.previewScale * std::min(double(outW) / inW, double(outH) / inH);
}

void startPhotoMap(ImageMeta& meta, int w, int h, const RenderOptions& o) {
    setPhotoMap(meta, w, h);
    meta.ground = o.ground;
}

}  // namespace detail

namespace {

void runComponent(const std::string& id, const std::vector<std::pair<std::string, std::string>>& params, Image& img) {
    detail::runStep(id, params, img);
}

std::vector<std::pair<std::string, std::string>> members(const Json& o) {
    std::vector<std::pair<std::string, std::string>> out;
    if (o.isObject())
        for (const auto& m : o.members()) out.push_back({m.first, m.second.toText()});
    return out;
}

}  // namespace

std::vector<Step> parseSteps(const std::string& json) {
    std::vector<Step> out;
    if (json.empty()) return out;
    Json root;
    std::string err;
    if (!Json::parse(json, root, err)) throw ProcessError(tr("処理の指定が読めません: ") + err);
    if (!root.isArray()) throw ProcessError(tr("処理の指定は配列です"));
    for (const auto& it : root.items()) {
        Step s;
        if (const Json* id = it.get("id")) s.id = id->toText();
        if (const Json* p = it.get("params")) s.params = members(*p);
        if (const Json* u = it.get("uid")) s.uid = u->toText();
        if (!s.id.empty()) out.push_back(std::move(s));
    }
    return out;
}

RenderOptions parseOptions(const std::string& json) {
    RenderOptions o;
    if (json.empty()) return o;
    Json root;
    std::string err;
    if (!Json::parse(json, root, err)) throw ProcessError(tr("レンダリングの指定が読めません: ") + err);
    if (const Json* v = root.get("debayer")) o.debayer = v->toText();
    if (const Json* v = root.get("wb")) o.wb = v->toText();
    if (const Json* v = root.get("matrix")) o.cameraMatrix = v->toText() != "false" && v->toText() != "0";
    if (const Json* v = root.get("ev")) o.ev = std::atof(v->toText().c_str());
    if (const Json* v = root.get("maxDim")) o.maxDim = std::atoi(v->toText().c_str());
    if (const Json* v = root.get("width")) o.width = std::atoi(v->toText().c_str());
    if (const Json* v = root.get("height")) o.height = std::atoi(v->toText().c_str());
    if (const Json* v = root.get("crop")) o.crop = members(*v);
    if (const Json* v = root.get("memoryMB")) o.memoryMB = std::max(0.0, std::atof(v->toText().c_str()));
    // the ridge traced on the photo: [[x, y], …] fractions of the photo; groundFeather: its soft edge
    if (const Json* v = root.get("ground"))
        if (v->isArray()) {
            auto g = std::make_shared<GroundLine>();
            for (const auto& pt : v->items())
                if (pt.isArray() && pt.items().size() >= 2) {
                    const double x = pt.items()[0].asNumber(std::atof(pt.items()[0].toText().c_str()));
                    const double y = pt.items()[1].asNumber(std::atof(pt.items()[1].toText().c_str()));
                    if (std::isfinite(x) && std::isfinite(y)) g->points.emplace_back(x, y);
                }
            std::sort(g->points.begin(), g->points.end());
            if (const Json* f = root.get("groundFeather")) g->feather = std::max(1e-4, std::atof(f->toText().c_str()));
            if (g->points.size() >= 2) o.ground = g;
        }
    if (const Json* g = root.get("grid")) {
        if (const Json* v = g->get("cols")) o.gridCols = std::atoi(v->toText().c_str());
        if (const Json* v = g->get("rows")) o.gridRows = std::atoi(v->toText().c_str());
        if (const Json* v = g->get("values"))
            for (const auto& it : v->items()) o.grid.push_back(std::atof(it.toText().c_str()));
        if (o.gridCols <= 0 || o.gridRows <= 0 || int(o.grid.size()) != o.gridCols * o.gridRows) {
            o.gridCols = o.gridRows = 0;
            o.grid.clear();
        }
    }
    if (const Json* v = root.get("linear")) o.keepLinear = v->toText() == "true" || v->toText() == "1";
    if (const Json* v = root.get("fast")) o.fast = !(v->toText() == "false" || v->toText() == "0");
    if (const Json* v = root.get("highlights")) o.clipHighlights = v->toText() != "none";
    if (const Json* m = root.get("measures"))
        if (m->isObject())
            for (const auto& kv : m->members()) {
                std::vector<double> nums;
                for (const auto& it : kv.second.items()) nums.push_back(it.asNumber(std::atof(it.toText().c_str())));  // (full precision)
                if (!nums.empty()) o.measures[kv.first] = std::move(nums);
            }
    if (const Json* v = root.get("recordMeasures")) o.recordMeasures = !(v->toText() == "false" || v->toText() == "0");
    return o;
}

MeasureReport& lastMeasures() {
    static thread_local MeasureReport r;
    return r;
}

namespace {
// the mean without the lowest and highest 20 % (a measurement that jumped in one frame does not count)
double trimmedMean(std::vector<double>& v) {
    std::sort(v.begin(), v.end());
    const size_t cut = v.size() >= 5 ? v.size() / 5 : 0;
    double s = 0;
    for (size_t i = cut; i < v.size() - cut; ++i) s += v[i];
    return s / double(v.size() - 2 * cut);
}
}  // namespace

std::vector<Measures> smoothMeasures(const std::vector<const Measures*>& frames, int window) {
    const int n = int(frames.size());
    std::vector<Measures> out(size_t(std::max(0, n)));
    const int half = std::max(0, window / 2);
    // every measurement and how many numbers it usually has
    std::map<std::string, std::map<size_t, int>> lengths;
    for (const Measures* f : frames)
        if (f)
            for (const auto& kv : *f) ++lengths[kv.first][kv.second.size()];
    std::vector<double> column;
    for (const auto& entry : lengths) {
        const std::string& key = entry.first;
        size_t L = 0;
        int most = 0;
        for (const auto& c : entry.second)
            if (c.second > most) { most = c.second; L = c.first; }
        if (L == 0) continue;
        // the frames that have it (with the usual count)
        std::vector<int> have;
        std::vector<const std::vector<double>*> values;
        for (int i = 0; i < n; ++i) {
            if (!frames[size_t(i)]) continue;
            auto it = frames[size_t(i)]->find(key);
            if (it == frames[size_t(i)]->end() || it->second.size() != L) continue;
            have.push_back(i);
            values.push_back(&it->second);
        }
        // frames between two measured ones (not more than a window apart: the app measures only every few
        // frames) get the values on the straight line between them, so that the mean over the window moves on
        // from frame to frame (not in steps where a measured frame comes in)
        std::vector<std::vector<double>> filled;
        std::vector<int> at;
        for (size_t k = 0; k < have.size(); ++k) {
            filled.push_back(*values[k]);
            at.push_back(have[k]);
            if (k + 1 < have.size()) {
                const int a = have[k], b = have[k + 1];
                if (window > 1 && b - a > 1 && b - a <= window) {
                    for (int j = a + 1; j < b; ++j) {
                        const double t = double(j - a) / double(b - a);
                        std::vector<double> v(L);
                        for (size_t c = 0; c < L; ++c) v[c] = (1.0 - t) * (*values[k])[c] + t * (*values[k + 1])[c];
                        filled.push_back(std::move(v));
                        at.push_back(j);
                    }
                }
            }
        }
        size_t lo = 0, hi = 0;
        for (int i = 0; i < n; ++i) {
            while (lo < at.size() && at[lo] < i - half) ++lo;
            while (hi < at.size() && at[hi] <= i + half) ++hi;
            if (lo >= hi) continue;  // none near this frame
            std::vector<double> v(L);
            for (size_t c = 0; c < L; ++c) {
                column.clear();
                for (size_t k = lo; k < hi; ++k) column.push_back(filled[k][c]);
                v[c] = trimmedMean(column);
            }
            out[size_t(i)][key] = std::move(v);
        }
    }
    return out;
}

int stepMeasures(const Step& step, int& unsmoothable) {
    unsmoothable = 0;
    // a small linear test picture: a sky with a gradient, some stars and noise
    const int w = 160, h = 108;
    Image img(w, h, 3);
    std::mt19937 rng(11);
    std::normal_distribution<float> nd(0.0f, 0.004f);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) img.at(x, y, c) = 0.05f + 0.03f * float(x) / w + 0.02f * float(y) / h + nd(rng);
    for (int k = 0; k < 40; ++k) {
        const int sx = 4 + int(rng() % unsigned(w - 8)), sy = 4 + int(rng() % unsigned(h - 8));
        for (int dy = -2; dy <= 2; ++dy)
            for (int dx = -2; dx <= 2; ++dx)
                for (int c = 0; c < 3; ++c) img.at(sx + dx, sy + dy, c) += 0.6f * std::exp(-0.5f * float(dx * dx + dy * dy) / 1.2f);
    }
    MeasureSession session(nullptr, true);
    MeasureSession::Scope scope(&session);
    try {
        MeasureSession::Step ms(step.measureKey(0));
        runComponent(step.id, step.params, img);
    } catch (...) {
    }
    unsmoothable = session.unsmoothable;
    return int(session.recorded.size()) + session.unsmoothable;
}

Timings& lastTimings() {
    static thread_local Timings t;
    return t;
}

bool quickDevelopment(const Image& in, const RenderOptions& o) {
    if (!in.isCFA()) return false;
    if (o.maxDim > 0) return true;
    if (!o.fast || o.width <= 0 || o.height <= 0) return false;
    double cw = 1, ch = 1;
    for (const auto& kv : o.crop) {
        if (kv.first == "w") cw = std::atof(kv.second.c_str());
        if (kv.first == "h") ch = std::atof(kv.second.c_str());
    }
    // the part of the photo the video needs, relative to the photo
    const double required = std::max(o.width / std::max(1.0, cw * in.width), o.height / std::max(1.0, ch * in.height));
    return required <= 0.5;
}

namespace {
void cameraMatrix(Image& img, const RenderOptions& o) {
    if (o.cameraMatrix && img.meta.hasColorMatrix && img.channels == 3 && !img.meta.displayReferred)
        runComponent("color.camera_matrix", {{"strength", "1"}}, img);
}

// development without the colour matrix (linear: it is applied after the downscale, on fewer pixels)
ImagePtr developRaw(const Image& in, const RenderOptions& o, bool& matrixPending, detail::StepClock* ck) {
    matrixPending = false;
    auto img = std::make_shared<Image>(in);
    if (!in.isCFA()) {
        if (ck) ck->mark("develop.copy", &Timings::develop);
        return img;
    }
    // black / white level (the sensor range becomes 0..1), white balance, blown highlights
    const detail::RawLevels L = detail::rawLevels(in, o);
    parallelFor(0, img->height, [&](int y) {
        float* r = img->row(y);
        for (int x = 0; x < img->width; ++x) r[x] = detail::developSample(r[x], cfaColorAt(img->cfa, x, y), L);
    }, 16);
    for (float& b : img->meta.blackLevel) b = 0;
    img->meta.whiteLevel = 1.0f;
    if (L.cameraWB) {
        for (float& v : img->meta.camMul) v = 1.0f;  // applied once
        img->meta.history.push_back("WB camera (highlights kept white)");
    }
    if (o.wb == "median") runComponent("color.white_balance", {{"mode", "median"}}, *img);
    if (ck) ck->mark("develop.levels", &Timings::develop);
    runComponent("color.debayer", {{"method", quickDevelopment(in, o) ? "superpixel" : o.debayer}}, *img);
    // super pixel: half size (radii of the adjustments are given in pixels of the original)
    if (img->width != in.width) img->meta.previewScale *= double(img->width) / in.width;
    if (ck) ck->mark("develop.demosaic", &Timings::develop);
    matrixPending = o.cameraMatrix && img->meta.hasColorMatrix;
    return img;
}
}  // namespace

namespace {
// rows of a band of developBands: about this many samples of the mosaic. (RCD holds about 14 planes of a band at a
// time; planes under 16 MB: on iPhone / iPad larger ones go to the storage when the memory is short, MemoryGuard.cpp)
constexpr size_t kDevelopBand = size_t(2) << 20;

// developRaw and the downscale after it in one go, in bands of rows: the photo in full colour never exists as a whole
// (36 MP: 430 MB, with the levels and the passes of the downscale 1 GB; on an iPhone with little memory left that was
// done on the storage, 35 s a photo). The same pixels as one after the other. nullptr: not for this photo.
ImagePtr developBands(const Image& in, const RenderOptions& o, bool& matrixPending, detail::StepClock& ck) {
    matrixPending = false;
    if (!in.isCFA() || o.wb == "median" || in.width < 64 || in.height < 64) return nullptr;  // (the median: of the whole photo)
    using clock = std::chrono::steady_clock;
    auto since = [](clock::time_point& t) {
        const auto now = clock::now();
        const double s = std::chrono::duration<double>(now - t).count();
        t = now;
        return s;
    };
    auto t0 = clock::now();
    const bool quick = quickDevelopment(in, o);
    const DemosaicMethod method = quick ? DemosaicMethod::SuperPixel
                                  : o.debayer == "bilinear" ? DemosaicMethod::Bilinear
                                  : o.debayer == "superpixel" ? DemosaicMethod::SuperPixel : DemosaicMethod::RCD;
    const bool half = method == DemosaicMethod::SuperPixel;
    const int W = half ? in.width / 2 : in.width, H = half ? in.height / 2 : in.height;
    int outW = W, outH = H;
    const bool resized = detail::preResize(W, H, o, outW, outH);
    if (!resized) { outW = W; outH = H; }
    const detail::RawLevels L = detail::rawLevels(in, o);
    const float shift = std::max(0.0f, -L.minimum);  // (rcdShift of the developed mosaic)
    double levels = since(t0), demosaicing = 0, resizing = 0;

    auto img = std::make_shared<Image>(outW, outH, 3);
    img->meta = in.meta;
    for (float& b : img->meta.blackLevel) b = 0;
    img->meta.whiteLevel = 1.0f;
    if (L.cameraWB) {
        for (float& v : img->meta.camMul) v = 1.0f;  // applied once
        img->meta.history.push_back("WB camera (highlights kept white)");
    }
    img->meta.history.push_back("debayer " + (quick ? std::string("superpixel") : o.debayer) + " (" + cfaName(in.cfa) + ")");
    // super pixel: half size (radii of the adjustments are given in pixels of the original)
    if (W != in.width) img->meta.previewScale *= double(W) / in.width;
    detail::startPhotoMap(img->meta, W, H, o);  // where the pixels are on the photo (the ground)
    if (resized) detail::resizeMeta(img->meta, W, H, outW, outH);

    const ResampleTaps tx = resampleTaps(W, outW), ty = resampleTaps(H, outH);
    auto firstRow = [&](int y) { return resized ? *std::min_element(ty.index.begin() + ty.offset[size_t(y)], ty.index.begin() + ty.offset[size_t(y) + 1]) : y; };
    auto lastRow = [&](int y) { return resized ? *std::max_element(ty.index.begin() + ty.offset[size_t(y)], ty.index.begin() + ty.offset[size_t(y) + 1]) : y; };
    const int band = std::max(48, int(kDevelopBand / size_t(in.width)) / (half ? 2 : 1));  // rows of the colour image
    std::vector<float> across;
    for (int y0 = 0; y0 < outH;) {
        // the rows of the result whose rows of the photo are in this band (at least one)
        const int r0 = firstRow(y0);
        int y1 = y0 + 1, r1 = lastRow(y0) + 1;
        while (y1 < outH && lastRow(y1) < r0 + band) r1 = std::max(r1, lastRow(y1++) + 1);
        int oy = 0;
        const Image rgb = demosaicRows(in.width, in.height, in.cfa, method, shift, r0, r1, [&](int y, float* d) {
            const float* s = in.row(y);
            for (int x = 0; x < in.width; ++x) d[x] = detail::developSample(s[x], cfaColorAt(in.cfa, x, y), L);
        }, oy);
        demosaicing += since(t0);
        const int rows = r1 - r0;
        if (!resized) {
            parallelFor(0, 3 * rows, [&](int k) {
                const float* s = rgb.row(r0 + k % rows - oy, k / rows);
                std::copy(s, s + W, img->row(y0 + k % rows, k / rows));
            }, 16);
        } else {
            across.resize(size_t(outW) * rows * 3);
            parallelFor(0, 3 * rows, [&](int k) {
                resampleRow(rgb.row(r0 + k % rows - oy, k / rows), across.data() + size_t(k) * outW, outW, tx);
            }, 8);
            const int n = y1 - y0;
            parallelFor(0, 3 * n, [&](int k) {
                std::vector<float> weights(size_t(outW), 0.0f);
                const float* plane = across.data() + size_t(k / n) * rows * outW;
                resampleColumn(img->row(y0 + k % n, k / n), outW, y0 + k % n, ty, weights.data(),
                               [&](int r) { return plane + size_t(r - r0) * outW; });
            }, 4);
        }
        resizing += since(t0);
        y0 = y1;
    }
    ck.add("develop.levels", &Timings::develop, levels);
    ck.add("develop.demosaic", &Timings::develop, demosaicing);
    if (resized) ck.add("develop.resize", &Timings::develop, resizing);
    matrixPending = o.cameraMatrix && img->meta.hasColorMatrix;
    return img;
}
}  // namespace

ImagePtr develop(const Image& in, const RenderOptions& o) {
    bool pending = false;
    ImagePtr img = developRaw(in, o, pending, nullptr);
    if (pending) cameraMatrix(*img, o);
    return img;
}

Image resize(const Image& in, int w, int h) {
    w = std::max(1, w);
    h = std::max(1, h);
    if (w == in.width && h == in.height) return in;
    Image out(w, h, in.channels);
    resamplePlanes(in.data.data(), in.width, in.height, in.channels, out.data.data(), w, h);
    out.meta = in.meta;
    detail::resizeMeta(out.meta, in.width, in.height, w, h);
    return out;
}

namespace {
// owner: the caller's hold on the photo, let go once it is developed (its memory is free for the steps)
ImagePtr renderCPU(const Image& source, const std::vector<Step>& steps, const RenderOptions& o, Timings& t,
                   ImagePtr* owner = nullptr) {
    detail::StepClock ck(t, false);
    bool matrixPending = false;
    ImagePtr img = developBands(source, o, matrixPending, ck);
    int sw = 0, sh = 0;
    if (!img && !source.isCFA() && detail::preResize(source.width, source.height, o, sw, sh)) {
        // a developed picture (JPEG …): reduced as it is read, without a copy of the whole (a 50 MP photo of a phone:
        // 600 MB each; Android ended the app)
        img = std::make_shared<Image>(resize(source, sw, sh));
        detail::startPhotoMap(img->meta, source.width, source.height, o);
        scalePhotoMap(img->meta, source.width, source.height, sw, sh);
        ck.mark("develop.resize", &Timings::develop);
    }
    if (!img) {
        img = developRaw(source, o, matrixPending, &ck);
        detail::startPhotoMap(img->meta, img->width, img->height, o);  // where the pixels are on the photo (the ground)
        int w = 0, h = 0;
        if (detail::preResize(img->width, img->height, o, w, h)) {
            *img = resize(*img, w, h);
            ck.mark("develop.resize", &Timings::develop);
        }
    }
    if (source.isCFA() && img->width < source.width) {
        if (const double sigma = detail::calmSigma(source.width, img->width)) {
            detail::calmColour(*img, sigma);
            ck.mark("develop.calm", &Timings::develop);
        }
    }
    if (owner) owner->reset();
    // the colour matrix is linear like the downscale: applied on the smaller image
    if (matrixPending && o.cameraMatrix && img->meta.hasColorMatrix && img->channels == 3 && !img->meta.displayReferred) {
        cameraMatrix(*img, o);
        ck.mark("develop.matrix", &Timings::develop);
    }
    // exposure offset and the area map are for the whole photo; then the part of the video only
    // goes through the recipe (fewer pixels)
    if (o.ev != 0.0 || (o.gridCols > 0 && o.gridRows > 0 && int(o.grid.size()) == o.gridCols * o.gridRows)) {
        applyExposure(*img, o.ev, o.gridCols, o.gridRows, o.grid);
        ck.mark("develop.exposure", &Timings::develop);
    }
    if (!o.crop.empty()) {
        runComponent("geometry.crop", o.crop, *img);
        ck.mark("develop.crop", &Timings::develop);
    }
    for (size_t i = 0; i < steps.size(); ++i) {
        const Step& s = steps[i];
        {
            MeasureSession::Step ms(s.measureKey(i));  // its whole-frame measurements: recorded / given
            runComponent(s.id, s.params, *img);
        }
        ck.mark(s.id, &Timings::adjust);
    }
    if (o.width > 0 && o.height > 0 && (img->width != o.width || img->height != o.height)) {
        *img = resize(*img, o.width, o.height);
        ck.mark("finish.resize", &Timings::finish);
    }
    // the frames of a video are always for display: a fixed sRGB rendering when the recipe has none
    // (never an automatic stretch, which would differ from frame to frame)
    if (!o.keepLinear && !img->meta.displayReferred) {
        runComponent("tone.display", {{"shoulder", "0"}}, *img);
        ck.mark("finish.display", &Timings::finish);
    }
    return img;
}
}  // namespace

// the measurements of the steps of this frame: given (smoothed) / recorded, reported in lastMeasures
struct FrameSession {
    MeasureSession session;
    MeasureSession::Scope scope;
    explicit FrameSession(const RenderOptions& o)
        : session(o.measures.empty() ? nullptr : &o.measures, o.recordMeasures), scope(&session) {
        lastMeasures() = MeasureReport();
    }
    ~FrameSession() {
        MeasureReport& r = lastMeasures();
        r.recorded = std::move(session.recorded);
        r.given = int(session.used.size());
        r.unsmoothable = session.unsmoothable;
    }
};

ImagePtr renderOnCPU(const Image& source, const std::vector<Step>& steps, const RenderOptions& o) {
    Timings& t = lastTimings();
    t = Timings();
    t.quick = quickDevelopment(source, o);
    gpu::CPUOnly cpu;
    FrameSession fs(o);
    return renderCPU(source, steps, o, t);
}

ImagePtr render(const Image& source, const std::vector<Step>& steps, const RenderOptions& o) {
    return render(ImagePtr(ImagePtr(), const_cast<Image*>(&source)), steps, o);  // (not owned)
}

ImagePtr render(ImagePtr photo, const std::vector<Step>& steps, const RenderOptions& o) {
    const Image& source = *photo;
    Timings& t = lastTimings();
    t = Timings();
    t.quick = quickDevelopment(source, o);
    FrameSession fs(o);
    // on the GPU when it is on: the whole chain, the photo stays on the GPU until the video frame
    std::string problem;
    if (gpu::enabled()) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            ImagePtr out;
            if (gpu::renderTimelapse(source, steps, o, out, t, attempt > 0)) return out;
            t = Timings();  // the GPU could not: again alone (its memory ran out next to other frames) or the CPU
            t.quick = quickDevelopment(source, o);
            fs.session.recorded.clear();
            fs.session.used.clear();
            fs.session.unsmoothable = 0;
            if (!gpu::lastRefusal().tryAlone) break;
        }
        problem = gpu::lastRefusal().reason;
    }
    ImagePtr img = renderCPU(source, steps, o, t, &photo);
    t.gpuProblem = problem;
    return img;
}

void applyExposure(Image& img, double ev, int cols, int rows, const std::vector<double>& grid) {
    const bool useGrid = cols > 0 && rows > 0 && int(grid.size()) == cols * rows;
    if (ev == 0.0 && !useGrid) return;
    const bool disp = img.meta.displayReferred;
    const int W = img.width, H = img.height;
    // gain of each column for one row of cells (bilinear between the cell centres)
    parallelFor(0, H, [&](int y) {
        std::vector<float> gain(size_t(W), float(std::pow(2.0, ev)));
        if (useGrid) {
            const double fy = std::min(double(rows - 1), std::max(0.0, (y + 0.5) / H * rows - 0.5));
            const int y0 = int(fy), y1 = std::min(rows - 1, y0 + 1);
            const double ty = fy - y0;
            for (int x = 0; x < W; ++x) {
                const double fx = std::min(double(cols - 1), std::max(0.0, (x + 0.5) / W * cols - 0.5));
                const int x0 = int(fx), x1 = std::min(cols - 1, x0 + 1);
                const double tx = fx - x0;
                const double e = (1 - ty) * ((1 - tx) * grid[size_t(y0) * cols + x0] + tx * grid[size_t(y0) * cols + x1]) +
                                 ty * ((1 - tx) * grid[size_t(y1) * cols + x0] + tx * grid[size_t(y1) * cols + x1]);
                gain[size_t(x)] = float(std::pow(2.0, ev + e));
            }
        }
        for (int c = 0; c < img.channels; ++c) {
            float* r = img.row(y, c);
            for (int x = 0; x < W; ++x) r[x] = disp ? linearToSrgb(srgbToLinear(r[x]) * gain[size_t(x)]) : r[x] * gain[size_t(x)];
        }
    }, 8);
}

void luminanceGrid(const Image& img, double trim, int cols, int rows, double* out) {
    cols = std::max(1, cols);
    rows = std::max(1, rows);
    const bool disp = img.meta.displayReferred;
    parallelFor(0, cols * rows, [&](int cell) {
        const int cx = cell % cols, cy = cell / cols;
        const int x0 = cx * img.width / cols, x1 = std::max(x0 + 1, (cx + 1) * img.width / cols);
        const int y0 = cy * img.height / rows, y1 = std::max(y0 + 1, (cy + 1) * img.height / rows);
        std::vector<float> v;
        v.reserve(size_t(x1 - x0) * (y1 - y0));
        for (int y = y0; y < y1 && y < img.height; ++y)
            for (int x = x0; x < x1 && x < img.width; ++x) {
                float l;
                if (img.channels >= 3) {
                    float r = img.at(x, y, 0), g = img.at(x, y, 1), b = img.at(x, y, 2);
                    if (disp) { r = srgbToLinear(r); g = srgbToLinear(g); b = srgbToLinear(b); }
                    l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
                } else {
                    l = disp ? srgbToLinear(img.at(x, y, 0)) : img.at(x, y, 0);
                }
                if (l == l) v.push_back(std::max(0.0f, l));
            }
        double mean = 0;
        if (!v.empty()) {
            size_t keep = v.size();
            if (trim > 0) {
                keep = std::max<size_t>(1, size_t(v.size() * (1.0 - std::min(0.9, trim))));
                std::nth_element(v.begin(), v.begin() + long(keep - 1), v.end());
            }
            double s = 0;
            for (size_t i = 0; i < keep; ++i) s += v[i];
            mean = s / keep;
        }
        out[cell] = mean;
    }, 1);
}

double luminance(const Image& img, double trim) {
    const size_t n = img.planeSize();
    if (!n) return 0;
    const size_t step = std::max<size_t>(1, n / 250000);
    std::vector<float> v;
    v.reserve(n / step + 1);
    const bool disp = img.meta.displayReferred;
    for (size_t i = 0; i < n; i += step) {
        float l;
        if (img.channels >= 3) {
            float r = img.plane(0)[i], g = img.plane(1)[i], b = img.plane(2)[i];
            if (disp) { r = srgbToLinear(r); g = srgbToLinear(g); b = srgbToLinear(b); }
            l = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        } else {
            l = disp ? srgbToLinear(img.plane(0)[i]) : img.plane(0)[i];
        }
        if (l == l) v.push_back(std::max(0.0f, l));
    }
    if (v.empty()) return 0;
    size_t keep = v.size();
    if (trim > 0) {
        keep = std::max<size_t>(1, size_t(v.size() * (1.0 - std::min(0.9, trim))));
        std::nth_element(v.begin(), v.begin() + long(keep - 1), v.end());
    }
    double s = 0;
    for (size_t i = 0; i < keep; ++i) s += v[i];
    return s / keep;
}

Image Trails::add(const Image& frame, const Image* mask) {
    const size_t n = frame.data.size();
    if (!acc_ || acc_->width != frame.width || acc_->height != frame.height || acc_->channels != frame.channels) {
        acc_ = std::make_shared<Image>(frame);
        window_.clear();
    } else if (mode_ == Accumulate || mode_ == Decay) {
        const float d = mode_ == Decay ? float(std::min(1.0, std::max(0.0, decay_))) : 1.0f;
        float* a = acc_->data.data();
        const float* f = frame.data.data();
        const size_t chunk = 1 << 16;
        parallelFor(0, int((n + chunk - 1) / chunk), [&](int k) {
            const size_t e = std::min(n, size_t(k + 1) * chunk);
            for (size_t i = size_t(k) * chunk; i < e; ++i) a[i] = std::max(a[i] * d, f[i]);
        }, 1);
    }
    Image out = frame;
    if (mode_ == Window) {
        std::vector<uint16_t> q(n);
        parallelFor(0, frame.channels * frame.height, [&](int row) {
            const size_t a = size_t(row) * frame.width, e = a + frame.width;
            for (size_t i = a; i < e; ++i) q[i] = uint16_t(std::lround(std::min(1.0f, std::max(0.0f, frame.data[i])) * 65535.0f));
        }, 16);
        window_.push_back(std::move(q));
        while (int(window_.size()) > length_) window_.pop_front();
        parallelFor(0, frame.channels * frame.height, [&](int row) {
            const size_t a = size_t(row) * frame.width, e = a + frame.width;
            for (size_t i = a; i < e; ++i) {
                uint16_t m = 0;
                for (const auto& f : window_) m = std::max(m, f[i]);
                out.data[i] = std::max(frame.data[i], m / 65535.0f);
            }
        }, 8);
    } else {
        out.data = acc_->data;
    }
    // no trails on the ground traced on the photos (地上マスク): with them the lights and the noise of the ground of
    // every frame before piled up, and only the first frame of the video looked as its mask says
    const std::vector<float> ground = groundWeights(frame);
    const bool masked = mask && mask->width == frame.width && mask->height == frame.height;
    if (masked || !ground.empty()) {
        const size_t plane = frame.planeSize();
        const float* m = masked ? mask->plane(0) : nullptr;
        parallelFor(0, frame.channels * frame.height, [&](int row) {
            const int c = row / frame.height;
            const size_t a = size_t(row) * frame.width, e = a + frame.width;
            for (size_t i = a; i < e; ++i) {
                const size_t p = i - size_t(c) * plane;
                const float t = (m ? m[p] : 1.0f) * (ground.empty() ? 1.0f : 1.0f - ground[p]);
                out.data[i] = frame.data[i] + t * (out.data[i] - frame.data[i]);
            }
        }, 16);
    }
    return out;
}

// ---- frames in memory -----------------------------------------------------------------------------------

struct FrameMemory::Impl {
    std::mutex m;
    std::condition_variable cv;
    int count = 0, aloneWaiting = 0, maxFrames = 0;  // maxFrames 0: not limited
    bool aloneIn = false;
    uint64_t reserved = 0;  // what the frames in need
    State state;
    Watch seen;
    bool watching = false;

    // the memory now (under the lock)
    void sample() {
        const uint64_t free = memoryForWork(), app = processMemoryBytes();
        if (!watching) {
            watching = true;
            seen = Watch();
            seen.freeFirst = free;
            seen.freeLowest = free;
        }
        if (free && (seen.freeLowest == 0 || free < seen.freeLowest)) seen.freeLowest = free;
        seen.appMost = std::max(seen.appMost, app);
    }

    bool fits(uint64_t need) const {
        const uint64_t free = memoryForWork();
        if (free == 0) return true;  // not known: the number of frames only
        const uint64_t reserve = std::max<uint64_t>(uint64_t(512) << 20, physicalMemoryBytes() / 16);
        return free >= need + reserve + reserved / 2;
    }
};

FrameMemory& FrameMemory::instance() {
    static FrameMemory g;
    return g;
}

FrameMemory::Impl& FrameMemory::impl() {
    static Impl i;
    return i;
}

FrameMemory::Ticket::Ticket(uint64_t need, bool alone) : need_(need), alone_(alone) {
    Impl& g = FrameMemory::instance().impl();
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> l(g.m);
    if (alone) ++g.aloneWaiting;
    for (;;) {
        g.sample();
        bool ok;
        if (alone)
            ok = g.count == 0;
        else
            ok = g.aloneWaiting == 0 && !g.aloneIn &&
                 (g.count == 0 || ((g.maxFrames == 0 || g.count < g.maxFrames) && g.fits(need)));
        if (ok) break;
        g.cv.wait_for(l, std::chrono::milliseconds(200));  // (the free memory changes by itself)
    }
    if (alone) {
        --g.aloneWaiting;
        g.aloneIn = true;
        testing::spare(true);  // (tests that make allocations fail: the memory is free again)
    }
    ++g.count;
    g.reserved += need;
    waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

FrameMemory::Ticket::~Ticket() {
    Impl& g = FrameMemory::instance().impl();
    {
        std::lock_guard<std::mutex> l(g.m);
        g.sample();  // (the frame's memory is still in use)
        --g.count;
        g.reserved -= std::min(g.reserved, need_);
        if (alone_) g.aloneIn = false;
    }
    if (alone_) testing::spare(false);
    g.cv.notify_all();
}

void FrameMemory::Ticket::ranOut() {
    Impl& g = FrameMemory::instance().impl();
    std::lock_guard<std::mutex> l(g.m);
    ++g.state.failures;
    const int now = g.maxFrames > 0 ? std::min(g.maxFrames, g.count) : g.count;
    g.maxFrames = std::max(1, now - 1);
}

FrameMemory::State FrameMemory::state() {
    Impl& g = impl();
    std::lock_guard<std::mutex> l(g.m);
    State s = g.state;
    s.maxFrames = g.maxFrames;
    return s;
}

FrameMemory::Watch FrameMemory::watch(bool restart) {
    Impl& g = impl();
    std::lock_guard<std::mutex> l(g.m);
    if (restart) g.watching = false;
    g.sample();
    return g.seen;
}

void FrameMemory::noteRetried() {
    Impl& g = impl();
    std::lock_guard<std::mutex> l(g.m);
    ++g.state.retried;
}

void FrameMemory::reset() {
    Impl& g = impl();
    std::lock_guard<std::mutex> l(g.m);
    g.maxFrames = 0;
    g.state = State();
}

}  // namespace tl
}  // namespace astro
