// C API implementation
#include "AstroCore.h"

#include <cmath>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "algo/ToneCurve.hpp"
#include "core/FrameMeasures.hpp"
#include "core/Activity.hpp"
#include "planetary/Lucky.hpp"
#include "livestack/LiveStack.hpp"
#include "camera/Camera.hpp"
#include "camera/Simulator.hpp"
#include "core/Stats.hpp"
#include "core/FileUtil.hpp"
#include "core/SystemInfo.hpp"
#include "io/ImageIO.hpp"
#include "io/RawIO.hpp"
#include "components/Blend.hpp"
#include "io/TiffIO.hpp"
#include "io/Package.hpp"
#include "algo/PixelMath.hpp"
#include "components/RepairMap.hpp"
#include "core/Snapshots.hpp"
#include "timelapse/Timelapse.hpp"
#include "timelapse/VideoPixels.hpp"
#include "gpu/Gpu.hpp"
#include "algo/ColorSpace.hpp"
#include "pipeline/Json.hpp"
#include "polar/PolarAlign.hpp"
#include "pipeline/Pipeline.hpp"
#include "render/Preview.hpp"
#include "i18n/I18n.hpp"

using namespace astro;

struct ASImage {
    explicit ASImage(ImagePtr i) : img(std::move(i)) {}
    ImagePtr img;
    // measurements of this image as a whole frame, shared by its previews and detail crops (lazily)
    mutable std::shared_ptr<FrameMeasures> measures;
};

struct ASPipeline {
    Pipeline pipeline;
};

struct ASLucky {
    std::unique_ptr<lucky::FrameSource> src;
    std::vector<lucky::FrameInfo> info;
    lucky::AnalyzeOptions analyzed;
    lucky::StackResult result;
    std::mutex m;
};

namespace {

int copyOut(const std::string& s, char* buf, int len) {
    if (buf && len > 0) {
        size_t n = std::min(s.size(), static_cast<size_t>(len - 1));
        // a text cut short ends before a character, not inside one (UTF-8: no continuation byte first)
        while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
        std::memcpy(buf, s.data(), n);
        buf[n] = 0;
    }
    return static_cast<int>(s.size()) + 1;
}

void setErr(char* err, int len, const std::string& msg) { copyOut(msg, err, len); }

thread_local bool tlsOutOfMemory = false;  // as_last_out_of_memory

// the text of the exception being handled (out of memory in the user's words)
std::string failureText() {
    try {
        throw;
    } catch (const std::bad_alloc&) {
        tlsOutOfMemory = true;
        return tr("メモリが足りません");
    } catch (const std::exception& e) {
        return e.what();
    } catch (...) {
        return tr("処理できませんでした");
    }
}

// the frame measurements of an image (created on first use)
std::shared_ptr<FrameMeasures> measuresOf(const ASImage* a) {
    static std::mutex m;
    std::lock_guard<std::mutex> g(m);
    if (!a->measures) a->measures = std::make_shared<FrameMeasures>(std::weak_ptr<const Image>(a->img));
    return a->measures;
}

// a new image made from others (a process result, a blend, a crop …): it is not a preview or a detail
// of a frame any more, the frame measurements of its source do not describe it
ASImage* newImage(ImagePtr img) {
    img->meta.frame.reset();
    return new ASImage{std::move(img)};
}

template <size_t N>
void copyFixed(char (&dst)[N], const std::string& s) {
    size_t n = std::min(s.size(), N - 1);
    // do not cut a UTF-8 sequence in half
    while (n > 0 && n < s.size() && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    std::memcpy(dst, s.data(), n);
    dst[n] = 0;
}

void fillInfo(ASImageInfo* info, int w, int h, int c, CFAPattern cfa, const ImageMeta& m) {
    std::memset(info, 0, sizeof(*info));
    info->width = w;
    info->height = h;
    info->channels = c;
    info->cfa = static_cast<int>(cfa);
    info->exposure = m.exposure;
    info->iso = m.iso;
    info->gain = m.gain;
    info->temperature = m.temperature;
    info->stackCount = m.stackCount;
    copyFixed(info->format, m.sourceFormat);
    copyFixed(info->camera, m.camera);
    copyFixed(info->dateObs, m.dateObs);
    copyFixed(info->filter, m.filter);
}

const Registry::Entry* entry(const char* id) { return id ? Registry::instance().find(id) : nullptr; }

PreviewOptions previewOpts(int maxDim, int colorMode, int stretch) {
    PreviewOptions o;
    o.maxDim = maxDim;
    o.color = colorMode == AS_PREVIEW_MOSAIC ? PreviewColor::Mosaic : PreviewColor::SuperPixel;
    o.stretch = stretch == AS_STRETCH_LINEAR ? PreviewStretch::Linear
              : stretch == AS_STRETCH_AUTO_LINKED ? PreviewStretch::AutoLinked
              : stretch == AS_STRETCH_AUTOMATIC ? PreviewStretch::Automatic
              : stretch == AS_STRETCH_CAMERA ? PreviewStretch::Camera
                                                  : PreviewStretch::Auto;
    return o;
}

std::unique_ptr<Component> makeComponent(const char* id, const char* json, std::string& err) {
    if (!id) { err = tr("コンポーネントが指定されていません"); return nullptr; }
    auto c = Registry::instance().create(id);
    if (!c) { err = std::string(tr("不明なコンポーネント: ")) + id; return nullptr; }
    if (json && *json) {
        Json root;
        if (!Json::parse(json, root, err)) return nullptr;
        for (const auto& m : root.members()) {
            if (m.second.isArray()) {
                std::vector<std::string> list;
                for (const auto& it : m.second.items()) list.push_back(it.toText());
                c->params.set(m.first, joinLines(list));
            } else {
                c->params.set(m.first, m.second.toText());
            }
        }
    }
    return c;
}

int runPipeline(ASPipeline* p, int stopBefore, ASProgressCallback progress, ASLogCallback log, void* user, char* err,
                int errLen) {
    if (!p) return AS_RUN_ERROR;
    Progress prog(
        [&](double f, const std::string& m) { return progress ? progress(user, f, m.c_str()) == 0 : true; },
        [&](LogLevel l, const std::string& m) { if (log) log(user, static_cast<int>(l), m.c_str()); });
    try {
        p->pipeline.run(prog, stopBefore);
        p->pipeline.context.progress = nullptr;
        return AS_RUN_OK;
    } catch (const CancelledError& e) {
        p->pipeline.context.progress = nullptr;
        setErr(err, errLen, e.what());
        if (log) log(user, AS_LOG_WARNING, e.what());
        return AS_RUN_CANCELLED;
    } catch (const std::exception& e) {
        p->pipeline.context.progress = nullptr;
        setErr(err, errLen, e.what());
        if (log) log(user, AS_LOG_ERROR, e.what());
        return AS_RUN_ERROR;
    }
}

}  // namespace

extern "C" {

const char* as_version(void) { return "AstroStudio core 0.5.6 (processing: tone)"; }

// ---------------------------------------------------------------- language
int as_set_language(const char* code) { return code && i18n::setLanguage(std::string(code)) ? 1 : 0; }
const char* as_language(void) { return i18n::code(); }
const char* as_translate(const char* text) { return tr(text); }

int as_has_raw_support(void) { return rawSupportAvailable() ? 1 : 0; }

const char* as_supported_extensions(void) {
    try {
        static const std::string s = [] {
            std::string r;
            for (const auto& e : supportedExtensions()) {
                if (!r.empty()) r += ',';
                r += e;
            }
            return r;
        }();
        return s.c_str();
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_physical_memory_mb(void) { return static_cast<int>(physicalMemoryBytes() >> 20); }
int as_memory_for_work_mb(void) {
    try {
        return static_cast<int>(std::min<uint64_t>(memoryForWork() >> 20, uint64_t(1) << 30));
    } catch (...) {
        return 0;
    }
}
int as_last_out_of_memory(void) { return tlsOutOfMemory ? 1 : 0; }
int as_process_memory_mb(void) { return static_cast<int>(processMemoryBytes() >> 20); }
int as_gpu_memory_mb(void) { return static_cast<int>(gpu::allocatedBytes() >> 20); }
int as_file_backed_mb(void) { return static_cast<int>(fileBackedBytes() >> 20); }
int as_address_space_mb(int* total) {
    uint64_t used = 0, all = 0;
    if (!addressSpace(used, all)) {
        if (total) *total = 0;
        return 0;
    }
    if (total) *total = static_cast<int>(all >> 20);
    return static_cast<int>(used >> 20);
}
int as_auto_memory_budget_mb(void) { return static_cast<int>(autoMemoryBudget() >> 20); }

// ---------------------------------------------------------------- registry
int as_component_count(void) { return static_cast<int>(Registry::instance().entries().size()); }

const char* as_component_id(int index) {
    const auto& e = Registry::instance().entries();
    if (index < 0 || index >= static_cast<int>(e.size())) return nullptr;
    return e[index]->info.id.c_str();
}
// (the names and labels are made in the language set when the processes are first listed; tr() here also
// covers those made before as_set_language)
const char* as_component_name(const char* id) { auto e = entry(id); return e ? tr(e->info.name.c_str()) : nullptr; }
const char* as_component_category(const char* id) { auto e = entry(id); return e ? e->info.category.c_str() : nullptr; }
const char* as_component_description(const char* id) { auto e = entry(id); return e ? tr(e->info.description.c_str()) : nullptr; }
int as_component_kind(const char* id) { auto e = entry(id); return e ? static_cast<int>(e->info.kind) : -1; }
int as_component_param_count(const char* id) { auto e = entry(id); return e ? static_cast<int>(e->info.params.size()) : 0; }

int as_component_param(const char* id, int index, ASParamSpec* out) {
    auto e = entry(id);
    if (!e || !out || index < 0 || index >= static_cast<int>(e->info.params.size())) return 0;
    const ParamSpec& s = e->info.params[index];
    out->key = s.key.c_str();
    out->label = tr(s.label.c_str());
    out->description = tr(s.description.c_str());
    out->type = static_cast<int>(s.type);
    out->defaultValue = s.defaultValue.c_str();
    out->minValue = s.minValue;
    out->maxValue = s.maxValue;
    out->optionCount = static_cast<int>(s.options.size());
    return 1;
}

const char* as_component_param_option(const char* id, int paramIndex, int optionIndex, const char** label) {
    auto e = entry(id);
    if (!e || paramIndex < 0 || paramIndex >= static_cast<int>(e->info.params.size())) return nullptr;
    const auto& opts = e->info.params[paramIndex].options;
    if (optionIndex < 0 || optionIndex >= static_cast<int>(opts.size())) return nullptr;
    if (label) *label = tr(opts[optionIndex].label.c_str());
    return opts[optionIndex].value.c_str();
}

// ---------------------------------------------------------------- images
int as_image_read_header(const char* path, ASImageInfo* info, char* err, int errLen) {
    try {
        if (!path || !info) return 0;
        ImageHeader h;
        std::string e;
        if (!loadImageHeader(path, h, e)) { setErr(err, errLen, e); return 0; }
        fillInfo(info, h.width, h.height, h.channels, h.cfa, h.meta);
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

ASImage* as_image_load(const char* path, char* err, int errLen) {
    if (!path) return nullptr;
    try {
        std::string e;
        ImagePtr img = loadImage(path, e);
        if (!img) { setErr(err, errLen, e); return nullptr; }
        return new ASImage{img};
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return nullptr;
    }
}

void as_image_free(ASImage* image) { delete image; }

void as_image_get_info(const ASImage* image, ASImageInfo* info) {
    try {
        if (!image || !info) return;
        const Image& i = *image->img;
        fillInfo(info, i.width, i.height, i.channels, i.cfa, i.meta);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

int as_image_stats(const ASImage* image, ASStats* out) {
    try {
        if (!image || !out) return 0;
        ImageStats st = computeStats(*image->img);
        std::memset(out, 0, sizeof(*out));
        out->groups = st.groups;
        for (int g = 0; g < st.groups && g < 3; ++g) {
            out->mean[g] = st.g[g].mean;
            out->median[g] = st.g[g].median;
            out->stddev[g] = st.g[g].stddev;
            out->mad[g] = st.g[g].mad;
            out->min[g] = st.g[g].min;
            out->max[g] = st.g[g].max;
        }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

float as_image_pixel(const ASImage* image, int x, int y, int c) {
    try {
        if (!image) return NAN;
        const Image& i = *image->img;
        if (x < 0 || y < 0 || x >= i.width || y >= i.height || c < 0 || c >= i.channels) return NAN;
        return i.at(x, y, c);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_preview_size(const ASImage* image, int maxDim, int colorMode, int* w, int* h) {
    try {
        if (!image || !w || !h) return 0;
        previewSize(*image->img, previewOpts(maxDim, colorMode, 0), *w, *h);
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_render_preview(const ASImage* image, int maxDim, int colorMode, int stretch, uint8_t* rgba, int w, int h) {
    try {
        if (!image) return 0;
        return renderPreview(*image->img, previewOpts(maxDim, colorMode, stretch), rgba, w, h) ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_display_stretch(const ASImage* image, int colorMode, int stretchMode, ASDisplayStretch* out) {
    try {
        if (!image || !out) return 0;
        const PreviewOptions o = previewOpts(0, colorMode, stretchMode);
        const DisplayStretch d = computeDisplayStretch(*image->img, o.color, o.stretch);
        for (int c = 0; c < 3; ++c) {
            out->c0[c] = d.c0[c];
            out->scale[c] = d.scale[c];
            out->mid[c] = d.mid[c];
        }
        out->linear = d.linear ? 1 : 0;
        out->camera = d.camera ? 1 : 0;
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_is_display_referred(const ASImage* image) {
    try {
        return image && image->img->meta.displayReferred ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_render_region(const ASImage* image, int colorMode, const ASDisplayStretch* stretch, double x, double y,
                           double w, double h, int outW, int outH, uint8_t* rgba) {
    try {
        if (!image || !rgba || outW <= 0 || outH <= 0 || w <= 0 || h <= 0) return 0;
        DisplayStretch d;
        if (stretch) {
            for (int c = 0; c < 3; ++c) {
                d.c0[c] = stretch->c0[c];
                d.scale[c] = stretch->scale[c];
                d.mid[c] = stretch->mid[c];
            }
            d.linear = stretch->linear != 0;
            d.camera = stretch->camera != 0;
        }
        renderRegion(*image->img, previewOpts(0, colorMode, 0).color, d, x, y, w, h, outW, outH, rgba);
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_mask_render_region(const ASImage* mask, double x, double y, double w, double h, int outW, int outH,
                          uint8_t* gray) {
    try {
        if (!mask || !gray || outW <= 0 || outH <= 0 || w <= 0 || h <= 0) return 0;
        const Image& m = *mask->img;
        const double sx = w / outW, sy = h / outH;
        for (int oy = 0; oy < outH; ++oy)
            for (int ox = 0; ox < outW; ++ox) {
                const int px = static_cast<int>(std::floor(x + (ox + 0.5) * sx));
                const int py = static_cast<int>(std::floor(y + (oy + 0.5) * sy));
                float v = 0;
                if (px >= 0 && py >= 0 && px < m.width && py < m.height) v = m.at(px, py);
                if (v != v) v = 0;
                gray[static_cast<size_t>(oy) * outW + ox] =
                    static_cast<uint8_t>(std::lround(std::min(1.0f, std::max(0.0f, v)) * 255.0f));
            }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_mask_render_overlay(const ASImage* mask, double x, double y, double w, double h, int outW, int outH, int red,
                           int green, int blue, double opacity, uint8_t* rgba) {
    try {
        if (!rgba || outW <= 0 || outH <= 0) return 0;
        std::vector<uint8_t> gray(static_cast<size_t>(outW) * outH);
        if (!as_mask_render_region(mask, x, y, w, h, outW, outH, gray.data())) return 0;
        const double k = std::min(1.0, std::max(0.0, opacity)) / 255.0;
        for (size_t i = 0; i < gray.size(); ++i) {
            const double a = gray[i] * k;
            uint8_t* d = rgba + i * 4;
            d[0] = static_cast<uint8_t>(std::lround(red * a));
            d[1] = static_cast<uint8_t>(std::lround(green * a));
            d[2] = static_cast<uint8_t>(std::lround(blue * a));
            d[3] = static_cast<uint8_t>(std::lround(255 * a));
        }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_image_preview(const ASImage* image, int maxDim) {
    try {
        if (!image) return nullptr;
        auto pv = std::make_shared<Image>(downscaleForPreview(*image->img, std::max(64, maxDim)));
        pv->meta.frame = measuresOf(image);  // global measurements come from the full image
        return new ASImage{pv};
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_image_detail_region(const ASImage* full, const ASImage* stats, int* x, int* y, int* w, int* h) {
    try {
        if (!full || !x || !y || !w || !h) return nullptr;
        const Image& src = *full->img;
        int x0 = std::max(0, std::min(*x, src.width - 1)), y0 = std::max(0, std::min(*y, src.height - 1));
        int x1 = std::max(x0 + 1, std::min(src.width, *x + std::max(1, *w)));
        int y1 = std::max(y0 + 1, std::min(src.height, *y + std::max(1, *h)));
        if (src.isCFA()) {
            x0 &= ~1;
            y0 &= ~1;
            x1 = std::min(src.width & ~1, (x1 + 1) & ~1);
            y1 = std::min(src.height & ~1, (y1 + 1) & ~1);
            if (x1 <= x0 || y1 <= y0) return nullptr;
        }
        auto crop = std::make_shared<Image>(cropImage(src, x0, y0, x1 - x0, y1 - y0));
        crop->meta.previewScale = 1.0;
        if (stats) crop->meta.statsSource = stats->img;
        crop->meta.frame = measuresOf(full);  // global measurements come from the full image
        crop->meta.originX = x0;
        crop->meta.originY = y0;
        crop->meta.fullWidth = src.width;
        crop->meta.fullHeight = src.height;
        *x = x0;
        *y = y0;
        *w = x1 - x0;
        *h = y1 - y0;
        return new ASImage{crop};
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_save_tiff(const ASImage* image, const char* path, int bits, int stretch, char* err, int errLen) {
    try {
        if (!image || !path) { setErr(err, errLen, tr("画像がありません")); return 0; }
        const Image& img = *image->img;
        StretchParams sp;
        const StretchParams* p = nullptr;
        // "自動" (1): as the display's 自動 — a single camera RAW with the camera's look, other linear images stretched
        std::unique_ptr<CameraLook> look;
        if (stretch == 1 && resolveStretch(img, PreviewStretch::Automatic) == PreviewStretch::Camera) {
            look = std::make_unique<CameraLook>(img);
        } else if (stretch == 2 || (stretch == 1 && !img.meta.displayReferred)) {
            sp = computeAutoStretch(img, true);
            p = &sp;
        }
        std::string e;
        if (!writeTiff(path, img, bits == 8 ? 8 : (bits == 32 ? 32 : 16), p, e, look.get())) {
            setErr(err, errLen, e);
            return 0;
        }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_image_export_fits(const ASImage* image, const char* path, int bitpix, int stretch, char* err, int errLen) {
    try {
        if (!image || !path) { setErr(err, errLen, tr("画像がありません")); return 0; }
        const Image& img = *image->img;
        std::string e;
        if (stretch == 1 && img.channels >= 3 && resolveStretch(img, PreviewStretch::Automatic) == PreviewStretch::Camera) {
            // a single camera RAW: the camera's look, as the display's 自動
            const CameraLook look(img);
            Image st = img;
            const size_t n = st.planeSize();
            float* pl[3] = {st.plane(0), st.plane(1), st.plane(2)};
            parallelFor(0, st.height, [&](int y) {
                for (size_t i = size_t(y) * size_t(st.width), e2 = i + size_t(st.width); i < e2 && i < n; ++i) {
                    float v[3];
                    for (int c = 0; c < 3; ++c) v[c] = look.sample(c, pl[c][i]);
                    look.mix(v);
                    for (int c = 0; c < 3; ++c) pl[c][i] = float(CameraLook::tone(v[c]));
                }
            }, 16);
            for (float& b : st.meta.blackLevel) b = 0;
            st.meta.whiteLevel = 1.0f;
            st.meta.displayReferred = true;
            st.meta.history.push_back("camera look (export)");
            if (!writeFits(path, st, bitpix, e)) { setErr(err, errLen, e); return 0; }
            return 1;
        }
        if (stretch == 2 || (stretch == 1 && !img.meta.displayReferred)) {
            const StretchParams sp = computeAutoStretch(img, true);
            Image st = img;
            const int groups = st.channels >= 3 ? 3 : 1;
            for (int c = 0; c < st.channels; ++c) {
                float* p = st.plane(c);
                const int k = groups == 3 ? c : 0;
                for (size_t i = 0; i < st.planeSize(); ++i) p[i] = static_cast<float>(sp.apply(k, p[i]));
            }
            st.meta.displayReferred = true;
            st.meta.history.push_back("display stretch (export)");
            if (!writeFits(path, st, bitpix, e)) { setErr(err, errLen, e); return 0; }
            return 1;
        }
        if (!writeFits(path, img, bitpix, e)) { setErr(err, errLen, e); return 0; }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_document_save(const char* path, const char* json, const ASImage* original, const uint8_t* previewJpeg,
                     int previewLen, char* err, int errLen) {
    try {
        return as_document_save_with_images(path, json, original, nullptr, nullptr, 0, previewJpeg, previewLen, err, errLen);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_document_save_with_images(const char* path, const char* json, const ASImage* original, const char* const* names,
                                 const ASImage* const* images, int count, const uint8_t* previewJpeg, int previewLen,
                                 char* err, int errLen) {
    if (!path || !json || !original) { setErr(err, errLen, tr("保存する内容がありません")); return 0; }
    try {
        std::vector<uint8_t> pv;
        if (previewJpeg && previewLen > 0) pv.assign(previewJpeg, previewJpeg + previewLen);
        std::vector<DocumentImage> extra;
        for (int k = 0; k < count; ++k)
            if (names && images && names[k] && images[k]) extra.push_back({names[k], images[k]->img.get()});
        std::string e;
        if (!writeDocument(path, json, *original->img, pv, e, extra)) { setErr(err, errLen, e); return 0; }
        return 1;
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return 0;
    }
}

ASImage* as_document_load_image(const char* path, const char* name, char* err, int errLen) {
    if (!path || !name) { setErr(err, errLen, tr("ファイルがありません")); return nullptr; }
    try {
        auto img = std::make_shared<Image>();
        std::string e;
        if (!readDocumentImage(path, name, *img, e)) { setErr(err, errLen, e); return nullptr; }
        return new ASImage{img};
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return nullptr;
    }
}

ASImage* as_image_blend(const ASImage* below, const ASImage* above, const char* mode, double opacity, char* err,
                        int errLen) {
    try {
        return as_image_blend_masked(below, above, mode, opacity, nullptr, err, errLen);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

ASImage* as_image_blend_masked(const ASImage* below, const ASImage* above, const char* mode, double opacity,
                               const ASImage* mask, char* err, int errLen) {
    if (!below || !above) { setErr(err, errLen, tr("重ねる画像がありません")); return nullptr; }
    try {
        auto out = std::make_shared<Image>(*below->img);
        blendImage(*out, *above->img, mode ? mode : "normal", opacity, true, mask ? mask->img.get() : nullptr);
        return newImage(out);
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return nullptr;
    }
}

ASImage* as_document_load(const char* path, char** jsonOut, char* err, int errLen) {
    if (jsonOut) *jsonOut = nullptr;
    if (!path) { setErr(err, errLen, tr("ファイルがありません")); return nullptr; }
    try {
        std::string json, e;
        auto img = std::make_shared<Image>();
        if (!readDocument(path, json, *img, e)) { setErr(err, errLen, e); return nullptr; }
        if (jsonOut) {
            *jsonOut = static_cast<char*>(std::malloc(json.size() + 1));
            if (*jsonOut) std::memcpy(*jsonOut, json.c_str(), json.size() + 1);
        }
        return new ASImage{img};
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return nullptr;
    }
}

void as_string_free(char* s) { std::free(s); }

int as_gpu_available(void) { return gpu::available() ? 1 : 0; }
void as_gpu_set_enabled(int on) { gpu::setEnabled(on != 0); }
int as_gpu_enabled(void) { return gpu::enabled() ? 1 : 0; }

void as_cancel_waiting_frames(void) { activity::cancelWaiting(); }

char* as_activity_lines(void) {
    try {
        const std::string s = activity::lines();
        char* out = static_cast<char*>(std::malloc(s.size() + 1));
        if (out) std::memcpy(out, s.c_str(), s.size() + 1);
        return out;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

char* as_gpu_status(void) {
    try {
        const std::string s = gpu::status();
        char* out = static_cast<char*>(std::malloc(s.size() + 1));
        if (out) std::memcpy(out, s.c_str(), s.size() + 1);
        return out;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_preview_set_camera_wb(int on) { setPreviewCameraWhiteBalance(on != 0); }

int as_image_display_camera_wb(const ASImage* image) {
    try {
        return image && previewUsesCameraWhiteBalance(*image->img) ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_image_from_rgb16(int width, int height, int channels, const uint16_t* data, int displayReferred) {
    try {
        if (!data || width <= 0 || height <= 0 || (channels != 1 && channels != 3 && channels != 4)) return nullptr;
        const int outC = channels == 1 ? 1 : 3;
        auto img = std::make_shared<Image>(width, height, outC);
        parallelFor(0, height, [&](int y) {
            const uint16_t* src = data + size_t(y) * width * channels;
            for (int c = 0; c < outC; ++c) {
                float* d = img->row(y, c);
                for (int x = 0; x < width; ++x) d[x] = src[size_t(x) * channels + c] / 65535.0f;
            }
        }, 16);
        img->meta.displayReferred = displayReferred != 0;
        img->meta.sourceFormat = "IMAGE";
        return new ASImage{img};
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_get_bgra8(const ASImage* image, uint8_t* out, int strideBytes) {
    try {
        if (!image || !out) return 0;
        const Image& img = *image->img;
        if (strideBytes < img.width * 4) return 0;
        const bool disp = img.meta.displayReferred;
        parallelFor(0, img.height, [&](int y) {
            uint8_t* row = out + size_t(y) * strideBytes;
            for (int x = 0; x < img.width; ++x) {
                float rgb[3];
                for (int c = 0; c < 3; ++c) {
                    float v = img.at(x, y, img.channels >= 3 ? c : 0);
                    if (v != v) v = 0;
                    if (!disp) v = linearToSrgb(std::min(1.0f, std::max(0.0f, v)));
                    rgb[c] = std::min(1.0f, std::max(0.0f, v));
                }
                row[4 * x + 0] = uint8_t(std::lround(rgb[2] * 255));
                row[4 * x + 1] = uint8_t(std::lround(rgb[1] * 255));
                row[4 * x + 2] = uint8_t(std::lround(rgb[0] * 255));
                row[4 * x + 3] = 255;
            }
        }, 16);
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_get_argb64be(const ASImage* image, uint8_t* out, int strideBytes) {
    try {
        if (!image || !out || strideBytes < image->img->width * 8) return 0;
        video::toARGB64BE(*image->img, out, size_t(strideBytes));
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_get_yuv420_10(const ASImage* image, uint8_t* y, int yStrideBytes, uint8_t* uv, int uvStrideBytes, int fullRange) {
    try {
        if (!image || !y || !uv) return 0;
        const int w = image->img->width;
        if (yStrideBytes < w * 2 || uvStrideBytes < ((w + 1) / 2) * 4) return 0;
        video::toYUV420P10(*image->img, y, size_t(yStrideBytes), uv, size_t(uvStrideBytes), fullRange != 0);
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_raw_thumbnail(const char* path, int minSize, uint8_t** data, int* size, int* width, int* height, int* isJpeg, int* flip,
                     char* err, int errLen) {
    if (data) *data = nullptr;
    if (!path || !data) return 0;
    RawThumbnail t;
    std::string e;
    try {
        if (!readRawThumbnail(path, minSize, t, e)) { setErr(err, errLen, e); return 0; }
    } catch (const std::exception& x) {
        setErr(err, errLen, x.what());
        return 0;
    }
    auto* out = static_cast<uint8_t*>(std::malloc(std::max<size_t>(1, t.data.size())));
    if (!out) { setErr(err, errLen, tr("メモリが足りません")); return 0; }
    if (!t.data.empty()) std::memcpy(out, t.data.data(), t.data.size());
    *data = out;
    if (size) *size = int(t.data.size());
    if (width) *width = t.width;
    if (height) *height = t.height;
    if (isJpeg) *isJpeg = t.jpeg ? 1 : 0;
    if (flip) *flip = t.flip;
    return 1;
}

void as_bytes_free(uint8_t* data) { std::free(data); }

ASImage* as_image_resize(const ASImage* image, int width, int height) {
    try {
        if (!image || width <= 0 || height <= 0) return nullptr;
        return newImage(std::make_shared<Image>(tl::resize(*image->img, width, height)));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_image_mix(const ASImage* a, const ASImage* b, double t) {
    try {
        if (!a || !b) return nullptr;
        const Image& A = *a->img;
        const Image& B = *b->img;
        if (A.width != B.width || A.height != B.height || A.channels != B.channels) return nullptr;
        auto out = std::make_shared<Image>(A);
        const float tf = float(t);
        float* o = out->data.data();
        const float* bd = B.data.data();
        const size_t n = out->data.size(), chunk = 1 << 16;
        parallelFor(0, int((n + chunk - 1) / chunk), [&](int k) {
            const size_t e = std::min(n, size_t(k + 1) * chunk);
            for (size_t i = size_t(k) * chunk; i < e; ++i) o[i] += tf * (bd[i] - o[i]);
        }, 1);
        return newImage(out);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_tl_render(const char* path, const ASImage* input, const char* stepsJson, const char* optionsJson,
                      char* err, int errLen) {
    try {
        const auto steps = tl::parseSteps(stepsJson ? stepsJson : "");
        const auto opts = tl::parseOptions(optionsJson ? optionsJson : "");
        std::string name = path ? std::string(path) : std::string(tr("（アプリで読んだ画像）"));
        const size_t slash = name.find_last_of("/\\");
        if (path && slash != std::string::npos) name = name.substr(slash + 1);
        if (!input && !path) { setErr(err, errLen, tr("画像がありません")); return nullptr; }
        activity::Job job(name);
        // in tl::FrameMemory: starts when the memory can take it; out of memory, done again alone
        const uint64_t need = static_cast<uint64_t>(opts.memoryMB * 1048576.0);
        ImagePtr result;
        std::string loadError;
        double loadSeconds = 0, memoryWait = 0, retrySeconds = 0;
        RawLoadTimes raw;
        auto attempt = [&](bool alone) {
            tl::FrameMemory::Ticket ticket(need, alone);
            memoryWait += ticket.waited;
            try {
                activity::stage("read");
                ImagePtr src;
                if (input) {
                    src = input->img;
                } else {
                    lastRawLoadTimes() = RawLoadTimes();
                    const auto t0 = std::chrono::steady_clock::now();
                    src = loadImage(path, loadError);
                    loadSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                    if (!src) return false;
                }
                raw = lastRawLoadTimes();
                activity::stage("develop");
                result = tl::render(std::move(src), steps, opts);
                return true;
            } catch (const std::bad_alloc&) {
                ticket.ranOut();  // fewer frames at a time from now on
                throw;            // (this frame's memory is freed on the way out)
            }
        };
        bool ok;
        const auto started = std::chrono::steady_clock::now();
        try {
            ok = attempt(false);
        } catch (const std::bad_alloc&) {
            retrySeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
            try {
                ok = attempt(true);  // alone, once the other frames have finished
            } catch (const std::bad_alloc& ex) {
                setErr(err, errLen, std::string(tr("メモリが足りません（ほかの写真が終わるのを待って 1 枚だけで処理しても足りませんでした）: ")) + ex.what());
                return nullptr;
            }
            if (ok) tl::FrameMemory::instance().noteRetried();
        }
        if (!ok) {
            setErr(err, errLen, loadError);
            return nullptr;
        }
        auto* out = new ASImage{result};
        tl::Timings& t = tl::lastTimings();
        t.load = loadSeconds;
        std::vector<tl::StepTime> parts;
        auto part = [&](const char* id, double s, double amount = 0) {
            tl::StepTime st;
            st.id = id;
            st.seconds = s;
            st.amount = amount;
            parts.push_back(st);
        };
        if (memoryWait > 0.0005) part("memory.wait", memoryWait);
        if (retrySeconds > 0) part("memory.retry", retrySeconds);
        if (!input) {  // the parts of the loading first
            if (raw.valid) {
                part("load.wait", raw.wait);
                part("load.read", raw.read, raw.bytes);
                part("load.streams", 0, raw.streams);
                part("load.unpack", raw.unpack);
                part("load.convert", raw.convert);
            } else {
                part("load.file", loadSeconds);
            }
        }
        t.steps.insert(t.steps.begin(), parts.begin(), parts.end());
        return out;
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return nullptr;
    }
}

void as_tl_memory_state(int* failures, int* retried, int* maxFrames) {
    try {
        const tl::FrameMemory::State s = tl::FrameMemory::instance().state();
        if (failures) *failures = s.failures;
        if (retried) *retried = s.retried;
        if (maxFrames) *maxFrames = s.maxFrames;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

void as_tl_memory_watch(int restart, double* freeFirstMB, double* freeLowestMB, double* appMostMB) {
    try {
        const tl::FrameMemory::Watch w = tl::FrameMemory::instance().watch(restart != 0);
        if (freeFirstMB) *freeFirstMB = w.freeFirst / 1048576.0;
        if (freeLowestMB) *freeLowestMB = w.freeLowest / 1048576.0;
        if (appMostMB) *appMostMB = w.appMost / 1048576.0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

void as_test_fail_allocations(int every) { testing::failEvery.store(std::max(0, every)); }

double as_tl_luminance(const ASImage* image, double trim) { return image ? tl::luminance(*image->img, trim) : 0.0; }

namespace {
char* tlText(const std::string& s) {
    char* out = static_cast<char*>(std::malloc(s.size() + 1));
    if (out) std::memcpy(out, s.c_str(), s.size() + 1);
    return out;
}
void appendNumber(std::string& out, double v) {
    char b[32];
    if (!std::isfinite(v)) v = 0;
    std::snprintf(b, sizeof b, "%.9g", v);
    out += b;
}
void appendMeasures(std::string& out, const tl::Measures& m) {
    out += '{';
    bool first = true;
    for (const auto& kv : m) {
        if (!first) out += ',';
        first = false;
        out += Json::string(kv.first).dump(0);
        out += ":[";
        for (size_t i = 0; i < kv.second.size(); ++i) {
            if (i) out += ',';
            appendNumber(out, kv.second[i]);
        }
        out += ']';
    }
    out += '}';
}
// (an output parameter: this part of the file has C linkage)
void parseMeasures(const Json& o, tl::Measures& m) {
    m.clear();
    if (!o.isObject()) return;
    for (const auto& kv : o.members()) {
        std::vector<double> nums;
        for (const auto& it : kv.second.items()) nums.push_back(it.asNumber(std::atof(it.toText().c_str())));
        if (!nums.empty()) m[kv.first] = std::move(nums);
    }
}
}  // namespace

char* as_tl_last_measures(int* given, int* unsmoothable) {
    try {
        const tl::MeasureReport& r = tl::lastMeasures();
        if (given) *given = r.given;
        if (unsmoothable) *unsmoothable = r.unsmoothable;
        std::string out;
        appendMeasures(out, r.recorded);
        return tlText(out);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

char* as_tl_smooth_measures(const char* framesJson, int window) {
    try {
        Json root;
        std::string e;
        if (!framesJson || !Json::parse(framesJson, root, e) || !root.isArray()) return tlText("[]");
        std::vector<tl::Measures> frames;
        std::vector<bool> present;
        for (const auto& it : root.items()) {
            present.push_back(it.isObject());
            frames.emplace_back();
            parseMeasures(it, frames.back());
        }
        std::vector<const tl::Measures*> ptrs(frames.size());
        for (size_t i = 0; i < frames.size(); ++i) ptrs[i] = present[i] ? &frames[i] : nullptr;
        const std::vector<tl::Measures> sm = tl::smoothMeasures(ptrs, window);
        std::string out = "[";
        for (size_t i = 0; i < sm.size(); ++i) {
            if (i) out += ',';
            if (sm[i].empty()) out += "null";
            else appendMeasures(out, sm[i]);
        }
        out += ']';
        return tlText(out);
    } catch (...) {
        return tlText("[]");
    }
}

int as_tl_step_measures(const char* stepJson, int* unsmoothable) {
    if (unsmoothable) *unsmoothable = 0;
    try {
        const std::string text = std::string("[") + (stepJson ? stepJson : "") + "]";
        const auto steps = tl::parseSteps(text);
        if (steps.empty()) return 0;
        int u = 0;
        const int n = tl::stepMeasures(steps[0], u);
        if (unsmoothable) *unsmoothable = u;
        return n;
    } catch (...) {
        return 0;
    }
}

void as_tl_last_timings(double* out5) {
    try {
        if (!out5) return;
        const tl::Timings& t = tl::lastTimings();
        out5[0] = t.load;
        out5[1] = t.develop;
        out5[2] = t.adjust;
        out5[3] = t.finish;
        out5[4] = t.quick ? 1.0 : 0.0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

char* as_tl_last_steps(void) {
    try {
        std::string s;
        char num[64];
        for (const auto& st : tl::lastTimings().steps) {
            std::snprintf(num, sizeof num, "\t%.6f\t%d\t%.0f\n", st.seconds, st.gpu ? 1 : 0, st.amount);
            s += st.id + num;
        }
        char* out = static_cast<char*>(std::malloc(s.size() + 1));
        if (out) std::memcpy(out, s.c_str(), s.size() + 1);
        return out;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_tl_last_on_gpu(void) { return tl::lastTimings().gpu ? 1 : 0; }

char* as_tl_last_gpu_problem(void) {
    try {
        const std::string& s = tl::lastTimings().gpuProblem;
        char* out = static_cast<char*>(std::malloc(s.size() + 1));
        if (out) std::memcpy(out, s.c_str(), s.size() + 1);
        return out;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_tl_luminance_grid(const ASImage* image, double trim, int cols, int rows, double* out) {
    try {
        if (!image || !out || cols <= 0 || rows <= 0) return;
        tl::luminanceGrid(*image->img, trim, cols, rows, out);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

struct ASTrails {
    tl::Trails t;
};

ASTrails* as_tl_trails_create(int mode, int length, double decay) { return new ASTrails{tl::Trails(mode, length, decay)}; }

ASImage* as_tl_trails_add(ASTrails* trails, const ASImage* frame, const ASImage* mask) {
    if (!trails || !frame) return nullptr;
    try {
        return new ASImage{std::make_shared<Image>(trails->t.add(*frame->img, mask ? mask->img.get() : nullptr))};
    } catch (const std::exception&) {
        return nullptr;
    }
}

void as_tl_trails_free(ASTrails* trails) { delete trails; }

void as_snapshot_set(const char* name, const ASImage* image) {
    try {
        if (!name) return;
        if (image) setSnapshot(name, image->img); else removeSnapshot(name);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

void as_snapshot_clear(void) { clearSnapshots(); }

int as_pixelmath_check(const char* expression, char* err, int errLen) {
    try {
        PixelExpression e(expression ? expression : "");
        return 1;
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return 0;
    }
}

int as_pixelmap_save(const char* paramsJson, const char* path, char* err, int errLen) {
    if (!path) { setErr(err, errLen, tr("保存先がありません")); return -1; }
    try {
        std::string e;
        auto c = makeComponent("repair.pixelmap", paramsJson, e);
        if (!c) { setErr(err, errLen, e); return -1; }
        auto map = buildPixelMap(c->params);
        if (!map->write(path, e)) { setErr(err, errLen, e); return -1; }
        return static_cast<int>(map->points.size() + map->columns.size() + map->rows.size());
    } catch (const std::exception& ex) {
        setErr(err, errLen, ex.what());
        return -1;
    }
}

ASImage* as_image_crop(const ASImage* image, int x, int y, int w, int h) {
    try {
        if (!image) return nullptr;
        return newImage(std::make_shared<Image>(cropImage(*image->img, x, y, w, h)));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_histogram(const ASImage* image, int bins, uint32_t* out) {
    try {
        if (!image || !out || bins < 2) return 0;
        const Image& im = *image->img;
        const int groups = im.groupCount() >= 3 ? 3 : 1;
        std::fill(out, out + static_cast<size_t>(groups) * bins, 0u);
        for (int c = 0; c < im.channels; ++c)
            for (int y = 0; y < im.height; ++y) {
                const float* r = im.row(y, c);
                for (int x = 0; x < im.width; ++x) {
                    const float v = r[x];
                    if (v != v) continue;
                    const int g = groups == 1 ? 0 : im.groupOf(x, y, c);
                    int b = static_cast<int>(std::min(1.0f, std::max(0.0f, v)) * (bins - 1) + 0.5f);
                    ++out[static_cast<size_t>(g) * bins + b];
                }
            }
        return groups;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_histogram4(const ASImage* image, int bins, uint32_t* out) {
    try {
        if (!image || !out || bins < 2) return 0;
        const Image& im = *image->img;
        std::fill(out, out + static_cast<size_t>(4) * bins, 0u);
        auto binOf = [bins](float v) {
            return static_cast<int>(std::min(1.0f, std::max(0.0f, v)) * (bins - 1) + 0.5f);
        };
        // at most ~8 million pixels (regular sub-sampling)
        const double total = double(im.width) * im.height;
        const int step = std::max(1, static_cast<int>(std::sqrt(total / 8.0e6)));
        if (im.isCFA()) {
            const int cs = std::max(2, step & ~1);  // whole 2x2 cells
            for (int y = 0; y + 1 < im.height; y += cs)
                for (int x = 0; x + 1 < im.width; x += cs) {
                    float rgb[3] = {0, 0, 0};
                    int n[3] = {0, 0, 0};
                    bool nan = false;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) {
                            const float v = im.at(x + dx, y + dy);
                            if (v != v) { nan = true; continue; }
                            const int c = cfaColorAt(im.cfa, x + dx, y + dy);
                            ++out[static_cast<size_t>(c) * bins + binOf(v)];
                            rgb[c] += v;
                            ++n[c];
                        }
                    if (nan || !n[0] || !n[1] || !n[2]) continue;
                    const float L = luminance(rgb[0] / n[0], rgb[1] / n[1], rgb[2] / n[2]);
                    ++out[static_cast<size_t>(3) * bins + binOf(L)];
                }
            return 3;
        }
        if (im.channels >= 3) {
            for (int y = 0; y < im.height; y += step)
                for (int x = 0; x < im.width; x += step) {
                    const float r = im.at(x, y, 0), g = im.at(x, y, 1), b = im.at(x, y, 2);
                    if (r != r || g != g || b != b) continue;
                    ++out[binOf(r)];
                    ++out[static_cast<size_t>(bins) + binOf(g)];
                    ++out[static_cast<size_t>(2) * bins + binOf(b)];
                    ++out[static_cast<size_t>(3) * bins + binOf(luminance(r, g, b))];
                }
            return 3;
        }
        for (int y = 0; y < im.height; y += step)
            for (int x = 0; x < im.width; x += step) {
                const float v = im.at(x, y);
                if (v != v) continue;
                const int b = binOf(v);
                for (int c = 0; c < 4; ++c) ++out[static_cast<size_t>(c) * bins + b];
            }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_histogram4_masked(const ASImage* image, const ASImage* mask, int bins, uint32_t* out, double* coverage) {
    try {
        if (coverage) *coverage = 0;
        if (!image || !mask || !out || bins < 2) return 0;
        const Image& im = *image->img;
        const Image& mk = *mask->img;
        std::fill(out, out + static_cast<size_t>(4) * bins, 0u);
        if (im.width <= 0 || im.height <= 0 || mk.width <= 0 || mk.height <= 0) return 0;
        auto binOf = [bins](float v) {
            return static_cast<int>(std::min(1.0f, std::max(0.0f, v)) * (bins - 1) + 0.5f);
        };
        // the mask at an image pixel (the same size, or scaled to it)
        auto weight = [&](int x, int y) {
            const int mx = mk.width == im.width ? x : std::min(mk.width - 1, int((x + 0.5) * mk.width / im.width));
            const int my = mk.height == im.height ? y : std::min(mk.height - 1, int((y + 0.5) * mk.height / im.height));
            const float w = mk.at(mx, my, 0);
            return w == w ? std::min(1.0f, std::max(0.0f, w)) : 0.0f;
        };
        // a pixel fully inside counts 64 (a feathered edge partly); at most ~8 million pixels
        auto add = [&](int group, float v, float w) {
            out[static_cast<size_t>(group) * bins + binOf(v)] += static_cast<uint32_t>(w * 64.0f + 0.5f);
        };
        const double total = double(im.width) * im.height;
        const int step = std::max(1, static_cast<int>(std::sqrt(total / 8.0e6)));
        double inside = 0, count = 0;
        if (im.isCFA()) {
            const int cs = std::max(2, step & ~1);
            for (int y = 0; y + 1 < im.height; y += cs)
                for (int x = 0; x + 1 < im.width; x += cs) {
                    const float w = weight(x, y);
                    count += 1;
                    if (w <= 0) continue;
                    float rgb[3] = {0, 0, 0};
                    int n[3] = {0, 0, 0};
                    bool nan = false;
                    for (int dy = 0; dy < 2; ++dy)
                        for (int dx = 0; dx < 2; ++dx) {
                            const float v = im.at(x + dx, y + dy);
                            if (v != v) { nan = true; continue; }
                            const int c = cfaColorAt(im.cfa, x + dx, y + dy);
                            add(c, v, w);
                            rgb[c] += v;
                            ++n[c];
                        }
                    inside += w;
                    if (nan || !n[0] || !n[1] || !n[2]) continue;
                    add(3, luminance(rgb[0] / n[0], rgb[1] / n[1], rgb[2] / n[2]), w);
                }
            if (coverage) *coverage = count > 0 ? inside / count : 0;
            return 3;
        }
        const bool color = im.channels >= 3;
        for (int y = 0; y < im.height; y += step)
            for (int x = 0; x < im.width; x += step) {
                const float w = weight(x, y);
                count += 1;
                if (w <= 0) continue;
                inside += w;
                if (color) {
                    const float r = im.at(x, y, 0), g = im.at(x, y, 1), b = im.at(x, y, 2);
                    if (r != r || g != g || b != b) continue;
                    add(0, r, w);
                    add(1, g, w);
                    add(2, b, w);
                    add(3, luminance(r, g, b), w);
                } else {
                    const float v = im.at(x, y);
                    if (v != v) continue;
                    for (int c = 0; c < 4; ++c) add(c, v, w);
                }
            }
        if (coverage) *coverage = count > 0 ? inside / count : 0;
        return color ? 3 : 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_auto_stretch(const ASImage* image, int linked, double target, double clipSigma, double black[3],
                          double mid[3], double white[3]) {
    try {
        if (!image) return 0;
        const StretchParams sp = computeAutoStretch(*image->img, linked != 0, target, clipSigma);
        for (int c = 0; c < 3; ++c) {
            if (black) black[c] = sp.c0[c];
            if (mid) mid[c] = sp.mid[c];
            if (white) white[c] = sp.c0[c] + 1.0 / sp.scale[c];
        }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_image_save_fits(const ASImage* image, const char* path, int bitpix, char* err, int errLen) {
    try {
        if (!image || !path) return 0;
        std::string e;
        if (!writeFits(path, *image->img, bitpix, e)) { setErr(err, errLen, e); return 0; }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

// ---------------------------------------------------------------- pipeline
ASPipeline* as_pipeline_create(int withDefaultSteps) {
    try {
        auto* p = new ASPipeline();
        if (withDefaultSteps) p->pipeline.loadDefaultCalibration();
        return p;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_pipeline_destroy(ASPipeline* p) { delete p; }

int as_pipeline_step_count(ASPipeline* p) { return p ? static_cast<int>(p->pipeline.steps.size()) : 0; }

int as_pipeline_add_step(ASPipeline* p, const char* id, int insertAt) {
    try {
        return (p && id) ? p->pipeline.addStep(id, insertAt) : -1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return -1;
    }
}
int as_pipeline_remove_step(ASPipeline* p, int index) { return p && p->pipeline.removeStep(index) ? 1 : 0; }
int as_pipeline_move_step(ASPipeline* p, int from, int to) { return p && p->pipeline.moveStep(from, to) ? 1 : 0; }

const char* as_pipeline_step_component(ASPipeline* p, int index) {
    try {
        Component* c = p ? p->pipeline.step(index) : nullptr;
        return c ? c->info().id.c_str() : nullptr;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_step_enabled(ASPipeline* p, int index) {
    try {
        if (!p || index < 0 || index >= static_cast<int>(p->pipeline.steps.size())) return 0;
        return p->pipeline.steps[index].enabled ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_set_step_enabled(ASPipeline* p, int index, int enabled) {
    try {
        if (!p || index < 0 || index >= static_cast<int>(p->pipeline.steps.size())) return 0;
        p->pipeline.steps[index].enabled = enabled != 0;
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_set_param(ASPipeline* p, int step, const char* key, const char* value) {
    try {
        Component* c = p ? p->pipeline.step(step) : nullptr;
        if (!c || !key) return 0;
        return c->params.set(key, value ? value : "") ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_get_param(ASPipeline* p, int step, const char* key, char* buf, int len) {
    try {
        Component* c = p ? p->pipeline.step(step) : nullptr;
        if (!c || !key || !c->params.has(key)) return -1;
        return copyOut(c->params.get(key), buf, len);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return -1;
    }
}

void as_pipeline_set_output_dir(ASPipeline* p, const char* dir) { if (p) p->pipeline.outputDir = dir ? dir : ""; }
int as_pipeline_get_output_dir(ASPipeline* p, char* buf, int len) { return p ? copyOut(p->pipeline.outputDir, buf, len) : -1; }
void as_pipeline_set_output_mode(ASPipeline* p, const char* mode) {
    try {
        if (!p || !mode) return;
        const std::string m = mode;
        p->pipeline.outputMode = (m == "ask" || m == "overwrite") ? m : "number";
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}
int as_pipeline_get_output_mode(ASPipeline* p, char* buf, int len) { return p ? copyOut(p->pipeline.outputMode, buf, len) : -1; }
void as_pipeline_set_next_run_naming(ASPipeline* p, const char* mode) {
    try {
        if (p) p->pipeline.nextRunNaming = (mode && std::string(mode) == "overwrite") ? "overwrite" : "number";
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}
int as_pipeline_existing_outputs(ASPipeline* p, char* buf, int len) {
    try {
        return p ? copyOut(joinLines(p->pipeline.existingOutputs()), buf, len) : -1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return -1;
    }
}
int as_pipeline_next_run_number(ASPipeline* p) { return p ? p->pipeline.nextRunNumber() : 0; }

void as_pipeline_set_memory_budget(ASPipeline* p, int mb) { if (p) p->pipeline.memoryBudgetMB = mb; }
int as_pipeline_get_memory_budget(ASPipeline* p) { return p ? p->pipeline.memoryBudgetMB : 0; }
int as_pipeline_frames_memory_kb(ASPipeline* p) {
    return p ? static_cast<int>(std::min<size_t>(p->pipeline.context.memoryUsed() >> 10, 1u << 30)) : 0;
}
int as_pipeline_release_frames(ASPipeline* p) {
    return p ? static_cast<int>(std::min<size_t>(p->pipeline.context.releaseFrameMemory() >> 10, 1u << 30)) : 0;
}

int as_pipeline_load_preset(ASPipeline* p, const char* name) {
    try {
        return (p && name && p->pipeline.loadPreset(name)) ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_to_json(ASPipeline* p, char* buf, int len) { return p ? copyOut(p->pipeline.toJson(), buf, len) : -1; }

int as_pipeline_from_json(ASPipeline* p, const char* json, char* err, int errLen) {
    try {
        if (!p || !json) return 0;
        std::string e;
        if (!p->pipeline.fromJson(json, e)) { setErr(err, errLen, e); return 0; }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_pipeline_run(ASPipeline* p, ASProgressCallback progress, ASLogCallback log, void* user, char* err, int errLen) {
    try {
        return runPipeline(p, -1, progress, log, user, err, errLen);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return AS_RUN_ERROR;
    }
}

int as_pipeline_run_until(ASPipeline* p, int stepIndex, ASProgressCallback progress, ASLogCallback log, void* user,
                          char* err, int errLen) {
    try {
        if (!p || stepIndex < 0) return AS_RUN_ERROR;
        return runPipeline(p, stepIndex, progress, log, user, err, errLen);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return AS_RUN_ERROR;
    }
}

int as_pipeline_can_reuse_until(ASPipeline* p, int stepIndex) {
    try {
        return p && p->pipeline.canReuseStackedImage(stepIndex) ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_pipeline_step_input(ASPipeline* p, int stepIndex) {
    try {
        if (!p) return nullptr;
        ImagePtr img = p->pipeline.stepInput(stepIndex);
        return img ? new ASImage{img} : nullptr;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_step_input_is_frame(ASPipeline* p, int stepIndex) {
    try {
        return p && p->pipeline.stepInputIsFrame(stepIndex) ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_pipeline_step_mask(ASPipeline* p, int stepIndex) {
    try {
        if (!p) return nullptr;
        ImagePtr m = p->pipeline.stepInputMask(stepIndex);
        return m ? new ASImage{m} : nullptr;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_pipeline_set_step_keep_full(ASPipeline* p, int stepIndex, int on) {
    try {
        if (!p || stepIndex < 0 || stepIndex >= static_cast<int>(p->pipeline.steps.size())) return;
        p->pipeline.steps[stepIndex].keepFullInput = on != 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

int as_pipeline_step_keep_full(ASPipeline* p, int stepIndex) {
    try {
        if (!p || stepIndex < 0 || stepIndex >= static_cast<int>(p->pipeline.steps.size())) return 0;
        return p->pipeline.steps[stepIndex].keepFullInput ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_step_full_size(ASPipeline* p, int stepIndex, int* width, int* height) {
    try {
        if (!p) return 0;
        const StepFullInput* f = p->pipeline.stepFullInput(stepIndex);
        if (!f) return 0;
        if (width) *width = f->image->width;
        if (height) *height = f->image->height;
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_pipeline_step_input_region(ASPipeline* p, int stepIndex, int* x, int* y, int* w, int* h) {
    try {
        if (!p || !x || !y || !w || !h) return nullptr;
        const StepFullInput* f = p->pipeline.stepFullInput(stepIndex);
        if (!f) return nullptr;
        const Image& src = *f->image;
        int x0 = std::max(0, std::min(*x, src.width - 1)), y0 = std::max(0, std::min(*y, src.height - 1));
        int x1 = std::max(x0 + 1, std::min(src.width, *x + std::max(1, *w)));
        int y1 = std::max(y0 + 1, std::min(src.height, *y + std::max(1, *h)));
        if (src.isCFA()) {  // keep whole 2x2 cells
            x0 &= ~1;
            y0 &= ~1;
            x1 = std::min(src.width & ~1, (x1 + 1) & ~1);
            y1 = std::min(src.height & ~1, (y1 + 1) & ~1);
            if (x1 <= x0 || y1 <= y0) return nullptr;
        }
        auto crop = std::make_shared<Image>(cropImage(src, x0, y0, x1 - x0, y1 - y0));
        crop->meta.previewScale = 1.0;
        crop->meta.statsSource = p->pipeline.stepInput(stepIndex);
        crop->meta.frame = f->measures;
        crop->meta.originX = x0;
        crop->meta.originY = y0;
        crop->meta.fullWidth = src.width;
        crop->meta.fullHeight = src.height;
        *x = x0;
        *y = y0;
        *w = x1 - x0;
        *h = y1 - y0;
        return new ASImage{crop};
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_pipeline_step_mask_region(ASPipeline* p, int stepIndex, int x, int y, int w, int h) {
    try {
        if (!p) return nullptr;
        const StepFullInput* f = p->pipeline.stepFullInput(stepIndex);
        if (!f || !f->mask) return nullptr;
        return new ASImage{std::make_shared<Image>(cropImage(*f->mask, x, y, w, h))};
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_preview_size(ASPipeline* p) { return p ? p->pipeline.previewMaxDim : 0; }
void as_pipeline_set_preview_size(ASPipeline* p, int maxDim) {
    try {
        if (p) p->pipeline.previewMaxDim = std::max(64, std::min(8192, maxDim));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

ASImage* as_component_apply(const char* componentId, const char* paramsJson, const ASImage* input, char* err,
                            int errLen) {
    try {
        return as_component_apply_masked(componentId, paramsJson, input, nullptr, err, errLen);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_component_context_margin(const char* componentId, const char* paramsJson) {
    try {
        std::string e;
        auto c = makeComponent(componentId, paramsJson, e);
        return c ? std::max(0, std::min(4096, c->contextMargin())) : 64;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_component_is_mask_operation(const char* componentId) {
    try {
        std::string e;
        auto c = makeComponent(componentId, nullptr, e);
        return c && c->isMaskOperation() ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_component_accepts_bayer(const char* componentId) {
    try {
        std::string e;
        auto c = makeComponent(componentId, nullptr, e);
        return c && (c->info().bayer || c->info().kind != ComponentKind::Transform || c->isMaskOperation()) ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_component_changes_geometry(const char* componentId) {
    std::string e;
    auto c = makeComponent(componentId, nullptr, e);
    return c && c->changesGeometry() ? 1 : 0;
}

ASImage* as_component_make_mask(const char* componentId, const char* paramsJson, const ASImage* input, char* err,
                                int errLen) {
    tlsOutOfMemory = false;
    if (!input) { setErr(err, errLen, tr("入力画像がありません")); return nullptr; }
    try {
        std::string e;
        auto c = makeComponent(componentId, paramsJson, e);
        if (!c) { setErr(err, errLen, e); return nullptr; }
        if (!c->isMaskOperation()) { setErr(err, errLen, tr("マスクの処理ではありません")); return nullptr; }
        Progress quiet;
        ProcessContext ctx;
        ctx.progress = &quiet;
        ctx.imageStage = true;
        Image work = *input->img;
        c->prepare(ctx);
        if (c->active) c->apply(work, ctx);
        return ctx.mask ? new ASImage{ctx.mask} : nullptr;
    } catch (...) {
        setErr(err, errLen, failureText());
        return nullptr;
    }
}

namespace {
thread_local std::string tlsApplyMessages;  // info / warnings of the last as_component_apply_masked
}

char* as_component_last_messages(void) {
    try {
        char* out = static_cast<char*>(std::malloc(tlsApplyMessages.size() + 1));
        if (out) std::memcpy(out, tlsApplyMessages.c_str(), tlsApplyMessages.size() + 1);
        return out;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_component_apply_masked(const char* componentId, const char* paramsJson, const ASImage* input,
                                   const ASImage* mask, char* err, int errLen) {
    tlsApplyMessages.clear();
    tlsOutOfMemory = false;
    if (!input) { setErr(err, errLen, tr("入力画像がありません")); return nullptr; }
    try {
        std::string e;
        auto c = makeComponent(componentId, paramsJson, e);
        if (!c) { setErr(err, errLen, e); return nullptr; }
        if (c->info().kind != ComponentKind::Transform) {
            setErr(err, errLen, tr("この処理はプレビューに対応していません"));
            return nullptr;
        }
        // the notes of the process (info, warnings) are kept for as_component_last_messages
        std::vector<std::string> notes;
        Progress quiet(nullptr, [&notes](LogLevel, const std::string& m) { if (!m.empty()) notes.push_back(m); });
        ProcessContext ctx;
        ctx.progress = &quiet;
        ctx.imageStage = true;
        struct Keep {
            std::vector<std::string>& n;
            ~Keep() {
                for (const auto& m : n) tlsApplyMessages += (tlsApplyMessages.empty() ? "" : "\n") + m;
            }
        } keep{notes};
        // the selection mask is visible to the process (e.g. スマート補修 fills the masked area)
        if (mask && mask->img->width == input->img->width && mask->img->height == input->img->height) ctx.mask = mask->img;
        checkBayerInput(*c, *input->img);
        c->prepare(ctx);
        auto out = std::make_shared<Image>(*input->img);
        if (c->active && !c->isMaskOperation()) c->apply(*out, ctx);
        const Image& in = *input->img;
        if (mask && !c->isMaskOperation() && out->width == in.width && out->height == in.height &&
            out->channels == in.channels && mask->img->width == in.width && mask->img->height == in.height) {
            const float* mk = mask->img->plane(0);
            for (int ch = 0; ch < out->channels; ++ch) {
                float* d = out->plane(ch);
                const float* b = in.plane(ch);
                for (size_t i = 0; i < out->planeSize(); ++i) d[i] = b[i] + mk[i] * (d[i] - b[i]);
            }
        }
        return newImage(out);
    } catch (...) {
        setErr(err, errLen, failureText());
        return nullptr;
    }
}

int as_component_transfer_curve(const char* componentId, const char* paramsJson, const ASImage* input, int channel,
                                int n, float* out) {
    if (!out || n < 2) return 0;
    try {
        std::string e;
        auto c = makeComponent(componentId, paramsJson, e);
        if (!c) return 0;
        return c->transferCurveFor(input ? input->img.get() : nullptr, channel, n, out) ? 1 : 0;
    } catch (...) {
        return 0;
    }
}

int as_pipeline_step_status(ASPipeline* p, int index) {
    try {
        return p ? static_cast<int>(p->pipeline.stepStatus(index)) : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_has_result(ASPipeline* p) { return p && p->pipeline.context.result ? 1 : 0; }

int as_pipeline_frame_count(ASPipeline* p, int role) {
    try {
        if (!p || role < 0 || role >= kRoleCount) return 0;
        return static_cast<int>(p->pipeline.context.frames[role].size());
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_pipeline_frame_path(ASPipeline* p, int role, int index, char* buf, int len) {
    try {
        if (!p || role < 0 || role >= kRoleCount) return -1;
        const auto& l = p->pipeline.context.frames[role];
        if (index < 0 || index >= static_cast<int>(l.size())) return -1;
        return copyOut(l[index].sourcePath, buf, len);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return -1;
    }
}

int as_pipeline_has_master(ASPipeline* p, int role) {
    try {
        if (!p || role <= 0 || role >= kRoleCount) return 0;
        return p->pipeline.context.masters[role] ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_pipeline_get_image(ASPipeline* p, int target, int index, char* err, int errLen) {
    if (!p) return nullptr;
    ProcessContext& ctx = p->pipeline.context;
    try {
        if (target == AS_TARGET_RESULT) {
            if (!ctx.result) { setErr(err, errLen, tr("結果画像がありません")); return nullptr; }
            return new ASImage{ctx.result};
        }
        if (target == AS_ROLE_LIGHT) {
            auto& l = ctx.frames[0];
            if (index < 0 || index >= static_cast<int>(l.size())) { setErr(err, errLen, tr("フレームがありません")); return nullptr; }
            return new ASImage{ctx.loadFrame(l[index])};
        }
        if (target > 0 && target < kRoleCount) {
            if (!ctx.masters[target]) { setErr(err, errLen, tr("マスターがありません")); return nullptr; }
            return new ASImage{ctx.masters[target]};
        }
    } catch (const std::exception& e) {
        setErr(err, errLen, e.what());
    }
    return nullptr;
}

}  // extern "C"

// ---- 月・惑星 -------------------------------------------------------------------------------------
namespace {
std::string jsonText(const Json* o, const char* key, const std::string& def) {
    const Json* v = o ? o->get(key) : nullptr;
    return v && v->isString() ? v->asString() : def;
}
double jsonNumber(const Json* o, const char* key, double def) {
    const Json* v = o ? o->get(key) : nullptr;
    if (!v) return def;
    if (v->type() == Json::Type::Number) return v->asNumber(def);
    if (v->type() == Json::Type::Bool) return v->asBool() ? 1 : 0;
    if (v->isString()) {
        char* end = nullptr;
        const double d = std::strtod(v->asString().c_str(), &end);
        return end && end != v->asString().c_str() ? d : def;
    }
    return def;
}
lucky::Progress luckyProgress(ASProgressCallback cb, void* user) {
    if (!cb) return nullptr;
    return [cb, user](double f, const std::string& m) { return cb(user, f, m.c_str()) == 0; };
}
char* dupText(const std::string& s) {
    char* out = static_cast<char*>(std::malloc(s.size() + 1));
    if (out) std::memcpy(out, s.c_str(), s.size() + 1);
    return out;
}
}  // namespace

ASLucky* as_lucky_open_video(const char* path, char* err, int errLen) {
    try {
        std::string e;
        auto src = lucky::openVideo(path ? path : "", e);
        if (!src) { setErr(err, errLen, e); return nullptr; }
        auto* l = new ASLucky;
        l->src = std::move(src);
        return l;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

ASLucky* as_lucky_open_images(const char* const* paths, int count, char* err, int errLen) {
    try {
        std::vector<std::string> p;
        for (int i = 0; i < count; ++i)
            if (paths && paths[i]) p.push_back(paths[i]);
        std::string e;
        auto src = lucky::imageSource(p, e);
        if (!src) { setErr(err, errLen, e); return nullptr; }
        auto* l = new ASLucky;
        l->src = std::move(src);
        return l;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

ASLucky* as_lucky_open_callback(int count, int width, int height, int color, double fps, const char* kind,
                                ASLuckyFrameCallback frame, void* user) {
    try {
        if (count <= 0 || width <= 0 || height <= 0 || !frame) return nullptr;
        auto* l = new ASLucky;
        l->src = lucky::callbackSource(count, width, height, color != 0, fps,
                                       [frame, user](int i, Image& out, std::string& error) {
                                           ASImage* a = frame(user, i);
                                           if (!a) { error = tr("フレームを読めません"); return false; }
                                           out = *a->img;
                                           delete a;
                                           return true;
                                       },
                                       kind ? kind : tr("動画"));
        return l;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_lucky_free(ASLucky* l) { delete l; }

char* as_lucky_description(const ASLucky* l) { return dupText(l ? l->src->description() : ""); }
int as_lucky_count(const ASLucky* l) { return l ? l->src->count() : 0; }
void as_lucky_size(const ASLucky* l, int* width, int* height) {
    try {
        if (width) *width = l ? l->src->width() : 0;
        if (height) *height = l ? l->src->height() : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}
double as_lucky_fps(const ASLucky* l) { return l ? l->src->fps() : 0; }

void as_lucky_set_bayer(ASLucky* l, int pattern) {
    try {
        if (!l || pattern < 0 || pattern > 4) return;
        std::lock_guard<std::mutex> g(l->m);
        l->src->setBayer(static_cast<CFAPattern>(pattern));
        l->info.clear();
        l->result = lucky::StackResult();
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}
int as_lucky_bayer(const ASLucky* l) { return l ? static_cast<int>(l->src->bayer()) : 0; }

ASImage* as_lucky_frame(ASLucky* l, int index, char* err, int errLen) {
    try {
        if (!l) return nullptr;
        auto img = std::make_shared<Image>();
        std::string e;
        if (!l->src->frame(index, *img, e)) { setErr(err, errLen, e); return nullptr; }
        return newImage(std::move(img));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_lucky_analyze(ASLucky* l, const char* optionsJson, ASProgressCallback progress, void* user, char* err, int errLen) {
    try {
        if (!l) return 0;
        Json o;
        std::string e;
        Json::parse(optionsJson && *optionsJson ? optionsJson : "{}", o, e);
        lucky::AnalyzeOptions ao;
        ao.target = jsonText(&o, "target", "planet") == "surface" ? lucky::Target::Surface : lucky::Target::Planet;
        ao.blur = jsonNumber(&o, "blur", ao.blur);
        std::vector<lucky::FrameInfo> info;
        if (!lucky::analyze(*l->src, ao, info, luckyProgress(progress, user), e)) { setErr(err, errLen, e); return 0; }
        std::lock_guard<std::mutex> g(l->m);
        l->info = std::move(info);
        l->analyzed = ao;
        l->result = lucky::StackResult();
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_lucky_frame_info(const ASLucky* l, double* quality, double* cx, double* cy, int n) {
    try {
        if (!l) return 0;
        const int k = std::min(n, int(l->info.size()));
        for (int i = 0; i < k; ++i) {
            const auto& f = l->info[size_t(i)];
            if (quality) quality[i] = f.ok ? f.quality : 0;
            if (cx) cx[i] = f.cx;
            if (cy) cy[i] = f.cy;
        }
        return int(l->info.size());
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_video_bgra_to_rgb16(const unsigned char* bgra, int width, int height, int strideBytes, int outWidth,
                            int outHeight, unsigned short* out) {
    try {
        video::fromBGRA8(bgra, width, height, size_t(std::max(0, strideBytes)), outWidth, outHeight, out);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

int as_lucky_damaged_count(const ASLucky* l) {
    try {
        if (!l) return 0;
        int n = 0;
        for (const auto& f : l->info) n += f.damaged ? 1 : 0;
        return n;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

char* as_lucky_frame_note(const ASLucky* l, int index) {
    try {
        if (!l || index < 0 || index >= int(l->info.size())) return dupText("");
        const auto& f = l->info[size_t(index)];
        if (!f.ok) return dupText(f.why);
        return dupText(f.edge ? tr("端にかかっています（重ねません）") : "");
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_lucky_ranking(const ASLucky* l, int* out, int n) {
    try {
        if (!l) return 0;
        const auto r = lucky::ranking(l->info);
        for (int i = 0; i < std::min(n, int(r.size())); ++i) out[i] = r[size_t(i)];
        return int(r.size());
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

ASImage* as_lucky_stack(ASLucky* l, const char* optionsJson, ASProgressCallback progress, void* user, char* err, int errLen) {
    try {
        if (!l) return nullptr;
        if (l->info.empty()) { setErr(err, errLen, tr("先にフレームを評価してください")); return nullptr; }
        Json o;
        std::string e;
        Json::parse(optionsJson && *optionsJson ? optionsJson : "{}", o, e);
        lucky::StackOptions so;
        so.keepPercent = jsonNumber(&o, "keepPercent", so.keepPercent);
        so.keepCount = int(jsonNumber(&o, "keepCount", so.keepCount));
        so.apSize = int(jsonNumber(&o, "apSize", so.apSize));
        so.searchRadius = int(jsonNumber(&o, "searchRadius", so.searchRadius));
        so.localSelection = jsonNumber(&o, "localSelection", so.localSelection ? 1 : 0) != 0;
        so.scale = jsonNumber(&o, "scale", so.scale);
        so.normalize = jsonNumber(&o, "normalize", so.normalize ? 1 : 0) != 0;
        so.referenceFrames = int(jsonNumber(&o, "referenceFrames", so.referenceFrames));
        so.autoCrop = jsonNumber(&o, "autoCrop", so.autoCrop ? 1 : 0) != 0;
        so.apMinBrightness = jsonNumber(&o, "apMinBrightness", so.apMinBrightness);
        so.apMinContrast = jsonNumber(&o, "apMinContrast", so.apMinContrast);
        lucky::StackResult r;
        if (!lucky::stack(*l->src, l->info, l->analyzed, so, r, luckyProgress(progress, user), e)) {
            setErr(err, errLen, e);
            return nullptr;
        }
        auto img = std::make_shared<Image>(std::move(r.image));
        r.image = Image();
        std::lock_guard<std::mutex> g(l->m);
        l->result = std::move(r);
        return newImage(std::move(img));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

char* as_lucky_stack_message(const ASLucky* l) { return dupText(l ? l->result.message : ""); }

void as_lucky_stack_roi(const ASLucky* l, int* x, int* y, int* w, int* h, double* scale, int* anchor, int* frames) {
    try {
        const lucky::StackResult r = l ? l->result : lucky::StackResult();
        if (x) *x = r.roiX;
        if (y) *y = r.roiY;
        if (w) *w = r.roiW;
        if (h) *h = r.roiH;
        if (scale) *scale = r.scale;
        if (anchor) *anchor = r.anchor;
        if (frames) *frames = r.framesStacked;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

int as_lucky_points(const ASLucky* l, double* xysf, int maxPoints) {
    try {
        if (!l) return 0;
        const auto& p = l->result.points;
        for (int i = 0; i < std::min(maxPoints, int(p.size())); ++i) {
            xysf[4 * i] = p[size_t(i)].x;
            xysf[4 * i + 1] = p[size_t(i)].y;
            xysf[4 * i + 2] = p[size_t(i)].size;
            xysf[4 * i + 3] = p[size_t(i)].frames;
        }
        return int(p.size());
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

// ---- ライブスタック ------------------------------------------------------------------------------
struct ASLive {
    std::unique_ptr<live::LiveStacker> s;
};

namespace {
std::string liveReport(const live::FrameReport& r) {
    Json o = Json::object();
    o.set("accepted", Json::number(r.accepted ? 1.0 : 0.0));
    o.set("reason", Json::string(r.reason));
    o.set("name", Json::string(r.name));
    o.set("stars", Json::number(double(r.stars)));
    o.set("fwhm", Json::number(r.fwhm));
    o.set("dx", Json::number(r.dx));
    o.set("dy", Json::number(r.dy));
    o.set("rotation", Json::number(r.rotation));
    o.set("background", Json::number(r.background));
    o.set("seconds", Json::number(r.seconds));
    o.set("exposure", Json::number(r.exposure));
    return o.dump(0);
}
}  // namespace

ASLive* as_live_create(const char* optionsJson, char* err, int errLen) {
    Json o;
    std::string e;
    Json::parse(optionsJson && *optionsJson ? optionsJson : "{}", o, e);
    live::Options lo;
    lo.align = jsonNumber(&o, "align", 1) != 0;
    lo.rotation = jsonNumber(&o, "rotation", 1) != 0;
    lo.starSigma = jsonNumber(&o, "sigma", lo.starSigma);
    lo.maxStars = int(jsonNumber(&o, "maxStars", lo.maxStars));
    lo.sigmaClip = jsonNumber(&o, "sigmaClip", 1) != 0;
    lo.kappa = jsonNumber(&o, "kappa", lo.kappa);
    lo.maxFwhmRatio = jsonNumber(&o, "maxFwhmRatio", lo.maxFwhmRatio);
    lo.minStarsRatio = jsonNumber(&o, "minStarsRatio", lo.minStarsRatio);
    lo.matchBackground = jsonNumber(&o, "matchBackground", 1) != 0;
    lo.hotPixels = jsonNumber(&o, "hotPixels", 1) != 0;
    lo.dark = jsonText(&o, "dark", "");
    lo.flat = jsonText(&o, "flat", "");
    lo.bias = jsonText(&o, "bias", "");
    lo.master = jsonNumber(&o, "master", 0) != 0;
    try {
        auto s = std::make_unique<live::LiveStacker>(lo);
        if (!s->prepare(e)) { setErr(err, errLen, e); return nullptr; }
        auto* l = new ASLive;
        l->s = std::move(s);
        return l;
    } catch (const std::exception& x) {
        setErr(err, errLen, x.what());
        return nullptr;
    }
}

void as_live_free(ASLive* l) { delete l; }

int as_live_add_file(ASLive* l, const char* path, char** report) {
    if (report) *report = nullptr;
    if (!l || !path) return 0;
    live::FrameReport r;
    try {
        r = l->s->addFile(path);
    } catch (const std::exception& x) {
        r.name = fileName(path);
        r.reason = x.what();
    }
    if (report) *report = dupText(liveReport(r));
    return r.accepted ? 1 : 0;
}

int as_live_add_image(ASLive* l, const ASImage* image, const char* name, char** report) {
    if (report) *report = nullptr;
    if (!l || !image || !image->img) return 0;
    live::FrameReport r;
    try {
        r = l->s->add(*image->img, name ? name : "");
    } catch (const std::exception& x) {
        r.name = name ? name : "";
        r.reason = x.what();
    }
    if (report) *report = dupText(liveReport(r));
    return r.accepted ? 1 : 0;
}

ASImage* as_live_snapshot(const ASLive* l) {
    try {
        if (!l) return nullptr;
        auto img = std::make_shared<Image>(l->s->snapshot());
        if (img->data.empty()) return nullptr;
        return newImage(std::move(img));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_live_stacked(const ASLive* l) { return l ? l->s->stacked() : 0; }
int as_live_rejected(const ASLive* l) { return l ? l->s->rejected() : 0; }
double as_live_exposure(const ASLive* l) { return l ? l->s->totalExposure() : 0; }
void as_live_reset(ASLive* l) {
    try {
        if (l) l->s->reset();
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

// ---- カメラ ---------------------------------------------------------------------------------------------
struct ASCamera {
    std::unique_ptr<cam::Camera> c;
};

namespace {
const char* cfaText(CFAPattern p) {
    switch (p) {
        case CFAPattern::RGGB: return "RGGB";
        case CFAPattern::BGGR: return "BGGR";
        case CFAPattern::GRBG: return "GRBG";
        case CFAPattern::GBRG: return "GBRG";
        default: return "";
    }
}
Json cameraJson(const cam::CameraInfo& i) {
    Json o = Json::object();
    o.set("id", Json::string(i.id));
    o.set("name", Json::string(i.name));
    o.set("driver", Json::string(i.driver));
    o.set("width", Json::number(i.width));
    o.set("height", Json::number(i.height));
    o.set("color", Json::number(i.color ? 1 : 0));
    o.set("bayer", Json::string(cfaText(i.bayer)));
    o.set("pixelSize", Json::number(i.pixelSize));
    o.set("bits", Json::number(i.bits));
    o.set("cooler", Json::number(i.cooler ? 1 : 0));
    o.set("note", Json::string(i.note));
    return o;
}
}  // namespace

void as_camera_configure(const char* json) {
    try {
        Json o;
        std::string e;
        if (!json || !Json::parse(json, o, e)) return;
        std::lock_guard<std::mutex> g(cam::settingsLock());
        cam::Settings& s = cam::settings();
        s.indiEnabled = jsonNumber(&o, "indi", s.indiEnabled ? 1 : 0) != 0;
        s.indiHost = jsonText(&o, "indiHost", s.indiHost);
        s.indiPort = int(jsonNumber(&o, "indiPort", s.indiPort));
        s.latitude = jsonNumber(&o, "latitude", s.latitude);
        s.longitude = jsonNumber(&o, "longitude", s.longitude);
        if (const Json* libs = o.get("zwoLibraries")) {
            s.zwoLibraries.clear();
            for (const auto& it : libs->items()) s.zwoLibraries.push_back(it.toText());
        }
        s.alpacaEnabled = jsonNumber(&o, "alpaca", s.alpacaEnabled ? 1 : 0) != 0;
        s.alpacaHost = jsonText(&o, "alpacaHost", s.alpacaHost);
        s.alpacaPort = int(jsonNumber(&o, "alpacaPort", s.alpacaPort));
        if (const Json* folders = o.get("sdkFolders")) {
            s.sdkFolders.clear();
            for (const auto& it : folders->items()) s.sdkFolders.push_back(it.toText());
        }
        if (const Json* libs = o.get("playerOneLibraries")) {
            s.playerOneLibraries.clear();
            for (const auto& it : libs->items()) s.playerOneLibraries.push_back(it.toText());
        }
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

char* as_camera_list(void) {
    std::vector<std::string> notes;
    std::vector<cam::CameraInfo> list;
    try {
        list = cam::listAll(notes);
    } catch (const std::exception& x) {
        notes.push_back(x.what());
    }
    Json cams = Json::array();
    for (const auto& i : list) cams.push(cameraJson(i));
    Json ns = Json::array();
    for (const auto& n : notes) ns.push(Json::string(n));
    Json o = Json::object();
    o.set("cameras", cams);
    o.set("notes", ns);
    return dupText(o.dump(0));
}

ASCamera* as_camera_open(const char* id, char* err, int errLen) {
    if (!id) return nullptr;
    std::string e;
    try {
        auto c = cam::open(id, e);
        if (!c) {
            setErr(err, errLen, e);
            return nullptr;
        }
        auto* a = new ASCamera;
        a->c = std::move(c);
        return a;
    } catch (const std::exception& x) {
        setErr(err, errLen, x.what());
        return nullptr;
    }
}

int as_camera_setup(const char* id, char* err, int errLen) {
    if (!id) return 0;
    std::string e;
    try {
        if (cam::setup(id, e)) return 1;
        setErr(err, errLen, e);
    } catch (const std::exception& x) {
        setErr(err, errLen, x.what());
    }
    return 0;
}

void as_camera_close(ASCamera* c) { delete c; }

char* as_camera_info(ASCamera* c) { return c ? dupText(cameraJson(c->c->info()).dump(0)) : nullptr; }

char* as_camera_controls(ASCamera* c) {
    try {
        if (!c) return nullptr;
        Json a = Json::array();
        for (const auto& k : c->c->controls()) {
            Json o = Json::object();
            o.set("id", Json::string(k.id));
            o.set("name", Json::string(k.name));
            o.set("min", Json::number(k.min));
            o.set("max", Json::number(k.max));
            o.set("step", Json::number(k.step));
            o.set("value", Json::number(k.value));
            o.set("writable", Json::number(k.writable ? 1 : 0));
            Json ch = Json::array();
            for (const auto& x : k.choices) ch.push(Json::string(x));
            o.set("choices", ch);
            o.set("unit", Json::string(k.unit));
            o.set("help", Json::string(k.help));
            a.push(o);
        }
        return dupText(a.dump(0));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_camera_set(ASCamera* c, const char* control, double value, char* err, int errLen) {
    try {
        if (!c || !control) return 0;
        std::string e;
        if (!c->c->set(control, value, e)) {
            setErr(err, errLen, e);
            return 0;
        }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_camera_start(ASCamera* c, double seconds, int dark, char* err, int errLen) {
    try {
        if (!c) return 0;
        std::string e;
        if (!c->c->start(seconds, dark != 0, e)) {
            setErr(err, errLen, e);
            return 0;
        }
        return 1;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

int as_camera_state(ASCamera* c, double* progress, char* err, int errLen) {
    try {
        if (!c) return 4;
        double p = 0;
        const cam::State s = c->c->state(p);
        if (progress) *progress = p;
        if (s == cam::State::Failed) setErr(err, errLen, c->c->lastError);
        return int(s);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        setErr(err, errLen, failureText());
        return {};
    }
}

ASImage* as_camera_download(ASCamera* c, char* err, int errLen) {
    if (!c) return nullptr;
    auto img = std::make_shared<Image>();
    std::string e;
    try {
        if (!c->c->download(*img, e)) {
            setErr(err, errLen, e);
            return nullptr;
        }
    } catch (const std::exception& x) {
        setErr(err, errLen, x.what());
        return nullptr;
    }
    return newImage(std::move(img));
}

void as_camera_abort(ASCamera* c) {
    try {
        if (c) c->c->abort();
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

ASImage* as_camera_simulate(const char* paramsJson, double unixTime, int seed) {
    try {
        Json o;
        std::string e;
        Json::parse(paramsJson && *paramsJson ? paramsJson : "{}", o, e);
        cam::SimParams p;
        p.view = int(jsonNumber(&o, "view", p.view));
        p.width = int(jsonNumber(&o, "width", p.width));
        p.height = int(jsonNumber(&o, "height", p.height));
        p.fov = jsonNumber(&o, "fov", p.fov);
        p.color = jsonNumber(&o, "color", 0) != 0;
        p.exposure = jsonNumber(&o, "exposure", p.exposure);
        p.gain = jsonNumber(&o, "gain", p.gain);
        p.offset = jsonNumber(&o, "offset", p.offset);
        p.altError = jsonNumber(&o, "altError", p.altError);
        p.azError = jsonNumber(&o, "azError", p.azError);
        p.raAngle = jsonNumber(&o, "raAngle", p.raAngle);
        p.tracking = jsonNumber(&o, "tracking", 1) != 0;
        p.trackingStart = jsonNumber(&o, "trackingStart", unixTime);
        p.pointHA = jsonNumber(&o, "pointHA", p.pointHA);
        p.pointDec = jsonNumber(&o, "pointDec", p.pointDec);
        p.roll = jsonNumber(&o, "roll", p.roll);
        p.axisX = jsonNumber(&o, "axisX", p.axisX);
        p.axisY = jsonNumber(&o, "axisY", p.axisY);
        p.mirror = jsonNumber(&o, "mirror", 0) != 0;
        p.clouds = jsonNumber(&o, "clouds", p.clouds);
        p.latitude = jsonNumber(&o, "latitude", p.latitude);
        p.longitude = jsonNumber(&o, "longitude", p.longitude);
        p.refraction = jsonNumber(&o, "refraction", 1) != 0;
        p.seeing = jsonNumber(&o, "seeing", p.seeing);
        p.dark = jsonNumber(&o, "dark", 0) != 0;
        p.flatPanel = jsonNumber(&o, "flatPanel", 0) != 0;
        auto img = std::make_shared<Image>();
        cam::renderSim(p, unixTime, *img, uint32_t(seed));
        return newImage(std::move(img));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_image_set_fits_card(ASImage* image, const char* key, const char* value) {
    try {
        if (!image || !key || !value) return;
        if (image->img.use_count() > 1) image->img = std::make_shared<Image>(*image->img);  // (others keep theirs)
        ImageMeta& m = image->img->meta;
        const std::string k = key, v = value;
        if (k == "IMAGETYP") m.imageType = v;
        else if (k == "FILTER") m.filter = v;
        else if (k == "INSTRUME") m.camera = v;
        else {
            for (auto& kv : m.fitsCards)
                if (kv.first == k) {
                    kv.second = v;
                    return;
                }
            m.fitsCards.emplace_back(k, v);
        }
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

void as_image_set_display_referred(ASImage* image, int displayReferred) {
    try {
        if (!image || image->img->meta.displayReferred == (displayReferred != 0)) return;
        if (image->img.use_count() > 1) image->img = std::make_shared<Image>(*image->img);
        image->img->meta.displayReferred = displayReferred != 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}

// ---- 極軸合わせ ----------------------------------------------------------------------------------------------

namespace {
Json wcsJson(const polar::Wcs& w) {
    Json o = Json::object();
    o.set("ra0", Json::number(w.ra0));
    o.set("dec0", Json::number(w.dec0));
    Json m = Json::array();
    for (double v : w.m) m.push(Json::number(v));
    o.set("m", m);
    o.set("width", Json::number(w.width));
    o.set("height", Json::number(w.height));
    return o;
}

bool wcsFrom(const Json* o, polar::Wcs& w) {
    if (!o || !o->isObject()) return false;
    const Json* m = o->get("m");
    if (!m || !m->isArray() || m->items().size() != 6) return false;
    w.ra0 = jsonNumber(o, "ra0", 0);
    w.dec0 = jsonNumber(o, "dec0", 90);
    for (int i = 0; i < 6; ++i) w.m[i] = m->items()[size_t(i)].asNumber(0);
    w.width = int(jsonNumber(o, "width", 0));
    w.height = int(jsonNumber(o, "height", 0));
    w.valid = true;
    return true;
}

bool wcsFrom(const char* text, polar::Wcs& w) {
    Json o;
    std::string e;
    return text && Json::parse(text, o, e) && wcsFrom(&o, w);
}

Json errorJson(const polar::PolarError& r) {
    Json o = Json::object();
    o.set("ok", Json::number(r.ok ? 1 : 0));
    o.set("alt", Json::number(r.alt));
    o.set("az", Json::number(r.az));
    o.set("total", Json::number(r.total));
    o.set("axisRa", Json::number(r.axisRa));
    o.set("axisDec", Json::number(r.axisDec));
    o.set("targetRa", Json::number(r.targetRa));
    o.set("targetDec", Json::number(r.targetDec));
    o.set("targetX", Json::number(r.targetX));
    o.set("targetY", Json::number(r.targetY));
    o.set("targetVisible", Json::number(r.targetVisible ? 1 : 0));
    o.set("poleX", Json::number(r.poleX));
    o.set("poleY", Json::number(r.poleY));
    o.set("poleVisible", Json::number(r.poleVisible ? 1 : 0));
    o.set("upX", Json::number(r.upX));
    o.set("upY", Json::number(r.upY));
    o.set("eastX", Json::number(r.eastX));
    o.set("eastY", Json::number(r.eastY));
    o.set("refraction", Json::number(r.refraction));
    return o;
}

double nowUnix() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
}  // namespace

char* as_polar_solve(const ASImage* image, const char* optionsJson) {
    Json o, out = Json::object();
    std::string e;
    Json::parse(optionsJson && *optionsJson ? optionsJson : "{}", o, e);
    if (!image) {
        out.set("ok", Json::number(0));
        out.set("message", Json::string(tr("画像がありません")));
        return dupText(out.dump(0));
    }
    polar::SolveOptions so;
    so.unixTime = jsonNumber(&o, "time", nowUnix());
    so.latitude = jsonNumber(&o, "latitude", so.latitude);
    so.longitude = jsonNumber(&o, "longitude", so.longitude);
    so.fov = jsonNumber(&o, "fov", 0);
    so.searchRadius = jsonNumber(&o, "searchRadius", 0);
    polar::Wcs hint;
    if (wcsFrom(o.get("hint"), hint)) so.hint = &hint;
    polar::SolveResult r;
    try {
        r = polar::solve(*image->img, so);
    } catch (const std::exception& x) {
        r.message = x.what();
    }
    out.set("ok", Json::number(r.ok ? 1 : 0));
    out.set("message", Json::string(r.message));
    out.set("detected", Json::number(r.detected));
    out.set("seconds", Json::number(r.seconds));
    if (r.ok) {
        const polar::Wcs& w = r.wcs;
        out.set("wcs", wcsJson(w));
        out.set("matched", Json::number(r.matched));
        out.set("rms", Json::number(r.rms));
        out.set("fov", Json::number(r.fov));
        out.set("scale", Json::number(w.scale()));
        out.set("rotation", Json::number(w.rotation()));
        out.set("mirrored", Json::number(w.mirrored() ? 1 : 0));
        out.set("centerRa", Json::number(r.centerRa));
        out.set("centerDec", Json::number(r.centerDec));
        out.set("fromHint", Json::number(r.fromHint ? 1 : 0));
        Json stars = Json::array();
        for (const auto& s : r.stars) {
            Json j = Json::object();
            j.set("x", Json::number(s.x));
            j.set("y", Json::number(s.y));
            j.set("mag", Json::number(s.mag));
            if (!s.name.empty()) j.set("name", Json::string(s.name));
            stars.push(j);
        }
        out.set("stars", stars);
        double px = 0, py = 0;
        const bool front = w.toPixel(0, so.latitude >= 0 ? 90 : -90, px, py);
        Json pole = Json::object();
        pole.set("x", Json::number(px));
        pole.set("y", Json::number(py));
        pole.set("visible", Json::number(front && px >= 0 && py >= 0 && px < w.width && py < w.height ? 1 : 0));
        out.set("pole", pole);
        if (o.get("axisX") && o.get("axisY")) {
            out.set("error", errorJson(polar::polarError(w, jsonNumber(&o, "axisX", 0), jsonNumber(&o, "axisY", 0), so.unixTime,
                                                         so.latitude, so.longitude, jsonNumber(&o, "refraction", 1) != 0)));
        }
    }
    return dupText(out.dump(0));
}

char* as_polar_axis(const char* wcsA, const char* wcsB) {
    try {
        polar::Wcs a, b;
        Json out = Json::object();
        double x = 0, y = 0, angle = 0;
        const bool ok = wcsFrom(wcsA, a) && wcsFrom(wcsB, b) && polar::axisPixel(a, b, x, y, angle);
        out.set("ok", Json::number(ok ? 1 : 0));
        out.set("x", Json::number(x));
        out.set("y", Json::number(y));
        out.set("angle", Json::number(angle));
        return dupText(out.dump(0));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

char* as_polar_error(const char* wcs, double axisX, double axisY, const char* optionsJson) {
    try {
        Json o;
        std::string e;
        Json::parse(optionsJson && *optionsJson ? optionsJson : "{}", o, e);
        polar::Wcs w;
        polar::PolarError r;
        if (wcsFrom(wcs, w))
            r = polar::polarError(w, axisX, axisY, jsonNumber(&o, "time", nowUnix()), jsonNumber(&o, "latitude", 35),
                                  jsonNumber(&o, "longitude", 139), jsonNumber(&o, "refraction", 1) != 0);
        return dupText(errorJson(r).dump(0));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_polar_to_pixel(const char* wcs, double ra, double dec, double* x, double* y) {
    try {
        polar::Wcs w;
        double px = 0, py = 0;
        const bool ok = wcsFrom(wcs, w) && w.toPixel(ra, dec, px, py);
        if (x) *x = px;
        if (y) *y = py;
        return ok ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

int as_polar_to_sky(const char* wcs, double x, double y, double* ra, double* dec) {
    try {
        polar::Wcs w;
        double r = 0, d = 0;
        const bool ok = wcsFrom(wcs, w) && w.toSky(x, y, r, d);
        if (ra) *ra = r;
        if (dec) *dec = d;
        return ok ? 1 : 0;
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

char* as_polar_stars(const ASImage* image, int maxStars) {
    try {
        Json out = Json::object(), list = Json::array();
        if (image) {
            StarDetectParams p;
            p.maxStars = std::max(1, maxStars);
            p.maxFwhm = 30;
            const StarField f = detectStars(*image->img, p);
            for (const auto& s : f.stars) {
                Json j = Json::object();
                j.set("x", Json::number(s.x));
                j.set("y", Json::number(s.y));
                j.set("flux", Json::number(s.flux));
                j.set("peak", Json::number(s.peak));
                j.set("fwhm", Json::number(s.fwhm));
                list.push(j);
            }
            out.set("background", Json::number(f.background));
            out.set("noise", Json::number(f.noise));
            out.set("fwhm", Json::number(f.medianFwhm));
        }
        out.set("stars", list);
        return dupText(out.dump(0));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

char* as_polar_pole_star(double unixTime, double latitude, double longitude) {
    try {
        const double jd = sky::julianDate(unixTime);
        const bool north = latitude >= 0;
        const sky::PoleStar s = sky::poleStar(north, jd, longitude);
        Json o = Json::object();
        o.set("name", Json::string(north ? "Polaris" : "σ Oct"));
        o.set("hourAngle", Json::number(s.hourAngle));
        o.set("distance", Json::number(s.distance));
        o.set("ra", Json::number(s.ra));
        o.set("dec", Json::number(s.dec));
        o.set("lst", Json::number(sky::lst(jd, longitude)));
        o.set("refraction", Json::number(sky::refraction(std::fabs(latitude))));
        return dupText(o.dump(0));
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
        return {};
    }
}

void as_polar_drift_coefficients(double hourAngle, double dec, double latitude, double* kAlt, double* kAz,
                                 double* refraction) {
    try {
        double a = 0, z = 0;
        polar::driftCoefficients(hourAngle, dec, latitude, a, z);
        if (kAlt) *kAlt = a;
        if (kAz) *kAz = z;
        if (refraction) *refraction = polar::driftRefraction(hourAngle, dec, latitude);
    } catch (...) {  // nothing leaves the C API (out of memory …): the failure value
    }
}
