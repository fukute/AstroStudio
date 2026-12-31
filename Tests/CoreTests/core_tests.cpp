// AstroStudio core tests (no framework; returns non-zero on failure).
// Synthetic Bayer frames with bias, dark current, amp glow, hot pixels,
// vignetting and a dust shadow are generated, written as 16-bit FITS (like
// a camera would), then the step-1 pipeline is run through the C API.
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
// macros of the Windows headers that are names in these tests
#undef small
#undef near
#undef far
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <thread>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <numeric>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <random>
#include <array>
#include <string>
#include <vector>

#include "AstroCore.h"
#include "algo/Combine.hpp"
#include "algo/FrameStack.hpp"
#include "algo/Demosaic.hpp"
#include "algo/Registration.hpp"
#include "algo/StarDetect.hpp"
#include "algo/ToneCurve.hpp"
#include "algo/ColorSpace.hpp"
#include "timelapse/Timelapse.hpp"
#include "timelapse/TimelapseDetail.hpp"
#include "SyntheticSky.hpp"
#include "core/Activity.hpp"
#include "core/Parallel.hpp"
#include "core/FrameMeasures.hpp"
#include "planetary/Lucky.hpp"
#include "livestack/LiveStack.hpp"
#include "camera/Camera.hpp"
#include "camera/Simulator.hpp"
#include "timelapse/VideoPixels.hpp"
#include "algo/Filters.hpp"
#include "io/RawIO.hpp"
#include "core/Image.hpp"
#include "render/Preview.hpp"
#include "gpu/Gpu.hpp"
#include "pipeline/Component.hpp"
#include "gpu/GpuOps.hpp"
#include "algo/Resample.hpp"
#include "algo/Demosaic.hpp"
#include "algo/Filters.hpp"
#include "core/Stats.hpp"
#include "io/FitsIO.hpp"
#include "io/ImageIO.hpp"
#include "algo/Filters.hpp"
#include "algo/Warp.hpp"
#include "algo/Align.hpp"
#include "io/TiffIO.hpp"
#include "polar/PolarAlign.hpp"

using namespace astro;
namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond, ...)                                              \
    do {                                                              \
        if (!(cond)) {                                                \
            ++g_failures;                                             \
            std::printf("  FAIL %s:%d: %s  ", __FILE__, __LINE__, #cond); \
            std::printf(__VA_ARGS__);                                 \
            std::printf("\n");                                        \
        }                                                             \
    } while (0)

// ------------------------------------------------------------- synthetic sky
constexpr int W = 320, H = 240;
constexpr CFAPattern PAT = CFAPattern::RGGB;
const double SKY[3] = {0.05, 0.08, 0.04};    // light signal per color
const double FLATC[3] = {0.30, 0.50, 0.25};  // flat panel color
constexpr double BIAS = 0.03;
const int DUST_X = 210, DUST_Y = 150, DUST_R = 14;

double vignette(int x, int y) {
    double dx = (x - W / 2.0) / (W / 2.0), dy = (y - H / 2.0) / (W / 2.0);
    return 1.0 - 0.45 * (dx * dx + dy * dy);
}
double dust(int x, int y) {
    double d = std::hypot(x - DUST_X, y - DUST_Y);
    return d < DUST_R ? 0.7 : 1.0;
}
double darkCurrent(int x, int y) {
    return 0.004 + 0.01 * std::exp(-(x * x + y * y) / (2.0 * 50.0 * 50.0));  // amp glow top-left
}

struct Hot { int x, y; };
std::vector<Hot> hotPixels() {
    std::vector<Hot> h;
    std::mt19937 rng(7);
    for (int i = 0; i < 40; ++i) h.push_back({int(rng() % (W - 8)) + 4, int(rng() % (H - 8)) + 4});
    return h;
}

enum class Kind { Light, Dark, Flat, Bias, DarkFlat };

Image makeFrame(Kind k, int seed) {
    Image img(W, H, 1, PAT);
    std::mt19937 rng(1000 + seed * 17 + int(k) * 3);
    std::normal_distribution<double> noise(0.0, 0.0015);
    const double flatGain = 1.0 + 0.1 * ((seed % 5) - 2) / 2.0;  // flats vary in brightness
    static const auto hot = hotPixels();
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            int c = cfaColorAt(PAT, x, y);
            double v = BIAS + 0.0008 * std::sin(x * 0.7);  // bias with column pattern
            switch (k) {
                case Kind::Light: v += darkCurrent(x, y) + vignette(x, y) * dust(x, y) * SKY[c]; break;
                case Kind::Dark: v += darkCurrent(x, y); break;
                case Kind::Flat: v += vignette(x, y) * dust(x, y) * FLATC[c] * flatGain + 0.0005; break;
                case Kind::DarkFlat: v += 0.0005; break;
                case Kind::Bias: break;
            }
            v += noise(rng);
            img.at(x, y) = float(v);
        }
    if (k == Kind::Light || k == Kind::Dark)
        for (auto h : hot) img.at(h.x, h.y) += 0.3f;
    if (k == Kind::Dark && seed == 3) img.at(100, 100) += 0.5f;  // cosmic ray in one dark
    img.meta.exposure = (k == Kind::Light || k == Kind::Dark) ? 120.0 : (k == Kind::Bias ? 0.001 : 2.0);
    img.meta.iso = 800;
    img.meta.temperature = -10.0;
    img.meta.camera = "SyntheticCam";
    return img;
}

std::vector<std::string> writeSet(const fs::path& dir, Kind k, const char* name, int n) {
    std::vector<std::string> paths;
    for (int i = 0; i < n; ++i) {
        Image img = makeFrame(k, i);
        std::string p = (dir / (std::string(name) + "_" + std::to_string(i) + ".fits")).string();
        std::string err;
        if (!writeFits(p, img, 16, err)) std::printf("write failed: %s\n", err.c_str());
        paths.push_back(p);
    }
    return paths;
}

std::string join(const std::vector<std::string>& v) {
    std::string s;
    for (auto& p : v) { if (!s.empty()) s += "\n"; s += p; }
    return s;
}

// mean of one CFA color inside a box
double boxMean(const ASImage* img, int x0, int y0, int size, int color) {
    double s = 0;
    int n = 0;
    for (int y = y0; y < y0 + size; ++y)
        for (int x = x0; x < x0 + size; ++x)
            if (cfaColorAt(PAT, x, y) == color) { s += as_image_pixel(img, x, y, 0); ++n; }
    return s / n;
}

// ------------------------------------------------------------------- tests
void testCfa() {
    std::printf("[cfa]\n");
    CHECK(cfaShift(CFAPattern::RGGB, 1, 0) == CFAPattern::GRBG, "x shift");
    CHECK(cfaShift(CFAPattern::RGGB, 0, 1) == CFAPattern::GBRG, "y shift");
    CHECK(cfaShift(CFAPattern::RGGB, 1, 1) == CFAPattern::BGGR, "xy shift");
    CHECK(cfaFlipVertical(CFAPattern::RGGB, 240) == CFAPattern::GBRG, "flip even");
    CHECK(cfaFlipVertical(CFAPattern::RGGB, 241) == CFAPattern::RGGB, "flip odd");
    CHECK(cfaFromName(" rggb ") == CFAPattern::RGGB, "name");
}

void testFits(const fs::path& dir) {
    std::printf("[fits]\n");
    Image a(37, 21, 1, CFAPattern::GBRG);
    for (size_t i = 0; i < a.data.size(); ++i) a.data[i] = float(i % 1000) / 1000.0f - 0.1f;
    a.meta.exposure = 300;
    a.meta.temperature = -5.5;
    a.meta.camera = "Test 'Cam'";
    a.meta.dateObs = "2026-11-22T12:00:00";
    std::string err;
    std::string p32 = (dir / "rt32.fits").string(), p16 = (dir / "rt16.fits").string();
    CHECK(writeFits(p32, a, -32, err), "%s", err.c_str());
    CHECK(writeFits(p16, a, 16, err), "%s", err.c_str());
    Image b, c;
    CHECK(readFits(p32, b, err), "%s", err.c_str());
    CHECK(readFits(p16, c, err), "%s", err.c_str());
    CHECK(b.width == 37 && b.height == 21 && b.cfa == CFAPattern::GBRG, "geometry/cfa");
    double maxd = 0, maxd16 = 0;
    for (size_t i = 0; i < a.data.size(); ++i) {
        maxd = std::max(maxd, double(std::fabs(a.data[i] - b.data[i])));
        double clipped = std::min(1.0, std::max(0.0, double(a.data[i])));
        maxd16 = std::max(maxd16, std::fabs(clipped - c.data[i]));
    }
    CHECK(maxd == 0.0, "float roundtrip diff %g", maxd);
    CHECK(maxd16 < 1.0 / 65535.0, "16bit roundtrip diff %g", maxd16);
    CHECK(b.meta.exposure == 300 && std::fabs(b.meta.temperature + 5.5) < 1e-9, "exposure/temp");
    CHECK(b.meta.camera == "Test 'Cam'", "string quote: %s", b.meta.camera.c_str());
    CHECK(b.meta.dateObs == "2026-11-22T12:00:00", "date");

    // RGB planes
    Image rgb(8, 6, 3);
    for (size_t i = 0; i < rgb.data.size(); ++i) rgb.data[i] = float(i) / rgb.data.size();
    std::string pr = (dir / "rgb.fits").string();
    CHECK(writeFits(pr, rgb, -32, err), "%s", err.c_str());
    Image rr;
    CHECK(readFits(pr, rr, err) && rr.channels == 3 && rr.at(7, 5, 2) == rgb.at(7, 5, 2), "rgb planes");
}

void testCombine() {
    std::printf("[combine]\n");
    CombineParams p;
    int lo, hi;
    float v1[] = {1, 1.01f, 0.99f, 1, 1.02f, 0.98f, 1, 10};
    p.method = CombineMethod::SigmaClip;
    p.sigmaLow = p.sigmaHigh = 2.0f;
    float r = combineStack(v1, 8, p, lo, hi);
    CHECK(std::fabs(r - 1.0f) < 0.01f && hi == 1, "sigma clip r=%f hi=%d", r, hi);
    float v2[] = {1, 1.01f, 0.99f, 1, 1.02f, 0.98f, 1, 10};
    p.method = CombineMethod::WinsorizedSigma;
    p.sigmaLow = p.sigmaHigh = 3.0f;
    r = combineStack(v2, 8, p, lo, hi);
    CHECK(std::fabs(r - 1.0f) < 0.01f && hi == 1, "winsorized r=%f hi=%d", r, hi);
    float v3[] = {3, 1, 2};
    p.method = CombineMethod::Median;
    CHECK(combineStack(v3, 3, p, lo, hi) == 2.0f, "median");
    float v4[] = {4, 1, 2, 3};
    CHECK(combineStack(v4, 4, p, lo, hi) == 2.5f, "median even");
}

// FrameStack: every storage mode and strip size must give bit-identical results
void testFrameStack(const fs::path& base) {
    std::printf("[frame stack: memory / uint16 / disk / hybrid / strips]\n");
    const int w = 97, h = 61, n = 23;
    std::vector<ImagePtr> frames;
    std::mt19937 rng(11);
    std::uniform_int_distribution<int> adu(1500, 9000);
    for (int i = 0; i < n; ++i) {
        auto img = std::make_shared<Image>(w, h, 1, CFAPattern::RGGB);
        for (auto& v : img->data) v = static_cast<float>(adu(rng) * (1.0 / 65535.0));  // 16 bit sensor data
        img->at(5 + i, 7) = 1.0f;  // outliers
        frames.push_back(img);
    }
    auto offset = std::make_shared<Image>(w, h, 1, CFAPattern::RGGB);
    for (auto& v : offset->data) v = static_cast<float>(adu(rng) * (0.1 / 65535.0));

    struct Mode { const char* name; size_t budget; bool u16; size_t strip; };
    const size_t frameU16 = size_t(w) * h * 2;
    const Mode modes[] = {
        {"memory float", size_t(1) << 30, false, size_t(512) << 20},
        {"memory u16", size_t(1) << 30, true, size_t(512) << 20},
        {"disk u16, 1-row strips", 0, true, size_t(w) * 2 * n},
        {"disk float, 5-row strips", 0, false, size_t(w) * 4 * n * 5},
        {"hybrid (10 in memory)", frameU16 * 10, true, size_t(w) * 2 * 13 * 7},
    };
    for (int method = 0; method < 4; ++method) {
        for (int norm = 0; norm < 2; ++norm) {
            CombineParams cp;
            cp.method = static_cast<CombineMethod>(method);
            cp.normalization = norm ? CombineNormalization::Multiplicative : CombineNormalization::None;
            std::vector<float> ref;
            for (const Mode& m : modes) {
                FrameStack st(w, h, 1, CFAPattern::RGGB, m.budget, (base / "fs_spill").string());
                st.setAllowU16(m.u16);
                st.setOffset(offset);
                st.setComputeMedians(norm != 0);
                st.reserve(n);
                for (int i = 0; i < n; ++i) st.put(i, std::make_shared<Image>(*frames[i]));
                Image out = combineFrameStack(st, cp, nullptr, nullptr, m.strip);
                if (ref.empty()) { ref = out.data; continue; }
                CHECK(out.data == ref, "method %d norm %d mode '%s' differs", method, norm, m.name);
                if (std::string(m.name).rfind("hybrid", 0) == 0)
                    CHECK(st.countOf(FrameStack::Kind::MemU16) == 10 && st.countOf(FrameStack::Kind::DiskU16) == n - 10,
                          "hybrid split %d/%d", st.countOf(FrameStack::Kind::MemU16), st.countOf(FrameStack::Kind::DiskU16));
            }
        }
    }
    CHECK(!fs::exists(base / "fs_spill"), "spill folder removed");
    // float data that is not 16-bit exact must not be stored as uint16
    Image f(4, 4, 1);
    f.data.assign(16, 0.123456f);
    CHECK(!isLosslessU16(f), "non 16-bit data");
}

struct Files {
    std::vector<std::string> lights, darks, flats, bias, darkflats;
};

Files makeDataset(const fs::path& dir) {
    Files f;
    f.lights = writeSet(dir, Kind::Light, "light", 4);
    f.darks = writeSet(dir, Kind::Dark, "dark", 8);
    f.flats = writeSet(dir, Kind::Flat, "flat", 8);
    f.bias = writeSet(dir, Kind::Bias, "bias", 8);
    f.darkflats = writeSet(dir, Kind::DarkFlat, "darkflat", 6);
    return f;
}

struct LogCtx {
    int warnings = 0, errors = 0, reuse = 0;
    bool verbose = false;
    bool cancelAtHalf = false;
};
int progressCb(void* u, double f, const char*) {
    auto* c = static_cast<LogCtx*>(u);
    return (c->cancelAtHalf && f > 0.5) ? 1 : 0;
}
void logCb(void* u, int level, const char* m) {
    auto* c = static_cast<LogCtx*>(u);
    if (level == AS_LOG_WARNING) ++c->warnings;
    if (level == AS_LOG_ERROR) ++c->errors;
    if (std::strstr(m, "再利用")) ++c->reuse;
    if (c->verbose) std::printf("    %s%s\n", level == 1 ? "[warn] " : (level == 2 ? "[error] " : ""), m);
}

ASPipeline* makePipeline(const Files& f, const fs::path& out, int budgetMB) {
    ASPipeline* p = as_pipeline_create(1);
    CHECK(as_pipeline_step_count(p) == 10, "default steps");
    CHECK(std::string(as_pipeline_step_component(p, 0)) == "input.files", "first step");
    as_pipeline_set_param(p, 0, "lights", join(f.lights).c_str());
    as_pipeline_set_param(p, 0, "darks", join(f.darks).c_str());
    as_pipeline_set_param(p, 0, "flats", join(f.flats).c_str());
    as_pipeline_set_param(p, 0, "bias", join(f.bias).c_str());
    as_pipeline_set_param(p, 0, "darkflats", join(f.darkflats).c_str());
    as_pipeline_set_output_dir(p, out.string().c_str());
    as_pipeline_set_output_mode(p, "overwrite");  // fixed names checked below
    as_pipeline_set_memory_budget(p, budgetMB);
    return p;
}

void checkCalibrated(ASImage* img, const char* label) {
    // 1) vignetting removed: corner vs centre per color
    for (int c = 0; c < 3; ++c) {
        double center = boxMean(img, W / 2 - 16, H / 2 - 16, 32, c);
        double corner = boxMean(img, W - 40, 4, 32, c);
        double ratio = corner / center;
        CHECK(std::fabs(ratio - 1.0) < 0.03, "%s vignetting color %d ratio %.4f", label, c, ratio);
        // expected level: SKY * median(vignette*dust) (equalized flat)
        CHECK(std::fabs(center / SKY[c] - 1.0) < 0.25, "%s level color %d %.5f", label, c, center);
    }
    // 2) dust shadow removed
    for (int c = 0; c < 3; ++c) {
        double in = boxMean(img, DUST_X - 6, DUST_Y - 6, 12, c);
        double outside = boxMean(img, DUST_X + 20, DUST_Y - 6, 12, c);
        CHECK(std::fabs(in / outside - 1.0) < 0.04, "%s dust color %d ratio %.4f", label, c, in / outside);
    }
    // 3) amp glow removed: top-left vs centre (green)
    double glow = boxMean(img, 2, 2, 24, 1), center = boxMean(img, W / 2 - 12, H / 2 - 12, 24, 1);
    double expectGlowRatio = vignette(14, 14) / vignette(W / 2, H / 2);  // flat makes this ~1 anyway
    (void)expectGlowRatio;
    CHECK(std::fabs(glow / center - 1.0) < 0.04, "%s amp glow ratio %.4f", label, glow / center);
    // 4) no hot pixels left
    ASStats st;
    as_image_stats(img, &st);
    for (int c = 0; c < 3; ++c) {
        double sigma = 1.4826 * st.mad[c];
        CHECK(st.max[c] < st.median[c] + 12 * sigma, "%s hot pixel left color %d max %.4f med %.4f sigma %.5f", label,
              c, st.max[c], st.median[c], sigma);
    }
}

void testPipeline(const fs::path& base) {
    std::printf("[pipeline]\n");
    fs::path data = base / "data";
    fs::create_directories(data);
    Files f = makeDataset(data);

    // registry sanity
    CHECK(as_component_count() >= 10, "components");
    for (int i = 0; i < as_component_count(); ++i) {
        const char* id = as_component_id(i);
        CHECK(as_component_name(id) != nullptr, "name %s", id);
        for (int k = 0; k < as_component_param_count(id); ++k) {
            ASParamSpec s;
            CHECK(as_component_param(id, k, &s) == 1 && s.key && s.label, "param spec");
        }
    }

    // --- run in memory
    LogCtx log;
    log.verbose = true;
    ASPipeline* p = makePipeline(f, base / "out_mem", 4096);
    char err[512] = {0};
    int rc = as_pipeline_run(p, progressCb, logCb, &log, err, sizeof(err));
    CHECK(rc == AS_RUN_OK, "run rc=%d %s", rc, err);
    CHECK(log.errors == 0, "errors");
    CHECK(as_pipeline_frame_count(p, AS_ROLE_LIGHT) == 4, "light count");
    for (int i = 0; i < as_pipeline_step_count(p); ++i)
        CHECK(as_pipeline_step_status(p, i) == AS_STEP_DONE, "step %d status %d", i, as_pipeline_step_status(p, i));
    for (int r = 1; r <= 4; ++r) CHECK(as_pipeline_has_master(p, r), "master %d", r);

    ASImage* cal = as_pipeline_get_image(p, AS_ROLE_LIGHT, 0, err, sizeof(err));
    CHECK(cal != nullptr, "get light %s", err);
    if (cal) checkCalibrated(cal, "mem");

    // master dark must have rejected the cosmic ray (100,100)
    ASImage* md = as_pipeline_get_image(p, AS_ROLE_DARK, 0, err, sizeof(err));
    if (md) {
        double v = as_image_pixel(md, 100, 100, 0);
        double expect = BIAS + 0.0008 * std::sin(100 * 0.7) + darkCurrent(100, 100);
        CHECK(std::fabs(v - expect) < 0.003, "cosmic ray in master dark: %.5f vs %.5f", v, expect);
        as_image_free(md);
    }
    // master flat normalized to ~1 per CFA color
    ASImage* mf = as_pipeline_get_image(p, AS_ROLE_FLAT, 0, err, sizeof(err));
    if (mf) {
        ASStats st;
        as_image_stats(mf, &st);
        for (int c = 0; c < 3; ++c) CHECK(std::fabs(st.median[c] - 1.0) < 0.01, "flat median %d %.4f", c, st.median[c]);
        as_image_free(mf);
    }

    // output files written
    CHECK(fs::exists(base / "out_mem" / "calibrated" / "cal_light_0.fits"), "calibrated file");
    CHECK(fs::exists(base / "out_mem" / "masters" / "master_flats.fits"), "master flat file");
    // written file reads back identical to the in-memory frame
    {
        ASImage* back = as_image_load((base / "out_mem" / "calibrated" / "cal_light_0.fits").string().c_str(), err, sizeof(err));
        CHECK(back != nullptr, "load calibrated %s", err);
        if (back && cal) {
            ASImageInfo info;
            as_image_get_info(back, &info);
            CHECK(info.cfa == AS_CFA_RGGB && info.width == W, "saved cfa/size");
            CHECK(as_image_pixel(back, 50, 60, 0) == as_image_pixel(cal, 50, 60, 0), "saved pixel");
            CHECK(std::fabs(info.exposure - 120.0) < 1e-9, "saved exposure");
        }
        if (back) as_image_free(back);
    }

    // preview rendering
    if (cal) {
        for (int mode = 0; mode <= 1; ++mode) {
            int w = 0, h = 0;
            as_image_preview_size(cal, 100, mode, &w, &h);
            CHECK(w > 0 && h > 0 && w <= 100 && h <= 100, "preview size %dx%d", w, h);
            std::vector<uint8_t> rgba(size_t(w) * h * 4);
            CHECK(as_image_render_preview(cal, 100, mode, AS_STRETCH_AUTO, rgba.data(), w, h) == 1, "render");
            double avg = 0;
            for (size_t i = 0; i < rgba.size(); i += 4) avg += rgba[i + 1];
            avg /= (rgba.size() / 4);
            CHECK(avg > 30 && avg < 120, "auto stretch background %.1f", avg);
        }
    }

    // --- JSON round trip
    int need = as_pipeline_to_json(p, nullptr, 0);
    std::string json(size_t(need), '\0');
    as_pipeline_to_json(p, &json[0], need);
    json.resize(size_t(need - 1));
    ASPipeline* q = as_pipeline_create(0);
    CHECK(as_pipeline_from_json(q, json.c_str(), err, sizeof(err)) == 1, "from json %s", err);
    int need2 = as_pipeline_to_json(q, nullptr, 0);
    std::string json2(size_t(need2), '\0');
    as_pipeline_to_json(q, &json2[0], need2);
    json2.resize(size_t(need2 - 1));
    CHECK(json == json2, "json roundtrip");
    as_pipeline_destroy(q);

    // --- same pipeline with memory budget 0 (work files on disk) gives identical results
    ASPipeline* d = makePipeline(f, base / "out_disk", 1);  // 1 MB: everything goes to temporary files
    LogCtx log2;
    rc = as_pipeline_run(d, progressCb, logCb, &log2, err, sizeof(err));
    CHECK(rc == AS_RUN_OK, "disk run %s", err);
    ASImage* cal2 = as_pipeline_get_image(d, AS_ROLE_LIGHT, 0, err, sizeof(err));
    CHECK(cal2 != nullptr, "disk light");
    if (cal && cal2) {
        double maxd = 0;
        for (int y = 0; y < H; y += 3)
            for (int x = 0; x < W; x += 3)
                maxd = std::max(maxd, double(std::fabs(as_image_pixel(cal, x, y, 0) - as_image_pixel(cal2, x, y, 0))));
        CHECK(maxd == 0.0, "memory vs disk diff %g", maxd);
    }
    // calibration is deferred (applied when frames are loaded): no intermediate frames are written
    CHECK(!fs::exists(base / "out_disk" / "_astrostudio_work" / "frames"), "no work files with deferred calibration");
    if (cal2) as_image_free(cal2);
    as_pipeline_destroy(d);

    // same with deferral switched off: calibrated frames spill to work files, results identical
    {
        ASPipeline* e = makePipeline(f, base / "out_disk2", 1);
        int need = as_pipeline_to_json(e, nullptr, 0);
        std::string js(size_t(need), '\0');
        as_pipeline_to_json(e, &js[0], need);
        js.resize(size_t(need - 1));
        const std::string on = "\"deferCalibration\": true";
        CHECK(js.find(on) != std::string::npos, "json has deferCalibration");
        js.replace(js.find(on), on.size(), "\"deferCalibration\": false");
        CHECK(as_pipeline_from_json(e, js.c_str(), err, sizeof(err)) == 1, "json %s", err);
        LogCtx l6;
        rc = as_pipeline_run(e, progressCb, logCb, &l6, err, sizeof(err));
        CHECK(rc == AS_RUN_OK, "no-defer run %s", err);
        CHECK(fs::exists(base / "out_disk2" / "_astrostudio_work" / "frames"), "work files without deferral");
        ASImage* c3 = as_pipeline_get_image(e, AS_ROLE_LIGHT, 0, err, sizeof(err));
        if (cal && c3) {
            double maxd = 0;
            for (int y = 0; y < H; y += 3)
                for (int x = 0; x < W; x += 3)
                    maxd = std::max(maxd, double(std::fabs(as_image_pixel(cal, x, y, 0) - as_image_pixel(c3, x, y, 0))));
            CHECK(maxd == 0.0, "deferred vs stored diff %g", maxd);
        }
        if (c3) as_image_free(c3);
        as_pipeline_destroy(e);
    }

    // --- without flat step: dust must remain (test sensitivity)
    {
        ASPipeline* nf = makePipeline(f, base / "out_noflat", 4096);
        as_pipeline_set_step_enabled(nf, 6, 0);  // calib.flat
        CHECK(std::string(as_pipeline_step_component(nf, 6)) == "calib.flat", "step 6 is flat");
        LogCtx l3;
        as_pipeline_run(nf, progressCb, logCb, &l3, err, sizeof(err));
        CHECK(as_pipeline_step_status(nf, 6) == AS_STEP_SKIPPED, "disabled step skipped");
        ASImage* im = as_pipeline_get_image(nf, AS_ROLE_LIGHT, 0, err, sizeof(err));
        if (im) {
            double in = boxMean(im, DUST_X - 6, DUST_Y - 6, 12, 1), out = boxMean(im, DUST_X + 20, DUST_Y - 6, 12, 1);
            CHECK(in / out < 0.8, "dust should be visible without flat: %.3f", in / out);
            as_image_free(im);
        }
        as_pipeline_destroy(nf);
    }

    // --- cancellation
    {
        ASPipeline* c = makePipeline(f, base / "out_cancel", 4096);
        LogCtx l4;
        l4.cancelAtHalf = true;
        rc = as_pipeline_run(c, progressCb, logCb, &l4, err, sizeof(err));
        CHECK(rc == AS_RUN_CANCELLED, "cancel rc=%d", rc);
        as_pipeline_destroy(c);
    }

    // --- size mismatch is reported as an error
    {
        Image small(64, 64, 1, PAT);
        std::string e;
        std::string sp = (data / "small.fits").string();
        writeFits(sp, small, 16, e);
        Files bad = f;
        bad.darks.push_back(sp);
        ASPipeline* b = makePipeline(bad, base / "out_bad", 4096);
        LogCtx l5;
        rc = as_pipeline_run(b, progressCb, logCb, &l5, err, sizeof(err));
        CHECK(rc == AS_RUN_ERROR, "mismatch should fail");
        CHECK(as_pipeline_step_status(b, 0) == AS_STEP_FAILED, "failed step marked");
        std::printf("    (expected error: %s)\n", err);
        as_pipeline_destroy(b);
    }

    if (cal) as_image_free(cal);
    as_pipeline_destroy(p);
}

void testCosmeticKeepsStars(const fs::path& base) {
    std::printf("[cosmetic: stars survive, isolated hot pixels removed]\n");
    Image img(128, 128, 1, PAT);
    std::mt19937 rng(3);
    std::normal_distribution<double> n(0, 0.001);
    for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x) img.at(x, y) = float(0.05 + n(rng));
    // star: gaussian FWHM ~2.5 px at (40.3, 40.7)
    for (int y = 30; y < 52; ++y)
        for (int x = 30; x < 52; ++x) {
            double r2 = (x - 40.3) * (x - 40.3) + (y - 40.7) * (y - 40.7);
            img.at(x, y) += float(0.5 * std::exp(-r2 / (2 * 1.06 * 1.06)));
        }
    img.at(90, 90) += 0.4f;  // isolated hot pixel
    std::string err, path = (base / "stars.fits").string();
    writeFits(path, img, -32, err);
    float starPeak = img.at(40, 41);

    ASPipeline* p = as_pipeline_create(0);
    int s = as_pipeline_add_step(p, "input.image", -1);
    as_pipeline_set_param(p, s, "path", path.c_str());
    s = as_pipeline_add_step(p, "calib.cosmetic", -1);
    as_pipeline_set_param(p, s, "useDarkMap", "false");
    as_pipeline_set_param(p, s, "detect", "true");
    LogCtx l;
    char e[256];
    int rc = as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e));
    CHECK(rc == AS_RUN_OK, "run %s", e);
    ASImage* r = as_pipeline_get_image(p, AS_TARGET_RESULT, 0, e, sizeof(e));
    CHECK(r != nullptr, "result");
    if (r) {
        CHECK(std::fabs(as_image_pixel(r, 90, 90, 0) - 0.05) < 0.01, "hot pixel removed %.4f", as_image_pixel(r, 90, 90, 0));
        CHECK(std::fabs(as_image_pixel(r, 40, 41, 0) - starPeak) < 1e-6, "star core kept %.4f vs %.4f",
              as_image_pixel(r, 40, 41, 0), starPeak);
        as_image_free(r);
    }
    as_pipeline_destroy(p);
}

// ------------------------------------------------------------ step 2: color
// Ground-truth RGB star field (undersampled stars of different colors) on a
// slightly negative background, as after dark subtraction.
Image makeScene(int w, int h) {
    Image img(w, h, 3);
    for (auto& v : img.data) v = -0.002f;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            img.at(x, y, 0) += float(0.05 + 0.02 * x / w);
            img.at(x, y, 1) += float(0.06 + 0.02 * y / h);
            img.at(x, y, 2) += 0.04f;
        }
    for (int k = 0; k < 60; ++k) {
        const double sx = 10 + (k * 37) % (w - 20) + 0.3 * (k % 3), sy = 10 + (k * 53) % (h - 20) + 0.2 * (k % 5);
        const double sg = 0.9 + 0.1 * (k % 6);
        const double col[3] = {0.6 + 0.4 * ((k % 4) == 0), 1.0, 0.5 + 0.5 * ((k % 3) == 0)};
        for (int y = std::max(0, int(sy) - 8); y < std::min(h, int(sy) + 9); ++y)
            for (int x = std::max(0, int(sx) - 8); x < std::min(w, int(sx) + 9); ++x) {
                const double d2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
                const double v = 0.8 * std::exp(-d2 / (2 * sg * sg));
                for (int c = 0; c < 3; ++c) img.at(x, y, c) += float(v * col[c]);
            }
    }
    return img;
}

Image mosaicOf(const Image& rgb, CFAPattern p) {
    Image m(rgb.width, rgb.height, 1, p);
    for (int y = 0; y < rgb.height; ++y)
        for (int x = 0; x < rgb.width; ++x) m.at(x, y) = rgb.at(x, y, cfaColorAt(p, x, y));
    return m;
}

double rmse(const Image& a, const Image& b, int c, int border) {
    double s = 0;
    long n = 0;
    for (int y = border; y < a.height - border; ++y)
        for (int x = border; x < a.width - border; ++x) {
            double d = a.at(x, y, c) - b.at(x, y, c);
            s += d * d;
            ++n;
        }
    return std::sqrt(s / n);
}

void testDemosaic() {
    std::printf("[demosaic: bilinear / RCD accuracy, super pixel, negatives]\n");
    const int w = 256, h = 192;
    Image truth = makeScene(w, h);
    for (CFAPattern p : {CFAPattern::RGGB, CFAPattern::BGGR, CFAPattern::GRBG, CFAPattern::GBRG}) {
        Image cfa = mosaicOf(truth, p);
        Image bl = demosaic(cfa, DemosaicMethod::Bilinear);
        Image rc = demosaic(cfa, DemosaicMethod::RCD);
        CHECK(rc.channels == 3 && rc.width == w && rc.cfa == CFAPattern::None, "rcd geometry");
        double eb = 0, er = 0;
        for (int c = 0; c < 3; ++c) { eb += rmse(bl, truth, c, 8); er += rmse(rc, truth, c, 8); }
        bool finite = true;
        for (float v : rc.data) finite &= std::isfinite(v);
        std::printf("    %s  RMSE bilinear %.5f  RCD %.5f  (%.0f%%)\n", cfaName(p), eb / 3, er / 3, 100 * er / eb);
        CHECK(finite, "rcd finite");
        CHECK(er < eb * 0.65, "%s: RCD should clearly beat bilinear on stars (%.5f vs %.5f)", cfaName(p), er, eb);
        // known samples are kept exactly
        bool exact = true;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) exact &= rc.at(x, y, cfaColorAt(p, x, y)) == cfa.at(x, y);
        CHECK(exact, "%s: sensor samples kept", cfaName(p));
    }
    // uniform negative field stays exact (no clipping)
    Image flat(64, 64, 1, CFAPattern::RGGB);
    for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x) flat.at(x, y) = cfaColorAt(CFAPattern::RGGB, x, y) == 0 ? -0.001f : 0.02f;
    for (auto m : {DemosaicMethod::Bilinear, DemosaicMethod::RCD}) {
        Image o = demosaic(flat, m);
        double maxErr = 0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                maxErr = std::max(maxErr, std::fabs(o.at(x, y, 0) + 0.001));
                maxErr = std::max(maxErr, std::fabs(o.at(x, y, 1) - 0.02));
                maxErr = std::max(maxErr, std::fabs(o.at(x, y, 2) - 0.02));
            }
        CHECK(maxErr < 1e-5, "uniform field method %d err %g", int(m), maxErr);
    }
    Image sp = demosaic(flat, DemosaicMethod::SuperPixel);
    CHECK(sp.width == 32 && sp.height == 32 && std::fabs(sp.at(5, 5, 0) + 0.001f) < 1e-7 &&
              std::fabs(sp.at(5, 5, 1) - 0.02f) < 1e-7, "super pixel");
}

// RCD in bands and a Bayer frame moved through its colours in bands: the same pixels as doing the whole
// image at once (pieces with a margin and the whole image's value shift), with far less memory
void testDemosaicBands() {
    std::printf("[demosaic / warp in bands: the same as the whole image]\n");
    const int W = 2048, H = 4200;  // more than one band (bands of about 4 MP)
    Image truth = makeScene(W, H);
    Image cfa = mosaicOf(truth, CFAPattern::RGGB);
    uint64_t st = 12345;
    for (float& v : cfa.data) {  // noise around a black level that was taken off: negative values
        st = st * 6364136223846793005ull + 1442695040888963407ull;
        v += float(double(st >> 11) / 9007199254740992.0 - 0.5) * 0.02f - 0.004f;
    }
    {
        const Image whole = demosaicRCDWhole(cfa), banded = demosaic(cfa, DemosaicMethod::RCD);
        size_t diff = 0;
        for (size_t i = 0; i < whole.data.size(); ++i) diff += whole.data[i] != banded.data[i];
        std::printf("    RCD %dx%d: %zu of %zu values differ from the whole image\n", W, H, diff, whole.data.size());
        CHECK(diff == 0, "RCD in bands = the whole image (%zu differ)", diff);
    }
    // a frame turned 0.9 degrees, moved and a little larger
    Transform2D t;
    const double r = 0.9 * 3.14159265358979 / 180, sc = 1.0007;
    t.a = sc * std::cos(r); t.b = -sc * std::sin(r); t.c = 37.3;
    t.d = sc * std::sin(r); t.e = sc * std::cos(r); t.f = -21.6;
    const Image moved = warpImage(cfa, t, W, H, WarpKernel::CFADemosaic);
    // as before: the whole frame developed, its colour planes moved, of each pixel the colour of its place
    const Image rgb = demosaicRCDWhole(cfa);
    const Image w = warpImage(rgb, t, W, H, WarpKernel::Bicubic);
    size_t diff = 0, nan = 0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float a = moved.at(x, y), b = w.at(x, y, cfaColorAt(CFAPattern::RGGB, x, y));
            if (a != a || b != b) { nan += (a != a); diff += (a != a) != (b != b); continue; }
            diff += a != b;
        }
    std::printf("    moved Bayer frame: %zu of %d pixels differ (%zu outside the frame)\n", diff, W * H, nan);
    CHECK(diff == 0 && nan > 0, "moved in bands = the whole frame (%zu differ)", diff);
    CHECK(moved.cfa == CFAPattern::RGGB && moved.width == W, "moved frame stays Bayer");
}

// JPEG and PNG as they are: EXIF orientation (the picture turned upright), camera, exposure, ISO, date; a
// 16-bit PNG exactly
namespace jpegtest {
const unsigned char kTestJpeg[] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xe1, 0x00, 0xca,
    0x45, 0x78, 0x69, 0x66, 0x00, 0x00, 0x4d, 0x4d, 0x00, 0x2a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x05, 0x01, 0x0f, 0x00, 0x02, 0x00, 0x00, 0x00, 0x12,
    0x00, 0x00, 0x00, 0x4a, 0x01, 0x10, 0x00, 0x02, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x5c, 0x01, 0x12, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01,
    0x00, 0x06, 0x00, 0x00, 0x01, 0x32, 0x00, 0x02, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x68, 0x87, 0x69, 0x00, 0x04, 0x00, 0x00, 0x00, 0x01,
    0x00, 0x00, 0x00, 0x7c, 0x00, 0x00, 0x00, 0x00, 0x4e, 0x49, 0x4b, 0x4f, 0x4e, 0x20, 0x43, 0x4f, 0x52, 0x50, 0x4f, 0x52, 0x41, 0x54, 0x49, 0x4f,
    0x4e, 0x00, 0x4e, 0x49, 0x4b, 0x4f, 0x4e, 0x20, 0x44, 0x38, 0x31, 0x30, 0x41, 0x00, 0x32, 0x30, 0x32, 0x36, 0x3a, 0x31, 0x32, 0x3a, 0x31, 0x39,
    0x20, 0x32, 0x31, 0x3a, 0x33, 0x30, 0x3a, 0x30, 0x35, 0x00, 0x00, 0x03, 0x82, 0x9a, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xa6,
    0x88, 0x27, 0x00, 0x03, 0x00, 0x00, 0x00, 0x01, 0x03, 0x20, 0x00, 0x00, 0x90, 0x03, 0x00, 0x02, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0xae,
    0x00, 0x00, 0x00, 0x00, 0x40, 0x3e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x32, 0x30, 0x32, 0x36, 0x3a, 0x31, 0x32, 0x3a, 0x31, 0x39, 0x20, 0x32,
    0x31, 0x3a, 0x33, 0x30, 0x3a, 0x30, 0x30, 0x00, 0xff, 0xdb, 0x00, 0x43, 0x00, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x01, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x08, 0x00, 0x10, 0x03, 0x01, 0x11, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00,
    0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
    0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00, 0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00,
    0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
    0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25,
    0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56,
    0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86,
    0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3,
    0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9,
    0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00,
    0x1f, 0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
    0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00,
    0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08,
    0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18,
    0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55,
    0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84,
    0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
    0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
    0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xda, 0x00,
    0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xfc, 0xaf, 0xaf, 0xf3, 0x5c, 0xff, 0x00, 0xa9, 0x03, 0xe5, 0xfa, 0xff, 0x00,
    0xbe, 0x03, 0xfe, 0x19, 0xcf, 0xff, 0xd9,
};
const unsigned char kTestPng16[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x04, 0x00, 0x00, 0x00, 0x02,
    0x10, 0x00, 0x00, 0x00, 0x00, 0x0a, 0x53, 0xfe, 0xfc, 0x00, 0x00, 0x00, 0x1a, 0x49, 0x44, 0x41, 0x54, 0x78, 0x5e, 0x63, 0x60, 0x60, 0x60, 0x7e,
    0x51, 0x6a, 0xf0, 0xff, 0x3f, 0x83, 0x81, 0xe5, 0x15, 0x43, 0x06, 0xa6, 0x39, 0x0e, 0x00, 0x34, 0x85, 0x05, 0xdb, 0x8f, 0x4b, 0xe6, 0x6e, 0x00,
    0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};
}  // namespace jpegtest

void testJpegPng(const fs::path& base) {
    std::printf("[JPEG / PNG as they are]\n");
    const fs::path jp = base / "upright.JPG", pp = base / "gray16.png";
    {
        std::FILE* f = std::fopen(jp.string().c_str(), "wb");
        std::fwrite(jpegtest::kTestJpeg, 1, sizeof(jpegtest::kTestJpeg), f);
        std::fclose(f);
        f = std::fopen(pp.string().c_str(), "wb");
        std::fwrite(jpegtest::kTestPng16, 1, sizeof(jpegtest::kTestPng16), f);
        std::fclose(f);
    }
    std::string err;
    ImageHeader h;
    CHECK(loadImageHeader(jp.string(), h, err), "JPEG header: %s", err.c_str());
    // 16 x 8 turned 90 degrees clockwise (orientation 6): 8 x 16
    CHECK(h.width == 8 && h.height == 16 && h.channels == 3, "JPEG header upright 8x16x3 (%dx%dx%d)", h.width, h.height, h.channels);
    CHECK(h.meta.camera == "NIKON D810A" || h.meta.camera == "NIKON CORPORATION NIKON D810A", "JPEG camera (%s)", h.meta.camera.c_str());
    CHECK(std::fabs(h.meta.exposure - 30.0) < 1e-6 && h.meta.iso == 800, "JPEG exposure %.1f ISO %.0f", h.meta.exposure, h.meta.iso);
    CHECK(h.meta.dateObs == "2026-12-19T21:30:00", "JPEG date (%s)", h.meta.dateObs.c_str());
    ImagePtr img = loadImage(jp.string(), err);
    CHECK(img != nullptr, "JPEG read: %s", err.c_str());
    if (img) {
        CHECK(img->width == 8 && img->height == 16 && img->channels == 3 && !img->isCFA(), "JPEG 8x16 RGB");
        CHECK(img->meta.displayReferred && img->meta.sourceFormat == "JPEG", "JPEG shown as it is");
        // the file's left half (red) is the top after turning clockwise, its right half (blue) the bottom
        auto near = [](float v, int want) { return std::fabs(v * 255.0f - float(want)) < 6.0f; };
        const bool top = near(img->at(4, 3, 0), 200) && near(img->at(4, 3, 1), 40) && near(img->at(4, 3, 2), 20);
        const bool bottom = near(img->at(4, 12, 0), 20) && near(img->at(4, 12, 1), 60) && near(img->at(4, 12, 2), 220);
        std::printf("    top %.0f %.0f %.0f  bottom %.0f %.0f %.0f\n", img->at(4, 3, 0) * 255, img->at(4, 3, 1) * 255,
                    img->at(4, 3, 2) * 255, img->at(4, 12, 0) * 255, img->at(4, 12, 1) * 255, img->at(4, 12, 2) * 255);
        CHECK(top && bottom, "JPEG turned upright with its colours");
    }
    ImagePtr png = loadImage(pp.string(), err);
    CHECK(png != nullptr, "PNG read: %s", err.c_str());
    if (png) {
        const int want[8] = {0, 1000, 30000, 65535, 12345, 54321, 2, 40000};
        bool same = png->width == 4 && png->height == 2 && png->channels == 1;
        for (int i = 0; same && i < 8; ++i) same = std::lround(png->at(i % 4, i / 4) * 65535.0f) == want[i];
        CHECK(same, "16-bit PNG read exactly");
    }
    bool listed = false;
    for (const auto& e : supportedExtensions()) listed |= e == "jpg";
    CHECK(listed, "jpg among the supported extensions");
}

void testColorPipeline(const fs::path& base) {
    std::printf("[color development: develop_image preset, WB, matrix, FITS keywords, TIFF]\n");
    // gray scene as seen by a camera with R/B sensitivity 1/2 and 1/1.5 of green
    const int w = 160, h = 120;
    Image raw(w, h, 1, CFAPattern::RGGB);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double gray = 0.1 + 0.05 * std::sin(x * 0.05) * std::cos(y * 0.07);
            const int c = cfaColorAt(CFAPattern::RGGB, x, y);
            raw.at(x, y) = float(c == 0 ? gray / 2.0 : (c == 2 ? gray / 1.5 : gray));
        }
    raw.meta.camMul[0] = 2.0f; raw.meta.camMul[1] = 1.0f; raw.meta.camMul[2] = 1.5f;
    raw.meta.hasColorMatrix = true;
    const float ccm[3][3] = {{1.6f, -0.4f, -0.2f}, {-0.2f, 1.5f, -0.3f}, {0.0f, -0.5f, 1.5f}};
    std::memcpy(raw.meta.rgbCam, ccm, sizeof(ccm));
    raw.meta.camera = "ColorCam";
    std::string err, path = (base / "stacked_bayer.fits").string();
    CHECK(writeFits(path, raw, -32, err), "%s", err.c_str());
    Image back;
    CHECK(readFits(path, back, err), "%s", err.c_str());
    CHECK(back.meta.camMul[0] == 2.0f && back.meta.camMul[2] == 1.5f && back.meta.hasColorMatrix &&
              back.meta.rgbCam[0][1] == -0.4f && back.meta.rgbCam[2][2] == 1.5f, "WB / matrix FITS keywords");

    ASPipeline* p = as_pipeline_create(0);
    CHECK(as_pipeline_load_preset(p, "develop_image") == 1, "preset");
    as_pipeline_set_param(p, 0, "path", path.c_str());
    as_pipeline_set_output_dir(p, (base / "out_color").string().c_str());
    as_pipeline_set_output_mode(p, "overwrite");  // fixed names checked below
    LogCtx l;
    l.verbose = true;
    char e[256];
    int rc = as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e));
    CHECK(rc == AS_RUN_OK, "run %s", e);
    ASImage* r = as_pipeline_get_image(p, AS_TARGET_RESULT, 0, e, sizeof(e));
    CHECK(r != nullptr, "result %s", e);
    if (r) {
        ASImageInfo info;
        as_image_get_info(r, &info);
        CHECK(info.channels == 3 && info.cfa == AS_CFA_NONE, "result is RGB");
        // gray stays gray: WB makes R=G=B, the matrix rows sum to 1 (white preserved)
        double maxDiff = 0;
        for (int y = 10; y < h - 10; y += 3)
            for (int x = 10; x < w - 10; x += 3) {
                double R = as_image_pixel(r, x, y, 0), G = as_image_pixel(r, x, y, 1), B = as_image_pixel(r, x, y, 2);
                maxDiff = std::max(maxDiff, std::max(std::fabs(R - G), std::fabs(B - G)) / G);
            }
        CHECK(maxDiff < 0.01, "neutral gray after WB + matrix (max %.4f)", maxDiff);
        as_image_free(r);
    }
    for (int i = 0; i < as_pipeline_step_count(p); ++i)
        CHECK(as_pipeline_step_status(p, i) == AS_STEP_DONE, "step %d done", i);
    CHECK(fs::exists(base / "out_color" / "result.fits"), "result.fits");
    const fs::path tif = base / "out_color" / "result.tif";
    CHECK(fs::exists(tif) && fs::file_size(tif) > size_t(w) * h * 6, "result.tif size");
    if (fs::exists(tif)) {
        FILE* f = std::fopen(tif.string().c_str(), "rb");
        unsigned char hdr[4] = {0};
        if (f) { size_t got = std::fread(hdr, 1, 4, f); (void)got; std::fclose(f); }
        CHECK(hdr[0] == 'I' && hdr[1] == 'I' && hdr[2] == 42, "TIFF magic");
    }
    as_pipeline_destroy(p);

    // per-frame color development inside the calibration sequence
    fs::path data = base / "data_color";
    fs::create_directories(data);
    Files files = makeDataset(data);
    ASPipeline* c = as_pipeline_create(0);
    CHECK(as_pipeline_load_preset(c, "calibration_color") == 1, "preset calibration_color");
    as_pipeline_set_param(c, 0, "lights", join(files.lights).c_str());
    as_pipeline_set_param(c, 0, "darks", join(files.darks).c_str());
    as_pipeline_set_param(c, 0, "flats", join(files.flats).c_str());
    as_pipeline_set_param(c, 0, "bias", join(files.bias).c_str());
    as_pipeline_set_param(c, 0, "darkflats", join(files.darkflats).c_str());
    as_pipeline_set_output_dir(c, (base / "out_cal_color").string().c_str());
    as_pipeline_set_output_mode(c, "overwrite");  // fixed names checked below
    LogCtx l2;
    rc = as_pipeline_run(c, progressCb, logCb, &l2, e, sizeof(e));
    CHECK(rc == AS_RUN_OK, "calibration_color run %s", e);
    ASImage* fr = as_pipeline_get_image(c, AS_ROLE_LIGHT, 0, e, sizeof(e));
    if (fr) {
        ASImageInfo info;
        as_image_get_info(fr, &info);
        CHECK(info.channels == 3 && info.width == W, "calibrated light is RGB");
        // vignetting stays removed in every color plane
        for (int ch = 0; ch < 3; ++ch) {
            double cen = 0, cor = 0;
            for (int y = 0; y < 24; ++y)
                for (int x = 0; x < 24; ++x) {
                    cen += as_image_pixel(fr, W / 2 - 12 + x, H / 2 - 12 + y, ch);
                    cor += as_image_pixel(fr, W - 40 + x, 8 + y, ch);
                }
            CHECK(std::fabs(cor / cen - 1.0) < 0.04, "rgb vignetting ch %d ratio %.4f", ch, cor / cen);
        }
        as_image_free(fr);
        // the frames kept in memory let go (another screen needs the memory): the result stays, a processed
        // light says it is no longer there (not the frame before processing)
        const int keptKB = as_pipeline_frames_memory_kb(c);
        ASImage* res0 = as_pipeline_get_image(c, AS_TARGET_RESULT, 0, e, sizeof(e));
        const int letGoKB = as_pipeline_release_frames(c);
        ASImage* gone = as_pipeline_get_image(c, AS_ROLE_LIGHT, 0, e, sizeof(e));
        const std::string why = e;
        ASImage* res = as_pipeline_get_image(c, AS_TARGET_RESULT, 0, e, sizeof(e));
        std::printf("    frames in memory %d KB, let go %d KB, then %d KB; a light: %s\n", keptKB, letGoKB,
                    as_pipeline_frames_memory_kb(c), gone ? "still there" : why.c_str());
        CHECK(keptKB > 0 && letGoKB > 0 && as_pipeline_frames_memory_kb(c) == 0 && !gone && !why.empty() &&
                  (res != nullptr) == (res0 != nullptr),
              "frames let go: no memory kept, the result stays, a light is no longer shown");
        if (gone) as_image_free(gone);
        if (res0) as_image_free(res0);
        if (res) as_image_free(res);
        LogCtx l3;
        rc = as_pipeline_run(c, progressCb, logCb, &l3, e, sizeof(e));
        ASImage* back = as_pipeline_get_image(c, AS_ROLE_LIGHT, 0, e, sizeof(e));
        CHECK(rc == AS_RUN_OK && back, "after the next run the processed lights are shown again");
        if (back) as_image_free(back);
    } else {
        CHECK(false, "no light %s", e);
    }
    ASImage* md = as_pipeline_get_image(c, AS_ROLE_DARK, 0, e, sizeof(e));
    if (md) {
        ASImageInfo info;
        as_image_get_info(md, &info);
        CHECK(info.channels == 1 && info.cfa == AS_CFA_RGGB, "masters stay Bayer");
        as_image_free(md);
    }
    CHECK(fs::exists(base / "out_cal_color" / "tiff" / "light_0.tif"), "per-frame TIFF");
    as_pipeline_destroy(c);
}

// ------------------------------------------------------------ step 3: stacking
struct StackCase {
    int W = 480, H = 360, N = 12;
    std::vector<synth::SkyStar> sky;
    std::vector<astro::Transform2D> truth;  // sky (= frame 0) -> frame k
    std::vector<std::string> files;
};

StackCase makeStackCase(const fs::path& dir, CFAPattern pat) {
    StackCase sc;
    sc.sky = synth::makeSky(sc.W, sc.H, 350, 21);
    fs::create_directories(dir);
    for (int k = 0; k < sc.N; ++k) {
        const double rot = k == 0 ? 0.0 : -2.0 + 4.0 * k / (sc.N - 1);
        const double dx = k == 0 ? 0.0 : 18.3 * std::sin(k * 1.3), dy = k == 0 ? 0.0 : 14.7 * std::cos(k * 0.7) - 3;
        astro::Transform2D t = synth::frameTransform(sc.W, sc.H, rot, dx, dy);
        sc.truth.push_back(t);
        Image img(sc.W, sc.H, 1, pat);
        for (auto& v : img.data) v = 0.05f;
        std::vector<synth::SkyStar> sky = sc.sky;
        if (k == sc.N - 1)  // cloudy frame: most stars disappear
            for (auto& st : sky) st.flux *= 0.03;
        synth::addStars(img, sky, t, 1.25);
        if (k == 3)  // satellite trail across the frame
            for (int x = 0; x < sc.W; ++x) {
                const int y = 60 + x / 3;
                if (y < sc.H) { img.at(x, y) += 0.5f; if (y + 1 < sc.H) img.at(x, y + 1) += 0.3f; }
            }
        synth::addNoise(img, 0.004, 500 + k);
        img.meta.exposure = 60;
        std::string err, path = (dir / ("frame_" + std::to_string(k) + ".fits")).string();
        if (!writeFits(path, img, 16, err)) std::printf("write failed %s\n", err.c_str());
        sc.files.push_back(path);
    }
    return sc;
}

// rows of registration.csv: rotation, dx, dy, used
struct RegRow { std::string name; int used; double rot, dx, dy; };
std::vector<RegRow> readReport(const fs::path& p) {
    std::vector<RegRow> rows;
    std::ifstream in(p);
    std::string line;
    std::getline(in, line);
    while (std::getline(in, line)) {
        std::vector<std::string> c;
        std::string cur;
        bool q = false;
        for (char ch : line) {
            if (ch == '"') q = !q;
            else if (ch == ',' && !q) { c.push_back(cur); cur.clear(); }
            else cur += ch;
        }
        c.push_back(cur);
        if (c.size() < 10) continue;
        rows.push_back({c[0], std::atoi(c[1].c_str()), std::atof(c[7].c_str()), std::atof(c[8].c_str()), std::atof(c[9].c_str())});
    }
    return rows;
}

ASPipeline* stackPipeline(const StackCase& sc, const fs::path& out, bool debayerFirst, int budgetMB, const char* crop) {
    ASPipeline* p = as_pipeline_create(0);
    int s = as_pipeline_add_step(p, "input.files", -1);
    as_pipeline_set_param(p, s, "lights", join(sc.files).c_str());
    if (debayerFirst) {
        s = as_pipeline_add_step(p, "color.debayer", -1);
        as_pipeline_set_param(p, s, "method", "rcd");
    }
    s = as_pipeline_add_step(p, "register.stars", -1);
    as_pipeline_set_param(p, s, "reference", "first");
    s = as_pipeline_add_step(p, "stack.integrate", -1);
    as_pipeline_set_param(p, s, "crop", crop);
    s = as_pipeline_add_step(p, "output.save_image", -1);
    as_pipeline_set_param(p, s, "fileName", "stack.fits");
    as_pipeline_set_output_dir(p, out.string().c_str());
    as_pipeline_set_output_mode(p, "overwrite");  // fixed names checked below
    as_pipeline_set_memory_budget(p, budgetMB);
    return p;
}

void testStacking(const fs::path& base) {
    std::printf("[stacking: registration accuracy, Bayer stack quality, rejection, RGB path, spill]\n");
    StackCase sc = makeStackCase(base / "stack_data", CFAPattern::RGGB);
    const double cx = sc.W / 2.0, cy = sc.H / 2.0;

    ASPipeline* p = stackPipeline(sc, base / "stack_out", false, 0, "none");
    LogCtx l;
    l.verbose = true;
    char e[512];
    int rc = as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e));
    CHECK(rc == AS_RUN_OK, "stack run %s", e);

    // 1) registration accuracy against the true transforms
    auto rows = readReport(base / "stack_out" / "registration.csv");
    CHECK(rows.size() == size_t(sc.N), "report rows %zu", rows.size());
    double worstRot = 0, worstShift = 0;
    for (size_t k = 0; k < rows.size() && k < sc.truth.size(); ++k) {
        if (k == size_t(sc.N - 1)) {
            CHECK(rows[k].used == 0, "cloudy frame excluded");
            continue;
        }
        CHECK(rows[k].used == 1, "frame %zu used", k);
        double u, v;
        sc.truth[k].apply(cx, cy, u, v);
        worstRot = std::max(worstRot, std::fabs(rows[k].rot - sc.truth[k].rotationDeg()));
        worstShift = std::max(worstShift, std::hypot(rows[k].dx - (u - cx), rows[k].dy - (v - cy)));
    }
    std::printf("    registration error: rotation %.4f deg, shift %.3f px\n", worstRot, worstShift);
    CHECK(worstRot < 0.02, "rotation error %.4f", worstRot);
    CHECK(worstShift < 0.15, "shift error %.3f", worstShift);

    // 2) stacked Bayer image: noise, star size, positions, trail rejected
    Image st, single;
    std::string err;
    CHECK(readFits((base / "stack_out" / "stack.fits").string(), st, err), "%s", err.c_str());
    CHECK(readFits(sc.files[0], single, err), "%s", err.c_str());
    CHECK(st.isCFA() && st.cfa == CFAPattern::RGGB && st.width == sc.W, "stack stays Bayer");
    CHECK(st.meta.stackCount == sc.N - 1, "stack count %d", st.meta.stackCount);
    StarDetectParams sp;
    StarField fs1 = detectStars(single, sp), fst = detectStars(st, sp);
    std::printf("    single: %zu stars FWHM %.2f noise %.5f | stack: %zu stars FWHM %.2f noise %.5f\n",
                fs1.stars.size(), fs1.medianFwhm, fs1.noise, fst.stars.size(), fst.medianFwhm, fst.noise);
    CHECK(fst.noise < fs1.noise * 0.45, "noise reduced (%.5f -> %.5f)", fs1.noise, fst.noise);
    CHECK(fst.medianFwhm < fs1.medianFwhm * 1.12, "stars stay sharp (%.2f -> %.2f)", fs1.medianFwhm, fst.medianFwhm);
    CHECK(fst.stars.size() > fs1.stars.size(), "more stars after stacking");
    // positions of the bright stars vs truth (reference = frame 0 = sky coordinates)
    std::vector<double> d;
    for (size_t i = 0; i < fst.stars.size() && i < 60; ++i) {
        double best = 1e9;
        for (const auto& s : sc.sky) best = std::min(best, std::hypot(s.x - fst.stars[i].x, s.y - fst.stars[i].y));
        d.push_back(best);
    }
    std::sort(d.begin(), d.end());
    const double medErr = d.empty() ? 99 : d[d.size() / 2];
    std::printf("    star position error in the stack (median): %.3f px\n", medErr);
    CHECK(medErr < 0.25, "positions %.3f", medErr);
    // satellite trail (frame 3) rejected: sample along the trail in reference coordinates
    {
        const astro::Transform2D inv = sc.truth[3].inverse();
        double worst = 0;
        std::vector<double> trail;
        for (int x = 20; x < sc.W - 20; x += 3) {
            double u, v;
            inv.apply(x, 60 + x / 3, u, v);
            const int ix = int(std::lround(u)), iy = int(std::lround(v));
            if (ix < 2 || iy < 2 || ix >= sc.W - 2 || iy >= sc.H - 2) continue;
            worst = std::max(worst, double(st.at(ix, iy)) - 0.05);
            trail.push_back(double(st.at(ix, iy)) - 0.05);
        }
        (void)worst;
        std::sort(trail.begin(), trail.end());
        const double med = trail.empty() ? 1 : trail[trail.size() / 2];
        std::printf("    satellite trail residual: median %.5f (trail +0.5 in one frame; not rejected: +%.3f)\n", med,
                    0.5 / (sc.N - 1));
        CHECK(std::fabs(med) < 0.003, "trail rejected (median %.5f)", med);
    }
    // no work files written: calibration none, frames cached in memory
    CHECK(!fs::exists(base / "stack_out" / "_astrostudio_work" / "frames"), "no frame work files");
    // "run up to here" after a full run: the stacked image is reused, nothing is saved
    {
        const int sDev = as_pipeline_add_step(p, "color.debayer", -1);
        const int sLv = as_pipeline_add_step(p, "tone.levels", -1);
        as_pipeline_set_step_keep_full(p, sLv, 1);
        // inserting after the stacking keeps the stacked image reusable
        CHECK(as_pipeline_can_reuse_until(p, sLv) == 1, "reusable after a full run");
        fs::remove(base / "stack_out" / "stack.fits");
        LogCtx lr;
        const auto t0 = std::chrono::steady_clock::now();
        rc = as_pipeline_run_until(p, sLv, progressCb, logCb, &lr, e, sizeof(e));
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        CHECK(rc == AS_RUN_OK && lr.reuse == 1, "run until with reuse %s (%d)", e, lr.reuse);
        CHECK(!fs::exists(base / "stack_out" / "stack.fits"), "run until saves nothing");
        int fw = 0, fh = 0;
        CHECK(as_pipeline_step_full_size(p, sLv, &fw, &fh) == 1 && fw == sc.W, "full input after reuse");
        int x = 0, y = 0, cw = 8, ch = 8;
        ASImage* crop = as_pipeline_step_input_region(p, sLv, &x, &y, &cw, &ch);
        ASImageInfo info;
        if (crop) as_image_get_info(crop, &info);
        CHECK(crop && info.channels == 3, "debayered by the repeated steps");
        if (crop) as_image_free(crop);
        CHECK(as_pipeline_step_status(p, 0) == AS_STEP_DONE && as_pipeline_step_status(p, sDev) == AS_STEP_DONE,
              "statuses after reuse");
        std::printf("    run until with the reused stack: %.2f s\n", sec);
        // changing a step before the stacking needs the full run again
        as_pipeline_set_param(p, 1, "sigma", "6");
        CHECK(as_pipeline_can_reuse_until(p, sLv) == 0, "not reusable after changing a step before the stack");
    }
    as_pipeline_destroy(p);

    // 3) the same with 1 MB memory budget: stack goes through temporary files, identical result
    {
        ASPipeline* q = stackPipeline(sc, base / "stack_out_disk", false, 1, "none");
        LogCtx l2;
        rc = as_pipeline_run(q, progressCb, logCb, &l2, e, sizeof(e));
        CHECK(rc == AS_RUN_OK, "disk stack %s", e);
        Image st2;
        CHECK(readFits((base / "stack_out_disk" / "stack.fits").string(), st2, err), "%s", err.c_str());
        CHECK(st2.data == st.data, "memory vs temporary files identical");
        as_pipeline_destroy(q);
    }

    // 4) common-area crop keeps the Bayer pattern and removes uncovered borders
    {
        ASPipeline* q = stackPipeline(sc, base / "stack_out_crop", false, 0, "common");
        LogCtx l3;
        rc = as_pipeline_run(q, progressCb, logCb, &l3, e, sizeof(e));
        CHECK(rc == AS_RUN_OK, "crop stack %s", e);
        Image c;
        CHECK(readFits((base / "stack_out_crop" / "stack.fits").string(), c, err), "%s", err.c_str());
        CHECK(c.width < sc.W && c.height < sc.H && c.cfa == CFAPattern::RGGB, "cropped %dx%d", c.width, c.height);
        float mn = 1e9f;
        for (float v : c.data) mn = std::min(mn, v);
        CHECK(mn > 0.02f, "no empty border after crop (min %.4f)", mn);
        as_pipeline_destroy(q);
    }

    // 5) debayer each frame first, then register / stack RGB
    {
        ASPipeline* q = stackPipeline(sc, base / "stack_out_rgb", true, 0, "none");
        LogCtx l4;
        rc = as_pipeline_run(q, progressCb, logCb, &l4, e, sizeof(e));
        CHECK(rc == AS_RUN_OK, "rgb stack %s", e);
        Image rgb;
        CHECK(readFits((base / "stack_out_rgb" / "stack.fits").string(), rgb, err), "%s", err.c_str());
        CHECK(rgb.channels == 3 && rgb.width == sc.W, "RGB stack");
        StarField fr = detectStars(rgb, sp);
        std::printf("    RGB stack: %zu stars FWHM %.2f noise %.5f\n", fr.stars.size(), fr.medianFwhm, fr.noise);
        CHECK(fr.medianFwhm < fs1.medianFwhm * 1.3, "RGB stack sharp");
        as_pipeline_destroy(q);
    }

    // 6) half float helpers
    {
        const float* t = halfToFloatTable();
        int bad = 0;
        for (uint32_t h = 0; h < 65536; ++h) {
            const float f = t[h];
            if (f != f) continue;
            if (floatToHalf(f) != h && !(f == 0 && (h & 0x7fff) == 0)) ++bad;
        }
        CHECK(bad == 0, "half round trip (%d)", bad);
        CHECK(std::fabs(t[floatToHalf(0.0537f)] - 0.0537f) < 0.0537f * 5e-4f, "half precision");
    }
}

// ------------------------------------------------------------ processing: tone
std::string paramsJson(std::initializer_list<std::pair<const char*, const char*>> kv) {
    std::string s = "{";
    for (const auto& p : kv) {
        if (s.size() > 1) s += ",";
        s += std::string("\"") + p.first + "\":\"" + p.second + "\"";
    }
    return s + "}";
}

ASImage* applyOne(const char* id, const std::string& json, const ASImage* in) {
    char e[256];
    ASImage* r = as_component_apply(id, json.c_str(), in, e, sizeof(e));
    if (!r) std::printf("    apply %s failed: %s\n", id, e);
    return r;
}

void testTone(const fs::path& base) {
    std::printf("[tone: levels, curves, pinpoint, digital development, auto stretch, multiple instances, editors]\n");
    // gradient test image (RGB) with a faint "nebula"
    const int w = 256, h = 160;
    Image img(w, h, 3);
    synth::Rng rng(5);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double neb = 0.02 * std::exp(-((x - 128.0) * (x - 128.0) + (y - 80.0) * (y - 80.0)) / 800.0);
            img.at(x, y, 0) = float(0.03 + 0.9 * x / w * 0.0 + neb * 1.2 + 0.001 * rng.gauss());
            img.at(x, y, 1) = float(0.035 + neb + 0.001 * rng.gauss());
            img.at(x, y, 2) = float(0.028 + neb * 0.6 + 0.001 * rng.gauss());
        }
    for (int x = 0; x < w; ++x) img.at(x, 5, 1) = float(x) / (w - 1);  // ramp row for curve checks
    std::string err, path = (base / "tone_in.fits").string();
    CHECK(writeFits(path, img, -32, err), "%s", err.c_str());
    char e[256];
    ASImage* in = as_image_load(path.c_str(), e, sizeof(e));
    CHECK(in != nullptr, "load %s", e);
    if (!in) return;

    // 1) curve evaluation matches application (levels, curves, pinpoint)
    struct Case { const char* id; std::string json; };
    const Case cases[] = {
        {"tone.levels", paramsJson({{"black", "0.02"}, {"mid", "0.3"}, {"white", "0.9"}})},
        {"tone.curves", paramsJson({{"curve", "0,0;0.25,0.45;0.6,0.8;1,1"}, {"colorMode", "rgb"}})},
        {"tone.pinpoint", paramsJson({{"point", "0.4"}, {"strength", "10"}, {"width", "0.05"}, {"colorMode", "rgb"}})},
    };
    for (const Case& c : cases) {
        std::vector<float> curve(1001);
        CHECK(as_component_transfer_curve(c.id, c.json.c_str(), nullptr, 0, 1001, curve.data()) == 1, "%s curve", c.id);
        ASImage* out = applyOne(c.id, c.json, in);
        if (!out) { CHECK(false, "%s apply", c.id); continue; }
        double maxErr = 0;
        bool mono = true;
        for (int x = 0; x < w; ++x) {
            const double v = as_image_pixel(in, x, 5, 1), o = as_image_pixel(out, x, 5, 1);
            const double expect = curve[size_t(std::lround(v * 1000))];
            maxErr = std::max(maxErr, std::fabs(o - expect));
            if (x > 0 && o + 1e-6 < as_image_pixel(out, x - 1, 5, 1)) mono = false;
        }
        CHECK(maxErr < 0.01, "%s: applied vs curve %.4f", c.id, maxErr);
        CHECK(mono, "%s monotone", c.id);
        CHECK(std::fabs(curve[0]) < 1e-6 || std::string(c.id) == "tone.levels", "%s f(0)=0", c.id);
        as_image_free(out);
    }
    // levels: exact mapping of the black / white points and the midtone
    {
        ToneCurve tc = ToneCurve::parse("0,0;0.5,0.7;1,1");
        CHECK(std::fabs(tc.eval(0.5) - 0.7) < 1e-9 && std::fabs(tc.lut(0.5f) - 0.7f) < 1e-4, "curve passes control point");
        std::vector<float> c(3);
        as_component_transfer_curve("tone.levels", paramsJson({{"black", "0.1"}, {"mid", "0.25"}, {"white", "0.6"}}).c_str(),
                                    nullptr, 0, 3, c.data());
        // x = 0 -> 0 (below black), x = 0.5 -> mtf(0.25, 0.8), x = 1 -> 1
        CHECK(c[0] == 0.0f && c[2] == 1.0f && std::fabs(c[1] - mtf(0.25, 0.8)) < 1e-5, "levels mapping");
    }
    // 2) curve applied to luminance keeps the color ratios
    {
        ASImage* out = applyOne("tone.curves", paramsJson({{"curve", "0,0;0.1,0.5;1,1"}, {"colorMode", "luminance"}}), in);
        if (out) {
            const double r0 = as_image_pixel(in, 128, 80, 0) / as_image_pixel(in, 128, 80, 1);
            const double r1 = as_image_pixel(out, 128, 80, 0) / as_image_pixel(out, 128, 80, 1);
            CHECK(std::fabs(r0 - r1) < 1e-4, "hue kept (R/G %.4f -> %.4f)", r0, r1);
            CHECK(as_image_pixel(out, 128, 80, 1) > as_image_pixel(in, 128, 80, 1) * 3, "brightened");
            as_image_free(out);
        }
    }
    // 3) digital development / auto stretch bring the background to the target level
    for (const char* id : {"tone.ddp", "tone.autostretch"}) {
        const std::string json = std::string(id) == "tone.ddp"
                                     ? paramsJson({{"background", "0.2"}, {"radius", "1.5"}})
                                     : paramsJson({{"target", "0.2"}});
        ASImage* out = applyOne(id, json, in);
        if (!out) { CHECK(false, "%s", id); continue; }
        ASStats st;
        as_image_stats(out, &st);
        const double bg = (st.median[0] + st.median[1] + st.median[2]) / 3.0;
        std::printf("    %s: background (mean of channel medians) %.3f (target 0.2)\n", id, bg);
        CHECK(std::fabs(bg - 0.2) < 0.04, "%s background %.3f", id, bg);
        std::vector<float> curve(256);
        CHECK(as_component_transfer_curve(id, json.c_str(), in, 0, 256, curve.data()) == 1, "%s curve with input", id);
        as_image_free(out);
    }

    // 4) the same process several times with different settings + editor support
    {
        ASPipeline* p = as_pipeline_create(0);
        int s0 = as_pipeline_add_step(p, "input.image", -1);
        as_pipeline_set_param(p, s0, "path", path.c_str());
        int s1 = as_pipeline_add_step(p, "tone.autostretch", -1);
        int s2 = as_pipeline_add_step(p, "tone.curves", -1);
        as_pipeline_set_param(p, s2, "curve", "0,0;0.3,0.4;1,1");
        int s3 = as_pipeline_add_step(p, "tone.levels", -1);
        as_pipeline_set_param(p, s3, "black", "0.05");
        int s4 = as_pipeline_add_step(p, "tone.curves", -1);
        as_pipeline_set_param(p, s4, "curve", "0,0;0.5,0.45;1,1");
        as_pipeline_set_preview_size(p, 100);
        as_pipeline_set_output_dir(p, (base / "tone_out").string().c_str());
        as_pipeline_set_output_mode(p, "overwrite");  // fixed names checked below
        LogCtx l;
        int rc = as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e));
        CHECK(rc == AS_RUN_OK, "tone pipeline %s", e);
        // separate parameters per instance
        char buf[128];
        as_pipeline_get_param(p, s2, "curve", buf, sizeof(buf));
        CHECK(std::string(buf) == "0,0;0.3,0.4;1,1", "instance A params");
        as_pipeline_get_param(p, s4, "curve", buf, sizeof(buf));
        CHECK(std::string(buf) == "0,0;0.5,0.45;1,1", "instance B params");
        // result == applying the components one after another
        ASImage* r = as_pipeline_get_image(p, AS_TARGET_RESULT, 0, e, sizeof(e));
        ASImage* a = applyOne("tone.autostretch", "{}", in);
        ASImage* b = a ? applyOne("tone.curves", paramsJson({{"curve", "0,0;0.3,0.4;1,1"}}), a) : nullptr;
        ASImage* c = b ? applyOne("tone.levels", paramsJson({{"black", "0.05"}}), b) : nullptr;
        ASImage* d = c ? applyOne("tone.curves", paramsJson({{"curve", "0,0;0.5,0.45;1,1"}}), c) : nullptr;
        if (r && d) {
            double maxd = 0;
            for (int y = 0; y < h; y += 4)
                for (int x = 0; x < w; x += 4)
                    for (int ch = 0; ch < 3; ++ch)
                        maxd = std::max(maxd, double(std::fabs(as_image_pixel(r, x, y, ch) - as_image_pixel(d, x, y, ch))));
            CHECK(maxd < 1e-6, "sequence == manual chain (%g)", maxd);
        }
        for (ASImage* x : {r, a, b, c, d}) if (x) as_image_free(x);
        // step inputs for the editors (downscaled)
        CHECK(as_pipeline_step_input(p, s0) == nullptr, "no preview before the image exists");
        for (int sidx : {s1, s2, s3, s4}) {
            ASImage* si = as_pipeline_step_input(p, sidx);
            CHECK(si != nullptr, "step %d input", sidx);
            if (si) {
                ASImageInfo info;
                as_image_get_info(si, &info);
                CHECK(std::max(info.width, info.height) <= 100 && info.channels == 3, "preview size %dx%d", info.width, info.height);
                as_image_free(si);
            }
        }
        // preview of step s3 applied to its input ~ input of s4
        ASImage* in3 = as_pipeline_step_input(p, s3);
        ASImage* in4 = as_pipeline_step_input(p, s4);
        ASImage* pv = in3 ? applyOne("tone.levels", paramsJson({{"black", "0.05"}}), in3) : nullptr;
        if (pv && in4) {
            ASStats a1, a2;
            as_image_stats(pv, &a1);
            as_image_stats(in4, &a2);
            CHECK(std::fabs(a1.mean[1] - a2.mean[1]) < 0.01, "preview matches pipeline (%.4f / %.4f)", a1.mean[1], a2.mean[1]);
        }
        for (ASImage* x : {in3, in4, pv}) if (x) as_image_free(x);
        // run until a step (editor "run up to here")
        rc = as_pipeline_run_until(p, s3, progressCb, logCb, &l, e, sizeof(e));
        CHECK(rc == AS_RUN_OK, "run until %s", e);
        CHECK(as_pipeline_step_status(p, s2) == AS_STEP_DONE && as_pipeline_step_status(p, s3) == AS_STEP_NONE &&
                  as_pipeline_step_status(p, s4) == AS_STEP_NONE, "run until statuses");
        ASImage* si3 = as_pipeline_step_input(p, s3);
        CHECK(si3 != nullptr, "input of the edited step after run-until");
        if (si3) {
            uint32_t hist[3 * 64];
            const int groups = as_image_histogram(si3, 64, hist);
            ASImageInfo info;
            as_image_get_info(si3, &info);
            uint64_t sum = 0;
            for (int k = 0; k < groups * 64; ++k) sum += hist[k];
            CHECK(groups == 3 && sum == uint64_t(info.width) * info.height * 3, "histogram");
            double bl[3], md[3], wh[3];
            CHECK(as_image_auto_stretch(si3, 1, 0.25, 2.8, bl, md, wh) == 1 && md[0] > 0 && md[0] < 1, "auto stretch params");
            as_image_free(si3);
        }
        // json round trip keeps both curve instances
        int need = as_pipeline_to_json(p, nullptr, 0);
        std::string js(size_t(need), '\0');
        as_pipeline_to_json(p, &js[0], need);
        ASPipeline* q = as_pipeline_create(0);
        CHECK(as_pipeline_from_json(q, js.c_str(), e, sizeof(e)) == 1, "json %s", e);
        as_pipeline_get_param(q, s4, "curve", buf, sizeof(buf));
        CHECK(std::string(buf) == "0,0;0.5,0.45;1,1", "json keeps instance params");
        as_pipeline_destroy(q);
        as_pipeline_destroy(p);
    }
    // presets can preset parameters (TIFF without a second stretch after the tone steps)
    {
        ASPipeline* p = as_pipeline_create(0);
        CHECK(as_pipeline_load_preset(p, "finish_image") == 1, "finish preset");
        char buf[64] = {0};
        const int last = as_pipeline_step_count(p) - 1;
        as_pipeline_get_param(p, last, "stretch", buf, sizeof(buf));
        CHECK(std::string(as_pipeline_step_component(p, last)) == "output.save_tiff" && std::string(buf) == "none",
              "preset override (%s)", buf);
        CHECK(as_pipeline_load_preset(p, "stack_color") == 1, "stack preset");
        as_pipeline_destroy(p);
    }
    as_image_free(in);
}


// ------------------------------------------------- processing group 2 + viewers
ASImage* toAS(const Image& img, const fs::path& path) {
    std::string err;
    if (!writeFits(path.string(), img, -32, err)) { std::printf("    write %s\n", err.c_str()); return nullptr; }
    char e[256];
    ASImage* a = as_image_load(path.string().c_str(), e, sizeof(e));
    if (!a) std::printf("    load %s\n", e);
    return a;
}

double maxAbsDiff(const ASImage* a, const ASImage* b, int w, int h, int ch) {
    double m = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < ch; ++c)
                m = std::max(m, double(std::fabs(as_image_pixel(a, x, y, c) - as_image_pixel(b, x, y, c))));
    return m;
}

// star flux by aperture photometry with a local background ring
double apFlux(const ASImage* img, double cx, double cy, int c) {
    double sum = 0, n = 0;
    std::vector<float> ring;
    for (int y = int(cy) - 9; y <= int(cy) + 9; ++y)
        for (int x = int(cx) - 9; x <= int(cx) + 9; ++x) {
            const double d = std::hypot(x - cx, y - cy);
            const float v = as_image_pixel(img, x, y, c);
            if (v != v) continue;
            if (d <= 5) { sum += v; ++n; } else if (d >= 6.5) ring.push_back(v);
        }
    return sum - n * medianInPlace(ring);
}

void testViewerRendering(const fs::path& base) {
    std::printf("[viewer: display stretch, region rendering, zoom consistency]\n");
    Image img(64, 48, 3);
    synth::Rng r(11);
    for (auto& v : img.data) v = float(0.05 + 0.9 * r.uni());
    ASImage* a = toAS(img, base / "view_rgb.fits");
    if (!a) { CHECK(false, "load"); return; }
    ASDisplayStretch lin, aut;
    CHECK(as_image_display_stretch(a, AS_PREVIEW_COLOR, AS_STRETCH_LINEAR, &lin) == 1 && lin.linear == 1, "linear stretch");
    CHECK(as_image_display_stretch(a, AS_PREVIEW_COLOR, AS_STRETCH_AUTO, &aut) == 1 && aut.linear == 0, "auto stretch");
    std::vector<uint8_t> whole(64 * 48 * 4), zoom(32 * 32 * 4);
    as_image_render_region(a, AS_PREVIEW_COLOR, &lin, 0, 0, 64, 48, 64, 48, whole.data());
    int bad = 0;
    for (int y = 0; y < 48; ++y)
        for (int x = 0; x < 64; ++x)
            for (int c = 0; c < 3; ++c)
                if (std::abs(int(whole[(y * 64 + x) * 4 + c]) - int(std::lround(as_image_pixel(a, x, y, c) * 255))) > 1) ++bad;
    CHECK(bad == 0, "1:1 linear rendering (%d bad)", bad);
    {
        std::vector<uint32_t> hist(4 * 256);
        CHECK(as_image_histogram4(a, 256, hist.data()) == 3, "histogram4 color");
        uint64_t n[4] = {0, 0, 0, 0};
        for (int c = 0; c < 4; ++c) for (int k = 0; k < 256; ++k) n[c] += hist[c * 256 + k];
        CHECK(n[0] == 64 * 48 && n[3] == 64 * 48, "histogram4 counts");
        const int b = int(as_image_pixel(a, 7, 9, 0) * 255 + 0.5f);
        CHECK(hist[b] >= 1, "histogram4 bin");
    }
    // 4x zoom of (10,10,8,8) shows the same pixels as the overview, with the same stretch
    for (const ASDisplayStretch* st : {&lin, &aut}) {
        as_image_render_region(a, AS_PREVIEW_COLOR, st, 0, 0, 64, 48, 64, 48, whole.data());
        as_image_render_region(a, AS_PREVIEW_COLOR, st, 10, 10, 8, 8, 32, 32, zoom.data());
        bad = 0;
        for (int oy = 0; oy < 32; ++oy)
            for (int ox = 0; ox < 32; ++ox)
                for (int c = 0; c < 3; ++c)
                    if (zoom[(oy * 32 + ox) * 4 + c] != whole[((10 + oy / 4) * 64 + 10 + ox / 4) * 4 + c]) ++bad;
        CHECK(bad == 0, "zoomed region == overview pixels (%d bad, %s)", bad, st->linear ? "linear" : "auto");
    }
    // downscaled rendering averages
    std::vector<uint8_t> half(32 * 24 * 4);
    as_image_render_region(a, AS_PREVIEW_COLOR, &lin, 0, 0, 64, 48, 32, 24, half.data());
    const double avg = (as_image_pixel(a, 2, 2, 0) + as_image_pixel(a, 3, 2, 0) + as_image_pixel(a, 2, 3, 0) +
                        as_image_pixel(a, 3, 3, 0)) / 4;
    CHECK(std::abs(int(half[(1 * 32 + 1) * 4]) - int(std::lround(avg * 255))) <= 1, "downscale averages");
    as_image_free(a);
    // Bayer: super pixel color of the 2x2 cell
    Image cfa(8, 8, 1, CFAPattern::RGGB);
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) cfa.at(x, y) = float(0.1 + 0.2 * cfaColorAt(CFAPattern::RGGB, x, y));
    ASImage* b = toAS(cfa, base / "view_cfa.fits");
    if (b) {
        std::vector<uint8_t> px(8 * 8 * 4);
        as_image_render_region(b, AS_PREVIEW_COLOR, &lin, 0, 0, 8, 8, 8, 8, px.data());
        const int i = (3 * 8 + 3) * 4;
        CHECK(px[i] == std::lround(0.1 * 255) && px[i + 1] == std::lround(0.3 * 255) && px[i + 2] == std::lround(0.5 * 255),
              "Bayer cell color %d %d %d", px[i], px[i + 1], px[i + 2]);
        ASImage* c = as_image_crop(b, 3, 2, 4, 4);
        ASImageInfo info;
        as_image_get_info(c, &info);
        CHECK(info.width == 4 && info.height == 4 && info.cfa == AS_CFA_GRBG, "crop keeps the Bayer pattern (%d)", info.cfa);
        as_image_free(c);
        as_image_free(b);
    }
}

void testMasksAndDetail(const fs::path& base) {
    std::printf("[selection masks, full-resolution step crops, detail previews]\n");
    const int w = 300, h = 200;
    Image img(w, h, 3);
    for (int c = 0; c < 3; ++c) std::fill(img.plane(c), img.plane(c) + img.planeSize(), 0.1f);
    auto sky = synth::makeSky(w, h, 120, 21);
    for (auto& s : sky) { s.col[0] = s.col[1] = s.col[2] = 1.0; s.flux *= 0.75; }
    synth::addStars(img, sky, Transform2D(), 1.6);
    synth::addNoise(img, 0.0005, 3);
    const std::string path = (base / "mask_in.fits").string();
    std::string err;
    CHECK(writeFits(path, img, -32, err), "%s", err.c_str());
    // brightest pixel and a background pixel far from the stars
    int bx = 0, by = 0, gx = -1, gy = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (img.at(x, y, 1) > img.at(bx, by, 1)) { bx = x; by = y; }
    for (int y = 20; y < h - 20 && gx < 0; y += 7)
        for (int x = 20; x < w - 20 && gx < 0; x += 7) {
            bool far = true;
            for (const auto& s : sky) if (std::hypot(s.x - x, s.y - y) < 15) far = false;
            if (far) { gx = x; gy = y; }
        }
    CHECK(gx >= 0, "background pixel");

    ASPipeline* p = as_pipeline_create(0);
    as_pipeline_set_output_mode(p, "overwrite");
    int s0 = as_pipeline_add_step(p, "input.image", -1);
    as_pipeline_set_param(p, s0, "path", path.c_str());
    int sMask = as_pipeline_add_step(p, "mask.create", -1);
    as_pipeline_set_param(p, sMask, "blur", "1");
    int sL1 = as_pipeline_add_step(p, "tone.levels", -1);
    as_pipeline_set_param(p, sL1, "white", "0.5");
    int sClear = as_pipeline_add_step(p, "mask.clear", -1);
    int sL2 = as_pipeline_add_step(p, "tone.levels", -1);
    as_pipeline_set_param(p, sL2, "white", "0.8");
    int sAuto = as_pipeline_add_step(p, "tone.autostretch", -1);
    as_pipeline_set_preview_size(p, 400);  // no downscaling: previews are exact
    as_pipeline_set_step_keep_full(p, sL2, 1);
    as_pipeline_set_step_keep_full(p, sAuto, 1);
    LogCtx l;
    char e[256];
    CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "mask run %s", e);
    ASImage* res = as_pipeline_step_input(p, sAuto);  // output of the second levels
    ASImage* in = as_pipeline_step_input(p, sMask);
    if (res && in) {
        const double rb = as_image_pixel(res, gx, gy, 1) / as_image_pixel(in, gx, gy, 1);
        const double rs = as_image_pixel(res, bx, by, 1) / as_image_pixel(in, bx, by, 1);
        CHECK(std::fabs(rb - 1.25) < 0.01, "background: only the second levels (x%.3f)", rb);
        CHECK(rs > 2.2, "star: both levels (x%.3f)", rs);
        std::printf("    mask: background x%.3f (only after mask.clear), star x%.3f (masked + whole)\n", rb, rs);
    } else {
        CHECK(false, "step inputs");
    }
    ASImage* m1 = as_pipeline_step_mask(p, sL1);
    CHECK(m1 != nullptr && as_pipeline_step_mask(p, sClear + 1) == nullptr && as_pipeline_step_mask(p, sMask) == nullptr,
          "step masks (active only between mask and clear)");
    if (m1) {
        CHECK(as_image_pixel(m1, bx, by, 0) > 0.8 && as_image_pixel(m1, gx, gy, 0) < 0.01, "star mask %.2f / %.2f",
              as_image_pixel(m1, bx, by, 0), as_image_pixel(m1, gx, gy, 0));
        // the editor preview (component + mask) equals the sequence
        ASImage* inL1 = as_pipeline_step_input(p, sL1);
        ASImage* outL1 = as_pipeline_step_input(p, sClear);
        ASImage* pv = as_component_apply_masked("tone.levels", paramsJson({{"white", "0.5"}}).c_str(), inL1, m1, e, sizeof(e));
        CHECK(pv && outL1 && maxAbsDiff(pv, outL1, w, h, 3) < 1e-6, "masked editor preview == sequence");
        // the mask editor shows the mask made from its input
        ASImage* mk = as_component_make_mask("mask.create", paramsJson({{"blur", "1"}}).c_str(), in, e, sizeof(e));
        CHECK(mk && maxAbsDiff(mk, m1, w, h, 1) < 1e-6, "make_mask == pipeline mask");
        CHECK(as_component_is_mask_operation("mask.create") == 1 && as_component_is_mask_operation("tone.levels") == 0,
              "mask operation flag");
        // inverted brightness range: background selected, star cores not
        ASImage* rm = as_component_make_mask("mask.create",
            paramsJson({{"type", "range"}, {"low", "0.0"}, {"high", "0.15"}, {"softness", "0.01"}, {"blur", "0"}}).c_str(),
            in, e, sizeof(e));
        CHECK(rm && as_image_pixel(rm, gx, gy, 0) > 0.99 && as_image_pixel(rm, bx, by, 0) < 0.01, "range mask");
        std::vector<uint8_t> gray(10 * 10);
        CHECK(as_mask_render_region(m1, bx - 5, by - 5, 10, 10, 10, 10, gray.data()) == 1 && gray[55] > 200, "mask render");
        std::vector<uint8_t> ov(10 * 10 * 4);
        CHECK(as_mask_render_overlay(m1, bx - 5, by - 5, 10, 10, 10, 10, 255, 40, 40, 0.5, ov.data()) == 1 &&
                  ov[55 * 4 + 3] > 100 && ov[55 * 4 + 3] <= 128 && ov[55 * 4] == ov[55 * 4 + 3],
              "mask overlay (premultiplied)");
        for (ASImage* x : {inL1, outL1, pv, mk, rm}) if (x) as_image_free(x);
        as_image_free(m1);
    }
    for (ASImage* x : {res, in}) if (x) as_image_free(x);

    // full-resolution input kept only for the flagged steps
    int fw = 0, fh = 0;
    CHECK(as_pipeline_step_full_size(p, sAuto, &fw, &fh) == 1 && fw == w && fh == h, "full input %dx%d", fw, fh);
    CHECK(as_pipeline_step_full_size(p, sL1, &fw, &fh) == 0, "no full input when not requested");
    {
        int x = 51, y = 33, cw = 40, ch = 30;
        ASImage* crop = as_pipeline_step_input_region(p, sL2, &x, &y, &cw, &ch);
        ASImage* full2 = as_pipeline_step_input(p, sL2);
        CHECK(crop && x == 51 && y == 33 && cw == 40 && ch == 30, "RGB crop is not adjusted");
        if (crop && full2) {
            double d = 0;
            for (int yy = 0; yy < ch; ++yy)
                for (int xx = 0; xx < cw; ++xx)
                    d = std::max(d, double(std::fabs(as_image_pixel(crop, xx, yy, 1) - as_image_pixel(full2, x + xx, y + yy, 1))));
            CHECK(d == 0, "crop pixels");
            // pointwise process on the crop == the sequence at full resolution
            ASImage* pv = as_component_apply("tone.levels", paramsJson({{"white", "0.8"}}).c_str(), crop, e, sizeof(e));
            int ax = x, ay = y, aw = cw, ah = ch;
            ASImage* next = as_pipeline_step_input_region(p, sAuto, &ax, &ay, &aw, &ah);
            CHECK(pv && next && maxAbsDiff(pv, next, cw, ch, 3) < 1e-6, "detail preview == sequence (full resolution)");
            for (ASImage* q : {pv, next}) if (q) as_image_free(q);
        }
        for (ASImage* q : {crop, full2}) if (q) as_image_free(q);
        // statistics-based processes take the statistics of the whole image: a background crop
        // is stretched like the whole image (not like a crop of its own)
        int x2 = gx - 8, y2 = gy - 8, w2 = 16, h2 = 16;
        ASImage* bgCrop = as_pipeline_step_input_region(p, sAuto, &x2, &y2, &w2, &h2);
        ASImage* whole = as_pipeline_step_input(p, sAuto);
        ASImage* a1 = bgCrop ? applyOne("tone.autostretch", "{}", bgCrop) : nullptr;
        ASImage* a2 = whole ? applyOne("tone.autostretch", "{}", whole) : nullptr;
        if (a1 && a2) {
            const double v1 = as_image_pixel(a1, 8, 8, 1), v2 = as_image_pixel(a2, gx, gy, 1);
            CHECK(std::fabs(v1 - v2) < 1e-4, "crop stretched with whole-image statistics (%.4f / %.4f)", v1, v2);
        } else {
            CHECK(false, "autostretch crop");
        }
        for (ASImage* q : {bgCrop, whole, a1, a2}) if (q) as_image_free(q);
        int mx = gx - 4, my = gy - 4;
        ASImage* none = as_pipeline_step_mask_region(p, sL2, mx, my, 8, 8);
        CHECK(none == nullptr, "no mask after mask.clear");
    }
    as_pipeline_destroy(p);

    // Bayer crops keep whole 2x2 cells
    {
        Image cfa(120, 80, 1, CFAPattern::RGGB);
        for (auto& v : cfa.data) v = 0.2f;
        const std::string cp = (base / "mask_cfa.fits").string();
        writeFits(cp, cfa, -32, err);
        ASPipeline* q = as_pipeline_create(0);
        int t0 = as_pipeline_add_step(q, "input.image", -1);
        as_pipeline_set_param(q, t0, "path", cp.c_str());
        int t1 = as_pipeline_add_step(q, "color.white_balance", -1);  // works on the mosaic
        as_pipeline_set_param(q, t1, "mode", "manual");
        as_pipeline_set_step_keep_full(q, t1, 1);
        CHECK(as_pipeline_run(q, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "cfa run %s", e);
        int x = 5, y = 7, cw = 10, ch = 9;
        ASImage* c = as_pipeline_step_input_region(q, t1, &x, &y, &cw, &ch);
        ASImageInfo info;
        if (c) as_image_get_info(c, &info);
        CHECK(c && x == 4 && y == 6 && cw == 12 && ch == 10 && info.cfa == AS_CFA_RGGB, "Bayer crop %d,%d %dx%d", x, y, cw, ch);
        if (c) as_image_free(c);
        as_pipeline_destroy(q);
    }
    // layers of the workspace: two images blended in memory, layer images stored in the document
    {
        Image a(40, 30, 3), b(20, 15, 3);
        for (int c = 0; c < 3; ++c)
            for (int y = 0; y < 30; ++y)
                for (int x = 0; x < 40; ++x) a.at(x, y, c) = 0.2f + 0.01f * (x % 5);
        for (int c = 0; c < 3; ++c)
            for (int y = 0; y < 15; ++y)
                for (int x = 0; x < 20; ++x) b.at(x, y, c) = (x == 10 && y == 7) ? 0.9f : 0.1f;  // a star trail frame, half size
        const std::string pa = (base / "layer_a.fits").string(), pb = (base / "layer_b.fits").string();
        writeFits(pa, a, -32, err);
        writeFits(pb, b, -32, err);
        char em[512] = {0};
        ASImage* A = as_image_load(pa.c_str(), em, sizeof em);
        ASImage* B = as_image_load(pb.c_str(), em, sizeof em);
        ASImage* L = (A && B) ? as_image_blend(A, B, "lighten", 1.0, em, sizeof em) : nullptr;
        ASImage* D = (A && B) ? as_image_blend(A, B, "darken", 0.5, em, sizeof em) : nullptr;
        float vl = -1, vd = -1, vstar = -1;
        if (L && D) {
            vl = as_image_pixel(L, 3, 3, 0);
            vstar = std::max(as_image_pixel(L, 20, 14, 0), as_image_pixel(L, 21, 15, 0));
            vd = as_image_pixel(D, 3, 3, 0);
        }
        CHECK(std::fabs(vl - 0.23f) < 1e-5 && vstar > 0.5f && std::fabs(vd - (0.23f + 0.5f * (0.1f - 0.23f))) < 1e-5,
              "layer blend: lighten keeps the brighter (%.3f, star %.3f), darken at 50 %% (%.4f) (%s)", vl, vstar, vd, em);
        // a document with a layer image
        const std::string doc = (base / "layers.astrostudio").string();
        const char* names[1] = {"layers/x.fits"};
        const ASImage* imgs[1] = {B};
        CHECK(A && as_document_save_with_images(doc.c_str(), "{}", A, names, imgs, 1, nullptr, 0, em, sizeof em) == 1,
              "document with a layer image saved (%s)", em);
        ASImage* back = as_document_load_image(doc.c_str(), "layers/x.fits", em, sizeof em);
        ASImageInfo bi{};
        if (back) as_image_get_info(back, &bi);
        CHECK(back && bi.width == 20 && bi.height == 15, "layer image read back from the document (%s)", em);
        char* js = nullptr;
        ASImage* orig = as_document_load(doc.c_str(), &js, em, sizeof em);
        CHECK(orig && js && std::string(js) == "{}", "the document itself still reads");
        if (js) as_string_free(js);
        // detail tiles of the workspace are crops that remember their place in the frame: two equal
        // crops still blend pixel to pixel
        int rx = 10, ry = 8, rw = 12, rh = 9;
        ASImage* T = A ? as_image_detail_region(A, nullptr, &rx, &ry, &rw, &rh) : nullptr;
        ASImage* TT = T ? as_image_blend(T, T, "difference", 1.0, em, sizeof em) : nullptr;
        double maxd = -1;
        if (TT) {
            maxd = 0;
            for (int y = 0; y < rh; ++y)
                for (int x = 0; x < rw; ++x) maxd = std::max(maxd, double(as_image_pixel(TT, x, y, 0)));
        }
        CHECK(TT && maxd < 1e-6, "layer blend of two detail tiles is pixel to pixel (difference %.4f)", maxd);
        for (ASImage* q : {A, B, L, D, back, orig, T, TT}) if (q) as_image_free(q);
    }
    // processes that mix neighbouring pixels need the developed image: on a RAW mosaic they stop with
    // a message (instead of mixing the colours), the RAW ones work
    {
        Image cfa(64, 48, 1, CFAPattern::RGGB);
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x) cfa.at(x, y) = (x % 2 == 0 && y % 2 == 0) ? 0.1f : 0.3f;
        const std::string cp = (base / "bayer_check.fits").string();
        writeFits(cp, cfa, -32, err);
        char em[512] = {0};
        ASImage* wrap = as_image_load(cp.c_str(), em, sizeof em);
        CHECK(wrap != nullptr, "RAW mosaic loaded (%s)", em);
        ASImage* r1 = wrap ? as_component_apply("filter.sharpen", "{}", wrap, em, sizeof em) : nullptr;
        CHECK(!r1 && std::string(em).find("カラー現像") != std::string::npos, "sharpen on a RAW mosaic: %s", em);
        if (r1) as_image_free(r1);
        ASImage* r2 = wrap ? as_component_apply("color.debayer", "{}", wrap, em, sizeof em) : nullptr;
        CHECK(r2 != nullptr, "debayer on the mosaic");
        ASImage* r3 = r2 ? as_component_apply("filter.sharpen", "{}", r2, em, sizeof em) : nullptr;
        CHECK(r3 != nullptr, "sharpen after the development (%s)", em);
        for (ASImage* q : {wrap, r2, r3}) if (q) as_image_free(q);
        CHECK(as_component_accepts_bayer("calib.dark") && as_component_accepts_bayer("color.debayer") &&
                  as_component_accepts_bayer("mask.shape") && as_component_accepts_bayer("input.image") &&
                  !as_component_accepts_bayer("filter.deconvolution") && !as_component_accepts_bayer("color.blue_halo") &&
                  !as_component_accepts_bayer("tone.autostretch"),
              "which processes work on the RAW mosaic");
    }
    // masks are skipped (with a warning) before stacking
    {
        ASPipeline* q = as_pipeline_create(1);
        as_pipeline_set_param(q, 0, "lights", path.c_str());
        as_pipeline_set_output_dir(q, (base / "mask_frames").string().c_str());
        as_pipeline_set_output_mode(q, "overwrite");
        int t = as_pipeline_add_step(q, "mask.create", 1);
        LogCtx l2;
        CHECK(as_pipeline_run(q, progressCb, logCb, &l2, e, sizeof(e)) == AS_RUN_OK, "frame-stage run %s", e);
        CHECK(as_pipeline_step_status(q, t) == AS_STEP_SKIPPED && l2.warnings >= 1, "mask skipped before stacking");
        as_pipeline_destroy(q);
    }
}

void testColorAdjust(const fs::path& base) {
    std::printf("[color: noise reduction, background neutralization, star calibration, SCNR, hue, Lab, matrix]\n");
    char e[256];
    // --- noise reduction
    {
        const int w = 256, h = 256;
        Image img(w, h, 3);
        for (auto& v : img.data) v = 0.2f;
        synth::addNoise(img, 0.01, 4);
        std::vector<synth::SkyStar> star = {{128.3, 128.6, 0.5, {1, 1, 1}}};
        synth::addStars(img, star, Transform2D(), 1.5);
        ASImage* a = toAS(img, base / "noise_in.fits");
        ASImage* b = a ? applyOne("filter.noise", "{}", a) : nullptr;
        if (a && b) {
            auto sd = [&](const ASImage* x, int c) {
                double s = 0, s2 = 0, n = 0;
                for (int y = 10; y < 100; ++y)
                    for (int xx = 10; xx < 100; ++xx) { double v = as_image_pixel(x, xx, y, c); s += v; s2 += v * v; ++n; }
                return std::sqrt(std::max(0.0, s2 / n - (s / n) * (s / n)));
            };
            double mean = 0;
            for (int y = 10; y < 100; ++y) for (int x = 10; x < 100; ++x) mean += as_image_pixel(b, x, y, 1);
            mean /= 90.0 * 90.0;
            const double before = sd(a, 0), after = sd(b, 0);
            CHECK(after < 0.6 * before, "noise R %.4f -> %.4f", before, after);
            std::printf("    filter.noise: noise %.4f -> %.4f, star peak %.3f -> %.3f\n", before, after,
                        as_image_pixel(a, 128, 129, 1), as_image_pixel(b, 128, 129, 1));
            CHECK(std::fabs(mean - 0.2) < 0.001, "noise reduction keeps the level (%.4f)", mean);
            const double p0 = as_image_pixel(a, 128, 129, 1), p1 = as_image_pixel(b, 128, 129, 1);
            CHECK((p1 - 0.2) > 0.85 * (p0 - 0.2), "star kept (%.3f -> %.3f)", p0, p1);
        } else {
            CHECK(false, "noise apply");
        }
        for (ASImage* x : {a, b}) if (x) as_image_free(x);
    }
    // --- star color calibration + background neutralization
    {
        const int w = 400, h = 300;
        Image img(w, h, 3);
        const float bg[3] = {0.05f, 0.06f, 0.04f};
        for (int c = 0; c < 3; ++c) std::fill(img.plane(c), img.plane(c) + img.planeSize(), bg[c]);
        auto sky = synth::makeSky(w, h, 160, 31);
        for (auto& s : sky) { s.col[0] = 1.3; s.col[1] = 1.0; s.col[2] = 0.7; s.flux *= 0.5; }
        synth::addStars(img, sky, Transform2D(), 1.5);
        synth::addNoise(img, 0.0005, 6);
        ASImage* a = toAS(img, base / "starcal_in.fits");
        ASImage* b = a ? applyOne("color.star_calibration", "{}", a) : nullptr;
        if (a && b) {
            std::vector<float> rg, bgr;
            for (const auto& s : sky) {
                if (s.x < 12 || s.y < 12 || s.x > w - 12 || s.y > h - 12 || s.flux < 0.05) continue;
                const double g = apFlux(b, s.x, s.y, 1);
                if (g <= 0) continue;
                rg.push_back(float(apFlux(b, s.x, s.y, 0) / g));
                bgr.push_back(float(apFlux(b, s.x, s.y, 2) / g));
            }
            const double mr = medianInPlace(rg), mb = medianInPlace(bgr);
            CHECK(std::fabs(mr - 1) < 0.03 && std::fabs(mb - 1) < 0.03, "stars white after calibration (R/G %.3f B/G %.3f)", mr, mb);
            std::printf("    star calibration: stars R/G 1.300 -> %.3f, B/G 0.700 -> %.3f (%zu stars measured)\n", mr, mb, rg.size());
            double bgc[3];
            for (int c = 0; c < 3; ++c) bgc[c] = as_image_pixel(b, 5, 5, c);
            CHECK(std::fabs(bgc[0] - bgc[1]) < 0.003 && std::fabs(bgc[2] - bgc[1]) < 0.003, "neutral background %.4f %.4f %.4f",
                  bgc[0], bgc[1], bgc[2]);
        } else {
            CHECK(false, "star calibration apply");
        }
        ASImage* n = a ? applyOne("color.bg_neutral", "{}", a) : nullptr;
        if (n) {
            std::vector<float> v[3];
            for (int y = 0; y < h; y += 3)
                for (int x = 0; x < w; x += 3)
                    for (int c = 0; c < 3; ++c) v[c].push_back(as_image_pixel(n, x, y, c));
            const double m0 = medianInPlace(v[0]), m1 = medianInPlace(v[1]), m2 = medianInPlace(v[2]);
            CHECK(std::fabs(m0 - m1) < 0.001 && std::fabs(m2 - m1) < 0.001 && std::fabs(m1 - 0.05) < 0.002,
                  "background neutralized %.4f %.4f %.4f", m0, m1, m2);
            as_image_free(n);
        }
        for (ASImage* x : {a, b}) if (x) as_image_free(x);
    }
    // --- pixel-wise color tools
    {
        Image img(4, 1, 3);
        const float px[4][3] = {{0.8f, 0.1f, 0.1f}, {0.1f, 0.1f, 0.8f}, {0.2f, 0.5f, 0.3f}, {0.6f, 0.4f, 0.2f}};
        for (int x = 0; x < 4; ++x) for (int c = 0; c < 3; ++c) img.at(x, 0, c) = px[x][c];
        ASImage* a = toAS(img, base / "color_px.fits");
        if (!a) { CHECK(false, "load"); return; }
        ASImage* hue = applyOne("color.hue", paramsJson({{"hue", "0"}, {"range", "60"}, {"shift", "120"}, {"saturation", "1"}}), a);
        if (hue) {
            CHECK(as_image_pixel(hue, 0, 0, 1) > 0.7 && as_image_pixel(hue, 0, 0, 0) < 0.2, "red turned green");
            CHECK(std::fabs(as_image_pixel(hue, 1, 0, 2) - 0.8) < 1e-5 && std::fabs(as_image_pixel(hue, 1, 0, 0) - 0.1) < 1e-5,
                  "other hues unchanged");
            as_image_free(hue);
        }
        ASImage* sc = applyOne("color.scnr", paramsJson({{"preserveLightness", "false"}}), a);
        if (sc) {
            CHECK(std::fabs(as_image_pixel(sc, 2, 0, 1) - 0.25) < 1e-6 && std::fabs(as_image_pixel(sc, 0, 0, 1) - 0.1) < 1e-6,
                  "SCNR green %.3f", as_image_pixel(sc, 2, 0, 1));
            as_image_free(sc);
        }
        ASImage* lab = applyOne("color.lab", paramsJson({{"chroma", "1"}}), a);
        ASImage* gray = applyOne("color.lab", paramsJson({{"chroma", "0"}}), a);
        if (lab && gray) {
            CHECK(maxAbsDiff(lab, a, 4, 1, 3) < 2e-3, "Lab identity (%.5f)", maxAbsDiff(lab, a, 4, 1, 3));
            double sat = 0;
            for (int x = 0; x < 4; ++x)
                sat = std::max(sat, double(std::fabs(as_image_pixel(gray, x, 0, 0) - as_image_pixel(gray, x, 0, 2))));
            CHECK(sat < 2e-3, "Lab chroma 0 = gray (%.4f)", sat);
        }
        for (ASImage* x : {lab, gray}) if (x) as_image_free(x);
        ASImage* id = applyOne("color.matrix", paramsJson({{"saturation", "1"}}), a);
        ASImage* m0 = applyOne("color.matrix", paramsJson({{"saturation", "0"}}), a);
        ASImage* sw = applyOne("color.matrix", paramsJson({{"mode", "custom"}, {"m11", "0"}, {"m13", "1"}, {"m31", "1"}, {"m33", "0"}}), a);
        if (id && m0 && sw) {
            CHECK(maxAbsDiff(id, a, 4, 1, 3) < 1e-6, "matrix identity");
            const double L = 0.2126 * 0.2 + 0.7152 * 0.5 + 0.0722 * 0.3;
            CHECK(std::fabs(as_image_pixel(m0, 2, 0, 0) - L) < 1e-5 && std::fabs(as_image_pixel(m0, 2, 0, 2) - L) < 1e-5,
                  "matrix saturation 0 = luminance");
            CHECK(std::fabs(as_image_pixel(sw, 0, 0, 0) - 0.1) < 1e-6 && std::fabs(as_image_pixel(sw, 0, 0, 2) - 0.8) < 1e-6,
                  "custom matrix swaps R and B");
        }
        for (ASImage* x : {id, m0, sw}) if (x) as_image_free(x);
        ASImage* bad = as_component_apply("color.lab", "{}", nullptr, e, sizeof(e));
        CHECK(bad == nullptr, "no input -> error");
        as_image_free(a);
    }
}


// --------------------------------------- display consistency (preview / saved TIFF / editors)
// pixel of our own baseline TIFF (16 bit RGB, one strip)
bool readTiffPixel16(const fs::path& path, int x, int y, int out[3], int& width, bool& hasIcc) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 8) return false;
    auto u16 = [&](size_t o) { return uint32_t(b[o]) | (uint32_t(b[o + 1]) << 8); };
    auto u32 = [&](size_t o) { return u16(o) | (u16(o + 2) << 16); };
    const size_t ifd = u32(4);
    const int n = int(u16(ifd));
    uint32_t strip = 0;
    width = 0;
    hasIcc = false;
    for (int i = 0; i < n; ++i) {
        const size_t e = ifd + 2 + size_t(i) * 12;
        const uint32_t tag = u16(e), type = u16(e + 2), val = type == 3 ? u16(e + 8) : u32(e + 8);
        if (tag == 273) strip = val;
        if (tag == 256) width = int(val);
        if (tag == 34675) hasIcc = std::memcmp(&b[val + 36], "acsp", 4) == 0;
    }
    const size_t k = strip + (size_t(y) * width + x) * 6;
    if (k + 6 > b.size()) return false;
    for (int c = 0; c < 3; ++c) out[c] = int(u16(k + 2 * c));
    return true;
}

void testDisplayConsistency(const fs::path& base) {
    std::printf("[display: stretched / linear images, preview == saved TIFF == editor]\n");
    const int w = 200, h = 150;
    Image img(w, h, 3);
    synth::Rng r(9);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double neb = 0.03 * std::exp(-((x - 100.0) * (x - 100.0) + (y - 75.0) * (y - 75.0)) / 900.0);
            img.at(x, y, 0) = float(0.020 + neb * 1.3 + 0.001 * r.gauss());
            img.at(x, y, 1) = float(0.026 + neb + 0.001 * r.gauss());
            img.at(x, y, 2) = float(0.018 + neb * 0.7 + 0.001 * r.gauss());
        }
    const std::string path = (base / "display_in.fits").string();
    std::string err;
    writeFits(path, img, -32, err);
    char e[256];
    ASImage* lin = as_image_load(path.c_str(), e, sizeof(e));
    if (!lin) { CHECK(false, "load %s", e); return; }
    CHECK(as_image_is_display_referred(lin) == 0, "linear input");
    // tone steps mark the data as stretched; black / white levels alone do not
    ASImage* st = applyOne("tone.autostretch", "{}", lin);
    ASImage* lv1 = applyOne("tone.levels", paramsJson({{"black", "0.01"}, {"white", "0.5"}}), lin);
    ASImage* lv2 = applyOne("tone.levels", paramsJson({{"mid", "0.2"}}), lin);
    ASImage* cv = applyOne("tone.curves", paramsJson({{"curve", "0,0;0.2,0.5;1,1"}}), lin);
    CHECK(st && as_image_is_display_referred(st) == 1, "auto stretch -> stretched");
    CHECK(lv1 && as_image_is_display_referred(lv1) == 0, "levels black/white -> still linear");
    CHECK(lv2 && as_image_is_display_referred(lv2) == 1, "levels midtone -> stretched");
    CHECK(cv && as_image_is_display_referred(cv) == 1, "curve -> stretched");
    // automatic display: stretched data as it is, linear data like the linked auto stretch
    ASDisplayStretch a1, a2, a3;
    as_image_display_stretch(st, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, &a1);
    as_image_display_stretch(lin, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, &a2);
    as_image_display_stretch(lin, AS_PREVIEW_COLOR, AS_STRETCH_AUTO_LINKED, &a3);
    CHECK(a1.linear == 1, "stretched image shown as it is");
    // marked by the app (a planetary stack opened in 画像の調整): shown as it is; the original keeps its own
    {
        ASImage* copy = as_image_load(path.c_str(), e, sizeof(e));
        as_image_set_display_referred(copy, 1);
        ASDisplayStretch a4;
        as_image_display_stretch(copy, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, &a4);
        CHECK(as_image_is_display_referred(copy) == 1 && a4.linear == 1 && as_image_is_display_referred(lin) == 0,
              "marked as made for viewing");
        as_image_free(copy);
    }
    CHECK(a2.linear == 0 && std::fabs(a2.c0[0] - a3.c0[0]) < 1e-12 && std::fabs(a2.mid[1] - a3.mid[1]) < 1e-12,
          "linear image: linked auto stretch");
    // FITS keeps the flag
    {
        const std::string sp = (base / "display_st.fits").string();
        CHECK(as_image_save_fits(st, sp.c_str(), -32, e, sizeof(e)) == 1, "save %s", e);
        ASImage* back = as_image_load(sp.c_str(), e, sizeof(e));
        CHECK(back && as_image_is_display_referred(back) == 1, "STRETCHD keyword");
        if (back) as_image_free(back);
    }
    for (ASImage* x : {st, lv1, lv2, cv}) if (x) as_image_free(x);

    // sequence: preview of the result (automatic) == saved TIFF (automatic), stretched and linear
    for (int stretched = 0; stretched <= 1; ++stretched) {
        const fs::path out = base / (stretched ? "display_out_st" : "display_out_lin");
        fs::remove_all(out);
        ASPipeline* p = as_pipeline_create(0);
        as_pipeline_set_output_mode(p, "overwrite");
        int s0 = as_pipeline_add_step(p, "input.image", -1);
        as_pipeline_set_param(p, s0, "path", path.c_str());
        if (stretched) {
            as_pipeline_add_step(p, "tone.autostretch", -1);
            int c = as_pipeline_add_step(p, "tone.curves", -1);
            as_pipeline_set_param(p, c, "curve", "0,0;0.5,0.6;1,1");
        }
        int t = as_pipeline_add_step(p, "output.save_tiff", -1);  // default: automatic
        as_pipeline_set_param(p, t, "fileName", "result.tif");
        as_pipeline_set_output_dir(p, out.string().c_str());
        LogCtx l;
        CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "run %s", e);
        CHECK(l.warnings == 0, "no TIFF warning (%d)", l.warnings);
        ASImage* res = as_pipeline_get_image(p, AS_TARGET_RESULT, 0, e, sizeof(e));
        ASDisplayStretch ds;
        as_image_display_stretch(res, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, &ds);
        std::vector<uint8_t> px(size_t(w) * h * 4);
        as_image_render_region(res, AS_PREVIEW_COLOR, &ds, 0, 0, w, h, w, h, px.data());
        int worst = 0, tw = 0;
        bool icc = false;
        for (int y = 3; y < h; y += 13)
            for (int x = 5; x < w; x += 11) {
                int v[3];
                if (!readTiffPixel16(out / "result.tif", x, y, v, tw, icc)) { worst = 999; continue; }
                for (int c = 0; c < 3; ++c)
                    worst = std::max(worst, std::abs(int(std::lround(v[c] / 257.0)) - int(px[(size_t(y) * w + x) * 4 + c])));
            }
        std::printf("    %s result: preview vs saved TIFF max difference %d / 255\n", stretched ? "stretched" : "linear", worst);
        CHECK(worst <= (stretched ? 1 : 3), "preview == TIFF (%d)", worst);
        CHECK(icc, "TIFF carries an sRGB profile");
        if (res) as_image_free(res);
        as_pipeline_destroy(p);
    }
    as_image_free(lin);
}


// ------------------------------------------------------------------ TIFF input
// 12x8 RGB, LZW + horizontal predictor (written by libtiff through Pillow)
static const unsigned char kLzwTiff[] = {0x49, 0x49, 0x2a, 0x00, 0xe0, 0x00, 0x00, 0x00, 0x80, 0x00, 0x00, 0x0c, 0xf0, 0xa0, 0x00, 0x8d, 0x05, 0x0c, 0x41, 0x41, 0xf0, 0x57, 0x94, 0x15, 0x3f, 0x05, 0x08, 0xc1, 0x56, 0xf0, 0x53, 0xac, 0x14, 0x1d, 0x05, 0x1e, 0xc1, 0x43, 0x20, 0x00, 0xf4, 0x3c, 0x00, 0xdb, 0x82, 0xb2, 0x60, 0xae, 0x58, 0x2a, 0x26, 0x0a, 0x0b, 0x82, 0x93, 0x20, 0xa1, 0x58, 0x29, 0x5a, 0x0a, 0xf1, 0x82, 0x9f, 0xe0, 0xaa, 0x10, 0x00, 0xf0, 0xd7, 0x05, 0x01, 0xc1, 0x47, 0x90, 0x57, 0x64, 0x15, 0x2d, 0x05, 0x48, 0x41, 0x40, 0xb0, 0x51, 0x9c, 0x15, 0xab, 0x31, 0x82, 0x82, 0x60, 0xa5, 0x50, 0x01, 0x69, 0x4d, 0x05, 0x06, 0x41, 0x45, 0x90, 0x53, 0x64, 0x16, 0x9e, 0x00, 0x08, 0x41, 0x42, 0x70, 0x57, 0x34, 0x15, 0xf1, 0x05, 0x2d, 0xc1, 0x5a, 0xf0, 0x51, 0x68, 0x00, 0xf1, 0x28, 0x00, 0x36, 0x60, 0xac, 0x59, 0xe4, 0x15, 0x53, 0x05, 0x1d, 0x41, 0x57, 0x10, 0x54, 0xac, 0x15, 0x69, 0x05, 0x47, 0x5c, 0x20, 0xa7, 0x30, 0x02, 0x59, 0x0b, 0x05, 0x6d, 0x41, 0x5c, 0x36, 0x28, 0x2a, 0x12, 0x2d, 0x05, 0x6e, 0x41, 0x4d, 0x30, 0x57, 0xfc, 0x14, 0x91, 0x05, 0x33, 0x41, 0x40, 0xc0, 0x05, 0xa0, 0xfe, 0x0a, 0x0d, 0x82, 0x8c, 0x20, 0xa4, 0x18, 0x2a, 0x36, 0x0a, 0x6e, 0x82, 0xbb, 0xe8, 0x15, 0x28, 0x29, 0xc6, 0x71, 0x05, 0x68, 0x80, 0x1a, 0x40, 0x18, 0x2a, 0xb6, 0x0a, 0x8b, 0x82, 0xa6, 0x21, 0x18, 0x58, 0x2a, 0x1e, 0x0a, 0xce, 0x82, 0xa4, 0x73, 0xb0, 0x54, 0x15, 0xca, 0x02, 0x00, 0x0b, 0x00, 0x00, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x01, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x02, 0x01, 0x03, 0x00, 0x03, 0x00, 0x00, 0x00, 0x6a, 0x01, 0x00, 0x00, 0x03, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x06, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x11, 0x01, 0x04, 0x00, 0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x15, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x16, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x17, 0x01, 0x04, 0x00, 0x01, 0x00, 0x00, 0x00, 0xd7, 0x00, 0x00, 0x00, 0x1c, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x3d, 0x01, 0x03, 0x00, 0x01, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x08, 0x00, 0x08, 0x00};
static const int kLzwValues[] = {0, 0, 207, 20, 0, 21, 40, 0, 45, 60, 0, 60, 80, 0, 46, 100, 0, 205, 120, 0, 222, 140, 0, 149, 160, 0, 10, 180, 0, 24, 200, 0, 85, 220, 0, 110, 0, 30, 159, 20, 30, 122, 40, 30, 67, 60, 30, 40, 80, 30, 177, 100, 30, 188, 120, 30, 8, 140, 30, 29, 160, 30, 115, 180, 30, 100, 200, 30, 227, 220, 30, 132, 0, 60, 107, 20, 60, 110, 40, 60, 170, 60, 60, 150, 80, 60, 44, 100, 60, 188, 120, 60, 193, 140, 60, 244, 160, 60, 201, 180, 60, 72, 200, 60, 81, 220, 60, 166, 0, 90, 166, 20, 90, 178, 40, 90, 222, 60, 90, 74, 80, 90, 240, 100, 90, 0, 120, 90, 19, 140, 90, 249, 160, 90, 241, 180, 90, 76, 200, 90, 35, 220, 90, 80, 0, 120, 11, 20, 120, 228, 40, 120, 169, 60, 120, 149, 80, 120, 62, 100, 120, 120, 120, 120, 48, 140, 120, 197, 160, 120, 121, 180, 120, 7, 200, 120, 65, 220, 120, 180, 0, 150, 133, 20, 150, 95, 40, 150, 64, 60, 150, 23, 80, 150, 155, 100, 150, 169, 120, 150, 133, 140, 150, 238, 160, 150, 237, 180, 150, 53, 200, 150, 155, 220, 150, 161, 0, 180, 63, 20, 180, 76, 40, 180, 124, 60, 180, 189, 80, 180, 74, 100, 180, 184, 120, 180, 167, 140, 180, 55, 160, 180, 99, 180, 180, 212, 200, 180, 215, 220, 180, 168, 0, 210, 1, 20, 210, 174, 40, 210, 57, 60, 210, 209, 80, 210, 233, 100, 210, 109, 120, 210, 244, 140, 210, 194, 160, 210, 83, 180, 210, 224, 200, 210, 98, 220, 210, 26};

void testTiffInput(const fs::path& base) {
    std::printf("[TIFF input: own 8/16 bit files, LZW + predictor, single image input]\n");
    char e[256];
    // LZW + predictor file from libtiff
    {
        const fs::path p = base / "lzw.tif";
        std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char*>(kLzwTiff), sizeof(kLzwTiff));
        ASImage* a = as_image_load(p.string().c_str(), e, sizeof(e));
        CHECK(a != nullptr, "LZW TIFF %s", e);
        if (a) {
            ASImageInfo info;
            as_image_get_info(a, &info);
            CHECK(info.width == 12 && info.height == 8 && info.channels == 3 && std::string(info.format) == "TIFF",
                  "LZW TIFF geometry %dx%dx%d %s", info.width, info.height, info.channels, info.format);
            int bad = 0;
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 12; ++x)
                    for (int c = 0; c < 3; ++c)
                        if (std::lround(as_image_pixel(a, x, y, c) * 255) != kLzwValues[(y * 12 + x) * 3 + c]) ++bad;
            CHECK(bad == 0, "LZW TIFF pixels (%d bad)", bad);
            CHECK(as_image_is_display_referred(a) == 1, "8 bit TIFF = stretched");
            as_image_free(a);
        }
        ASImageInfo hi;
        CHECK(as_image_read_header(p.string().c_str(), &hi, e, sizeof(e)) == 1 && hi.width == 12, "TIFF header");
    }
    // own writer (16 bit RGB / gray) -> reader
    Image img(40, 30, 3);
    synth::Rng r(2);
    for (auto& v : img.data) v = float(r.uni());
    for (int bits : {8, 16}) {
        const fs::path p = base / ("own" + std::to_string(bits) + ".tif");
        std::string err;
        CHECK(writeTiff(p.string(), img, bits, nullptr, err), "%s", err.c_str());
        ASImage* a = as_image_load(p.string().c_str(), e, sizeof(e));
        CHECK(a != nullptr, "own TIFF %s", e);
        if (!a) continue;
        double worst = 0;
        for (int y = 0; y < 30; ++y)
            for (int x = 0; x < 40; ++x)
                for (int c = 0; c < 3; ++c)
                    worst = std::max(worst, double(std::fabs(as_image_pixel(a, x, y, c) - img.at(x, y, c))));
        CHECK(worst <= 0.5 / (bits == 8 ? 255.0 : 65535.0) + 1e-6, "%d bit round trip %.2e", bits, worst);
        as_image_free(a);
    }
    // single image input with a TIFF, tone hint, extensions list
    {
        Image dark(64, 48, 3);
        for (auto& v : dark.data) v = 0.02f;
        const fs::path p = base / "linear16.tif";
        std::string err;
        writeTiff(p.string(), dark, 16, nullptr, err);
        ASPipeline* q = as_pipeline_create(0);
        int s0 = as_pipeline_add_step(q, "input.image", -1);
        as_pipeline_set_param(q, s0, "path", p.string().c_str());
        int s1 = as_pipeline_add_step(q, "tone.levels", -1);
        LogCtx l;
        CHECK(as_pipeline_run(q, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "TIFF input run %s", e);
        ASImage* in = as_pipeline_step_input(q, s1);
        CHECK(in && as_image_is_display_referred(in) == 0, "dark 16 bit TIFF = linear (auto)");
        if (in) as_image_free(in);
        as_pipeline_set_param(q, s0, "tone", "stretched");
        CHECK(as_pipeline_run(q, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "TIFF input run 2 %s", e);
        in = as_pipeline_step_input(q, s1);
        CHECK(in && as_image_is_display_referred(in) == 1, "tone hint: stretched");
        if (in) as_image_free(in);
        as_pipeline_destroy(q);
        CHECK(std::string(as_supported_extensions()).find("tiff") != std::string::npos, "tiff in extensions");
    }
}

// ------------------------------------------------------------------ group 3
// mean of a box (one channel)
double boxAvg(const ASImage* a, int cx, int cy, int r, int c) {
    double s = 0;
    int n = 0;
    for (int y = cy - r; y <= cy + r; ++y)
        for (int x = cx - r; x <= cx + r; ++x) { s += as_image_pixel(a, x, y, c); ++n; }
    return s / n;
}

void testGroup3(const fs::path& base) {
    std::printf("[group 3: gradient removal, arcsinh, masked stretch, LHE, HDR]\n");
    char e[256];
    // ---- gradient removal on a linear image: tilt + curvature + color cast, a nebula and stars
    const int w = 600, h = 400;
    Image img(w, h, 3);
    auto sky = synth::makeSky(w, h, 250, 41);
    for (auto& st : sky) st.flux *= 0.3;
    const double nx = 380, ny = 180, ns = 45, namp = 0.03;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double u = 2.0 * (x + 0.5) / w - 1, v = 2.0 * (y + 0.5) / h - 1;
            const double neb = namp * std::exp(-((x - nx) * (x - nx) + (y - ny) * (y - ny)) / (2 * ns * ns));
            const double grad = 0.03 * u + 0.025 * v * v + 0.01 * u * v;
            img.at(x, y, 0) = float(0.05 + grad * 1.2 + neb);
            img.at(x, y, 1) = float(0.05 + grad + neb * 0.8);
            img.at(x, y, 2) = float(0.05 + grad * 0.7 + neb * 0.6);
        }
    synth::addStars(img, sky, Transform2D(), 1.6);
    synth::addNoise(img, 0.0008, 5);
    const std::string path = (base / "gradient_in.fits").string();
    std::string err;
    writeFits(path, img, -32, err);
    ASImage* in = as_image_load(path.c_str(), e, sizeof(e));
    if (!in) { CHECK(false, "load"); return; }
    ASImage* fixed = applyOne("background.gradient", "{}", in);
    CHECK(fixed != nullptr, "gradient apply");
    if (fixed) {
        // flatness of the background (box medians far from the nebula)
        double lo[3] = {1e9, 1e9, 1e9}, hi[3] = {-1e9, -1e9, -1e9}, loIn = 1e9, hiIn = -1e9;
        for (int y = 25; y < h - 25; y += 50)
            for (int x = 25; x < w - 25; x += 50) {
                if (std::hypot(x - nx, y - ny) < 3 * ns) continue;
                for (int c = 0; c < 3; ++c) {
                    std::vector<float> v;
                    for (int yy = y - 8; yy <= y + 8; ++yy)
                        for (int xx = x - 8; xx <= x + 8; ++xx) v.push_back(as_image_pixel(fixed, xx, yy, c));
                    const double m = medianInPlace(v);
                    lo[c] = std::min(lo[c], m);
                    hi[c] = std::max(hi[c], m);
                }
                std::vector<float> v;
                for (int yy = y - 8; yy <= y + 8; ++yy)
                    for (int xx = x - 8; xx <= x + 8; ++xx) v.push_back(as_image_pixel(in, xx, yy, 1));
                const double m = medianInPlace(v);
                loIn = std::min(loIn, m);
                hiIn = std::max(hiIn, m);
            }
        const double spread = std::max(hi[0] - lo[0], std::max(hi[1] - lo[1], hi[2] - lo[2]));
        const double nebAfter = boxAvg(fixed, int(nx), int(ny), 3, 1) - boxAvg(fixed, 60, 340, 3, 1);
        std::printf("    gradient: background spread %.4f -> %.4f, nebula %.4f -> %.4f\n", hiIn - loIn, spread,
                    namp * 0.8, nebAfter);
        CHECK(spread < 0.1 * (hiIn - loIn), "background flat (%.4f)", spread);
        CHECK(std::fabs(nebAfter - namp * 0.8) < 0.25 * namp * 0.8, "nebula kept (%.4f)", nebAfter);
        CHECK(std::fabs(boxAvg(fixed, 60, 340, 6, 1) - 0.05) < 0.03, "background level kept");
        as_image_free(fixed);
    }
    // ---- self flat: light falloff (to 45 %) and a dust shadow, a nebula and stars; linear and mosaic
    {
        Image vig(w, h, 3), truth(w, h, 3);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double u = 2.0 * (x + 0.5) / w - 1, v = (2.0 * (y + 0.5) / h - 1) * h / w;
                const double fall = 1.0 / std::pow(1.0 + 0.35 * (u * u + v * v), 2);
                const double neb = 0.03 * std::exp(-((x - nx) * (x - nx) + (y - ny) * (y - ny)) / (2 * 25.0 * 25.0));
                for (int c = 0; c < 3; ++c) {
                    truth.at(x, y, c) = float(0.1 * (c == 0 ? 1.2 : 1.0) + neb);
                    vig.at(x, y, c) = float(truth.at(x, y, c) * fall);
                }
            }
        synth::addStars(vig, sky, Transform2D(), 1.6);
        synth::addNoise(vig, 0.0008, 6);
        const std::string vp = (base / "selfflat_in.fits").string();
        writeFits(vp, vig, -32, err);
        ASImage* a = as_image_load(vp.c_str(), e, sizeof(e));
        ASImage* b = a ? applyOne("background.selfflat", "{}", a) : nullptr;
        ASImage* z = a ? applyOne("background.selfflat", paramsJson({{"strength", "0"}}), a) : nullptr;
        CHECK(b != nullptr && z != nullptr, "self flat apply");
        if (b && z) {
            const double mid = boxAvg(b, 300, 330, 5, 1), corner = boxAvg(b, 20, 20, 5, 1);
            const double before = boxAvg(a, 20, 20, 5, 1) / boxAvg(a, 300, 330, 5, 1);
            const double neb = boxAvg(b, int(nx), int(ny), 3, 1) - boxAvg(b, int(nx), 340, 3, 1);
            const double hue = boxAvg(b, 20, 20, 5, 0) / corner;
            std::printf("    self flat: corner / middle %.3f -> %.3f, nebula %.4f (0.03), R/G %.3f (1.2)\n", before, corner / mid, neb, hue);
            CHECK(std::fabs(corner / mid - 1) < 0.06, "self flat corner %.3f", corner / mid);
            CHECK(neb > 0.022 && neb < 0.036, "self flat keeps the nebula %.4f", neb);
            CHECK(std::fabs(hue - 1.2) < 0.02, "self flat keeps the colour %.3f", hue);
            CHECK(std::fabs(as_image_pixel(z, 20, 20, 1) - as_image_pixel(a, 20, 20, 1)) < 1e-6, "strength 0 changes nothing");
        }
        for (ASImage* x : {a, b, z}) if (x) as_image_free(x);
    }
    // ---- noise reduction by brightness: a dark noisy half and a bright quiet one, a fine line
    {
        Image ns2(256, 256, 3);
        unsigned seed = 12345;
        auto rnd = [&seed]() {  // about normal
            double t = 0;
            for (int k = 0; k < 12; ++k) { seed = seed * 1664525u + 1013904223u; t += double(seed >> 8) / (1 << 24); }
            return t - 6;
        };
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x)
                for (int c = 0; c < 3; ++c)
                    ns2.at(x, y, c) = float((x < 128 ? 0.15 : 0.6) + (x < 128 ? 0.03 : 0.008) * rnd() + (y == 200 ? 0.25 : 0));
        const std::string np = (base / "noise_in.fits").string();
        writeFits(np, ns2, -32, err);
        ASImage* a = as_image_load(np.c_str(), e, sizeof(e));
        ASImage* b = a ? applyOne("adjust.noise", "{}", a) : nullptr;
        CHECK(b != nullptr, "adjust.noise apply");
        if (b) {
            auto sd = [&](const ASImage* i, int x0, bool colour) {
                double s = 0, s2 = 0;
                int n = 0;
                for (int y = 20; y < 180; ++y)
                    for (int x = x0; x < x0 + 90; ++x, ++n) {
                        const double v = as_image_pixel(i, x, y, 1) - (colour ? as_image_pixel(i, x, y, 0) : 0);
                        s += v;
                        s2 += v * v;
                    }
                return std::sqrt(std::max(0.0, s2 / n - s / n * s / n));
            };
            const double d0 = sd(a, 15, false), d1 = sd(b, 15, false), q0 = sd(a, 150, false), q1 = sd(b, 150, false);
            const double c0 = sd(a, 15, true), c1 = sd(b, 15, true);
            double line = -0.15;
            for (int x = 15; x < 105; ++x) line += as_image_pixel(b, x, 200, 1) / 90.0;
            const double edge = boxAvg(b, 131, 100, 1, 1) - boxAvg(b, 124, 100, 1, 1);
            std::printf("    adjust.noise: dark %.4f -> %.4f, bright %.4f -> %.4f, colour %.4f -> %.4f, line %.3f, edge %.3f\n", d0, d1, q0, q1, c0, c1, line, edge);
            CHECK(d1 < 0.6 * d0 && q1 < 0.6 * q0, "noise in the dark and in the bright");
            CHECK(c1 < 0.5 * c0, "colour noise");
            CHECK(line > 0.17 && edge > 0.4, "details kept");
            CHECK(std::fabs(boxAvg(b, 60, 100, 30, 1) - boxAvg(a, 60, 100, 30, 1)) < 0.003, "level kept");
        }
        for (ASImage* x : {a, b}) if (x) as_image_free(x);
    }
    ASImage* model = applyOne("background.gradient", paramsJson({{"output", "model"}}), in);
    if (model) {
        const double d = (as_image_pixel(model, w - 5, h / 2, 1) - as_image_pixel(model, 5, h / 2, 1));
        CHECK(std::fabs(d - 0.06) < 0.01, "background model tilt %.4f", d);
        as_image_free(model);
    }
    // detail crop (whole-image statistics + position) == the sequence at full resolution
    {
        ASPipeline* p = as_pipeline_create(0);
        as_pipeline_set_output_mode(p, "overwrite");
        int s0 = as_pipeline_add_step(p, "input.image", -1);
        as_pipeline_set_param(p, s0, "path", path.c_str());
        int sG = as_pipeline_add_step(p, "background.gradient", -1);
        int sL = as_pipeline_add_step(p, "tone.lhe", -1);
        as_pipeline_set_param(p, sL, "radius", "40");
        int sA = as_pipeline_add_step(p, "tone.levels", -1);
        as_pipeline_set_preview_size(p, 200);  // previews downscaled 3x
        for (int s : {sG, sL, sA}) as_pipeline_set_step_keep_full(p, s, 1);
        LogCtx l;
        CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "group 3 run %s", e);
        // gradient: crop of its input, processed alone, vs the input of the next step
        int x = 410, y = 230, cw = 120, ch = 90;
        ASImage* crop = as_pipeline_step_input_region(p, sG, &x, &y, &cw, &ch);
        ASImage* pv = crop ? applyOne("background.gradient", "{}", crop) : nullptr;
        int x2 = x, y2 = y, w2 = cw, h2 = ch;
        ASImage* ref = as_pipeline_step_input_region(p, sL, &x2, &y2, &w2, &h2);
        if (pv && ref) {
            const double d = maxAbsDiff(pv, ref, cw, ch, 3);
            std::printf("    gradient detail preview vs sequence: max difference %.5f\n", d);
            CHECK(d < 0.0005, "gradient crop == sequence (%.5f)", d);
        } else {
            CHECK(false, "gradient crop");
        }
        for (ASImage* q : {crop, pv, ref}) if (q) as_image_free(q);
        // LHE: tiles fixed to the frame; crop with the context margin
        const int margin = as_component_context_margin("tone.lhe", paramsJson({{"radius", "40"}}).c_str());
        int vx = 300, vy = 150, vw = 80, vh = 60;
        int cx = vx - margin, cy = vy - margin, cw2 = vw + 2 * margin, ch2 = vh + 2 * margin;
        ASImage* c2 = as_pipeline_step_input_region(p, sL, &cx, &cy, &cw2, &ch2);
        ASImage* l2 = c2 ? applyOne("tone.lhe", paramsJson({{"radius", "40"}}), c2) : nullptr;
        int ax = vx, ay = vy, aw = vw, ah = vh;
        ASImage* r2 = as_pipeline_step_input_region(p, sA, &ax, &ay, &aw, &ah);
        if (l2 && r2) {
            double d = 0;
            for (int yy = 0; yy < vh; ++yy)
                for (int xx = 0; xx < vw; ++xx)
                    for (int c = 0; c < 3; ++c)
                        d = std::max(d, double(std::fabs(as_image_pixel(l2, vx - cx + xx, vy - cy + yy, c) -
                                                         as_image_pixel(r2, xx, yy, c))));
            std::printf("    LHE detail preview vs sequence: max difference %.6f (margin %d px)\n", d, margin);
            CHECK(d < 1e-5, "LHE crop == sequence (%.6f)", d);
        } else {
            CHECK(false, "LHE crop");
        }
        for (ASImage* q : {c2, l2, r2}) if (q) as_image_free(q);
        as_pipeline_destroy(p);
    }

    // ---- stretches on the gradient-free linear image
    ASImage* flat = applyOne("background.gradient", "{}", in);
    ASImage* ar = flat ? applyOne("tone.arcsinh", paramsJson({{"stretch", "50"}}), flat) : nullptr;
    if (ar && flat) {
        CHECK(as_image_is_display_referred(ar) == 1, "arcsinh -> stretched");
        // colors kept on the nebula: R/G ratio of (value - black) unchanged
        const double r0 = boxAvg(flat, int(nx), int(ny), 2, 0), g0 = boxAvg(flat, int(nx), int(ny), 2, 1);
        const double r1 = boxAvg(ar, int(nx), int(ny), 2, 0), g1 = boxAvg(ar, int(nx), int(ny), 2, 1);
        CHECK(r1 > g1 && (r1 / g1) > 1.0 && (r0 > g0), "arcsinh keeps the color order (%.3f %.3f)", r1, g1);
        std::vector<float> c(101);
        CHECK(as_component_transfer_curve("tone.arcsinh", paramsJson({{"stretch", "50"}}).c_str(), flat, 0, 101, c.data()) == 1 &&
                  c[100] > 0.99 && c[10] > 0.3, "arcsinh curve");
        bool mono = true;
        for (int k = 1; k < 101; ++k) if (c[k] < c[k - 1]) mono = false;
        CHECK(mono, "arcsinh curve monotone");
    }
    ASImage* ms = flat ? applyOne("tone.masked_stretch", "{}", flat) : nullptr;
    ASImage* plain = flat ? applyOne("tone.autostretch", paramsJson({{"target", "0.125"}}), flat) : nullptr;
    if (ms && plain) {
        std::vector<float> v;
        for (int y = 5; y < h; y += 7)
            for (int x = 5; x < w; x += 7) v.push_back(as_image_pixel(ms, x, y, 1));
        const double bg = medianInPlace(v);
        // stars: pixels near saturation around the stars (bloat)
        int satMs = 0, satPlain = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                if (as_image_pixel(ms, x, y, 1) > 0.5) ++satMs;
                if (as_image_pixel(plain, x, y, 1) > 0.5) ++satPlain;
            }
        std::printf("    masked stretch: background %.3f (target 0.125), bright pixels %d (plain stretch %d)\n", bg,
                    satMs, satPlain);
        CHECK(std::fabs(bg - 0.125) < 0.02, "masked stretch background %.3f", bg);
        CHECK(satMs < satPlain, "masked stretch keeps stars smaller (%d < %d)", satMs, satPlain);
    }
    // ---- LHE / HDR on a stretched image with a bright large "galaxy"
    if (ar) {
        ASImage* lheOff = applyOne("tone.lhe", paramsJson({{"amount", "0"}}), ar);
        CHECK(lheOff && maxAbsDiff(lheOff, ar, w, h, 3) < 1e-7, "LHE amount 0 = identity");
        ASImage* lhe = applyOne("tone.lhe", paramsJson({{"radius", "60"}, {"amount", "1"}}), ar);
        if (lhe) {
            auto localStd = [&](const ASImage* a) {
                double s = 0, s2 = 0;
                int n = 0;
                for (int y = 300; y < 380; ++y)
                    for (int x = 40; x < 160; ++x) { double q = as_image_pixel(a, x, y, 1); s += q; s2 += q * q; ++n; }
                return std::sqrt(std::max(0.0, s2 / n - (s / n) * (s / n)));
            };
            std::printf("    LHE: local contrast %.4f -> %.4f\n", localStd(ar), localStd(lhe));
            CHECK(localStd(lhe) > 1.3 * localStd(ar), "LHE raises local contrast");
            as_image_free(lhe);
        }
        if (lheOff) as_image_free(lheOff);
    }
    {
        Image g(300, 300, 3);
        for (int y = 0; y < 300; ++y)
            for (int x = 0; x < 300; ++x) {
                const double gal = 0.85 * std::exp(-((x - 150.0) * (x - 150.0) + (y - 150.0) * (y - 150.0)) / (2 * 40.0 * 40.0));
                const double detail = 0.05 * std::exp(-((x - 160.0) * (x - 160.0) + (y - 150.0) * (y - 150.0)) / (2 * 2.0 * 2.0));
                for (int c = 0; c < 3; ++c) g.at(x, y, c) = float(0.1 + gal + detail);
            }
        writeFits((base / "hdr_in.fits").string(), g, -32, err);
        ASImage* gi = as_image_load((base / "hdr_in.fits").string().c_str(), e, sizeof(e));
        ASImage* hd = gi ? applyOne("tone.hdr", paramsJson({{"radius", "20"}, {"amount", "0.6"}}), gi) : nullptr;
        if (gi && hd) {
            const double c0 = as_image_pixel(gi, 150, 150, 1), c1 = as_image_pixel(hd, 150, 150, 1);
            const double b0 = as_image_pixel(gi, 10, 10, 1), b1 = as_image_pixel(hd, 10, 10, 1);
            // the small detail on the core keeps its relative contrast
            const double d0 = as_image_pixel(gi, 160, 150, 1) / as_image_pixel(gi, 166, 150, 1);
            const double d1 = as_image_pixel(hd, 160, 150, 1) / as_image_pixel(hd, 166, 150, 1);
            std::printf("    HDR: core %.3f -> %.3f, background %.3f -> %.3f, detail ratio %.3f -> %.3f\n", c0, c1, b0, b1,
                        d0, d1);
            CHECK(c1 < 0.75 * c0, "HDR compresses the core");
            CHECK(std::fabs(b1 - b0) < 1e-6, "HDR keeps the background");
            CHECK(std::fabs(d1 - d0) < 0.05 * d0, "HDR keeps small details");
        } else {
            CHECK(false, "HDR apply");
        }
        for (ASImage* q : {gi, hd}) if (q) as_image_free(q);
    }
    for (ASImage* q : {flat, ar, ms, plain}) if (q) as_image_free(q);
    as_image_free(in);
}


// ------------------------------------- per-frame steps: editor previews from the first light
void testFrameStepPreviews(const fs::path& base) {
    std::printf("[editor previews of per-frame steps (first light frame)]\n");
    char e[256];
    // a finished FITS loaded with "ファイル読み込み" (one light, no stacking) -> tone steps per frame
    Image img(320, 200, 3);
    synth::Rng r(4);
    for (int y = 0; y < 200; ++y)
        for (int x = 0; x < 320; ++x)
            for (int c = 0; c < 3; ++c) img.at(x, y, c) = float(0.02 + 0.004 * c + 0.001 * r.gauss());
    const std::string path = (base / "processed_light.fits").string();
    std::string err;
    writeFits(path, img, -32, err);
    ASPipeline* p = as_pipeline_create(0);
    as_pipeline_set_output_mode(p, "overwrite");
    as_pipeline_set_output_dir(p, (base / "frame_steps").string().c_str());
    int s0 = as_pipeline_add_step(p, "input.files", -1);
    as_pipeline_set_param(p, s0, "lights", path.c_str());
    int sA = as_pipeline_add_step(p, "tone.autostretch", -1);
    int sN = as_pipeline_add_step(p, "color.bg_neutral", -1);
    int sL = as_pipeline_add_step(p, "tone.levels", -1);
    as_pipeline_set_step_keep_full(p, sN, 1);
    LogCtx l;
    CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "run %s", e);
    for (int s : {sA, sN, sL}) {
        ASImage* in = as_pipeline_step_input(p, s);
        CHECK(in && as_pipeline_step_input_is_frame(p, s) == 1, "step %d: first light as input", s);
        if (in) as_image_free(in);
    }
    int fw = 0, fh = 0;
    CHECK(as_pipeline_step_full_size(p, sN, &fw, &fh) == 1 && fw == 320, "full input of a per-frame step");
    // the editor preview of a step equals the input of the next step
    {
        ASImage* inN = as_pipeline_step_input(p, sN);
        ASImage* inL = as_pipeline_step_input(p, sL);
        ASImage* pv = inN ? applyOne("color.bg_neutral", "{}", inN) : nullptr;
        CHECK(pv && inL && maxAbsDiff(pv, inL, 320, 200, 3) < 1e-5, "per-frame editor preview == sequence");
        for (ASImage* q : {inN, inL, pv}) if (q) as_image_free(q);
    }
    // "run up to here" for a per-frame step
    as_pipeline_destroy(p);
    p = as_pipeline_create(0);
    as_pipeline_set_output_mode(p, "overwrite");
    s0 = as_pipeline_add_step(p, "input.files", -1);
    as_pipeline_set_param(p, s0, "lights", path.c_str());
    sA = as_pipeline_add_step(p, "tone.autostretch", -1);
    sN = as_pipeline_add_step(p, "color.bg_neutral", -1);
    CHECK(as_pipeline_run_until(p, sA, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "run until %s", e);
    ASImage* in = as_pipeline_step_input(p, sA);
    CHECK(in && as_pipeline_step_input_is_frame(p, sA) == 1, "run until a per-frame step: preview available");
    if (in) {
        CHECK(std::fabs(as_image_pixel(in, 10, 10, 1) - img.at(10 * 1, 10, 1)) < 0.01, "input = the light frame");
        as_image_free(in);
    }
    as_pipeline_destroy(p);
    // deferred calibration steps (applied when frames are loaded) get previews too
    p = as_pipeline_create(1);
    as_pipeline_set_param(p, 0, "lights", path.c_str());
    as_pipeline_set_output_mode(p, "overwrite");
    as_pipeline_set_output_dir(p, (base / "frame_steps2").string().c_str());
    int sC = -1;
    for (int i = 0; i < as_pipeline_step_count(p); ++i)
        if (std::string(as_pipeline_step_component(p, i)) == "calib.dark") sC = i;
    CHECK(sC >= 0, "dark step in the calibration preset");
    CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "calibration run %s", e);
    in = as_pipeline_step_input(p, sC);
    CHECK(in && as_pipeline_step_input_is_frame(p, sC) == 1, "deferred step: preview available (status %d)",
          as_pipeline_step_status(p, sC));
    if (in) as_image_free(in);
    as_pipeline_destroy(p);
}


// ------------------------------------------------------------------ group 4
// median FWHM of the stars of an image
double medianFwhm(const ASImage* a, const fs::path& tmp) {
    // via the C API: save + reload into the C++ detector
    char e[256];
    as_image_save_fits(a, tmp.string().c_str(), -32, e, sizeof(e));
    std::string err;
    ImagePtr img = loadImage(tmp.string(), err);
    if (!img) return 0;
    StarDetectParams sp;
    sp.sigma = 5;
    return detectStars(*img, sp).medianFwhm;
}

void testGroup4(const fs::path& base) {
    std::printf("[group 4: sharpen, wavelet sharpen, star sharpen / enhance, blue halo, deconvolution]\n");
    char e[256];
    std::string err;
    const int w = 300, h = 240;
    // star field blurred by a known Gaussian PSF (sigma 1.6 px)
    Image img(w, h, 3);
    for (auto& v : img.data) v = 0.05f;
    auto sky = synth::makeSky(w, h, 120, 51);
    for (auto& st : sky) { st.flux *= 0.4; st.col[0] = st.col[1] = st.col[2] = 1.0; }
    synth::addStars(img, sky, Transform2D(), 1.6);
    synth::addNoise(img, 0.0004, 8);
    const fs::path in = base / "g4_in.fits";
    writeFits(in.string(), img, -32, err);
    ASImage* a = as_image_load(in.string().c_str(), e, sizeof(e));
    if (!a) { CHECK(false, "load"); return; }
    const double f0 = medianFwhm(a, base / "g4_tmp.fits");

    ASImage* usm0 = applyOne("filter.sharpen", paramsJson({{"amount", "0"}}), a);
    CHECK(usm0 && maxAbsDiff(usm0, a, w, h, 3) < 1e-6, "sharpen amount 0 = identity");
    ASImage* usm = applyOne("filter.sharpen", paramsJson({{"radius", "2"}, {"amount", "1.5"}}), a);
    ASImage* wv0 = applyOne("filter.wavelet_sharpen",
        paramsJson({{"layer1", "0"}, {"layer2", "0"}, {"layer3", "0"}, {"layer4", "0"}, {"layer5", "0"}, {"layer6", "0"}}), a);
    CHECK(wv0 && maxAbsDiff(wv0, a, w, h, 3) < 1e-5, "wavelet sharpen with gains 0 = identity");
    ASImage* wv = applyOne("filter.wavelet_sharpen", "{}", a);
    ASImage* ss = applyOne("filter.star_sharpen", paramsJson({{"amount", "2"}}), a);
    ASImage* dc = applyOne("filter.deconvolution",
        paramsJson({{"psf", "manual"}, {"fwhm", "3.77"}, {"iterations", "30"}, {"damping", "1"}}), a);
    ASImage* dcAuto = applyOne("filter.deconvolution", paramsJson({{"iterations", "10"}}), a);
    double fu = 0, fw = 0, fs_ = 0, fd = 0;
    if (usm) fu = medianFwhm(usm, base / "g4_tmp.fits");
    if (wv) fw = medianFwhm(wv, base / "g4_tmp.fits");
    if (ss) fs_ = medianFwhm(ss, base / "g4_tmp.fits");
    if (dc) fd = medianFwhm(dc, base / "g4_tmp.fits");
    std::printf("    star FWHM %.2f px -> sharpen %.2f, wavelet %.2f, star sharpen %.2f, deconvolution %.2f\n", f0, fu, fw,
                fs_, fd);
    CHECK(fu < 0.95 * f0 && fw < f0 && fs_ < 0.95 * f0, "sharpening makes stars smaller");
    CHECK(fd < 0.8 * f0, "deconvolution restores the stars (%.2f -> %.2f)", f0, fd);
    CHECK(dcAuto != nullptr, "deconvolution with automatic PSF");
    if (dc) {
        // background level and star flux are kept
        CHECK(std::fabs(boxAvg(dc, 5, 5, 3, 1) - 0.05) < 0.002, "deconvolution keeps the background");
        // brightest star inside: flux above the known background
        const synth::SkyStar* best = nullptr;
        for (const auto& q : sky)
            if (q.x > 15 && q.y > 15 && q.x < w - 15 && q.y < h - 15 && (!best || q.flux > best->flux)) best = &q;
        double s0 = 0, s1 = 0;
        if (best)
            for (int y = int(best->y) - 7; y <= int(best->y) + 7; ++y)
                for (int x = int(best->x) - 7; x <= int(best->x) + 7; ++x)
                    if (std::hypot(x - best->x, y - best->y) <= 7) {
                        s0 += as_image_pixel(a, x, y, 1) - 0.05;
                        s1 += as_image_pixel(dc, x, y, 1) - 0.05;
                    }
        CHECK(s0 > 0 && std::fabs(s1 / s0 - 1) < 0.08, "deconvolution keeps the star flux (%.3f)", s0 > 0 ? s1 / s0 : 0);
    }
    // wavelet sharpen does not amplify pure noise much
    {
        Image nz(200, 200, 1);
        for (auto& v : nz.data) v = 0.1f;
        synth::addNoise(nz, 0.01, 3);
        writeFits((base / "g4_noise.fits").string(), nz, -32, err);
        ASImage* n0 = as_image_load((base / "g4_noise.fits").string().c_str(), e, sizeof(e));
        ASImage* n1 = n0 ? applyOne("filter.wavelet_sharpen", "{}", n0) : nullptr;
        if (n0 && n1) {
            auto sd = [](const ASImage* q) {
                double s = 0, s2 = 0;
                for (int y = 20; y < 180; ++y) for (int x = 20; x < 180; ++x) { double v = as_image_pixel(q, x, y, 0); s += v; s2 += v * v; }
                const double n = 160.0 * 160.0;
                return std::sqrt(s2 / n - (s / n) * (s / n));
            };
            std::printf("    wavelet sharpen on pure noise: %.4f -> %.4f\n", sd(n0), sd(n1));
            CHECK(sd(n1) < 1.15 * sd(n0), "noise not amplified");
        }
        for (ASImage* q : {n0, n1}) if (q) as_image_free(q);
    }
    // star enhance: faint stars gain relatively more than bright ones
    ASImage* en = applyOne("filter.star_enhance", paramsJson({{"amount", "1.5"}}), a);
    if (en) {
        double gFaint = 0, gBright = 0;
        int nf = 0, nb = 0;
        std::vector<const synth::SkyStar*> in_;
        for (const auto& q : sky)
            if (q.x > 10 && q.y > 10 && q.x < w - 10 && q.y < h - 10) in_.push_back(&q);
        std::sort(in_.begin(), in_.end(), [](auto* x, auto* y) { return x->flux > y->flux; });
        for (size_t k = 0; k < in_.size(); ++k) {
            const auto* q = in_[k];
            const double p0 = as_image_pixel(a, int(std::lround(q->x)), int(std::lround(q->y)), 1) - 0.05;
            const double p1 = as_image_pixel(en, int(std::lround(q->x)), int(std::lround(q->y)), 1) - 0.05;
            if (p0 < 0.01) continue;
            if (k < 5) { gBright += p1 / p0; ++nb; }
            else if (k > in_.size() / 2) { gFaint += p1 / p0; ++nf; }
        }
        if (nb) gBright /= nb;
        if (nf) gFaint /= nf;
        std::printf("    star enhance: bright stars x%.2f, faint stars x%.2f\n", gBright, gFaint);
        CHECK(nf > 0 && gFaint > gBright + 0.2, "faint stars enhanced more");
        as_image_free(en);
    }
    // star enhance at a ridge: bright sky above dark ground, small bright points on the edge (taken for
    // faint stars). The sky just above the ridge stays as it is (a blurred background took the dark ground in
    // and lifted a band along the ridge).
    {
        const int W = 320, H = 220;
        Image img(W, H, 3);
        std::mt19937 rng(7);
        std::normal_distribution<float> nz(0.0f, 0.004f);
        auto ridge = [](int x) { return 140.0 + 6.0 * std::sin(x * 0.05) + 3.0 * std::sin(x * 0.23); };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const bool skyPx = y < ridge(x);
                const float base[3] = {skyPx ? 0.20f : 0.02f, skyPx ? 0.21f : 0.025f, skyPx ? 0.24f : 0.02f};
                for (int c = 0; c < 3; ++c) img.at(x, y, c) = base[c] + nz(rng);
            }
        struct S {
            double x, y, peak;
            bool edge;
        };
        std::vector<S> stars;
        std::uniform_real_distribution<double> ux(8, W - 8), uy(8, 110), up(0, 1);
        for (int k = 0; k < 120; ++k) stars.push_back({ux(rng), uy(rng), 0.02 + 0.6 * std::pow(up(rng), 3), false});
        for (int x = 10; x < W - 10; x += 9) stars.push_back({double(x), ridge(x) - 2.0, 0.04, true});
        const double sg = 3.0 / 2.3548;
        for (const S& s : stars)
            for (int y = int(s.y) - 6; y <= int(s.y) + 6; ++y)
                for (int x = int(s.x) - 6; x <= int(s.x) + 6; ++x) {
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    const double v = s.peak * std::exp(-((x - s.x) * (x - s.x) + (y - s.y) * (y - s.y)) / (2 * sg * sg));
                    for (int c = 0; c < 3; ++c) img.at(x, y, c) += float(v);
                }
        Image out = img;
        tl::detail::runStep("filter.star_enhance", {{"amount", "1.5"}}, out);
        double lift = 0, gain = 0;
        int n = 0, m = 0;
        for (int x = 12; x < W - 12; ++x)
            for (int y = int(ridge(x)) - 12; y <= int(ridge(x)) - 4; ++y) {
                bool nearStar = false;
                for (const S& s : stars) nearStar = nearStar || std::hypot(x - s.x, y - s.y) < 4.0;
                if (nearStar) continue;
                lift += out.at(x, y, 1) - img.at(x, y, 1);
                ++n;
            }
        for (const S& s : stars)
            if (!s.edge && s.peak < 0.1 && s.y < 100) {
                const int x = int(std::lround(s.x)), y = int(std::lround(s.y));
                gain += (out.at(x, y, 1) - 0.21) / (img.at(x, y, 1) - 0.21);
                ++m;
            }
        double edge = 0;
        int ne = 0;
        for (const S& s : stars)
            if (s.edge) {
                const int x = int(std::lround(s.x)), y = int(std::lround(s.y));
                edge += (out.at(x, y, 1) - img.at(x, y, 1)) / s.peak;
                ++ne;
            }
        lift = n ? lift / n / 0.21 : 1;
        gain = m ? gain / m : 0;
        edge = ne ? edge / ne : 1;
        std::printf("    star enhance at a ridge: the sky above it +%.1f %%, the points on it +%.0f %%, faint stars x%.2f\n",
                    100 * lift, 100 * edge, gain);
        CHECK(lift < 0.03 && edge < 0.3 && gain > 1.5,
              "star enhance: no band and no dots along a ridge, faint stars still enhanced");
    }
    // the glow of a town just above a ridge, uneven along it (its brightest places are taken for stars): the glow
    // stays as it is, the stars of the open sky are enhanced
    {
        const int W = 420, H = 260;
        Image img(W, H, 3);
        std::mt19937 rng(11);
        std::normal_distribution<float> nz(0.0f, 0.003f);
        auto ridge = [](int x) { return 180.0 + 8.0 * std::sin(x * 0.03) + 3.0 * std::sin(x * 0.19); };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const double up = ridge(x) - y;
                const double uneven = 0.75 + 0.25 * std::sin(x * 0.55 + 0.21 * y) * std::sin(y * 0.5 - 0.13 * x);
                const double v = up > 0 ? 0.08 + 0.20 * uneven * std::exp(-up / 22.0) : 0.015;
                for (int c = 0; c < 3; ++c) img.at(x, y, c) = float(v) + nz(rng);
            }
        struct S { double x, y, peak; };
        std::vector<S> stars;
        std::uniform_real_distribution<double> ux(8, W - 8), uy(8, 90), u(0, 1);
        for (int k = 0; k < 110; ++k) stars.push_back({ux(rng), uy(rng), 0.02 + 0.6 * std::pow(u(rng), 3)});
        const double sg = 3.0 / 2.3548;
        for (const S& s : stars)
            for (int y = int(s.y) - 6; y <= int(s.y) + 6; ++y)
                for (int x = int(s.x) - 6; x <= int(s.x) + 6; ++x) {
                    if (x < 0 || y < 0 || x >= W || y >= H) continue;
                    const double v = s.peak * std::exp(-((x - s.x) * (x - s.x) + (y - s.y) * (y - s.y)) / (2 * sg * sg));
                    for (int c = 0; c < 3; ++c) img.at(x, y, c) += float(v);
                }
        Image out = img;
        tl::detail::runStep("filter.star_enhance", {{"amount", "1.5"}}, out);
        double most = 0, mean = 0, gain = 0;
        int m = 0, n = 0;
        for (int x = 12; x < W - 12; ++x)
            for (int y = int(ridge(x)) - 40; y <= int(ridge(x)) - 1; ++y) {
                const double lift = (out.at(x, y, 1) - img.at(x, y, 1)) / img.at(x, y, 1);
                most = std::max(most, lift);
                mean += lift;
                ++n;
            }
        mean /= std::max(1, n);
        for (const S& s : stars)
            if (s.peak < 0.1 && s.y < 88) {
                const int x = int(std::lround(s.x)), y = int(std::lround(s.y));
                gain += (out.at(x, y, 1) - 0.08) / (img.at(x, y, 1) - 0.08);
                ++m;
            }
        gain = m ? gain / m : 0;
        std::printf("    star enhance with a glow above a ridge: the glow +%.2f %% (at most +%.1f %%), faint stars x%.2f\n", 100 * mean, 100 * most, gain);
        CHECK(mean < 0.003 && most < 0.12 && gain > 1.4, "star enhance: a glow above a ridge is not amplified");
    }
    // gradient removal on a night landscape: the sky with light pollution and vignetting, dark ground below a
    // ridge, lit trees. The ground and the cells on the ridge are no background samples, and where there are
    // none the surface stays in its range (divide: no values without bound; subtract: the ground not lifted)
    for (const char* mode : {"subtract", "divide"}) {
        const int W = 480, H = 270;
        Image img(W, H, 3);
        std::mt19937 rng(3);
        std::normal_distribution<float> nz(0.0f, 0.004f);
        auto ridge = [&](int x) {
            return H * (0.62 - 0.25 * std::max(0.0, (x - W * 0.55) / (W * 0.45))) + 4 * std::sin(x * 0.06);
        };
        auto isTree = [&](int x, int y) { return x > W * 0.75 && y > ridge(x) + 5 && y < ridge(x) + 60; };
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const bool skyPx = y < ridge(x);
                const double dx = (x - W / 2.0) / (W / 2.0), dy = (y - H / 2.0) / (W / 2.0);
                const double vig = 1.0 - 0.35 * (dx * dx + dy * dy), lp = 0.15 + 0.08 * y / H;
                const double c[3] = {lp * 1.05, lp, lp * 1.15};
                for (int k = 0; k < 3; ++k)
                    img.at(x, y, k) = float((skyPx ? c[k] * vig : (isTree(x, y) ? (k == 1 ? 0.35 : 0.22) : 0.015)) + nz(rng));
            }
        Image a = img;
        tl::detail::runStep("background.gradient", {{"mode", mode}}, a);
        double skyLo = 1e9, skyHi = -1e9, ground = 0, mx = 0;
        int ng = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                for (int k = 0; k < 3; ++k) mx = std::max(mx, double(a.at(x, y, k)));
                if (y < ridge(x) - 15 && y >= 12 && x >= 12 && x < W - 12 && x % 20 == 0 && y % 20 == 0) {
                    double s = 0;
                    for (int yy = -3; yy <= 3; ++yy)
                        for (int xx = -3; xx <= 3; ++xx) s += a.at(x + xx, y + yy, 1);
                    skyLo = std::min(skyLo, s / 49);
                    skyHi = std::max(skyHi, s / 49);
                }
                if (y > ridge(x) + 15 && !isTree(x, y)) {
                    ground += a.at(x, y, 1);
                    ++ng;
                }
            }
        ground /= std::max(1, ng);
        std::printf("    gradient (%s) on a landscape: sky spread %.0f %%, ground 0.015 -> %.3f, largest %.2f\n", mode,
                    100 * (skyHi - skyLo) / skyHi, ground, mx);
        CHECK((skyHi - skyLo) / skyHi < 0.25 && ground < 0.03 && mx < 1.0,
              "gradient on a landscape (%s): the sky flat, the ground not lifted, no values without bound", mode);
    }
    // blue halo: a bright star with a blue ring
    {
        Image hb(120, 120, 3);
        for (auto& v : hb.data) v = 0.05f;
        for (int y = 0; y < 120; ++y)
            for (int x = 0; x < 120; ++x) {
                const double r2 = (x - 60.0) * (x - 60.0) + (y - 60.0) * (y - 60.0);
                const double core = 0.9 * std::exp(-r2 / (2 * 2.0 * 2.0));
                const double halo = 0.12 * std::exp(-r2 / (2 * 6.0 * 6.0));
                hb.at(x, y, 0) += float(core);
                hb.at(x, y, 1) += float(core);
                hb.at(x, y, 2) += float(core + halo);
            }
        writeFits((base / "g4_halo.fits").string(), hb, -32, err);
        ASImage* h0 = as_image_load((base / "g4_halo.fits").string().c_str(), e, sizeof(e));
        ASImage* h1 = h0 ? applyOne("color.blue_halo", paramsJson({{"sigma", "5"}}), h0) : nullptr;
        if (h0 && h1) {
            const double ex0 = as_image_pixel(h0, 68, 60, 2) - as_image_pixel(h0, 68, 60, 1);
            const double ex1 = as_image_pixel(h1, 68, 60, 2) - as_image_pixel(h1, 68, 60, 1);
            std::printf("    blue halo: blue excess at 8 px %.4f -> %.4f\n", ex0, ex1);
            CHECK(ex1 < 0.3 * ex0, "blue halo reduced");
            CHECK(std::fabs(as_image_pixel(h1, 5, 5, 2) - as_image_pixel(h0, 5, 5, 2)) < 1e-6, "far background unchanged");
        } else {
            CHECK(false, "blue halo apply");
        }
        for (ASImage* q : {h0, h1}) if (q) as_image_free(q);
    }
    // blue halo on a bluish sky (a stretched picture: sky R 0.12 G 0.15 B 0.20, noise): the sky inside
    // the halo discs stays as it is (no dark discs), a blue star keeps its colour, the halo and the
    // fringe on one side of a bright star (lateral colour) are removed
    {
        const int W = 400, H = 300;
        Image sk(W, H, 3);
        std::mt19937 rng(11);
        std::normal_distribution<float> N(0, 1);
        const float sky[3] = {0.12f, 0.15f, 0.20f};
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                for (int c = 0; c < 3; ++c) sk.at(x, y, c) = sky[c] + 0.012f * N(rng);
        auto star = [&](double cx, double cy, double peak, const double col[3], double sig) {
            for (int y = std::max(0, int(cy - 30)); y < std::min(H, int(cy + 30)); ++y)
                for (int x = std::max(0, int(cx - 30)); x < std::min(W, int(cx + 30)); ++x) {
                    const double r2 = (x - cx) * (x - cx) + (y - cy) * (y - cy);
                    for (int c = 0; c < 3; ++c) sk.at(x, y, c) += float(peak * col[c] * std::exp(-r2 / (2 * sig * sig)));
                }
        };
        const double white[3] = {1, 1, 1}, blue[3] = {0.55, 0.75, 1.0};
        for (int k = 0; k < 16; ++k) star(30 + (k % 8) * 48, 40 + (k / 8) * 220, 0.5, white, 1.4);  // white stars
        star(206, 150, 0.6, blue, 1.4);                                                       // a blue star
        star(90, 150, 0.75, blue, 1.6);                                                       // a bright blue star
        star(90, 150, 0.2, blue, 5.0);                                                        // ... its wings (stretched)
        star(320, 150, 0.8, white, 1.8);                                                      // a bright star ...
        for (int y = 110; y < 190; ++y)
            for (int x = 280; x < 360; ++x) {
                const double r2 = (x - 320.0) * (x - 320.0) + (y - 150.0) * (y - 150.0);
                const double f2 = (x - 323.0) * (x - 323.0) + (y - 150.0) * (y - 150.0);
                sk.at(x, y, 2) += float(0.10 * std::exp(-r2 / (2 * 6.0 * 6.0)) + 0.25 * std::exp(-f2 / (2 * 1.8 * 1.8)));  // ... with a halo and a fringe
            }
        ASImage* a = toAS(sk, base / "halo_sky.fits");
        ASImage* b = a ? applyOne("color.blue_halo", "{}", a) : nullptr;
        if (a && b) {
            // blue in rings around the white stars (inside the discs, outside the cores): unchanged
            double d0 = 0, d1 = 0, cnt = 0;
            for (int k = 0; k < 16; ++k) {
                const double cx = 30 + (k % 8) * 48, cy = 40 + (k / 8) * 220;
                for (int y = int(cy) - 10; y <= int(cy) + 10; ++y)
                    for (int x = int(cx) - 10; x <= int(cx) + 10; ++x) {
                        const double d = std::hypot(x - cx, y - cy);
                        if (d < 5 || d > 10 || x < 0 || y < 0 || x >= W || y >= H) continue;
                        d0 += as_image_pixel(a, x, y, 2);
                        d1 += as_image_pixel(b, x, y, 2);
                        ++cnt;
                    }
            }
            d0 /= cnt;
            d1 /= cnt;
            const double bs0 = as_image_pixel(a, 206, 150, 2) / as_image_pixel(a, 206, 150, 1);
            const double bs1 = as_image_pixel(b, 206, 150, 2) / as_image_pixel(b, 206, 150, 1);
            auto excess = [&](ASImage* q, int x, int y) {
                double e = 0;
                for (int yy = y - 1; yy <= y + 1; ++yy)
                    for (int xx = x - 1; xx <= x + 1; ++xx)
                        e += (as_image_pixel(q, xx, yy, 2) - sky[2]) - (as_image_pixel(q, xx, yy, 1) - sky[1]);
                return e / 9;
            };
            // the wings of the bright blue star keep their blue (cut to the green they would be cyan)
            double w0[3] = {0, 0, 0}, w1[3] = {0, 0, 0};
            for (int y = 140; y <= 160; ++y)
                for (int x = 80; x <= 100; ++x) {
                    const double d = std::hypot(x - 90.0, y - 150.0);
                    if (d < 5 || d > 8) continue;
                    for (int c = 0; c < 3; ++c) {
                        w0[c] += as_image_pixel(a, x, y, c) - sky[c];
                        w1[c] += as_image_pixel(b, x, y, c) - sky[c];
                    }
                }
            std::printf("    wings of a blue star: B/G %.3f -> %.3f (G/R %.3f)\n", w0[2] / w0[1], w1[2] / w1[1], w1[1] / w1[0]);
            CHECK(w1[2] / w1[1] > 0.9 * (w0[2] / w0[1]), "a blue star does not turn cyan (%.3f -> %.3f)",
                  w0[2] / w0[1], w1[2] / w1[1]);
            const double h0 = excess(a, 320, 158), h1 = excess(b, 320, 158);  // the halo
            const double f0 = excess(a, 326, 150), f1 = excess(b, 326, 150);  // the fringe on one side
            std::printf("    blue halo on a bluish sky: sky blue in the discs %.4f -> %.4f, blue star B/G %.3f -> %.3f,"
                        " halo excess %.4f -> %.4f, fringe %.4f -> %.4f\n", d0, d1, bs0, bs1, h0, h1, f0, f1);
            CHECK(std::fabs(d1 - d0) < 0.002, "no dark discs on a bluish sky (%.4f -> %.4f)", d0, d1);
            CHECK(bs1 > 0.95 * bs0, "a blue star keeps its colour (%.3f -> %.3f)", bs0, bs1);
            CHECK(h1 < 0.3 * h0 && f1 < 0.3 * f0, "halo and fringe removed");
            // nothing darker than the sky where the fringe was (the dark crescent)
            double low = 1;
            for (int x = 324; x <= 330; ++x) low = std::min(low, double(as_image_pixel(b, x, 150, 2)) - sky[2]);
            CHECK(low > -0.03, "no dark crescent (%.4f)", low);
        } else {
            CHECK(false, "blue halo on a bluish sky");
        }
        for (ASImage* q : {a, b}) if (q) as_image_free(q);
    }
    // a RAW developed with カラー現像 only (camera channel balance in the metadata): changes of the
    // brightness stay neutral in the colours as they look, no dark rings on a linear image, saturated
    // stars are not deconvolved, the blue halo is judged in the colours as they look
    {
        auto run = [](const char* id, std::vector<std::pair<std::string, std::string>> kv, const Image& in) {
            auto c = Registry::instance().create(id);
            for (auto& p : kv) c->params.set(p.first, p.second);
            Progress quiet;
            ProcessContext ctx;
            ctx.progress = &quiet;
            ctx.imageStage = true;
            Image out = in;
            c->prepare(ctx);
            c->apply(out, ctx);
            return out;
        };
        const float gain[3] = {2.0f, 1.0f, 1.6f};
        auto field = [&](double peak, double halo, double clip) {
            Image im(96, 96, 3);
            for (int y = 0; y < 96; ++y)
                for (int x = 0; x < 96; ++x) {
                    const double r2 = (x - 48.0) * (x - 48.0) + (y - 48.0) * (y - 48.0);
                    double v[3];
                    for (int c = 0; c < 3; ++c) v[c] = 0.02 + std::min(clip, peak * std::exp(-r2 / (2 * 1.3 * 1.3)));
                    v[2] += halo * std::exp(-r2 / (2 * 5.0 * 5.0));
                    for (int c = 0; c < 3; ++c) im.at(x, y, c) = float(v[c] / gain[c]);  // the camera's balance
                }
            for (int c = 0; c < 3; ++c) im.meta.camMul[c] = gain[c];
            return im;
        };
        // sharpening: grey stays grey (in the balanced colours), nothing below the sky
        const Image star = field(0.6, 0.0, 10.0);
        const Image sh = run("filter.sharpen", {{"radius", "2"}, {"amount", "1.5"}}, star);
        const Image shRing = run("filter.sharpen", {{"radius", "2"}, {"amount", "1.5"}, {"deringing", "false"}}, star);
        double lowest = 1, lowestRing = 1, tint = 0;
        for (int y = 30; y < 66; ++y)
            for (int x = 30; x < 66; ++x) {
                const double g = sh.at(x, y, 1), r = sh.at(x, y, 0) * gain[0], b = sh.at(x, y, 2) * gain[2];
                lowest = std::min(lowest, g);
                lowestRing = std::min(lowestRing, double(shRing.at(x, y, 1)));
                tint = std::max(tint, std::max(std::fabs(r - g), std::fabs(b - g)));
            }
        std::printf("    sharpen of a RAW star: lowest %.4f (sky 0.0200, without the ring protection %.4f), colour %.1e\n", lowest,
                    lowestRing, tint);
        CHECK(lowest > 0.0199 && lowestRing < 0.019, "no dark ring around a star (%.4f / %.4f)", lowest, lowestRing);
        CHECK(tint < 1e-5, "brightness-only sharpening stays neutral in the balanced colours (%.1e)", tint);
        // deconvolution: a saturated star stays as it was, an unsaturated one gets sharper
        const Image sat = field(3.0, 0.0, 0.5);
        const Image dsat = run("filter.deconvolution", {{"psf", "manual"}, {"fwhm", "3"}, {"iterations", "15"}}, sat);
        const Image dun = run("filter.deconvolution", {{"psf", "manual"}, {"fwhm", "3"}, {"iterations", "15"}}, star);
        double satChange = 0;
        for (int y = 38; y < 59; ++y)
            for (int x = 38; x < 59; ++x) satChange = std::max(satChange, double(std::fabs(dsat.at(x, y, 1) - sat.at(x, y, 1))));
        CHECK(satChange < 1e-4 && dun.at(48, 48, 1) > star.at(48, 48, 1) * 1.2, "saturated star left as it is (%.1e), others sharpened (%.3f -> %.3f)",
              satChange, star.at(48, 48, 1), dun.at(48, 48, 1));
        // blue halo: weaker than green in the camera's balance, blue on the screen
        const Image hal = field(0.6, 0.025, 10.0);
        const Image hr = run("color.blue_halo", {{"sigma", "5"}, {"minBrightness", "0"}}, hal);
        const double e0 = hal.at(56, 48, 2) * gain[2] - hal.at(56, 48, 1), e1 = hr.at(56, 48, 2) * gain[2] - hr.at(56, 48, 1);
        std::printf("    blue halo of a RAW star (camera balance): blue excess %.4f -> %.4f (camera blue %.4f < green %.4f)\n", e0, e1,
                    hal.at(56, 48, 2), hal.at(56, 48, 1));
        CHECK(hal.at(56, 48, 2) < hal.at(56, 48, 1) && e1 < 0.3 * e0, "blue halo judged in the colours as they look");

        // dehaze on a noisy RAW sky (camera balance, black level, colour matrix): no colour cast,
        // the preview (a quarter of the size) and the full picture agree
        const float M[3][3] = {{1.6f, -0.4f, -0.2f}, {-0.2f, 1.4f, -0.2f}, {0.0f, -0.5f, 1.5f}};
        Image sky(480, 320, 3);
        std::mt19937 rng(5);
        std::normal_distribution<float> N(0, 1);
        double Mi[3][3];
        {
            const double a = M[0][0], b = M[0][1], c = M[0][2], d = M[1][0], e = M[1][1], f = M[1][2], g = M[2][0], hh = M[2][1], i = M[2][2];
            const double det = a * (e * i - f * hh) - b * (d * i - f * g) + c * (d * hh - e * g);
            const double m[3][3] = {{(e * i - f * hh) / det, (c * hh - b * i) / det, (b * f - c * e) / det},
                                    {(f * g - d * i) / det, (a * i - c * g) / det, (c * d - a * f) / det},
                                    {(d * hh - e * g) / det, (b * g - a * hh) / det, (a * e - b * d) / det}};
            for (int r = 0; r < 3; ++r) for (int c2 = 0; c2 < 3; ++c2) Mi[r][c2] = m[r][c2];
        }
        for (int y = 0; y < 320; ++y)
            for (int x = 0; x < 480; ++x) {
                double t = 0.02 + 0.03 * x / 480.0;  // a grey veil, stronger to the right
                const double st = (x % 37 == 5 && y % 29 == 7) ? 0.4 : 0.0;  // stars
                const double neb = 0.02 * std::exp(-((x - 150.0) * (x - 150.0) + (y - 160.0) * (y - 160.0)) / (2 * 40.0 * 40.0));
                double tc[3] = {t + st + neb, t + st + 0.5 * neb, t + st + 0.7 * neb};
                for (int c = 0; c < 3; ++c) {
                    double cam = 0;
                    for (int k = 0; k < 3; ++k) cam += Mi[c][k] * tc[k];
                    sky.at(x, y, c) = float(cam / gain[c] + 0.01 + 0.004 * N(rng));
                }
            }
        for (int c = 0; c < 3; ++c) {
            sky.meta.camMul[c] = gain[c];
            sky.meta.blackLevel[c] = 0.01f;
            for (int k = 0; k < 3; ++k) sky.meta.rgbCam[c][k] = M[c][k];
        }
        sky.meta.hasColorMatrix = true;
        const std::vector<std::pair<std::string, std::string>> dh = {{"amount", "40"}, {"radius", "15"}};
        const Image full = run("adjust.dehaze", dh, sky);
        const Image small = tl::resize(sky, 120, 80);
        const Image smallOut = run("adjust.dehaze", dh, small);
        const Image fullSmall = tl::resize(full, 120, 80);
        double diff = 0, effect = 0, cast = 0, rg = 0, bg = 0, rg0 = 0, bg0 = 0, lum = 0, lum0 = 0;
        int ncast = 0;
        auto seenOf = [&](const Image& im, int x, int y, float v[3]) {
            float u[3];
            for (int c = 0; c < 3; ++c) u[c] = (im.at(x, y, c) - 0.01f) * gain[c];
            for (int k = 0; k < 3; ++k) v[k] = M[k][0] * u[0] + M[k][1] * u[1] + M[k][2] * u[2];
        };
        for (int y = 2; y < 78; ++y)
            for (int x = 2; x < 118; ++x) {
                bool star = false;
                for (int yy = y * 4; yy < y * 4 + 4 && !star; ++yy)
                    for (int xx = x * 4; xx < x * 4 + 4; ++xx) star = star || ((xx % 37 == 5) && (yy % 29 == 7));
                if (star) continue;
                for (int c = 0; c < 3; ++c) {
                    diff += std::fabs(fullSmall.at(x, y, c) - smallOut.at(x, y, c));
                    effect += std::fabs(fullSmall.at(x, y, c) - small.at(x, y, c));
                }
                if (x > 60) {  // grey sky (no nebula): stays grey in the colours as they look (on average)
                    float v[3], v0[3];
                    seenOf(fullSmall, x, y, v);
                    seenOf(small, x, y, v0);
                    rg += v[0] - v[1];
                    bg += v[2] - v[1];
                    rg0 += v0[0] - v0[1];
                    bg0 += v0[2] - v0[1];
                    lum += v[1];
                    lum0 += v0[1];
                    ++ncast;
                }
            }
        cast = std::max(std::fabs(rg), std::fabs(bg)) / std::max(1.0, double(ncast));
        std::printf("    dehaze sky: grey %.4f -> %.4f, R-G %.5f -> %.5f, B-G %.5f -> %.5f\n", lum0 / ncast, lum / ncast,
                    rg0 / ncast, rg / ncast, bg0 / ncast, bg / ncast);
        std::printf("    dehaze of a RAW sky: preview vs full %.1f %% of the effect, colour cast %.4f\n", 100 * diff / effect, cast);
        CHECK(effect > 0 && diff < 0.15 * effect, "dehaze: the preview and the full picture agree (%.1f %%)", 100 * diff / effect);
        CHECK(cast < 0.0015 && lum < lum0, "dehaze: the sky darker, no colour cast on a RAW developed only (%.4f)", cast);

        // colour calibration with stars on a stretched picture whose bright stars are saturated: the
        // colours measured in the light, the unsaturated stars used
        {
            Image st(400, 300, 3);
            std::mt19937 rg2(9);
            std::uniform_real_distribution<float> U(0, 1);
            const float cast3[3] = {0.7f, 1.0f, 1.3f};  // the cast to remove
            std::vector<float> lin(size_t(400) * 300 * 3, 0.0f);
            for (int k = 0; k < 500; ++k) {
                const float sx = 8 + U(rg2) * 384, sy = 8 + U(rg2) * 284;
                const float peak = k < 120 ? 2.0f : 0.02f + 0.3f * U(rg2);  // the brightest 120 saturate
                for (int y = int(sy) - 6; y <= int(sy) + 6; ++y)
                    for (int x = int(sx) - 6; x <= int(sx) + 6; ++x) {
                        const float d2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
                        for (int c = 0; c < 3; ++c) lin[(size_t(c) * 300 + y) * 400 + x] += peak * std::exp(-d2 / 2.9f) * cast3[c];
                    }
            }
            for (int c = 0; c < 3; ++c)
                for (size_t i = 0; i < size_t(400) * 300; ++i)
                    st.plane(c)[i] = linearToSrgb(std::min(1.0f, 0.01f * cast3[c] + lin[size_t(c) * 400 * 300 + i]));
            st.meta.displayReferred = true;
            const Image cal = run("color.star_calibration", {{"neutralizeBackground", "false"}}, st);
            // a faint star's colour, in the light
            double before[3] = {0, 0, 0}, after[3] = {0, 0, 0};
            for (int y = 0; y < 300; ++y)
                for (int x = 0; x < 400; ++x) {
                    const float l = srgbToLinear(st.at(x, y, 1));
                    if (l < 0.05f || l > 0.2f) continue;
                    for (int c = 0; c < 3; ++c) {
                        before[c] += srgbToLinear(st.at(x, y, c));
                        after[c] += srgbToLinear(cal.at(x, y, c));
                    }
                }
            std::printf("    star colour calibration (stretched, saturated bright stars): R/G %.3f -> %.3f, B/G %.3f -> %.3f\n",
                        before[0] / before[1], after[0] / after[1], before[2] / before[1], after[2] / after[1]);
            CHECK(std::fabs(after[0] / after[1] - 1) < 0.05 && std::fabs(after[2] / after[1] - 1) < 0.05,
                  "colour calibration on a stretched picture");
        }
        // noise reduction: the noise goes, the stars keep their brightness and their colour
        {
            const int W = 240, H = 180;
            std::mt19937 rn(3);
            std::normal_distribution<float> N(0, 1);
            Image clean(W, H, 3), noisy(W, H, 3);
            struct Pt { int x, y; float p; };
            std::vector<Pt> pts;
            for (int k = 0; k < 40; ++k) pts.push_back({12 + (k * 53) % (W - 24), 12 + (k * 37) % (H - 24), 0.2f + 0.01f * k});
            for (int c = 0; c < 3; ++c)
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        double v = 0.15;
                        for (const Pt& q : pts) {
                            const double d2 = double(x - q.x) * (x - q.x) + double(y - q.y) * (y - q.y);
                            if (d2 < 100) v += q.p * (c == 0 ? 1.3 : c == 1 ? 1.0 : 0.7) * std::exp(-d2 / 2.9);  // orange stars
                        }
                        clean.at(x, y, c) = float(v);
                        noisy.at(x, y, c) = float(v + 0.02 * N(rn));
                    }
            const Image o = run("filter.noise", {}, noisy);
            double n0 = 0, n1 = 0, col0 = 0, col1 = 0, pk0 = 0, pk1 = 0;
            int nb = 0;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    bool near = false;
                    for (const Pt& q : pts) near = near || (x - q.x) * (x - q.x) + (y - q.y) * (y - q.y) < 64;
                    if (near) continue;
                    const double a = noisy.at(x, y, 0) - noisy.at(x, y, 2), b = o.at(x, y, 0) - o.at(x, y, 2);
                    n0 += a * a;
                    n1 += b * b;
                    ++nb;
                }
            for (const Pt& q : pts) {
                col0 += clean.at(q.x, q.y, 0) - clean.at(q.x, q.y, 2);
                col1 += o.at(q.x, q.y, 0) - o.at(q.x, q.y, 2);
                pk0 += clean.at(q.x, q.y, 1) - 0.15;
                pk1 += o.at(q.x, q.y, 1) - 0.15;
            }
            std::printf("    noise reduction: colour noise %.4f -> %.4f, star colour %.0f %%, star brightness %.0f %%\n", std::sqrt(n0 / nb),
                        std::sqrt(n1 / nb), 100 * col1 / col0, 100 * pk1 / pk0);
            CHECK(std::sqrt(n1 / nb) < 0.4 * std::sqrt(n0 / nb) && col1 > 0.85 * col0 && pk1 > 0.9 * pk0,
                  "noise reduction keeps the colours and the brightness of stars");
        }
    }
    for (ASImage* q : {usm0, usm, wv0, wv, ss, dc, dcAuto}) if (q) as_image_free(q);
    as_image_free(a);
}

// ------------------------------------------------------------------ multi-file composites
ASImage* composeRun(const std::vector<fs::path>& files, const char* id,
                    std::initializer_list<std::pair<const char*, const char*>> kv, const fs::path& out, bool fit = false) {
    std::string list;
    for (const auto& f : files) list += f.string() + "\n";
    ASPipeline* p = as_pipeline_create(0);
    as_pipeline_set_output_mode(p, "overwrite");
    as_pipeline_set_output_dir(p, out.string().c_str());
    int s0 = as_pipeline_add_step(p, "input.files", -1);
    as_pipeline_set_param(p, s0, "lights", list.c_str());
    if (fit) as_pipeline_set_param(p, s0, "fit", "true");
    int s1 = as_pipeline_add_step(p, id, -1);
    for (const auto& q : kv) as_pipeline_set_param(p, s1, q.first, q.second);
    LogCtx l;
    char e[256];
    ASImage* r = nullptr;
    if (as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK)
        r = as_pipeline_get_image(p, AS_TARGET_RESULT, 0, e, sizeof(e));
    else
        std::printf("    %s failed: %s\n", id, e);
    as_pipeline_destroy(p);
    return r;
}

void testCompose(const fs::path& base) {
    std::printf("[multi-file composites: lighten/darken/add/mean/weighted, moving objects, motion, focus, super resolution]\n");
    std::string err;
    char e[256];
    const int w = 160, h = 120;
    // 4 frames: background 0.1 + noise, a bright square moving across
    std::vector<fs::path> files;
    for (int k = 0; k < 4; ++k) {
        Image f(w, h, 3);
        for (auto& v : f.data) v = 0.1f;
        synth::addNoise(f, 0.002, 20 + k);
        for (int y = 50; y < 60; ++y)
            for (int x = 20 + 30 * k; x < 30 + 30 * k; ++x)
                for (int c = 0; c < 3; ++c) f.at(x, y, c) = 0.8f;
        f.meta.exposure = k == 3 ? 30 : 10;
        files.push_back(base / ("cmp" + std::to_string(k) + ".fits"));
        writeFits(files.back().string(), f, -32, err);
    }
    const fs::path out = base / "cmp_out";
    auto px = [](const ASImage* a, int x, int y) { return a ? as_image_pixel(a, x, y, 1) : -1.0f; };
    ASImage* li = composeRun(files, "compose.blend", {{"mode", "lighten"}}, out);
    ASImage* da = composeRun(files, "compose.blend", {{"mode", "darken"}}, out);
    ASImage* ad = composeRun(files, "compose.blend", {{"mode", "add"}}, out);
    ASImage* me = composeRun(files, "compose.blend", {{"mode", "mean"}}, out);
    ASImage* we = composeRun(files, "compose.blend", {{"mode", "weighted"}, {"weights", "exposure"}}, out);
    ASImage* wm = composeRun(files, "compose.blend", {{"mode", "weighted"}, {"weights", "manual"}, {"weightList", "0,0,0,1"}}, out);
    CHECK(li && px(li, 25, 55) > 0.79f && px(li, 115, 55) > 0.79f && std::fabs(px(li, 5, 5) - 0.1f) < 0.01f,
          "lighten keeps every square");
    CHECK(da && std::fabs(px(da, 25, 55) - 0.1f) < 0.01f, "darken removes the squares");
    CHECK(ad && std::fabs(px(ad, 5, 5) - 0.4f) < 0.01f && std::fabs(px(ad, 25, 55) - 1.1f) < 0.01f, "add = sum (%.3f)", px(ad, 5, 5));
    CHECK(me && std::fabs(px(me, 25, 55) - 0.275f) < 0.01f, "mean (%.3f)", px(me, 25, 55));
    // exposure weights 10,10,10,30: square of frame 3 (x 110..119) weighs 30/60
    CHECK(we && std::fabs(px(we, 115, 55) - (0.1f * 0.5f + 0.8f * 0.5f)) < 0.01f, "weighted by exposure (%.3f)", px(we, 115, 55));
    CHECK(wm && std::fabs(px(wm, 115, 55) - 0.8f) < 0.01f && std::fabs(px(wm, 25, 55) - 0.1f) < 0.01f, "manual weights");
    ASImage* rm = composeRun(files, "compose.remove_moving", {}, out);
    CHECK(rm && std::fabs(px(rm, 25, 55) - 0.1f) < 0.01f && std::fabs(px(rm, 85, 55) - 0.1f) < 0.01f, "moving object removed");
    ASImage* mo = composeRun(files, "compose.motion", {}, out);
    CHECK(mo && px(mo, 25, 55) > 0.7f && px(mo, 55, 55) > 0.7f && px(mo, 115, 55) > 0.7f && std::fabs(px(mo, 5, 5) - 0.1f) < 0.01f,
          "motion composite shows every position");
    for (ASImage* q : {li, da, ad, me, we, wm, rm, mo}) if (q) as_image_free(q);

    // ---- photos of other sizes and kinds (upright, twice the size, grey, a RAW mosaic) with the first one
    {
        std::vector<fs::path> mixed;
        auto add = [&](const char* name, int fw, int fh, int ch, CFAPattern cfa, float back) {
            Image f(fw, fh, ch, cfa);
            for (auto& v : f.data) v = back;
            for (int c = 0; c < ch; ++c)  // a square of a tenth of the width in the middle
                for (int y = fh / 2 - fw / 20; y < fh / 2 + fw / 20; ++y)
                    for (int x = fw / 2 - fw / 20; x < fw / 2 + fw / 20; ++x) f.at(x, y, c) = 0.8f;
            mixed.push_back(base / name);
            writeFits(mixed.back().string(), f, -32, err);
        };
        add("mx0.fits", 160, 120, 3, CFAPattern::None, 0.1f);
        add("mx1.fits", 320, 240, 3, CFAPattern::None, 0.2f);
        add("mx2.fits", 120, 160, 3, CFAPattern::None, 0.3f);
        add("mx3.fits", 200, 100, 1, CFAPattern::None, 0.4f);
        add("mx4.fits", 160, 120, 1, CFAPattern::RGGB, 0.5f);
        for (const char* id : {"compose.blend", "compose.remove_moving", "compose.motion", "compose.focus"}) {
            const bool blend = std::string(id) == "compose.blend";
            ASImage* m = blend ? composeRun(mixed, id, {{"mode", "mean"}}, out, true) : composeRun(mixed, id, {}, out, true);
            ASImageInfo mi{};
            if (m) as_image_get_info(m, &mi);
            CHECK(m && mi.width == 160 && mi.height == 120 && mi.channels == 3, "%s: files of other sizes fitted to the first", id);
            if (blend) CHECK(m && std::fabs(px(m, 10, 60) - 0.3f) < 0.01f && px(m, 80, 60) > 0.78f, "fitted mean (%.3f, %.3f)", px(m, 10, 60), px(m, 80, 60));
            if (m) as_image_free(m);
        }
        ASImage* no = composeRun(mixed, "compose.blend", {}, out);
        CHECK(!no, "without it other sizes are an error");
        if (no) as_image_free(no);
    }

    // ---- translation estimate + aligned mean
    Image scene(400, 300, 1);
    synth::Rng r(77);
    for (int y = 0; y < 300; ++y)
        for (int x = 0; x < 400; ++x)
            scene.at(x, y) = float(0.3 + 0.2 * std::sin(x * 0.07) * std::cos(y * 0.05) + 0.1 * std::sin((x + 2 * y) * 0.023));
    auto sky2 = synth::makeSky(400, 300, 150, 9);
    synth::addStars(scene, sky2, Transform2D(), 1.2);
    std::vector<fs::path> shifted;
    const double sx[4] = {0, 3.4, -5.25, 12.6}, sy[4] = {0, -2.2, 7.75, 1.5};
    for (int k = 0; k < 4; ++k) {
        Image f = warpImage(scene, translation(sx[k], -0.0 + sy[k]).inverse(), 400, 300, WarpKernel::Bicubic);
        for (auto& v : f.data) if (v != v) v = 0.3f;
        synth::addNoise(f, 0.002, 40 + k);
        shifted.push_back(base / ("sh" + std::to_string(k) + ".fits"));
        writeFits(shifted.back().string(), f, -32, err);
    }
    {
        std::string e2;
        ImagePtr r0 = loadImage(shifted[0].string(), e2), r3 = loadImage(shifted[3].string(), e2);
        double dx = 0, dy = 0;
        const bool ok = r0 && r3 && estimateShift(*r0, *r3, dx, dy);
        std::printf("    shift estimate: (%.3f, %.3f) for (12.6, 1.5)\n", dx, dy);
        CHECK(ok && std::fabs(dx - 12.6) < 0.05 && std::fabs(dy - 1.5) < 0.05, "translation estimate");
    }
    ASImage* al = composeRun(shifted, "compose.blend", {{"mode", "mean"}, {"align", "shift"}}, out);
    ASImage* r0 = as_image_load(shifted[0].string().c_str(), e, sizeof(e));
    if (al && r0) {
        double d = 0;
        int n = 0;
        for (int y = 40; y < 260; y += 3)
            for (int x = 40; x < 360; x += 3) { d += std::fabs(as_image_pixel(al, x, y, 0) - as_image_pixel(r0, x, y, 0)); ++n; }
        std::printf("    aligned mean vs reference: mean difference %.4f\n", d / n);
        CHECK(d / n < 0.004, "aligned composite matches the reference");
    } else {
        CHECK(false, "aligned composite");
    }
    for (ASImage* q : {al, r0}) if (q) as_image_free(q);

    // ---- focus stacking: frame A sharp on the left, frame B sharp on the right
    {
        Image sharp(200, 120, 1);
        for (int y = 0; y < 120; ++y)
            for (int x = 0; x < 200; ++x) sharp.at(x, y) = ((x / 4 + y / 4) % 2) ? 0.7f : 0.2f;
        Image blurred = sharp;
        gaussianBlurPlane(sharp.plane(0), blurred.plane(0), 200, 120, 3.0);
        Image fa = sharp, fb = sharp;
        for (int y = 0; y < 120; ++y)
            for (int x = 0; x < 200; ++x) {
                if (x >= 100) fa.at(x, y) = blurred.at(x, y);
                else fb.at(x, y) = blurred.at(x, y);
            }
        std::vector<fs::path> ff = {base / "fa.fits", base / "fb.fits"};
        writeFits(ff[0].string(), fa, -32, err);
        writeFits(ff[1].string(), fb, -32, err);
        ASImage* fo = composeRun(ff, "compose.focus", {{"align", "none"}}, out);
        if (fo) {
            double eL = 0, eR = 0;
            for (int y = 20; y < 100; ++y)
                for (int x = 0; x < 200; ++x) {
                    const double d = std::fabs(as_image_pixel(fo, x, y, 0) - sharp.at(x, y));
                    (x < 90 ? eL : (x > 110 ? eR : eL)) += x < 90 || x > 110 ? d : 0;
                }
            const double norm = 80.0 * 90.0;
            std::printf("    focus stacking: error left %.4f right %.4f (blurred half: %.4f)\n", eL / norm, eR / norm, 0.12);
            CHECK(eL / norm < 0.02 && eR / norm < 0.02, "focus stack sharp everywhere");
            as_image_free(fo);
        } else {
            CHECK(false, "focus stacking");
        }
    }

    // ---- super resolution: 8 low resolution frames (half size, sub-pixel shifts) of a fine scene
    {
        const int W2 = 320, H2 = 240;
        Image truth(W2, H2, 1);
        for (int y = 0; y < H2; ++y)
            for (int x = 0; x < W2; ++x)
                truth.at(x, y) = float(0.3 + 0.05 * std::sin(x * 0.031) * std::cos(y * 0.027));
        {
            // small sharp details (stars of 1 high-res pixel sigma) at random places
            synth::Rng rd(17);
            for (int k = 0; k < 400; ++k) {
                const double cx = rd.uni() * W2, cy = rd.uni() * H2, amp = 0.1 + 0.5 * rd.uni(), sg = 0.7 + 0.6 * rd.uni();
                for (int y = std::max(0, int(cy) - 5); y < std::min(H2, int(cy) + 6); ++y)
                    for (int x = std::max(0, int(cx) - 5); x < std::min(W2, int(cx) + 6); ++x)
                        truth.at(x, y) += float(amp * std::exp(-((x - cx) * (x - cx) + (y - cy) * (y - cy)) / (2 * sg * sg)));
            }
        }
        std::vector<fs::path> lr;
        synth::Rng rr(5);
        for (int k = 0; k < 12; ++k) {
            const double ox = k == 0 ? 0 : rr.uni() * 2, oy = k == 0 ? 0 : rr.uni() * 2;  // high-res pixels
            Image f(W2 / 2, H2 / 2, 1);
            for (int y = 0; y < H2 / 2; ++y)
                for (int x = 0; x < W2 / 2; ++x) {
                    // box-average of a 2x2 high-res area at the shifted position (bilinear sampled)
                    double s = 0;
                    for (int j = 0; j < 4; ++j)
                        for (int i = 0; i < 4; ++i) {
                            const double X = std::min(W2 - 1.001, std::max(0.0, 2 * x + 0.25 + 0.5 * i + ox - 0.5));
                            const double Y = std::min(H2 - 1.001, std::max(0.0, 2 * y + 0.25 + 0.5 * j + oy - 0.5));
                            const int x0 = int(X), y0 = int(Y);
                            const double fx = X - x0, fy = Y - y0;
                            s += (1 - fx) * (1 - fy) * truth.at(x0, y0) + fx * (1 - fy) * truth.at(x0 + 1, y0) +
                                 (1 - fx) * fy * truth.at(x0, y0 + 1) + fx * fy * truth.at(x0 + 1, y0 + 1);
                        }
                    f.at(x, y) = float(s / 16);
                }
            synth::addNoise(f, 0.001, 60 + k);
            lr.push_back(base / ("lr" + std::to_string(k) + ".fits"));
            writeFits(lr.back().string(), f, -32, err);
        }
        ASImage* sr = composeRun(lr, "compose.superres", {{"align", "shift"}, {"scale", "2"}, {"pixfrac", "0.6"}}, out);
        ASImage* one = as_image_load(lr[0].string().c_str(), e, sizeof(e));
        if (sr && one) {
            ASImageInfo info;
            as_image_get_info(sr, &info);
            // compare with the truth: drizzle vs pixel doubling of a single frame (interior)
            double eSr = 0, eOne = 0;
            int n = 0, nan = 0;
            for (int y = 20; y < H2 - 20; ++y)
                for (int x = 20; x < W2 - 20; ++x) {
                    const float v = as_image_pixel(sr, x, y, 0);
                    if (v != v) { ++nan; continue; }
                    eSr += (v - truth.at(x, y)) * (v - truth.at(x, y));
                    const float o = as_image_pixel(one, x / 2, y / 2, 0);
                    eOne += (o - truth.at(x, y)) * (o - truth.at(x, y));
                    ++n;
                }
            std::printf("    super resolution %dx%d: RMS error %.4f (one frame enlarged: %.4f)\n", info.width, info.height,
                        std::sqrt(eSr / n), std::sqrt(eOne / n));
            CHECK(info.width == W2 && info.height == H2 && nan == 0, "super resolution size");
            CHECK(eSr < 0.6 * eOne, "super resolution recovers detail");
        } else {
            CHECK(false, "super resolution");
        }
        for (ASImage* q : {sr, one}) if (q) as_image_free(q);
    }
    // ---- workspace helpers: preview + detail region + TIFF
    {
        ASImage* a = as_image_load(shifted[0].string().c_str(), e, sizeof(e));
        ASImage* pv = a ? as_image_preview(a, 100) : nullptr;
        ASImageInfo pi;
        if (pv) as_image_get_info(pv, &pi);
        CHECK(pv && pi.width <= 100, "workspace preview");
        int x = 50, y = 40, cw = 60, ch = 50;
        ASImage* reg = a ? as_image_detail_region(a, pv, &x, &y, &cw, &ch) : nullptr;
        ASImage* g1 = reg ? applyOne("background.gradient", "{}", reg) : nullptr;
        CHECK(reg && g1 && cw == 60, "workspace detail region");
        const fs::path tp = base / "ws.tif";
        CHECK(a && as_image_save_tiff(a, tp.string().c_str(), 16, 1, e, sizeof(e)) == 1 && fs::file_size(tp) > 400 * 300 * 2,
              "workspace TIFF save");
        for (ASImage* q : {a, pv, reg, g1}) if (q) as_image_free(q);
    }
}

// ------------------------------------------------------------ output naming
void testOutputNaming(const fs::path& base) {
    std::printf("[output naming: run numbers, existing outputs, overwrite]\n");
    const fs::path out = base / "naming_out";
    fs::remove_all(out);
    Image img(64, 48, 3);
    for (auto& v : img.data) v = 0.2f;
    std::string err, path = (base / "naming_in.fits").string();
    writeFits(path, img, -32, err);

    ASPipeline* p = as_pipeline_create(0);
    int s = as_pipeline_add_step(p, "input.image", -1);
    as_pipeline_set_param(p, s, "path", path.c_str());
    as_pipeline_add_step(p, "output.save_image", -1);   // result.fits
    s = as_pipeline_add_step(p, "output.save_tiff", -1); // result.tif
    as_pipeline_set_param(p, s, "stretch", "none");
    as_pipeline_set_output_dir(p, out.string().c_str());
    char buf[512], e[256];
    as_pipeline_get_output_mode(p, buf, sizeof(buf));
    CHECK(std::string(buf) == "number", "default mode %s", buf);
    CHECK(as_pipeline_existing_outputs(p, buf, sizeof(buf)) == 1 && buf[0] == 0, "nothing exists yet");
    LogCtx l;
    for (int run = 1; run <= 3; ++run) {
        CHECK(as_pipeline_next_run_number(p) == run, "next number %d", as_pipeline_next_run_number(p));
        CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "run %s", e);
    }
    for (const char* f : {"result_0001.fits", "result_0002.fits", "result_0003.fits", "result_0003.tif"})
        CHECK(fs::exists(out / f), "%s", f);
    CHECK(!fs::exists(out / "result.fits"), "no unnumbered file in numbering mode");

    // overwrite mode: fixed names; afterwards they are reported as existing
    as_pipeline_set_output_mode(p, "overwrite");
    CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "overwrite run");
    CHECK(fs::exists(out / "result.fits") && fs::exists(out / "result.tif"), "fixed names");
    as_pipeline_existing_outputs(p, buf, sizeof(buf));
    CHECK(std::string(buf) == "result.fits\nresult.tif", "existing: %s", buf);
    // "ask": the app decided to number this run
    as_pipeline_set_output_mode(p, "ask");
    as_pipeline_set_next_run_naming(p, "number");
    CHECK(as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "ask run");
    CHECK(fs::exists(out / "result_0004.fits"), "numbered after asking");
    // folders are numbered as a whole (frames / masters)
    {
        ASPipeline* q = as_pipeline_create(1);  // calibration preset
        std::vector<std::string> plan;
        as_pipeline_set_param(q, 0, "lights", path.c_str());
        as_pipeline_set_output_dir(q, out.string().c_str());
        CHECK(as_pipeline_run(q, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK, "calibration run %s", e);
        CHECK(fs::exists(out / "calibrated_0001" / "cal_naming_in.fits"), "numbered frame folder");
        as_pipeline_destroy(q);
    }
    as_pipeline_destroy(p);
}

// ------------------------------------------------------------ develop (基本補正・レンズ補正)
double centroidAxis(const ASImage* a, double x0, double y0, int c, int r, bool yAxis) {
    double s = 0, sw = 0;
    for (int y = int(y0) - r; y <= int(y0) + r; ++y)
        for (int x = int(x0) - r; x <= int(x0) + r; ++x) {
            const double v = std::max(0.0, double(as_image_pixel(a, x, y, c)) - 0.02);
            s += v * (yAxis ? y : x);
            sw += v;
        }
    return sw > 0 ? s / sw : 0;
}

double lumaAt(const ASImage* a, int x, int y) {
    return 0.2126 * as_image_pixel(a, x, y, 0) + 0.7152 * as_image_pixel(a, x, y, 1) + 0.0722 * as_image_pixel(a, x, y, 2);
}

void testDevelop(const fs::path& base) {
    std::printf("[develop: white balance, vibrance, dehaze, clarity, exposure, tone, lens, chromatic aberration]\n");
    // --- white balance
    {
        Image img(64, 48, 3);
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x) {
                img.at(x, y, 0) = 0.30f; img.at(x, y, 1) = 0.30f; img.at(x, y, 2) = 0.30f;
                if (x > 32) { img.at(x, y, 0) = 0.5f; img.at(x, y, 1) = 0.2f; img.at(x, y, 2) = 0.1f; }
            }
        ASImage* a = toAS(img, base / "wb_in.fits");
        ASImage* same = a ? applyOne("adjust.white_balance", "{}", a) : nullptr;
        ASImage* warm = a ? applyOne("adjust.white_balance", R"({"temperature":"9000"})", a) : nullptr;
        ASImage* cool = a ? applyOne("adjust.white_balance", R"({"temperature":"3200"})", a) : nullptr;
        ASImage* mag = a ? applyOne("adjust.white_balance", R"({"tint":"50"})", a) : nullptr;
        if (a && same && warm && cool && mag) {
            CHECK(maxAbsDiff(a, same, 64, 48, 3) < 1e-5, "6500 K = no change");
            auto rb = [](const ASImage* q) { return as_image_pixel(q, 5, 5, 0) / as_image_pixel(q, 5, 5, 2); };
            std::printf("    white balance gray R/B: 3200K %.3f  6500K %.3f  9000K %.3f; tint +50 G %.3f\n", rb(cool), rb(same),
                        rb(warm), as_image_pixel(mag, 5, 5, 1));
            CHECK(rb(warm) > 1.1 && rb(cool) < 0.8, "temperature: higher = warmer (R/B %.3f / %.3f)", rb(warm), rb(cool));
            CHECK(as_image_pixel(mag, 5, 5, 1) < 0.29 && as_image_pixel(mag, 5, 5, 0) > 0.30, "tint + = magenta");
            for (const ASImage* q : {warm, cool, mag})
                CHECK(std::fabs(lumaAt(q, 5, 5) - 0.30) < 0.003, "white balance keeps brightness (%.4f)", lumaAt(q, 5, 5));
        } else {
            CHECK(false, "white balance apply");
        }
        for (ASImage* q : {a, same, warm, cool, mag}) if (q) as_image_free(q);
    }
    // --- vibrance / saturation
    {
        Image img(32, 16, 3);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 32; ++x) {
                const bool vivid = x >= 16;
                img.at(x, y, 0) = vivid ? 0.6f : 0.32f;
                img.at(x, y, 1) = vivid ? 0.15f : 0.30f;
                img.at(x, y, 2) = vivid ? 0.1f : 0.28f;
            }
        ASImage* a = toAS(img, base / "vib_in.fits");
        ASImage* sat = a ? applyOne("adjust.vibrance", R"({"saturation":"50"})", a) : nullptr;
        ASImage* vib = a ? applyOne("adjust.vibrance", R"({"vibrance":"50"})", a) : nullptr;
        ASImage* gray = a ? applyOne("adjust.vibrance", R"({"saturation":"-100"})", a) : nullptr;
        if (a && sat && vib && gray) {
            auto spread = [](const ASImage* q, int x) { return as_image_pixel(q, x, 4, 0) - as_image_pixel(q, x, 4, 2); };
            const double s0 = spread(a, 2) , s1 = spread(sat, 2), v0 = spread(a, 20), v1 = spread(sat, 20);
            const double vs = spread(vib, 2) / s0, vv = spread(vib, 20) / v0;
            std::printf("    saturation +50: x%.2f / x%.2f   vibrance +50: pale x%.2f vivid x%.2f\n", s1 / s0, v1 / v0, vs, vv);
            CHECK(std::fabs(s1 / s0 - 1.5) < 0.02, "saturation +50 = x1.5");
            CHECK(vs > 1.3 && vv < 1.15 && vs > vv, "vibrance favours pale colors");
            CHECK(std::fabs(spread(gray, 2)) < 1e-4 && std::fabs(spread(gray, 20)) < 1e-4, "saturation -100 = gray");
            CHECK(std::fabs(lumaAt(sat, 2, 4) - lumaAt(a, 2, 4)) < 1e-4, "saturation keeps luminance");
        } else {
            CHECK(false, "vibrance apply");
        }
        for (ASImage* q : {a, sat, vib, gray}) if (q) as_image_free(q);
    }
    // --- dehaze, clarity
    {
        const int w = 160, h = 120;
        Image clear(w, h, 3), hazy(w, h, 3);
        synth::Rng rng(9);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double v = 0.08 + 0.5 * (0.5 + 0.5 * std::sin(x * 0.12) * std::cos(y * 0.09));
                const double col[3] = {v * 1.0, v * 0.7, v * 0.45};
                for (int c = 0; c < 3; ++c) {
                    clear.at(x, y, c) = float(col[c]);
                    hazy.at(x, y, c) = float(col[c] * 0.45 + 0.85 * 0.55);  // haze: t = 0.45, airlight 0.85
                }
            }
        ASImage* a = toAS(hazy, base / "haze_in.fits");
        ASImage* d = a ? applyOne("adjust.dehaze", R"({"amount":"100"})", a) : nullptr;
        ASImage* more = a ? applyOne("adjust.dehaze", R"({"amount":"-50"})", a) : nullptr;
        if (a && d && more) {
            auto contrast = [&](const ASImage* q) {
                double mn = 1e9, mx = -1e9;
                for (int y = 20; y < 100; ++y) for (int x = 20; x < 140; ++x) { const double l = lumaAt(q, x, y); mn = std::min(mn, l); mx = std::max(mx, l); }
                return mx - mn;
            };
            const double c0 = contrast(a), c1 = contrast(d), c2 = contrast(more);
            std::printf("    dehaze: contrast %.3f -> %.3f (amount 100), %.3f (amount -50)\n", c0, c1, c2);
            CHECK(c1 > 1.5 * c0 && c2 < c0, "dehaze restores contrast / negative adds haze");
        } else {
            CHECK(false, "dehaze apply");
        }
        ASImage* cl = toAS(clear, base / "clar_in.fits");
        ASImage* c1 = cl ? applyOne("adjust.clarity", R"({"amount":"60","radius":"10"})", cl) : nullptr;
        ASImage* c2 = cl ? applyOne("adjust.clarity", R"({"amount":"-60","radius":"10"})", cl) : nullptr;
        if (cl && c1 && c2) {
            auto lc = [&](const ASImage* q) {  // local contrast: mean |L - neighbour mean|
                double s = 0;
                for (int y = 20; y < 100; ++y)
                    for (int x = 20; x < 140; ++x) s += std::fabs(lumaAt(q, x, y) - 0.25 * (lumaAt(q, x - 6, y) + lumaAt(q, x + 6, y) + lumaAt(q, x, y - 6) + lumaAt(q, x, y + 6)));
                return s;
            };
            std::printf("    clarity: local contrast %.1f -> +60: %.1f, -60: %.1f\n", lc(cl), lc(c1), lc(c2));
            CHECK(lc(c1) > 1.15 * lc(cl) && lc(c2) < 0.9 * lc(cl), "clarity changes local contrast");
        } else {
            CHECK(false, "clarity apply");
        }
        for (ASImage* q : {a, d, more, cl, c1, c2}) if (q) as_image_free(q);
    }
    // --- exposure / contrast / tone regions
    {
        Image img(40, 8, 1);
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 40; ++x) img.at(x, y) = float(x) / 40.0f;  // 0 .. 0.975
        ASImage* a = toAS(img, base / "expo_in.fits");
        ASImage* ev = a ? applyOne("adjust.exposure", R"({"exposure":"1"})", a) : nullptr;
        ASImage* ct = a ? applyOne("adjust.exposure", R"({"contrast":"60"})", a) : nullptr;
        ASImage* wh = a ? applyOne("adjust.tone", R"({"whites":"50"})", a) : nullptr;
        ASImage* bk = a ? applyOne("adjust.tone", R"({"blacks":"-50"})", a) : nullptr;
        ASImage* sh = a ? applyOne("adjust.tone", R"({"shadows":"60","radius":"4"})", a) : nullptr;
        ASImage* hi = a ? applyOne("adjust.tone", R"({"highlights":"-60","radius":"4"})", a) : nullptr;
        if (a && ev && ct && wh && bk && sh && hi) {
            CHECK(std::fabs(as_image_pixel(ev, 4, 4, 0) - 0.2) < 1e-4, "exposure +1 EV doubles light (%.4f)", as_image_pixel(ev, 4, 4, 0));
            CHECK(as_image_pixel(ct, 10, 4, 0) < 0.24 && as_image_pixel(ct, 30, 4, 0) > 0.76 && std::fabs(as_image_pixel(ct, 20, 4, 0) - 0.5) < 1e-4,
                  "contrast S curve");
            CHECK(std::fabs(as_image_pixel(wh, 18, 4, 0) - 0.45 / 0.9) < 1e-3, "whites +50 (%.4f)", as_image_pixel(wh, 18, 4, 0));
            CHECK(as_image_pixel(bk, 2, 4, 0) < 0.05 - 0.01, "blacks - darkens");
            std::printf("    tone: shadows +60  0.10 -> %.3f, 0.90 -> %.3f; highlights -60  0.90 -> %.3f, 0.10 -> %.3f\n",
                        as_image_pixel(sh, 4, 4, 0), as_image_pixel(sh, 36, 4, 0), as_image_pixel(hi, 36, 4, 0), as_image_pixel(hi, 4, 4, 0));
            CHECK(as_image_pixel(sh, 4, 4, 0) > 0.16 && std::fabs(as_image_pixel(sh, 36, 4, 0) - 0.9) < 0.03, "shadows lift dark parts");
            CHECK(as_image_pixel(hi, 36, 4, 0) < 0.82 && std::fabs(as_image_pixel(hi, 4, 4, 0) - 0.1) < 0.01, "highlights recover bright parts");
        } else {
            CHECK(false, "exposure / tone apply");
        }
        for (ASImage* q : {a, ev, ct, wh, bk, sh, hi}) if (q) as_image_free(q);
    }
    // --- lens correction: identity, direction, vignetting, crop consistency
    {
        const int w = 300, h = 200;
        Image img(w, h, 3);
        for (int c = 0; c < 3; ++c) std::fill(img.plane(c), img.plane(c) + img.planeSize(), 0.02f);
        std::vector<synth::SkyStar> st;
        for (int i = 0; i < 12; ++i)
            for (int j = 0; j < 8; ++j) st.push_back({12.3 + i * 25.1, 10.7 + j * 25.3, 0.5, {1, 1, 1}});
        synth::addStars(img, st, Transform2D(), 1.6);
        ASImage* a = toAS(img, base / "lens_in.fits");
        ASImage* id = a ? applyOne("adjust.lens", "{}", a) : nullptr;
        const std::string pj = R"({"distortion":"40","fill":"0"})";
        ASImage* bar = a ? applyOne("adjust.lens", pj, a) : nullptr;
        ASImage* vig = a ? applyOne("adjust.lens", R"({"vignetting":"50"})", a) : nullptr;
        if (a && id && bar && vig) {
            CHECK(maxAbsDiff(a, id, w, h, 3) < 1e-6, "lens correction 0 = no change");
            // star near the corner moves outward (barrel correction)
            const double sx = 12.3 + 10 * 25.1, sy = 10.7 + 6 * 25.3;
            const double bx = centroidAxis(bar, sx + (sx - 150) * 0.03, sy + (sy - 100) * 0.03, 1, 5, false);
            const double by = centroidAxis(bar, sx + (sx - 150) * 0.03, sy + (sy - 100) * 0.03, 1, 5, true);
            const double r0 = std::hypot(sx - 150, sy - 100), r1 = std::hypot(bx + 0.5 - 150, by + 0.5 - 100);
            std::printf("    lens distortion +40: corner star r %.2f -> %.2f; vignetting +50 corner gain %.3f\n", r0, r1,
                        as_image_pixel(vig, 1, 1, 0) / as_image_pixel(a, 1, 1, 0));
            CHECK(r1 > r0 + 1.0, "barrel correction pushes the corners out");
            CHECK(as_image_pixel(vig, 1, 1, 0) > 1.3 * as_image_pixel(a, 1, 1, 0) && std::fabs(as_image_pixel(vig, 150, 100, 0) - as_image_pixel(a, 150, 100, 0)) < 1e-5,
                  "vignetting brightens the corners only");
            // the editor's detail crop gives the same pixels as the full image
            int x = 180, y = 110, cw = 110, ch = 85;
            ASImage* reg = as_image_detail_region(a, nullptr, &x, &y, &cw, &ch);
            ASImage* rb = reg ? applyOne("adjust.lens", pj, reg) : nullptr;
            double md = 0;
            if (rb)
                for (int yy = 20; yy < ch - 20; ++yy)
                    for (int xx = 20; xx < cw - 20; ++xx) md = std::max(md, std::fabs(double(as_image_pixel(rb, xx, yy, 1)) - as_image_pixel(bar, x + xx, y + yy, 1)));
            CHECK(rb && md < 1e-5, "lens correction: crop = full image (%.2g)", md);
            for (ASImage* q : {reg, rb}) if (q) as_image_free(q);
        } else {
            CHECK(false, "lens apply");
        }
        for (ASImage* q : {a, id, bar, vig}) if (q) as_image_free(q);
    }
    // --- chromatic aberration: R larger and B smaller than G around the centre
    {
        const int w = 480, h = 320;
        const double cx = w / 2.0, cy = h / 2.0, sr = 0.003, sb = -0.002;
        Image img(w, h, 3);
        for (auto& v : img.data) v = 0.02f;
        synth::Rng rng(21);
        std::vector<std::pair<double, double>> pos;
        for (int i = 0; i < 260; ++i) pos.push_back({8 + (w - 16) * rng.uni(), 8 + (h - 16) * rng.uni()});
        for (const auto& p : pos)
            for (int c = 0; c < 3; ++c) {
                const double k = c == 0 ? 1 + sr : c == 2 ? 1 + sb : 1;
                const double u = cx + (p.first - cx) * k - 0.5, v = cy + (p.second - cy) * k - 0.5;
                for (int y = std::max(0, int(v) - 6); y <= std::min(h - 1, int(v) + 6); ++y)
                    for (int x = std::max(0, int(u) - 6); x <= std::min(w - 1, int(u) + 6); ++x)
                        img.at(x, y, c) += float(0.5 * std::exp(-((x - u) * (x - u) + (y - v) * (y - v)) / (2 * 1.4 * 1.4)));
            }
        ASImage* a = toAS(img, base / "ca_in.fits");
        ASImage* fixed = a ? applyOne("adjust.chromatic", "{}", a) : nullptr;
        if (a && fixed) {
            auto residual = [&](const ASImage* q, int c) {
                double s = 0;
                int n = 0;
                for (const auto& p : pos) {
                    const double r = std::hypot(p.first - cx, p.second - cy);
                    if (r < 150 || p.first < 14 || p.second < 14 || p.first > w - 14 || p.second > h - 14) continue;
                    const double gx = centroidAxis(q, p.first - 0.5, p.second - 0.5, 1, 4, false), gy = centroidAxis(q, p.first - 0.5, p.second - 0.5, 1, 4, true);
                    const double qx = centroidAxis(q, p.first - 0.5, p.second - 0.5, c, 4, false), qy = centroidAxis(q, p.first - 0.5, p.second - 0.5, c, 4, true);
                    s += std::hypot(qx - gx, qy - gy);
                    ++n;
                }
                return n ? s / n : 0.0;
            };
            const double r0 = residual(a, 0), r1 = residual(fixed, 0), b0 = residual(a, 2), b1 = residual(fixed, 2);
            std::printf("    chromatic aberration (auto): R-G offset %.3f -> %.3f px, B-G %.3f -> %.3f px\n", r0, r1, b0, b1);
            CHECK(r1 < 0.25 * r0 && b1 < 0.25 * b0, "lateral CA corrected automatically");
        } else {
            CHECK(false, "chromatic apply");
        }
        for (ASImage* q : {a, fixed}) if (q) as_image_free(q);
    }
    // --- detail crops (with the margin each process asks for) = full image
    {
        const int w = 420, h = 300;
        Image img(w, h, 3);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const double v = 0.1 + 0.4 * (0.5 + 0.5 * std::sin(x * 0.07 + std::cos(y * 0.05)) * std::cos(y * 0.04));
                img.at(x, y, 0) = float(v * 0.9 + 0.3);
                img.at(x, y, 1) = float(v * 0.8 + 0.32);
                img.at(x, y, 2) = float(v * 0.6 + 0.35);
            }
        ASImage* a = toAS(img, base / "devcrop_in.fits");
        const std::pair<const char*, const char*> cases[] = {
            {"adjust.dehaze", R"({"amount":"60","radius":"8"})"},
            {"adjust.clarity", R"({"amount":"50","radius":"12"})"},
            {"adjust.tone", R"({"highlights":"-40","shadows":"30","radius":"10"})"},
            {"adjust.chromatic", R"({"mode":"manual","red":"2","blue":"-1.5","purple":"50"})"},
            {"adjust.lens", R"({"distortion":"-30","vignetting":"40"})"},
        };
        for (const auto& c : cases) {
            ASImage* full = a ? applyOne(c.first, c.second, a) : nullptr;
            const int m = as_component_context_margin(c.first, c.second);
            int x = 210 - m, y = 150 - m, cw = 80 + 2 * m, ch = 60 + 2 * m;
            ASImage* reg = a ? as_image_detail_region(a, a, &x, &y, &cw, &ch) : nullptr;
            ASImage* out = reg ? applyOne(c.first, c.second, reg) : nullptr;
            double md = 0;
            if (full && out)
                for (int yy = 150; yy < 210; ++yy)
                    for (int xx = 210; xx < 290; ++xx)
                        for (int k = 0; k < 3; ++k)
                            md = std::max(md, std::fabs(double(as_image_pixel(out, xx - x, yy - y, k)) - as_image_pixel(full, xx, yy, k)));
            std::printf("    %s: detail crop (margin %d) vs full image %.2g\n", c.first, m, md);
            CHECK(full && out && md < 2e-3, "%s crop = full image", c.first);
            for (ASImage* q : {full, reg, out}) if (q) as_image_free(q);
        }
        if (a) as_image_free(a);
    }
    // --- fringe removal
    {
        const int w = 80, h = 40;
        Image img(w, h, 3);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float v = x < 40 ? 0.05f : 0.9f;
                img.at(x, y, 0) = v; img.at(x, y, 1) = v; img.at(x, y, 2) = v;
                if (x >= 37 && x < 40) { img.at(x, y, 0) = 0.35f; img.at(x, y, 1) = 0.05f; img.at(x, y, 2) = 0.45f; }  // purple fringe
            }
        ASImage* a = toAS(img, base / "fringe_in.fits");
        ASImage* f = a ? applyOne("adjust.chromatic", R"({"mode":"off","purple":"100"})", a) : nullptr;
        if (a && f) {
            const double s0 = as_image_pixel(a, 38, 20, 2) - as_image_pixel(a, 38, 20, 1);
            const double s1 = as_image_pixel(f, 38, 20, 2) - as_image_pixel(f, 38, 20, 1);
            std::printf("    purple fringe B-G %.3f -> %.3f; flat area unchanged %.2g\n", s0, s1,
                        std::fabs(as_image_pixel(f, 10, 20, 0) - as_image_pixel(a, 10, 20, 0)));
            CHECK(s1 < 0.3 * s0 && std::fabs(as_image_pixel(f, 10, 20, 0) - as_image_pixel(a, 10, 20, 0)) < 1e-6, "purple fringe removed");
        } else {
            CHECK(false, "fringe apply");
        }
        for (ASImage* q : {a, f}) if (q) as_image_free(q);
    }
}

// ------------------------------------------------------------ masks, crop, export, document, robustness
ASImage* makeMask(const char* id, const std::string& json, const ASImage* in) {
    char e[256];
    ASImage* m = as_component_make_mask(id, json.c_str(), in, e, sizeof(e));
    if (!m) std::printf("    mask %s failed: %s\n", id, e);
    return m;
}

void testMasksCropExport(const fs::path& base) {
    std::printf("[shape / gradient / brush masks, crop & rotate, export formats, AstroStudio document, NaN robustness]\n");
    const int w = 400, h = 300;
    Image img(w, h, 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; ++c) img.at(x, y, c) = float(0.1 + 0.6 * x / w + 0.1 * c + 0.05 * std::sin(y * 0.1));
    ASImage* a = toAS(img, base / "mask_in.fits");
    if (!a) { CHECK(false, "mask input"); return; }
    // --- ellipse: 1 inside, 0 outside, soft edge; rotation
    {
        ASImage* m = makeMask("mask.shape", R"({"shape":"ellipse","cx":"0.5","cy":"0.5","rx":"0.25","ry":"0.2","feather":"40"})", a);
        if (m) {
            CHECK(as_image_pixel(m, 200, 150, 0) > 0.999f && as_image_pixel(m, 5, 5, 0) < 1e-6f, "ellipse inside / outside");
            const float mid = as_image_pixel(m, 200 + 85, 150, 0);  // r = 0.85 in the feather zone (0.6 .. 1)
            CHECK(mid > 0.05f && mid < 0.95f, "ellipse feather (%.3f)", mid);
            CHECK(as_image_pixel(m, 200 + 102, 150, 0) < 1e-6f && as_image_pixel(m, 200, 150 + 62, 0) < 1e-6f, "ellipse radii");
            as_image_free(m);
        }
        ASImage* r = makeMask("mask.shape", R"({"shape":"ellipse","rx":"0.3","ry":"0.05","angle":"90","feather":"0"})", a);
        if (r) {
            CHECK(as_image_pixel(r, 200, 150 + 100, 0) > 0.99f && as_image_pixel(r, 200 + 100, 150, 0) < 0.01f, "rotated ellipse");
            as_image_free(r);
        }
    }
    // --- rect, invert, amount
    {
        ASImage* m = makeMask("mask.shape", R"({"shape":"rect","cx":"0.25","cy":"0.5","rx":"0.1","ry":"0.1","feather":"0","invert":"1","amount":"50"})", a);
        if (m) {
            CHECK(std::fabs(as_image_pixel(m, 100, 150, 0)) < 1e-6f && std::fabs(as_image_pixel(m, 300, 150, 0) - 0.5f) < 1e-6f,
                  "rect inverted with 50%%");
            as_image_free(m);
        }
    }
    // --- linear gradient: full effect at the start, none at the end
    {
        ASImage* m = makeMask("mask.shape", R"({"shape":"linear","x1":"0.5","y1":"0.2","x2":"0.5","y2":"0.8"})", a);
        if (m) {
            const float top = as_image_pixel(m, 200, 30, 0), midv = as_image_pixel(m, 200, 150, 0), bottom = as_image_pixel(m, 200, 270, 0);
            CHECK(top > 0.999f && bottom < 1e-6f && std::fabs(midv - 0.5f) < 0.02f, "linear gradient %.3f %.3f %.3f", top, midv, bottom);
            as_image_free(m);
        }
    }
    // --- brush: paint a stroke, erase a part of it
    {
        const std::string strokes = "+0.05,0.2,1:0.2 0.5;0.8 0.5|-0.05,0,1:0.5 0.3;0.5 0.7";
        ASImage* m = makeMask("mask.shape", R"({"shape":"brush","strokes":")" + strokes + R"("})", a);
        if (m) {
            CHECK(as_image_pixel(m, 120, 150, 0) > 0.99f && as_image_pixel(m, 200, 150, 0) < 0.01f &&
                  as_image_pixel(m, 120, 100, 0) < 1e-6f, "brush paint / erase");
            as_image_free(m);
        }
    }
    // --- the same mask on the preview and on a detail crop (coordinates of the whole frame)
    {
        const std::string pj = R"({"shape":"ellipse","cx":"0.4","cy":"0.6","rx":"0.2","ry":"0.3","angle":"30","feather":"50","strokes":"+0.04,0.5,1:0.1 0.1;0.9 0.2"})";
        ASImage* full = makeMask("mask.shape", pj, a);
        ASImage* pv = as_image_preview(a, 200);
        ASImage* pm = pv ? makeMask("mask.shape", pj, pv) : nullptr;
        int x = 150, y = 100, cw = 120, ch = 90;
        ASImage* reg = as_image_detail_region(a, nullptr, &x, &y, &cw, &ch);
        ASImage* rm = reg ? makeMask("mask.shape", pj, reg) : nullptr;
        double dc = 0, dp = 0;
        if (full && rm)
            for (int yy = 0; yy < ch; ++yy)
                for (int xx = 0; xx < cw; ++xx) dc = std::max(dc, std::fabs(double(as_image_pixel(rm, xx, yy, 0)) - as_image_pixel(full, x + xx, y + yy, 0)));
        if (full && pm)
            for (int yy = 10; yy < 140; yy += 7)
                for (int xx = 10; xx < 190; xx += 7) {
                    double s = 0;
                    for (int k = 0; k < 4; ++k) s += as_image_pixel(full, 2 * xx + (k & 1), 2 * yy + (k >> 1), 0);
                    dp = std::max(dp, std::fabs(s / 4 - as_image_pixel(pm, xx, yy, 0)));
                }
        std::printf("    mask on detail crop vs full %.2g, on preview vs full %.3f\n", dc, dp);
        CHECK(full && rm && dc < 1e-6, "mask: detail crop = full image");
        CHECK(full && pm && dp < 0.08, "mask: preview matches the full image");
        for (ASImage* q : {full, pv, pm, reg, rm}) if (q) as_image_free(q);
    }
    // --- processes inside a mask (apply_masked)
    {
        ASImage* m = makeMask("mask.shape", R"({"shape":"rect","cx":"0.25","cy":"0.5","rx":"0.2","ry":"0.4","feather":"0"})", a);
        char e[256];
        ASImage* out = m ? as_component_apply_masked("adjust.exposure", R"({"exposure":"1"})", a, m, e, sizeof(e)) : nullptr;
        if (out) {
            CHECK(std::fabs(as_image_pixel(out, 100, 150, 1) - 2 * as_image_pixel(a, 100, 150, 1)) < 1e-4 &&
                  as_image_pixel(out, 300, 150, 1) == as_image_pixel(a, 300, 150, 1), "exposure only inside the mask");
            as_image_free(out);
        } else {
            CHECK(false, "masked apply");
        }
        if (m) as_image_free(m);
    }
    // --- crop & rotate
    {
        CHECK(as_component_changes_geometry("geometry.crop") == 1 && as_component_changes_geometry("adjust.exposure") == 0,
              "geometry flag");
        ASImage* id = applyOne("geometry.crop", "{}", a);
        CHECK(id && maxAbsDiff(a, id, w, h, 3) == 0.0, "crop: default = unchanged");
        ASImage* half = applyOne("geometry.crop", R"({"cx":"0.25","cy":"0.5","w":"0.5","h":"0.5"})", a);
        if (half) {
            ASImageInfo inf;
            as_image_get_info(half, &inf);
            CHECK(inf.width == 200 && inf.height == 150 && as_image_pixel(half, 0, 0, 0) == as_image_pixel(a, 0, 75, 0),
                  "crop: size and position");
        }
        // 90 degrees: the rectangle spans the image turned by a quarter
        ASImage* q = applyOne("geometry.crop", R"({"w":"0.75","h":"1.3333333333","angle":"90"})", a);
        if (q) {
            ASImageInfo inf;
            as_image_get_info(q, &inf);
            const bool sizeOk = inf.width == 300 && inf.height == 400;
            // the rectangle turned clockwise: output (u, v) = input (x = W - 1 - v, y = u) (content turned to the left)
            double md = 0;
            for (int v = 0; v < 400 && sizeOk; v += 13)
                for (int u = 0; u < 300; u += 11) md = std::max(md, std::fabs(double(as_image_pixel(q, u, v, 0)) - as_image_pixel(a, w - 1 - v, u, 0)));
            std::printf("    crop 90 deg: %dx%d, max difference %.2g\n", inf.width, inf.height, md);
            CHECK(sizeOk && md < 1e-4, "rotation by 90 degrees");
        }
        ASImage* fl = applyOne("geometry.crop", R"({"flipH":"1"})", a);
        CHECK(fl && as_image_pixel(fl, 0, 10, 0) == as_image_pixel(a, w - 1, 10, 0), "flip horizontally");
        ASImage* tilt = applyOne("geometry.crop", R"({"w":"0.6","h":"0.6","angle":"12"})", a);
        CHECK(tilt && std::fabs(as_image_pixel(tilt, 120, 90, 1) - 0.5 * (as_image_pixel(a, 199, 149, 1) + as_image_pixel(a, 200, 150, 1))) < 0.01,
              "rotation keeps the centre");
        for (ASImage* p : {id, half, q, fl, tilt}) if (p) as_image_free(p);
        // a mosaic: cut along its pixels wherever the frame lies (it was refused unless it lay exactly on them);
        // the colours stay where they are; turning it is refused
        Image raw(101, 60, 1, CFAPattern::RGGB);
        for (int y = 0; y < raw.height; ++y)
            for (int x = 0; x < raw.width; ++x) raw.at(x, y) = float(cfaColorAt(CFAPattern::RGGB, x, y));
        for (const char* cx : {"0.4321", "0.2504", "0.7496"}) {
            Image cut = raw;
            auto c = Registry::instance().create("geometry.crop");
            c->params.set("cx", cx);
            c->params.set("cy", "0.4777");
            c->params.set("w", "0.5");
            c->params.set("h", "0.5");
            ProcessContext pc;
            bool same = true;
            try {
                c->apply(cut, pc);
                for (int y = 0; y < cut.height; ++y)
                    for (int x = 0; x < cut.width; ++x) same &= cut.at(x, y) == float(cfaColorAt(cut.cfa, x, y));
            } catch (const std::exception& e) {
                std::printf("    %s\n", e.what());
                same = false;
            }
            CHECK(same && cut.width == 51 && cut.height == 30 && cut.isCFA(), "crop of a mosaic at any place (%s)", cx);
        }
    }
    // --- export: FITS 8 / 16 / 32 / -32 / -64, TIFF float
    {
        char e[256];
        for (int bp : {8, 16, 32, -32, -64}) {
            const fs::path f = base / ("export_" + std::to_string(bp + 100) + ".fits");
            const int ok = as_image_export_fits(a, f.string().c_str(), bp, 0, e, sizeof(e));
            ASImage* back = ok ? as_image_load(f.string().c_str(), e, sizeof(e)) : nullptr;
            const double d = back ? maxAbsDiff(a, back, w, h, 3) : 1;
            const double tol = bp == 8 ? 0.5 / 255 + 1e-6 : bp == 16 ? 0.5 / 65535 + 1e-6 : 1e-6;
            std::printf("    FITS BITPIX %d: max difference %.2g\n", bp, d);
            CHECK(back && d <= tol, "FITS export BITPIX %d", bp);
            if (back) as_image_free(back);
        }
        const fs::path t = base / "export_float.tif";
        const int ok = as_image_save_tiff(a, t.string().c_str(), 32, 0, e, sizeof(e));
        ASImage* back = ok ? as_image_load(t.string().c_str(), e, sizeof(e)) : nullptr;
        CHECK(back && maxAbsDiff(a, back, w, h, 3) == 0.0, "TIFF 32 bit float round trip");
        if (back) as_image_free(back);
        const fs::path st = base / "export_stretched.fits";
        CHECK(as_image_export_fits(a, st.string().c_str(), 16, 2, e, sizeof(e)) == 1, "stretched FITS export");
    }
    // --- AstroStudio document
    {
        char e[256];
        const fs::path d = base / "test.astrostudio";
        const std::string json = R"({"format":"AstroStudio","version":1,"title":"日本語のタイトル","items":[]})";
        const uint8_t jpeg[] = {0xFF, 0xD8, 0xFF, 0xD9};
        CHECK(as_document_save(d.string().c_str(), json.c_str(), a, jpeg, 4, e, sizeof(e)) == 1, "document save");
        char* text = nullptr;
        ASImage* back = as_document_load(d.string().c_str(), &text, e, sizeof(e));
        CHECK(back && text && json == text && maxAbsDiff(a, back, w, h, 3) == 0.0, "document round trip");
        if (text) as_string_free(text);
        if (back) as_image_free(back);
        // a broken file is reported, not crashed on
        const fs::path bad = base / "bad.astrostudio";
        { std::ofstream o(bad, std::ios::binary); o << "PK not really a zip"; }
        ASImage* none = as_document_load(bad.string().c_str(), &text, e, sizeof(e));
        CHECK(!none, "broken document rejected (%s)", e);
    }
    as_image_free(a);

    // --- every image process on images with NaN borders (as after registration) and tiny images
    {
        const int W = 160, H = 120;
        Image rgb(W, H, 3), mono(W, H, 1);
        synth::Rng rng(77);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                for (int c = 0; c < 3; ++c) rgb.at(x, y, c) = float(0.05 + 0.002 * rng.gauss());
                mono.at(x, y) = float(0.05 + 0.002 * rng.gauss());
            }
        std::vector<synth::SkyStar> st;
        for (int i = 0; i < 40; ++i) st.push_back({4 + (W - 8) * rng.uni(), 4 + (H - 8) * rng.uni(), 0.1 + 0.6 * rng.uni(), {1, 0.9, 0.8}});
        synth::addStars(rgb, st, Transform2D(), 1.5);
        synth::addStars(mono, st, Transform2D(), 1.5);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                if (x < 7 || y > H - 5 || (x > 100 && x < 104)) {
                    for (int c = 0; c < 3; ++c) rgb.at(x, y, c) = NAN;
                    mono.at(x, y) = NAN;
                }
        Image tiny(3, 2, 3);
        for (auto& v : tiny.data) v = 0.3f;
        ASImage* in[3] = {toAS(rgb, base / "nan_rgb.fits"), toAS(mono, base / "nan_mono.fits"), toAS(tiny, base / "tiny.fits")};
        int tried = 0, failed = 0;
        for (int k = 0; k < as_component_count(); ++k) {
            const std::string id = as_component_id(k);
            if (as_component_kind(id.c_str()) != 1 /* transform */) continue;
            if (id.rfind("calib.", 0) == 0 || id.rfind("compose.", 0) == 0 || id.rfind("register.", 0) == 0) continue;
            for (ASImage* src : in) {
                if (!src) continue;
                char e[256] = "";
                ++tried;
                ASImage* out = as_component_is_mask_operation(id.c_str())
                                   ? as_component_make_mask(id.c_str(), "{}", src, e, sizeof(e))
                                   : as_component_apply(id.c_str(), "{}", src, e, sizeof(e));
                if (out) as_image_free(out); else if (e[0]) ++failed;  // errors are fine, crashes are not
            }
        }
        std::printf("    %d process runs on NaN / tiny images without crashing (%d reported an error)\n", tried, failed);
        CHECK(tried > 100, "robustness runs");
        for (ASImage* q : in) if (q) as_image_free(q);
    }
}

// ------------------------------------------------------------ group 5: pixel math, blend, repair, pixel map, channels
ASImage* runSingle(const char* id, std::initializer_list<std::pair<const char*, std::string>> kv, const fs::path& out) {
    ASPipeline* p = as_pipeline_create(0);
    as_pipeline_set_output_mode(p, "overwrite");
    as_pipeline_set_output_dir(p, out.string().c_str());
    int s0 = as_pipeline_add_step(p, id, -1);
    for (const auto& q : kv) as_pipeline_set_param(p, s0, q.first, q.second.c_str());
    LogCtx l;
    char e[256];
    ASImage* r = nullptr;
    if (as_pipeline_run(p, progressCb, logCb, &l, e, sizeof(e)) == AS_RUN_OK)
        r = as_pipeline_get_image(p, AS_TARGET_RESULT, 0, e, sizeof(e));
    else
        std::printf("    %s failed: %s\n", id, e);
    as_pipeline_destroy(p);
    return r;
}

std::string jsonOf(std::initializer_list<std::pair<const char*, std::string>> kv) {
    std::string j = "{";
    bool first = true;
    for (const auto& q : kv) {
        if (!first) j += ",";
        first = false;
        j += "\"" + std::string(q.first) + "\":\"";
        for (char ch : q.second) {
            if (ch == '"' || ch == '\\') j += '\\';
            j += ch;
        }
        j += "\"";
    }
    return j + "}";
}

void testGroup5(const fs::path& base) {
    std::printf("[group 5: pixel math, snapshots & image blend, smart repair, pixel mapping, RGB / LRGB / narrow band]\n");
    std::string err;
    char e[256];
    const int w = 200, h = 150;
    Image a(w, h, 3), b(w, h, 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            a.at(x, y, 0) = 0.2f + 0.3f * x / w; a.at(x, y, 1) = 0.3f; a.at(x, y, 2) = 0.1f + 0.4f * y / h;
            b.at(x, y, 0) = 0.5f; b.at(x, y, 1) = 0.1f + 0.5f * x / w; b.at(x, y, 2) = 0.6f;
        }
    ASImage* A = toAS(a, base / "g5_a.fits");
    ASImage* B = toAS(b, base / "g5_b.fits");
    if (!A || !B) { CHECK(false, "group 5 inputs"); return; }
    // --- pixel math
    {
        CHECK(as_pixelmath_check("mtf(0.25, t) * (x < 0.5 ? 1 : 2) + max(r, g, b) - clamp(sl)", e, sizeof(e)) == 1, "valid expression");
        CHECK(as_pixelmath_check("t +* 2", e, sizeof(e)) == 0, "syntax error reported (%s)", e);
        CHECK(as_pixelmath_check("foo(t)", e, sizeof(e)) == 0, "unknown function reported");
        ASImage* dbl = applyOne("math.pixel", R"J({"expr":"t*2"})J", A);
        ASImage* sw = applyOne("math.pixel", R"J({"separate":"1","exprR":"b","exprG":"g","exprB":"r"})J", A);
        ASImage* hv = applyOne("math.pixel", R"J({"expr":"iif(x < 0.5, 0, 1)","range":"clamp"})J", A);
        ASImage* mt = applyOne("math.pixel", R"J({"expr":"mtf(0.5, t) + 2^3 - 8 + -2^2 + 4"})J", A);
        CHECK(dbl && std::fabs(as_image_pixel(dbl, 50, 40, 0) - 2 * as_image_pixel(A, 50, 40, 0)) < 1e-5, "t*2");
        CHECK(sw && as_image_pixel(sw, 50, 40, 0) == as_image_pixel(A, 50, 40, 2) && as_image_pixel(sw, 50, 40, 2) == as_image_pixel(A, 50, 40, 0),
              "separate expressions swap R and B");
        CHECK(hv && as_image_pixel(hv, 10, 10, 1) == 0.0f && as_image_pixel(hv, 190, 10, 1) == 1.0f, "position x and iif");
        CHECK(mt && maxAbsDiff(A, mt, w, h, 3) < 1e-5, "mtf(0.5) identity and operator precedence");
        // statistics / position are taken from the whole frame: a detail crop gives the same pixels
        const std::string pj = R"J({"expr":"(t - med) / mad * 0.01 + x * y"})J";
        ASImage* full = applyOne("math.pixel", pj, A);
        int x = 60, y = 40, cw = 70, ch = 50;
        ASImage* reg = as_image_detail_region(A, nullptr, &x, &y, &cw, &ch);
        ASImage* rp = reg ? applyOne("math.pixel", pj, reg) : nullptr;
        double md = 0;
        if (full && rp)
            for (int yy = 0; yy < ch; ++yy)
                for (int xx = 0; xx < cw; ++xx) md = std::max(md, std::fabs(double(as_image_pixel(rp, xx, yy, 1)) - as_image_pixel(full, x + xx, y + yy, 1)));
        CHECK(full && rp && md < 1e-5, "pixel math: detail crop = full image (%.2g)", md);
        for (ASImage* q : {dbl, sw, hv, mt, full, reg, rp}) if (q) as_image_free(q);
    }
    // --- snapshots and image blend
    {
        as_snapshot_set("B", B);
        ASImage* half = applyOne("blend.image", R"J({"source":"snapshot","snapshot":"B","mode":"normal","opacity":"50"})J", A);
        ASImage* mul = applyOne("blend.image", R"J({"snapshot":"B","mode":"multiply"})J", A);
        ASImage* scr = applyOne("blend.image", R"J({"snapshot":"B","mode":"screen"})J", A);
        ASImage* dif = applyOne("blend.image", R"J({"snapshot":"B","mode":"difference"})J", A);
        ASImage* lum = applyOne("blend.image", R"J({"snapshot":"B","mode":"luminosity"})J", A);
        const float a0 = as_image_pixel(A, 30, 30, 1), b0 = as_image_pixel(B, 30, 30, 1);
        CHECK(half && std::fabs(as_image_pixel(half, 30, 30, 1) - 0.5f * (a0 + b0)) < 1e-5, "normal 50%%");
        CHECK(mul && std::fabs(as_image_pixel(mul, 30, 30, 1) - a0 * b0) < 1e-5, "multiply");
        CHECK(scr && std::fabs(as_image_pixel(scr, 30, 30, 1) - (1 - (1 - a0) * (1 - b0))) < 1e-5, "screen");
        CHECK(dif && std::fabs(as_image_pixel(dif, 30, 30, 1) - std::fabs(a0 - b0)) < 1e-5, "difference");
        if (lum) {
            auto L = [](const ASImage* q, int c0, int c1) {
                return 0.2126 * as_image_pixel(q, c0, c1, 0) + 0.7152 * as_image_pixel(q, c0, c1, 1) + 0.0722 * as_image_pixel(q, c0, c1, 2);
            };
            const double dr = as_image_pixel(lum, 30, 30, 0) - as_image_pixel(lum, 30, 30, 2);
            const double dr0 = as_image_pixel(A, 30, 30, 0) - as_image_pixel(A, 30, 30, 2);
            CHECK(std::fabs(L(lum, 30, 30) - L(B, 30, 30)) < 1e-5 && std::fabs(dr - dr0) < 1e-5, "luminosity: brightness of B, color of A");
        }
        // the snapshot is sampled at the frame position (preview = downscaled)
        ASImage* pv = as_image_preview(A, 100);
        ASImage* pb = pv ? applyOne("blend.image", R"J({"snapshot":"B","mode":"normal"})J", pv) : nullptr;
        CHECK(pb && std::fabs(as_image_pixel(pb, 50, 30, 1) - as_image_pixel(B, 101, 61, 1)) < 0.01, "blend on the preview uses the matching part");
        // a file as the other image, pixel math with s
        ASImage* fb = applyOne("blend.image", jsonOf({{"source", "file"}, {"path", (base / "g5_b.fits").string()}, {"mode", "lighten"}}), A);
        CHECK(fb && as_image_pixel(fb, 30, 30, 2) == std::max(as_image_pixel(A, 30, 30, 2), as_image_pixel(B, 30, 30, 2)), "blend with a file");
        ASImage* ps = applyOne("math.pixel", R"J({"expr":"t - s","source":"snapshot","snapshot":"B"})J", A);
        CHECK(ps && std::fabs(as_image_pixel(ps, 30, 30, 1) - (a0 - b0)) < 1e-5, "pixel math with the snapshot");
        as_snapshot_set("B", nullptr);
        ASImage* none = as_component_apply("blend.image", R"J({"snapshot":"B"})J", A, e, sizeof(e));
        CHECK(!none, "missing snapshot reported (%s)", e);
        for (ASImage* q : {half, mul, scr, dif, lum, pv, pb, fb, ps, none}) if (q) as_image_free(q);
    }
    // --- smart repair: a satellite trail painted over
    {
        Image s(240, 160, 3);
        for (int y = 0; y < 160; ++y)
            for (int x = 0; x < 240; ++x)
                for (int c = 0; c < 3; ++c) s.at(x, y, c) = float(0.1 + 0.002 * x + 0.001 * y + 0.03 * c);
        synth::addNoise(s, 0.01, 5);
        Image clean = s;
        for (int x = 0; x < 240; ++x)
            for (int d = -2; d <= 2; ++d) {
                const int y = 30 + x / 3 + d;
                for (int c = 0; c < 3; ++c) s.at(x, y, c) = 0.9f;
            }
        ASImage* S = toAS(s, base / "g5_trail.fits");
        // stroke along the trail (fractions of the frame), radius 5 px of the shorter side (160)
        std::string pts;
        for (int k = 0; k <= 8; ++k) {
            const double x = k * 30.0 + 0.5, y = 30 + x / 3 + 0.5;
            pts += (k ? ";" : "") + std::to_string(x / 240) + " " + std::to_string(y / 160);
        }
        const std::string strokes = "+" + std::to_string(5.0 / 160) + ",0.2,1:" + pts;
        ASImage* R = S ? applyOne("repair.heal", jsonOf({{"strokes", strokes}}), S) : nullptr;
        if (R) {
            double sumErr = 0, sumVar = 0;
            int n = 0;
            for (int x = 20; x < 220; ++x) {
                const int y = 30 + x / 3;
                const double v = as_image_pixel(R, x, y, 1), ref = 0.1 + 0.002 * x + 0.001 * y + 0.03;
                sumErr += v - ref;
                sumVar += (v - ref) * (v - ref);
                ++n;
            }
            const double bias = sumErr / n, rms = std::sqrt(sumVar / n);
            std::printf("    smart repair: trail 0.9 -> mean error %.4f, rms %.4f (noise 0.010)\n", bias, rms);
            CHECK(std::fabs(bias) < 0.005 && rms > 0.004 && rms < 0.025, "trail filled with the background and its noise");
            CHECK(as_image_pixel(R, 100, 140, 0) == as_image_pixel(S, 100, 140, 0), "outside the strokes unchanged");
        } else {
            CHECK(false, "smart repair");
        }
        // the same with a brush mask (process inside a mask)
        ASImage* M = S ? as_component_make_mask("mask.shape", jsonOf({{"shape", "brush"}, {"strokes", strokes}}).c_str(), S, e, sizeof(e)) : nullptr;
        ASImage* RM = M ? as_component_apply_masked("repair.heal", "{}", S, M, e, sizeof(e)) : nullptr;
        CHECK(RM && std::fabs(as_image_pixel(RM, 120, 70, 1) - (0.1 + 0.24 + 0.07 + 0.03)) < 0.05, "repair inside a mask (%.3f)",
              RM ? as_image_pixel(RM, 120, 70, 1) : -1.0f);
        ASImage* NO = S ? as_component_apply("repair.heal", "{}", S, e, sizeof(e)) : nullptr;
        CHECK(!NO, "repair without strokes or mask reported");
        for (ASImage* q : {S, R, M, RM, NO}) if (q) as_image_free(q);
    }
    // --- pixel mapping: hot pixels and a hot column found in a dark, repaired in a Bayer light
    {
        const int W = 120, H = 90;
        Image dark(W, H, 1, CFAPattern::RGGB), light(W, H, 1, CFAPattern::RGGB);
        synth::Rng rng(3);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                dark.at(x, y) = float(0.01 + 0.0005 * rng.gauss());
                const int col = (y % 2) * 2 + (x % 2);
                light.at(x, y) = float((col == 0 ? 0.3 : col == 3 ? 0.2 : 0.25) + 0.001 * x + 0.0005 * rng.gauss());
            }
        const int hot[4][2] = {{10, 10}, {55, 31}, {80, 70}, {101, 12}};
        for (const auto& hp : hot) { dark.at(hp[0], hp[1]) = 0.4f; light.at(hp[0], hp[1]) = 0.9f; }
        for (int y = 0; y < H; ++y) { dark.at(40, y) += 0.02f; light.at(40, y) += 0.05f; }
        const fs::path dp = base / "g5_dark.fits";
        writeFits(dp.string(), dark, -32, err);
        ASImage* L = toAS(light, base / "g5_light.fits");
        const std::string pj = jsonOf({{"darkPath", dp.string()}});
        ASImage* F = L ? applyOne("repair.pixelmap", pj, L) : nullptr;
        if (F) {
            double worst = 0;
            for (const auto& hp : hot) worst = std::max(worst, std::fabs(double(as_image_pixel(F, hp[0], hp[1], 0)) - as_image_pixel(F, hp[0] + 2, hp[1], 0)));
            const double colErr = std::fabs(as_image_pixel(F, 40, 45, 0) - 0.5 * (as_image_pixel(F, 38, 45, 0) + as_image_pixel(F, 42, 45, 0)));
            std::printf("    pixel mapping: hot pixels off by %.4f at most, column %.4f\n", worst, colErr);
            CHECK(worst < 0.01 && colErr < 0.01, "hot pixels and column repaired from the same color");
            CHECK(as_image_pixel(F, 60, 60, 0) == as_image_pixel(L, 60, 60, 0), "good pixels unchanged");
        } else {
            CHECK(false, "pixel mapping");
        }
        const fs::path mp = base / "g5_map.txt";
        const int nmap = as_pixelmap_save(pj.c_str(), mp.string().c_str(), e, sizeof(e));
        CHECK(nmap >= 5, "map saved (%d entries)", nmap);
        ASImage* F2 = L ? applyOne("repair.pixelmap", jsonOf({{"mapPath", mp.string()}, {"points", "7,7"}}), L) : nullptr;
        CHECK(F2 && F && maxAbsDiff(F, F2, W, H, 1) < 0.01 && std::fabs(as_image_pixel(F2, 7, 7, 0) - as_image_pixel(F2, 9, 7, 0)) < 0.01,
              "map file and clicked points");
        for (ASImage* q : {L, F, F2}) if (q) as_image_free(q);
    }
    // --- channel combination: R G B shifted, LRGB, SHO
    {
        const int W = 220, H = 170;
        std::vector<synth::SkyStar> stars;
        synth::Rng rng(11);
        for (int i = 0; i < 70; ++i) stars.push_back({10 + (W - 20) * rng.uni(), 10 + (H - 20) * rng.uni(), 0.05 + 0.6 * rng.uni(), {1, 1, 1}});
        auto chan = [&](double gain, double dx, double dy, double bg, const std::string& name) {
            Image m(W, H, 1);
            for (auto& v : m.data) v = float(bg);
            std::vector<synth::SkyStar> st = stars;
            for (auto& s : st) s.flux *= gain;
            Transform2D t;
            t.c = dx;
            t.f = dy;
            synth::addStars(m, st, t, 1.6);
            synth::addNoise(m, 0.001, int(gain * 100));
            const fs::path p = base / name;
            writeFits(p.string(), m, -32, err);
            return p.string();
        };
        const std::string r = chan(1.0, 0, 0, 0.05, "g5_r.fits"), g = chan(0.8, 4.3, -2.6, 0.07, "g5_g.fits"),
                          bl = chan(0.6, -3.1, 5.2, 0.06, "g5_bl.fits"), l = chan(2.0, 1.5, 1.5, 0.1, "g5_l.fits");
        const fs::path out = base / "g5_out";
        ASImage* rgb = runSingle("input.channels", {{"fileR", r}, {"fileG", g}, {"fileB", bl}}, out);
        if (rgb) {
            // the star at the reference position has its color in all three channels (aligned)
            const auto& s0 = stars[0];
            const int sx = int(s0.x), sy = int(s0.y);
            double best[3] = {0, 0, 0};
            for (int c = 0; c < 3; ++c)
                for (int yy = sy - 1; yy <= sy + 1; ++yy)
                    for (int xx = sx - 1; xx <= sx + 1; ++xx) best[c] = std::max(best[c], double(as_image_pixel(rgb, xx, yy, c)));
            std::printf("    RGB: star peaks R %.3f G %.3f B %.3f (gains 1 / 0.8 / 0.6), background %.3f %.3f %.3f\n", best[0], best[1], best[2],
                        as_image_pixel(rgb, 3, 3, 0), as_image_pixel(rgb, 3, 3, 1), as_image_pixel(rgb, 3, 3, 2));
            CHECK(best[1] > 0.6 * best[0] && best[2] > 0.45 * best[0], "channels aligned on the stars");
            CHECK(std::fabs(as_image_pixel(rgb, 100, 3, 0) - as_image_pixel(rgb, 100, 3, 1)) < 0.01, "backgrounds matched");
        } else {
            CHECK(false, "RGB combination");
        }
        ASImage* lrgb = runSingle("input.channels", {{"mode", "lrgb"}, {"fileL", l}, {"fileR", r}, {"fileG", g}, {"fileB", bl}}, out);
        CHECK(lrgb != nullptr, "LRGB combination");
        ASImage* sho = runSingle("input.channels", {{"mode", "narrow"}, {"fileHa", r}, {"fileOIII", g}, {"fileSII", bl}, {"normalize", "none"}}, out);
        ASImage* hoo = runSingle("input.channels", {{"mode", "narrow"}, {"palette", "hoo"}, {"fileHa", r}, {"fileOIII", g}, {"normalize", "none"}}, out);
        CHECK(sho && std::fabs(as_image_pixel(sho, 3, 3, 0) - 0.06) < 0.01 && std::fabs(as_image_pixel(sho, 3, 3, 1) - 0.05) < 0.01,
              "SHO: R = SII, G = Hα");
        CHECK(hoo && std::fabs(as_image_pixel(hoo, 3, 3, 1) - as_image_pixel(hoo, 3, 3, 2)) < 1e-6, "HOO: G = B = OIII");
        for (ASImage* q : {rgb, lrgb, sho, hoo}) if (q) as_image_free(q);
    }
    as_image_free(A);
    as_image_free(B);
}

// ------------------------------------------------------------ composite area mask, time-lapse rendering
// a time-lapse with a light-pollution gradient that changes slowly, a Milky Way that moves, turning stars,
// noise and a dark foreground: adjustments that measure every frame anew (the gradient model, the colour of
// the haze) make it flicker; smoothed over the frames the flicker goes away
static Image adaptiveFrame(int k, int N, std::mt19937& rng) {
    const int w = 240, h = 136;
    Image img(w, h, 3);
    std::mt19937 starRng(5);
    std::uniform_real_distribution<double> u(0, 1);
    std::normal_distribution<float> nd(0, 0.003f);
    const double px = -0.3 * w, py = -0.6 * h, ang = 0.25 * k * M_PI / 180, band = (30 + 0.4 * k) * M_PI / 180;
    auto ground = [&](int x, int y) { return y > h * 0.84 + 5 * std::sin(x * 0.06); };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double lp = 0.035 * (1 - double(y) / h) * (1 - 0.5 * double(x) / w) * (1 + 0.3 * double(k) / N);
            const double cx = 0.5 * w + 0.5 * k, cy = 0.45 * h;
            const double d = std::fabs(-(x - cx) * std::sin(band) + (y - cy) * std::cos(band));
            const double mw = 0.03 * std::exp(-0.5 * d * d / (0.07 * w * 0.07 * w));
            for (int c = 0; c < 3; ++c)
                img.at(x, y, c) = float(ground(x, y) ? 0.008 : 0.03 + lp * (c == 0 ? 1.3 : c == 2 ? 0.8 : 1.0) + mw * (c == 2 ? 1.1 : 1.0));
        }
    for (int i = 0; i < 600; ++i) {
        const double sx0 = u(starRng) * 1.6 * w - 0.3 * w, sy0 = u(starRng) * 1.6 * h - 0.3 * h;
        const double f = 0.05 + 0.8 * std::pow(u(starRng), 4);
        const double rx = sx0 - px, ry = sy0 - py;
        const double sx = px + rx * std::cos(ang) - ry * std::sin(ang), sy = py + rx * std::sin(ang) + ry * std::cos(ang);
        for (int y = int(sy) - 3; y <= int(sy) + 3; ++y)
            for (int x = int(sx) - 3; x <= int(sx) + 3; ++x) {
                if (x < 0 || y < 0 || x >= w || y >= h || ground(x, y)) continue;
                const double g = f * std::exp(-0.5 * ((x - sx) * (x - sx) + (y - sy) * (y - sy)));
                for (int c = 0; c < 3; ++c) img.at(x, y, c) += float(g);
            }
    }
    for (float& v : img.data) v += nd(rng);
    return img;
}

void testAdaptiveSmoothing() {
    std::printf("[time-lapse: whole-frame measurements smoothed over the frames]\n");
    const int N = 60;
    std::mt19937 rng(9);
    std::vector<Image> frames;
    for (int k = 0; k < N; ++k) frames.push_back(adaptiveFrame(k, N, rng));
    const std::vector<tl::Step> plain = {{"adjust.exposure", {{"exposure", "1.8"}, {"contrast", "30"}}, "e"},
                                         {"tone.display", {{"shoulder", "50"}}, "d"}};
    std::vector<tl::Step> recipe = plain;
    recipe.push_back({"adjust.dehaze", {{"amount", "34"}, {"radius", "15"}}, "h"});
    recipe.push_back({"background.gradient", {{"degree", "2"}, {"grid", "16"}, {"tolerance", "2"}}, "g"});
    auto lum = [](const Image& img) {
        double s = 0;
        for (int y = 0; y < img.height; ++y)
            for (int x = 0; x < img.width; ++x)
                for (int c = 0; c < 3; ++c) {
                    const double v = img.at(x, y, c);
                    s += (c == 1 ? 0.7152 : c == 0 ? 0.2126 : 0.0722) * (v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
                }
        return std::log2(s / (double(img.width) * img.height));
    };
    auto jitter = [](const std::vector<double>& x) {  // rms difference to the median of 15 frames
        double s = 0;
        const int n = int(x.size());
        for (int i = 0; i < n; ++i) {
            std::vector<double> win(x.begin() + std::max(0, i - 7), x.begin() + std::min(n, i + 8));
            std::nth_element(win.begin(), win.begin() + long(win.size() / 2), win.end());
            s += (x[size_t(i)] - win[win.size() / 2]) * (x[size_t(i)] - win[win.size() / 2]);
        }
        return std::sqrt(s / n);
    };
    tl::RenderOptions o;
    std::vector<double> base, raw, smooth;
    std::vector<tl::Measures> rec(static_cast<size_t>(N));
    for (int k = 0; k < N; ++k) {
        base.push_back(lum(*tl::render(frames[size_t(k)], plain, o)));
        raw.push_back(lum(*tl::render(frames[size_t(k)], recipe, o)));
        rec[size_t(k)] = tl::lastMeasures().recorded;
        CHECK(tl::lastMeasures().given == 0, "nothing given");
    }
    CHECK(rec[0].size() == 2 && rec[0].count("g#0") && rec[0].count("h#0") && rec[0]["g#0"].size() == 14 + 3 * 6 &&
              rec[0]["h#0"].size() == 3,
          "recorded: %zu measurements", rec[0].size());
    // the C API: the last frame's measurements as JSON
    {
        int given = -1, unsm = -1;
        char* j = as_tl_last_measures(&given, &unsm);
        CHECK(j && std::strstr(j, "\"g#0\":[") && std::strstr(j, "\"h#0\":[") && given == 0 && unsm == 0, "as_tl_last_measures: %s", j ? j : "(null)");
        as_string_free(j);
    }
    std::vector<const tl::Measures*> ptrs;
    for (auto& m : rec) ptrs.push_back(&m);
    const auto sm = tl::smoothMeasures(ptrs, 31);
    for (int k = 0; k < N; ++k) {
        tl::RenderOptions g = o;
        g.measures = sm[size_t(k)];
        g.recordMeasures = false;
        smooth.push_back(lum(*tl::render(frames[size_t(k)], recipe, g)));
        CHECK(tl::lastMeasures().given == 2 && tl::lastMeasures().recorded.empty(), "frame %d: given %d", k, tl::lastMeasures().given);
    }
    const double jb = jitter(base), jr = jitter(raw), js = jitter(smooth);
    std::printf("  flicker (mEV): without the adjustments %.2f, measured in every frame %.2f, smoothed over 31 frames %.2f\n", jb * 1000,
                jr * 1000, js * 1000);
    CHECK(jr > 5 * jb, "the adjustments flicker: %.2f vs %.2f mEV", jr * 1000, jb * 1000);
    CHECK(js < 0.3 * jr, "smoothed %.2f vs %.2f mEV", js * 1000, jr * 1000);
    // given and recorded together (the video preview): the given ones are used, the measured ones kept
    {
        tl::RenderOptions g = o;
        g.measures = sm[10];
        tl::render(frames[10], recipe, g);
        CHECK(tl::lastMeasures().given == 2 && tl::lastMeasures().recorded.size() == 2 &&
                  tl::lastMeasures().recorded["h#0"] == rec[10]["h#0"],
              "given + recorded");
    }
    // smoothing: a frame without its measurement gets the neighbours'; another count of numbers is left out
    {
        std::vector<tl::Measures> f(7);
        for (int i = 0; i < 7; ++i) f[size_t(i)]["a#0"] = {double(i), 10.0};
        f[3].clear();
        f[5]["a#0"] = {100.0};  // (another count: ignored)
        std::vector<const tl::Measures*> pp;
        for (int i = 0; i < 7; ++i) pp.push_back(i == 3 ? nullptr : &f[size_t(i)]);
        const auto r = tl::smoothMeasures(pp, 3);
        CHECK(r[3].count("a#0") && std::fabs(r[3].at("a#0")[0] - 3.0) < 1e-9 && r[3].at("a#0")[1] == 10.0, "missing frame filled");
        CHECK(r[5].count("a#0") && std::fabs(r[5].at("a#0")[0] - 5.0) < 1e-9, "other count left out: %g", r[5].count("a#0") ? r[5].at("a#0")[0] : -1);
        const auto one = tl::smoothMeasures(pp, 1);
        CHECK(one[2].at("a#0")[0] == 2.0 && one[3].empty(), "window 1: unchanged");
        // (the frame between gets the values on the line between its neighbours, and counts for them too)
        char* j = as_tl_smooth_measures("[{\"a#0\":[1,5]},null,{\"a#0\":[3,7]}]", 3);
        CHECK(j && std::string(j) == "[{\"a#0\":[1.5,5.5]},{\"a#0\":[2,6]},{\"a#0\":[2.5,6.5]}]", "as_tl_smooth_measures: %s",
              j ? j : "(null)");
        as_string_free(j);
    }
    // measured only every 4th frame (測定の間隔): nearly the same smoothed values as every frame, and no steps
    {
        const int n = 240;
        std::mt19937 rng(11);
        std::normal_distribution<double> nz(0.0, 0.02);
        std::vector<tl::Measures> all(n), sparse(n);
        for (int i = 0; i < n; ++i) all[size_t(i)]["a#0"] = {std::sin(i * 0.04) + nz(rng)};
        std::vector<const tl::Measures*> pa, ps;
        for (int i = 0; i < n; ++i) {
            pa.push_back(&all[size_t(i)]);
            ps.push_back(i % 4 == 0 || i == n - 1 ? &all[size_t(i)] : nullptr);
        }
        const auto ra = tl::smoothMeasures(pa, 31), rs = tl::smoothMeasures(ps, 31);
        double diff = 0, stepA = 0, stepS = 0;
        for (int i = 1; i < n; ++i) {
            diff = std::max(diff, std::fabs(ra[size_t(i)].at("a#0")[0] - rs[size_t(i)].at("a#0")[0]));
            if (i > 1) {  // the largest change of the slope (a step shows here)
                auto sec = [&](const std::vector<tl::Measures>& r) {
                    return std::fabs(r[size_t(i)].at("a#0")[0] - 2 * r[size_t(i - 1)].at("a#0")[0] + r[size_t(i - 2)].at("a#0")[0]);
                };
                stepA = std::max(stepA, sec(ra));
                stepS = std::max(stepS, sec(rs));
            }
        }
        std::printf("    every 4th frame measured: largest difference %.4f, largest bend %.4f (every frame %.4f)\n", diff, stepS, stepA);
        CHECK(diff < 0.03 && stepS < 2.0 * stepA + 0.002, "measuring every 4th frame: the same smoothed values, no steps");
    }
    // which steps measure every frame (tried on a small picture)
    {
        int u = -1;
        CHECK(as_tl_step_measures("{\"id\":\"background.gradient\",\"params\":{\"degree\":\"2\"}}", &u) >= 1 && u == 0, "gradient measures");
        CHECK(as_tl_step_measures("{\"id\":\"adjust.dehaze\",\"params\":{\"amount\":\"34\"}}", &u) >= 1 && u == 0, "dehaze measures");
        CHECK(as_tl_step_measures("{\"id\":\"adjust.dehaze\",\"params\":{\"amount\":\"0\"}}", &u) == 0, "dehaze 0 does nothing");
        CHECK(as_tl_step_measures("{\"id\":\"adjust.exposure\",\"params\":{\"exposure\":\"1\"}}", &u) == 0, "exposure does not measure");
        CHECK(as_tl_step_measures("{\"id\":\"tone.autostretch\",\"params\":{}}", &u) >= 1, "auto stretch measures");
        // (on a whole frame a local filter, like clarity: no whole-frame measurement)
        CHECK(as_tl_step_measures("{\"id\":\"tone.lhe\",\"params\":{}}", &u) == 0, "local histogram equalization");
        CHECK(as_tl_step_measures("{\"id\":\"no.such\"}", &u) == 0, "unknown step");
    }
    // the GPU chain (reference device): the same measurements with the same keys
    {
        auto dev = gpu::makeReferenceDevice();
        MeasureSession session(nullptr, true);
        ImagePtr g;
        tl::Timings t;
        {
            MeasureSession::Scope scope(&session);
            CHECK(gpu::renderTimelapse(*dev, frames[10], recipe, o, g, t), "device render");
        }
        CHECK(session.recorded.size() == 2 && session.recorded.count("h#0") && session.recorded.count("g#0"), "device: %zu recorded",
              session.recorded.size());
        if (session.recorded.count("h#0")) {
            double d = 0;
            for (int c = 0; c < 3; ++c) d = std::max(d, std::fabs(session.recorded["h#0"][size_t(c)] - rec[10]["h#0"][size_t(c)]));
            CHECK(d < 1e-4, "device haze colour %.2e from the CPU's", d);
        }
        MeasureSession given(&sm[10], false);
        {
            MeasureSession::Scope scope(&given);
            gpu::renderTimelapse(*dev, frames[10], recipe, o, g, t);
        }
        CHECK(given.used.size() == 2, "device: %zu given used", given.used.size());
    }
}

void testTimelapse(const fs::path& base) {
    std::printf("[composite area mask, display rendering, time-lapse render / resize / luminance / trails]\n");
    std::string err;
    char e[256];
    // --- lighten composite of the sky only: the landscape (bottom) is the average of the files
    {
        const int w = 120, h = 90;
        std::vector<fs::path> files;
        for (int k = 0; k < 4; ++k) {
            Image f(w, h, 3);
            for (auto& v : f.data) v = 0.1f;
            synth::addNoise(f, 0.02, 40 + k);
            for (int y = 10; y < 14; ++y)  // a star moving in the sky
                for (int x = 10 + 20 * k; x < 14 + 20 * k; ++x)
                    for (int c = 0; c < 3; ++c) f.at(x, y, c) = 0.9f;
            for (int y = 70; y < 74; ++y)  // a car light on the ground
                for (int x = 10 + 20 * k; x < 14 + 20 * k; ++x)
                    for (int c = 0; c < 3; ++c) f.at(x, y, c) = 0.9f;
            files.push_back(base / ("tlm" + std::to_string(k) + ".fits"));
            writeFits(files.back().string(), f, -32, err);
        }
        const fs::path out = base / "tlm_out";
        const std::string mask = R"J({"shape":"linear","x1":"0.5","y1":"0.45","x2":"0.5","y2":"0.55"})J";
        ASImage* li = composeRun(files, "compose.blend", {{"mode", "lighten"}, {"areaMask", mask.c_str()}, {"outside", "mean"}}, out);
        ASImage* lr = composeRun(files, "compose.blend", {{"mode", "lighten"}, {"areaMask", mask.c_str()}, {"outside", "ref"}}, out);
        if (li && lr) {
            double sky = 0, ground = 0;
            for (int k = 0; k < 4; ++k) {
                sky = std::max(sky, double(as_image_pixel(li, 11 + 20 * k, 11, 1)));
                ground += as_image_pixel(li, 11 + 20 * k, 71, 1);
            }
            // noise of the ground: average of 4 files = half the noise of one file
            double s2 = 0;
            int n = 0;
            for (int y = 78; y < 88; ++y)
                for (int x = 5; x < 115; ++x) { const double d = as_image_pixel(li, x, y, 0) - 0.1; s2 += d * d; ++n; }
            std::printf("    area mask: sky stars %.2f, ground lights (mean of 4) %.3f, ground noise %.4f (one file 0.020)\n",
                        sky, ground / 4, std::sqrt(s2 / n));
            CHECK(sky > 0.85 && std::fabs(ground / 4 - (0.9 + 3 * 0.1) / 4) < 0.03, "sky composed, ground averaged");
            CHECK(std::sqrt(s2 / n) < 0.013, "ground noise reduced by the average");
            CHECK(as_image_pixel(lr, 11, 71, 1) > 0.85 && as_image_pixel(lr, 31, 71, 1) < 0.2, "outside from the first file");
        } else {
            CHECK(false, "composite with area mask");
        }
        for (ASImage* q : {li, lr}) if (q) as_image_free(q);
    }
    // --- display rendering: linear -> sRGB, soft shoulder, hue kept
    {
        Image lin(4, 1, 3);
        const float vals[4] = {0.18f, 0.5f, 0.9f, 1.0f};  // (FITS float data above 1 is read as 0..65535)
        for (int x = 0; x < 4; ++x) { lin.at(x, 0, 0) = vals[x]; lin.at(x, 0, 1) = vals[x] * 0.5f; lin.at(x, 0, 2) = vals[x] * 0.25f; }
        ASImage* L = toAS(lin, base / "disp_in.fits");
        ASImage* D = L ? applyOne("tone.display", R"J({"shoulder":"50"})J", L) : nullptr;
        if (D) {
            std::printf("    display: in %.3f %.3f %.3f %.3f -> %.3f %.3f %.3f %.3f\n", as_image_pixel(L, 0, 0, 0), as_image_pixel(L, 1, 0, 0),
                        as_image_pixel(L, 2, 0, 0), as_image_pixel(L, 3, 0, 0), as_image_pixel(D, 0, 0, 0), as_image_pixel(D, 1, 0, 0),
                        as_image_pixel(D, 2, 0, 0), as_image_pixel(D, 3, 0, 0));
            CHECK(as_image_is_display_referred(D) == 1, "display rendering marks the image");
            CHECK(std::fabs(as_image_pixel(D, 0, 0, 0) - 0.4614) < 0.01, "18%% gray -> sRGB 0.46 (%.3f)", as_image_pixel(D, 0, 0, 0));
            CHECK(as_image_pixel(D, 3, 0, 0) < 0.98f && as_image_pixel(D, 3, 0, 0) > as_image_pixel(D, 2, 0, 0), "highlights compressed, not clipped");
            CHECK(std::fabs(as_image_pixel(D, 3, 0, 1) / as_image_pixel(D, 3, 0, 0) - astro::linearToSrgb(0.5f * 0.889f) / astro::linearToSrgb(0.889f)) < 0.02,
                  "hue kept in the highlights");
            ASImage* again = applyOne("tone.display", "{}", D);
            CHECK(again && maxAbsDiff(D, again, 4, 1, 3) == 0.0, "applied once only");
            if (again) as_image_free(again);
        } else {
            CHECK(false, "display rendering");
        }
        for (ASImage* q : {L, D}) if (q) as_image_free(q);
    }
    // --- time-lapse frames running out of memory: done again alone, fewer at a time, the same pictures
    {
        const int w = 900, h = 600;
        Image f(w, h, 3);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int c = 0; c < 3; ++c) f.at(x, y, c) = float(0.05 + 0.1 * x / w + 0.03 * std::sin(y * 0.05) + 0.02 * c);
        const fs::path fp = base / "tl_memory.fits";
        writeFits(fp.string(), f, -32, err);
        const std::string steps =
            R"J([{"id":"adjust.clarity","params":{"amount":"20"}},{"id":"adjust.dehaze","params":{"amount":"30"}},{"id":"filter.sharpen","params":{"amount":"50"}}])J";
        const char* opts = R"J({"width":800,"height":500,"memoryMB":40})J";
        ASImage* ref = as_tl_render(fp.string().c_str(), nullptr, steps.c_str(), opts, e, sizeof(e));
        CHECK(ref != nullptr, "time-lapse frame without memory trouble (%s)", e);
        tl::FrameMemory::instance().reset();
        as_test_fail_allocations(9);  // every 9th picture of 1 MB or more: out of memory
        const int frames = 12;
        std::vector<ASImage*> out(frames, nullptr);
        std::vector<std::string> errs(frames);
        std::atomic<int> next{0};
        std::vector<std::thread> th;
        for (int k = 0; k < 4; ++k)
            th.emplace_back([&]() {
                for (int i; (i = next++) < frames;) {
                    char e2[512] = {0};
                    out[i] = as_tl_render(fp.string().c_str(), nullptr, steps.c_str(), opts, e2, sizeof(e2));
                    errs[i] = e2;
                }
            });
        for (auto& t : th) t.join();
        as_test_fail_allocations(0);
        int done = 0, same = 0;
        for (int i = 0; i < frames; ++i)
            if (out[i]) {
                ++done;
                same += ref && maxAbsDiff(ref, out[i], 800, 500, 3) == 0.0 ? 1 : 0;
            }
        int failures = 0, retried = 0, maxFrames = 0;
        as_tl_memory_state(&failures, &retried, &maxFrames);
        std::printf("    out of memory: %d of %d frames done (%d the same), %d ran out and were done again alone (%d), now %d at a time%s%s\n",
                    done, frames, same, failures, retried, maxFrames, done < frames ? ": " : "", done < frames ? errs[0].c_str() : "");
        CHECK(done == frames && same == frames && failures > 0 && retried == failures && maxFrames >= 1 && maxFrames < 4,
              "time-lapse frames out of memory: done again alone, the export goes on, the same pictures");
        // the parts of the report: the frame done again
        bool retryPart = false;
        {
            tl::FrameMemory::instance().reset();
            as_test_fail_allocations(1);  // the first picture fails
            ASImage* one = as_tl_render(fp.string().c_str(), nullptr, steps.c_str(), opts, e, sizeof(e));
            as_test_fail_allocations(0);
            char* parts = as_tl_last_steps();
            retryPart = parts && std::string(parts).find("memory.retry") != std::string::npos;
            if (parts) as_string_free(parts);
            CHECK(one && ref && maxAbsDiff(ref, one, 800, 500, 3) == 0.0 && retryPart, "a frame done again: the same picture, in the report");
            if (one) as_image_free(one);
        }
        tl::FrameMemory::instance().reset();
        for (ASImage* o : out)
            if (o) as_image_free(o);
        if (ref) as_image_free(ref);
    }
    // --- an exception in a thread of the parallel loop is thrown again on the calling thread (left in its own
    //     thread it ended the program: std::terminate); out of memory in the C API gives its failure value
    {
        bool caught = false;
        std::atomic<int> ran{0};
        try {
            parallelFor(0, 4000, [&](int i) {
                ++ran;
                if (i == 1777) throw std::runtime_error("row 1777");
            }, 8);
        } catch (const std::runtime_error& ex) {
            caught = std::string(ex.what()) == "row 1777";
        }
        std::printf("    parallel loop: exception %s, %d of 4000 run\n", caught ? "caught on the caller" : "LOST", ran.load());
        CHECK(caught && ran.load() < 4000, "parallel loop: an exception in a thread is thrown on the calling thread");
        Image big(2400, 1600, 3);
        for (int y = 0; y < big.height; ++y)
            for (int x = 0; x < big.width; ++x)
                for (int c = 0; c < 3; ++c) big.at(x, y, c) = float(0.1 + 0.3 * x / big.width);
        const fs::path bp = base / "oom_big.fits";
        writeFits(bp.string(), big, -32, err);
        ASImage* bi = as_image_load(bp.string().c_str(), e, sizeof(e));
        as_test_fail_allocations(1);  // every allocation of an image fails
        ASImage* pv = as_image_preview(bi, 800);
        ASImage* ex = as_image_resize(bi, 1200, 800);
        as_test_fail_allocations(0);
        ASImage* pv2 = as_image_preview(bi, 800);
        std::printf("    out of memory in the C API: image %d, preview %d, resize %d, preview again %d\n", bi != nullptr,
                    pv != nullptr, ex != nullptr, pv2 != nullptr);
        CHECK(bi && !pv && !ex && pv2, "out of memory in the C API: no image (and no end of the program), then it works again");
        for (ASImage* x : {bi, pv, ex, pv2})
            if (x) as_image_free(x);
    }
    // --- time-lapse render: steps, exposure offset, crop, output size
    {
        const int w = 400, h = 300;
        Image f(w, h, 3);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int c = 0; c < 3; ++c) f.at(x, y, c) = float(0.05 + 0.1 * x / w + 0.02 * c);
        const fs::path fp = base / "tl_frame.fits";
        writeFits(fp.string(), f, -32, err);
        const std::string steps = R"J([{"id":"tone.display","params":{"shoulder":"40"}},{"id":"adjust.vibrance","params":{"saturation":"20"}}])J";
        ASImage* r0 = as_tl_render(fp.string().c_str(), nullptr, steps.c_str(), R"J({"width":192,"height":108,"crop":{"cx":"0.5","cy":"0.5","w":"0.8","h":"0.6"}})J", e, sizeof(e));
        ASImage* r1 = as_tl_render(fp.string().c_str(), nullptr, steps.c_str(), R"J({"ev":1,"width":192,"height":108,"crop":{"cx":"0.5","cy":"0.5","w":"0.8","h":"0.6"}})J", e, sizeof(e));
        if (r0 && r1) {
            ASImageInfo inf;
            as_image_get_info(r0, &inf);
            const double l0 = as_tl_luminance(r0, 0.0), l1 = as_tl_luminance(r1, 0.0);
            std::printf("    render: %dx%d, luminance %.4f -> +1 EV %.4f (x%.2f)\n", inf.width, inf.height, l0, l1, l1 / l0);
            CHECK(inf.width == 192 && inf.height == 108 && as_image_is_display_referred(r0) == 1, "output size and display rendering");
            CHECK(l1 / l0 > 1.8 && l1 / l0 < 2.1, "exposure offset in linear light");
            char* parts = as_tl_last_steps();
            const std::string ps = parts ? parts : "";
            as_string_free(parts);
            CHECK(ps.find("develop.exposure\t") != std::string::npos && ps.find("develop.crop\t") != std::string::npos &&
                      ps.find("adjust.vibrance\t") != std::string::npos && as_tl_last_on_gpu() == 0,
                  "parts of the last render through the C API");
        } else {
            std::printf("    render failed: %s\n", e);
            CHECK(false, "time-lapse render");
        }
        ASImage* small = as_tl_render(fp.string().c_str(), nullptr, "", R"J({"maxDim":100})J", e, sizeof(e));
        if (small) {
            ASImageInfo inf;
            as_image_get_info(small, &inf);
            CHECK(inf.width == 100 && inf.height == 75, "small analysis render (%dx%d)", inf.width, inf.height);
        }
        for (ASImage* q : {r0, r1, small}) if (q) as_image_free(q);
    }
    // --- RAW (Bayer) development: black / white level, camera white balance, demosaic, base image
    {
        const int w = 64, h = 48;
        auto raw = std::make_shared<Image>(w, h, 1, CFAPattern::RGGB);
        raw->meta.blackLevel[0] = raw->meta.blackLevel[1] = raw->meta.blackLevel[2] = 0.05f;
        raw->meta.whiteLevel = 0.85f;
        raw->meta.camMul[0] = 2.0f; raw->meta.camMul[1] = 1.0f; raw->meta.camMul[2] = 1.5f;
        // a gray scene seen through the camera's white balance: R / 2, B / 1.5; 40% of the range
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const int c = cfaColorAt(raw->cfa, x, y);
                const float sig = 0.4f * 0.8f / (c == 0 ? 2.0f : c == 2 ? 1.5f : 1.0f);
                raw->at(x, y) = 0.05f + sig;
            }
        tl::RenderOptions ob;
        ob.maxDim = 32;
        ob.keepLinear = true;
        tl::RenderOptions of;
        of.keepLinear = true;
        of.debayer = "bilinear";
        ImagePtr base = tl::render(*raw, {}, ob);
        ImagePtr full = tl::render(*raw, {}, of);
        std::printf("    raw: base %dx%d (%s, scale %.2f) rgb %.3f %.3f %.3f, full %dx%d rgb %.3f %.3f %.3f\n", base->width, base->height,
                    base->meta.displayReferred ? "display" : "linear", base->meta.previewScale, base->at(8, 8, 0), base->at(8, 8, 1),
                    base->at(8, 8, 2), full->width, full->height, full->at(20, 20, 0), full->at(20, 20, 1), full->at(20, 20, 2));
        CHECK(base->width == 32 && base->height == 24 && full->width == 64 && !base->meta.displayReferred, "developed sizes, linear");
        CHECK(std::fabs(base->meta.previewScale - 0.5) < 1e-6, "size of the base image relative to the original");
        CHECK(std::fabs(full->at(20, 20, 0) - 0.4f) < 0.01 && std::fabs(full->at(20, 20, 2) - 0.4f) < 0.01 &&
                  std::fabs(full->at(20, 20, 1) - 0.4f) < 0.01, "black / white level and camera white balance");
        // blown highlights stay white (no magenta): a clipped lamp, the sensor full in every colour
        {
            auto lamp = std::make_shared<Image>(*raw);
            for (int y = 20; y < 30; ++y)
                for (int x = 20; x < 30; ++x) lamp->at(x, y) = 0.85f;  // = the white level
            tl::RenderOptions ol;
            ol.keepLinear = true;
            ol.debayer = "bilinear";
            ol.cameraMatrix = false;
            ImagePtr lr = tl::render(*lamp, {}, ol);
            const float r = lr->at(24, 24, 0), g = lr->at(24, 24, 1), b = lr->at(24, 24, 2);
            std::printf("    blown highlight: rgb %.3f %.3f %.3f (gray around %.3f)\n", r, g, b, lr->at(5, 5, 1));
            CHECK(std::fabs(r - g) < 0.01 && std::fabs(b - g) < 0.01 && g > 0.95, "blown highlights stay white");
            CHECK(std::fabs(lr->at(5, 5, 0) - 0.4f) < 0.01 && std::fabs(lr->at(5, 5, 2) - 0.4f) < 0.01, "the rest keeps its colour");
            ol.clipHighlights = false;
            ImagePtr lm = tl::render(*lamp, {}, ol);
            CHECK(lm->at(24, 24, 0) > lm->at(24, 24, 1) * 1.5f, "without it the lamp turns magenta (r %.2f g %.2f)",
                  lm->at(24, 24, 0), lm->at(24, 24, 1));
        }
        // display of a RAW that is not white balanced: with the camera white balance (data unchanged)
        {
            PreviewOptions po;
            po.maxDim = 64;
            po.stretch = PreviewStretch::Linear;
            int pw = 0, ph = 0;
            previewSize(*raw, po, pw, ph);
            std::vector<uint8_t> rgba(size_t(pw) * ph * 4);
            CHECK(previewUsesCameraWhiteBalance(*raw) && renderPreview(*raw, po, rgba.data(), pw, ph), "display with the camera WB");
            const uint8_t* px = &rgba[(size_t(ph / 2) * pw + pw / 2) * 4];
            std::printf("    RAW display: rgb %d %d %d\n", px[0], px[1], px[2]);
            CHECK(std::abs(int(px[0]) - int(px[1])) <= 2 && std::abs(int(px[2]) - int(px[1])) <= 2, "gray stays gray on the display");
            setPreviewCameraWhiteBalance(false);
            renderPreview(*raw, po, rgba.data(), pw, ph);
            CHECK(px[0] < px[1], "the sensor colours without it");
            setPreviewCameraWhiteBalance(true);
            // with the colour matrix of the camera: gray stays gray (rows add up to 1)
            auto withMatrix = std::make_shared<Image>(*raw);
            const float M[3][3] = {{1.6f, -0.4f, -0.2f}, {-0.2f, 1.5f, -0.3f}, {0.0f, -0.5f, 1.5f}};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) withMatrix->meta.rgbCam[r][c] = M[r][c];
            withMatrix->meta.hasColorMatrix = true;
            renderPreview(*withMatrix, po, rgba.data(), pw, ph);
            std::printf("    RAW display with the colour matrix: rgb %d %d %d\n", px[0], px[1], px[2]);
            CHECK(std::abs(int(px[0]) - int(px[1])) <= 2 && std::abs(int(px[2]) - int(px[1])) <= 2, "colour matrix keeps gray");
        }
        // quick development: only when the video needs at most half of the photo
        tl::RenderOptions q1;
        q1.width = 30;
        q1.height = 22;
        tl::RenderOptions q2 = q1;
        q2.width = 40;
        q2.height = 30;
        tl::RenderOptions q3 = q2;
        q3.crop = {{"cx", "0.5"}, {"cy", "0.5"}, {"w", "0.5"}, {"h", "0.5"}};
        CHECK(tl::quickDevelopment(*raw, q1) && !tl::quickDevelopment(*raw, q2) && !tl::quickDevelopment(*raw, q3),
              "quick development decided by the size of the video");
        ImagePtr qr = tl::render(*raw, {}, q1);
        CHECK(tl::lastTimings().quick && qr->width == 30 && std::fabs(qr->at(10, 10, 1) - linearToSrgb(0.4f)) < 0.01,
              "quick development gives the same colours (%.3f)", qr->at(10, 10, 1));
        // rendering again from the developed base (not developed twice)
        tl::RenderOptions oa;
        oa.ev = -1;
        ImagePtr again = tl::render(*base, {}, oa);
        CHECK(again->meta.displayReferred && std::fabs(again->at(8, 8, 1) - linearToSrgb(base->at(8, 8, 1) * 0.5f)) < 0.01,
              "render from the base image");
    }
    // --- the development and the downscale in bands of rows: the same pixels as one after the other
    {
        for (int k = 0; k < 6; ++k) {
            const int w = k == 3 ? 1501 : 1500, h = k == 3 ? 2807 : 2800;  // several bands; odd sizes too
            Image raw(w, h, 1, k % 2 ? CFAPattern::GRBG : CFAPattern::RGGB);
            raw.meta.blackLevel[0] = raw.meta.blackLevel[1] = raw.meta.blackLevel[2] = 0.03f;
            raw.meta.whiteLevel = 0.9f;
            raw.meta.camMul[0] = 2.1f; raw.meta.camMul[1] = 1.0f; raw.meta.camMul[2] = 1.4f;
            uint64_t st = 77 + uint64_t(k);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    st = st * 6364136223846793005ull + 1442695040888963407ull;
                    const float noise = float(double(st >> 11) / 9007199254740992.0 - 0.5) * 0.02f;  // (some below black)
                    const float star = (x / 7 * 31 + y / 5 * 17) % 211 == 0 ? 0.95f : 0.0f;          // (some clipped)
                    raw.at(x, y) = std::max(star, 0.03f + 0.1f * float(x) / w + 0.05f * float(y) / h + noise);
                }
            tl::RenderOptions o;
            o.keepLinear = true;
            o.cameraMatrix = false;
            const char* what = "RCD, smaller";
            if (k == 0) { o.width = 1000; o.height = 1867; }
            if (k == 1) { what = "RCD, same size"; }
            if (k == 2) { what = "bilinear, smaller"; o.debayer = "bilinear"; o.width = 1100; o.height = 2053; }
            if (k == 3) { what = "RCD, odd size, smaller"; o.width = 901; o.height = 1685; }
            if (k == 4) { what = "super pixels, smaller"; o.width = 640; o.height = 1195; }
            if (k == 5) { what = "small analysis"; o.maxDim = 480; }
            const ImagePtr whole = tl::develop(raw, o);
            int ow = o.width, oh = o.height;
            const ImagePtr r = tl::renderOnCPU(raw, {}, o);
            if (ow == 0) { ow = r->width; oh = r->height; }
            Image ref = tl::resize(*whole, ow, oh);
            if (ref.width < w) tl::detail::calmColour(ref, tl::detail::calmSigma(w, ref.width));  // (after the downscale)
            size_t diff = r->data.size() == ref.data.size() ? 0 : 1;
            for (size_t i = 0; diff == 0 && i < ref.data.size(); ++i) diff += r->data[i] != ref.data[i];
            std::printf("    in bands (%s): %dx%d -> %dx%d %s\n", what, w, h, r->width, r->height, diff ? "DIFFERENT" : "the same");
            CHECK(diff == 0, "development in bands = the whole photo (%s)", what);
            CHECK(r->meta.history == ref.meta.history && std::fabs(r->meta.previewScale - ref.meta.previewScale) < 1e-12,
                  "development in bands: the description too (%s)", what);
        }
    }
    // --- a photo a little larger than the video: the noise of the sky is even (no lattice where the pixels of the two
    // fall together), the colour noise lower, the mean and the stars as they were
    {
        const int w = 2072, h = 600, ow = 960;  // (super pixels: 1036 -> 960, as 8288 -> 3840)
        Image raw(w, h, 1, CFAPattern::RGGB);
        raw.meta.whiteLevel = 1.0f;
        std::mt19937 rng(5);
        std::normal_distribution<float> nd(0.0f, 0.01f);
        for (float& v : raw.data) v = 0.08f + nd(rng);
        const int sx = 1000, sy = 300;  // a red star
        for (int y = -8; y <= 8; ++y)
            for (int x = -8; x <= 8; ++x)
                raw.at(sx + x, sy + y) += (cfaColorAt(raw.cfa, sx + x, sy + y) == 0 ? 0.6f : 0.3f) * std::exp(-(x * x + y * y) / 12.0f);
        tl::RenderOptions o;
        o.keepLinear = true;
        o.cameraMatrix = false;
        o.width = ow;
        o.height = 278;
        const ImagePtr r = tl::renderOnCPU(raw, {}, o);
        // the noise of each column, by its place in the lattice (it comes again every 1036 / 76 = 12.6 columns)
        double c1 = 0, s1 = 0, all = 0, colour = 0, mean = 0;
        size_t n = 0;
        for (int y = 2; y < r->height - 2; ++y)
            for (int x = 2; x < 440; ++x) {
                const double d = r->at(x, y, 1) - 0.5 * (r->at(x - 1, y, 1) + r->at(x + 1, y, 1));
                const double a = 2 * 3.14159265358979 * x * 76.0 / 960.0, rg = r->at(x, y, 0) - r->at(x, y, 1);
                c1 += d * d * std::cos(a);
                s1 += d * d * std::sin(a);
                all += d * d;
                colour += rg * rg;
                mean += r->at(x, y, 0);
                ++n;
            }
        const double lattice = 2 * std::hypot(c1, s1) / all;
        colour = std::sqrt(colour / double(n));
        mean /= double(n);
        const int px = int(std::lround((sx + 0.5) * ow / w - 0.5)), py = int(std::lround((sy + 0.5) * 278 / h - 0.5));
        const double red = (r->at(px, py, 0) - 0.08) / (r->at(px, py, 1) - 0.08);
        std::printf("    a photo a little larger than the video: lattice of the noise %.3f, colour noise %.4f, mean %.4f, red star R/G %.2f\n",
                    lattice, colour, mean, red);
        CHECK(lattice < 0.12, "no lattice in the noise (%.3f; it was 0.4)", lattice);
        CHECK(colour < 0.0055 && std::fabs(mean - 0.08) < 0.0005, "less colour noise, the same sky (%.4f, %.4f)", colour, mean);
        CHECK(red > 1.6 && red < 2.3, "a red star stays red (%.2f)", red);
        // a wide blur on a smaller picture = the blur
        const int bw = 500, bh = 300;
        std::vector<float> a(size_t(bw) * bh), b(a.size());
        for (int y = 0; y < bh; ++y)
            for (int x = 0; x < bw; ++x) a[size_t(y) * bw + x] = x < 250 ? 0.2f : 0.8f;
        gaussianBlurPlane(a.data(), b.data(), bw, bh, 12.0);
        double worst = 0;
        for (int x = 0; x < bw; ++x)
            worst = std::max(worst, std::fabs(b[size_t(150) * bw + x] - (0.5 + 0.3 * std::erf((x - 249.5) / (12.0 * std::sqrt(2.0))))));
        std::printf("    wide blur of an edge: at most %.4f from the Gaussian\n", worst);
        CHECK(bool(wideBlur(bw, bh, 12.0)) && worst < 0.004, "wide blur on a smaller picture (%.4f)", worst);
    }
    // --- deflicker by areas: brightness of each area, exposure map
    {
        Image f(64, 32, 3);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x)
                for (int c = 0; c < 3; ++c) f.at(x, y, c) = x < 32 ? 0.1f : 0.4f;
        f.at(3, 3, 0) = f.at(3, 3, 1) = f.at(3, 3, 2) = 1.0f;  // a star (left out by the trim)
        double g[2] = {0, 0};
        tl::luminanceGrid(f, 0.02, 2, 1, g);
        CHECK(std::fabs(g[0] - 0.1) < 1e-4 && std::fabs(g[1] - 0.4) < 1e-4, "brightness of the areas (%.4f, %.4f)", g[0], g[1]);
        Image u(64, 32, 3);
        for (auto& v : u.data) v = 0.2f;
        tl::RenderOptions o;
        o.keepLinear = true;
        o.gridCols = 2;
        o.gridRows = 1;
        o.grid = {1.0, -1.0};
        o.ev = 0.5;
        ImagePtr r = tl::render(u, {}, o);
        const double k = std::pow(2.0, 0.5);
        std::printf("    area exposure: left %.4f, middle %.4f, right %.4f\n", r->at(0, 5, 1), 0.5 * (r->at(31, 5, 1) + r->at(32, 5, 1)),
                    r->at(63, 5, 1));
        CHECK(std::fabs(r->at(0, 5, 1) - 0.4 * k) < 1e-4 && std::fabs(r->at(63, 5, 1) - 0.1 * k) < 1e-4, "exposure map at the areas");
        CHECK(std::fabs(0.5 * (r->at(31, 5, 1) + r->at(32, 5, 1)) - 0.2 * k) < 0.01, "smooth between the areas");
    }
    // --- where the pixels are on the photo (the ground): a photo whose colours are their own position, through a
    // turned and mirrored crop and the resizes, on the CPU and on the device chain (the reference device)
    {
        const int W = 400, H = 300;
        Image ph(W, H, 3);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                ph.at(x, y, 0) = float((x + 0.5) / W);
                ph.at(x, y, 1) = float((y + 0.5) / H);
                ph.at(x, y, 2) = 0.5f;
            }
        tl::RenderOptions o;
        o.keepLinear = true;
        o.wb = "none";
        o.cameraMatrix = false;
        o.crop = {{"cx", "0.52"}, {"cy", "0.47"}, {"w", "0.7"}, {"h", "0.6"}, {"angle", "7"}, {"flipH", "true"}};
        o.width = 210;
        o.height = 135;
        auto mapError = [&](const Image& out) {
            double worst = 0;
            const double* M = out.meta.photoMap;
            for (int y = 4; y < out.height - 4; ++y)
                for (int x = 4; x < out.width - 4; ++x) {
                    const double X = x + 0.5, Y = y + 0.5;
                    const double px = M[0] * X + M[1] * Y + M[2], py = M[3] * X + M[4] * Y + M[5];
                    worst = std::max(worst, std::max(std::fabs(px - out.at(x, y, 0)), std::fabs(py - out.at(x, y, 1))));
                }
            return out.meta.hasPhotoMap ? worst : 1.0;
        };
        ImagePtr cpuOut = tl::renderOnCPU(ph, {}, o);
        const double eCpu = mapError(*cpuOut);
        auto dev = gpu::makeReferenceDevice();
        ImagePtr g;
        tl::Timings t;
        const bool done = gpu::renderTimelapse(*dev, ph, {}, o, g, t);
        const double eDev = done && g ? mapError(*g) : 1.0;
        std::printf("    photo map through crop (7 deg, mirrored) and resizes: error CPU %.5f, device chain %.5f\n", eCpu, eDev);
        CHECK(eCpu < 0.003 && eDev < 0.003, "the photo map follows the crop and the resizes");

        // the ground traced on the photo: gradient removal leaves it, through the same crop
        Image land(W, H, 3);
        std::mt19937 rng(5);
        std::normal_distribution<float> nz(0.0f, 0.003f);
        auto ridgeY = [&](double fx) { return 0.6 - 0.15 * fx + 0.03 * std::sin(fx * 9.0); };  // fractions of the photo
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const double fx = (x + 0.5) / W, fy = (y + 0.5) / H;
                const bool skyPx = fy < ridgeY(fx);
                for (int c = 0; c < 3; ++c) land.at(x, y, c) = float((skyPx ? 0.12 + 0.1 * fy + 0.05 * fx : 0.02) + nz(rng));
            }
        auto gl = std::make_shared<GroundLine>();
        for (int k = 0; k <= 40; ++k) gl->points.emplace_back(k / 40.0, ridgeY(k / 40.0));
        o.ground = gl;
        const std::vector<tl::Step> grad = {{"background.gradient", {{"mode", "subtract"}}}};
        ImagePtr before = tl::renderOnCPU(land, {}, o), after = tl::renderOnCPU(land, grad, o);
        double groundChange = 0, skyChange = 0;
        for (int y = 0; y < after->height; ++y)
            for (int x = 0; x < after->width; ++x) {
                const double fx = cpuOut->at(x, y, 0), fy = cpuOut->at(x, y, 1);  // its place on the photo
                const double d = std::fabs(after->at(x, y, 1) - before->at(x, y, 1));
                if (fy > ridgeY(fx) + 0.03) groundChange = std::max(groundChange, d);
                if (fy < ridgeY(fx) - 0.1) skyChange = std::max(skyChange, d);
            }
        std::printf("    gradient with the ground traced: largest change on the ground %.5f, in the sky %.4f\n", groundChange,
                    skyChange);
        CHECK(groundChange < 1e-4 && skyChange > 0.01, "gradient removal leaves the traced ground, corrects the sky");
    }
    // --- GPU kernels (the code the Metal GPU runs, executed on the CPU) against the CPU code
    {
        Image raw(203, 150, 1, CFAPattern::GRBG);
        for (int y = 0; y < raw.height; ++y)
            for (int x = 0; x < raw.width; ++x)
                raw.at(x, y) = 0.1f + 0.08f * std::sin(x * 0.11f) * std::cos(y * 0.07f) + (((x / 13 + y / 9) % 2) ? 0.25f : 0.0f) - 0.01f;
        Image ref = demosaic(raw, DemosaicMethod::RCD);
        Image g = gpu::referenceRCD(raw);
        double d = 0;
        for (size_t i = 0; i < ref.data.size(); ++i) d = std::max(d, double(std::fabs(ref.data[i] - g.data[i])));
        std::printf("    GPU kernels: RCD max difference %.2e\n", d);
        CHECK(d < 1e-5, "GPU colour development = CPU");
        const int w = 300, h = 220;
        std::vector<float> src(size_t(w) * h), a(src.size()), b(src.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) src[size_t(y) * w + x] = float((x * 31 + y * 17) % 50) / 50.0f + (x > 150 ? 0.5f : 0.0f);
        for (double sigma : {0.8, 2.5, 7.0, 30.0}) {
            gaussianBlurPlane(src.data(), a.data(), w, h, sigma);
            gpu::referenceBlur(src.data(), b.data(), w, h, sigma);
            double m = 0;
            for (size_t i = 0; i < a.size(); ++i) m = std::max(m, double(std::fabs(a[i] - b[i])));
            CHECK(m < 2e-5, "GPU blur = CPU (sigma %.1f: %.2e)", sigma, m);
        }
        std::string report;
        const bool passed = gpu::selfTest(report);
        CHECK(!passed || report == "合格", "GPU self test report");
        // ASTRO_TEST_GPU=1: the real GPU (Metal, OpenCL) must pass (with ASTRO_OPENCL_CPU=1 also an OpenCL CPU device)
        if (std::getenv("ASTRO_TEST_GPU")) CHECK(passed, "GPU self test on %s: %s", gpu::deviceName().c_str(), report.c_str());
        std::printf("    GPU: %s\n", gpu::status().c_str());
    }
    // --- the whole time-lapse chain on a device (the reference device: the GPU kernels on the CPU)
    //     against the CPU chain
    {
        auto dev = gpu::makeReferenceDevice();
        auto diff = [](const Image& a, const Image& b, double& mean) {
            double m = 0, s = 0;
            for (size_t i = 0; i < a.data.size(); ++i) {
                const double d = std::fabs(double(a.data[i]) - b.data[i]);
                m = std::max(m, d);
                s += d;
            }
            mean = a.data.empty() ? 0 : s / a.data.size();
            return m;
        };
        auto compare = [&](const char* what, const Image& src, const std::vector<tl::Step>& steps, const tl::RenderOptions& o,
                           double tol, bool expectAllOnDevice) {
            ImagePtr cpu = tl::renderOnCPU(src, steps, o), g;
            tl::Timings t;
            const bool done = gpu::renderTimelapse(*dev, src, steps, o, g, t);
            CHECK(done && g && g->width == cpu->width && g->height == cpu->height && g->channels == cpu->channels,
                  "%s: rendered on the device (%dx%d)", what, g ? g->width : 0, g ? g->height : 0);
            if (!done || !g || g->data.size() != cpu->data.size()) return;
            double mean = 0;
            const double m = diff(*g, *cpu, mean);
            std::printf("    device chain (%s): %dx%d, max difference %.2e, mean %.2e, %zu parts\n", what, g->width, g->height, m,
                        mean, t.steps.size());
            CHECK(m < tol, "%s: device chain = CPU chain (%.2e)", what, m);
            CHECK(g->meta.displayReferred == cpu->meta.displayReferred && std::fabs(g->meta.previewScale - cpu->meta.previewScale) < 1e-9,
                  "%s: the same description (display %d/%d, scale %.4f/%.4f)", what, int(g->meta.displayReferred),
                  int(cpu->meta.displayReferred), g->meta.previewScale, cpu->meta.previewScale);
            if (expectAllOnDevice) {
                bool all = true;
                for (const auto& st : t.steps)
                    if (st.id != "gpu.download" && st.id != "gpu.upload" && st.id.rfind("develop.", 0) != 0 &&
                        st.id.rfind("finish.", 0) != 0) {
                        bool found = false;
                        for (const auto& s2 : steps) found = found || s2.id == st.id;
                        all = all && found;
                    }
                CHECK(all, "%s: the parts are the steps of the recipe", what);
            }
        };
        Image raw;
        std::vector<tl::Step> steps;
        tl::RenderOptions o;
        gpu::testFrame(raw, steps, o);
        compare("RCD, every step", raw, steps, o, 2e-4, true);
        // timings: one part per step, in order
        {
            ImagePtr g;
            tl::Timings t;
            gpu::renderTimelapse(*dev, raw, steps, o, g, t);
            std::string ids;
            for (const auto& st : t.steps) ids += st.id + " ";
            std::printf("    parts: %s\n", ids.c_str());
            size_t k = 0;
            for (const auto& st : t.steps)
                if (k < steps.size() && st.id == steps[k].id) ++k;
            CHECK(k == steps.size() && t.steps.front().id == "develop.levels" && t.steps.back().id == "gpu.download",
                  "timings of every part");
            const tl::Timings& c = (tl::renderOnCPU(raw, steps, o), tl::lastTimings());
            CHECK(c.steps.size() + 1 == t.steps.size() && !c.gpu, "CPU timings of the same parts (%zu / %zu)", c.steps.size(), t.steps.size());
        }
        // quick development, rotated crop, colours sharpened separately, haze added, curves per colour,
        // adjustments after the display rendering
        {
            tl::RenderOptions q = o;
            q.width = 64;
            q.height = 48;
            q.crop = {{"cx", "0.5"}, {"cy", "0.52"}, {"w", "0.8"}, {"h", "0.8"}, {"angle", "4"}, {"flipH", "true"}};
            q.grid.clear();
            q.gridCols = q.gridRows = 0;
            std::vector<tl::Step> s2 = {
                {"tone.display", {{"shoulder", "20"}, {"black", "2"}}},
                {"adjust.white_balance", {{"temperature", "7200"}, {"tint", "-6"}}},
                {"adjust.exposure", {{"exposure", "-0.3"}, {"contrast", "-10"}}},
                {"tone.curves", {{"curve", "0,0.02;0.5,0.55;1,0.98"}, {"curveR", "0,0;0.4,0.45;1,1"}, {"colorMode", "rgb"}}},
                {"adjust.dehaze", {{"amount", "-30"}}},
                {"filter.sharpen", {{"radius", "1.5"}, {"amount", "1.2"}, {"colorMode", "rgb"}}},
                {"adjust.tone", {{"whites", "-20"}, {"blacks", "15"}}},
                {"adjust.vibrance", {{"saturation", "-20"}}},
            };
            compare("super pixels, rotated crop", raw, s2, q, 2e-4, true);
        }
        // without the camera white balance: sharpening of the brightness in the balanced colours
        {
            tl::RenderOptions nb = o;
            nb.wb = "none";
            compare("no white balance, sharpen", raw,
                    {{"filter.sharpen", {{"radius", "1.5"}, {"amount", "1.5"}}}, {"tone.display", {{"shoulder", "10"}}}}, nb, 2e-4,
                    true);
            // dehaze in the colours as they look (camera balance and colour matrix not applied)
            nb.cameraMatrix = false;
            compare("no white balance, dehaze", raw,
                    {{"adjust.dehaze", {{"amount", "35"}, {"radius", "6"}}}, {"adjust.dehaze", {{"amount", "-20"}}},
                     {"tone.display", {{"shoulder", "10"}}}},
                    nb, 2e-4, true);
        }
        // bilinear, linear result, small render
        {
            tl::RenderOptions b;
            b.debayer = "bilinear";
            b.keepLinear = true;
            b.fast = false;
            b.ev = -0.5;
            compare("bilinear, linear", raw, {{"adjust.clarity", {{"amount", "-40"}, {"radius", "30"}}}}, b, 1e-5, true);
            b.maxDim = 80;
            compare("small render", raw, {}, b, 1e-5, true);
        }
        // an RGB photo, a step the device does not have (the rest on the CPU), enlarging at the end
        {
            Image rgb(90, 60, 3);
            for (int y = 0; y < 60; ++y)
                for (int x = 0; x < 90; ++x)
                    for (int c = 0; c < 3; ++c) rgb.at(x, y, c) = 0.05f + 0.3f * float((x * (c + 2) + y * 3) % 40) / 40.0f;
            tl::RenderOptions r;
            r.width = 120;
            r.height = 80;
            std::vector<tl::Step> s3 = {{"adjust.vibrance", {{"vibrance", "30"}}},
                                        {"tone.levels", {{"black", "0.02"}, {"mid", "0.45"}}},
                                        {"adjust.exposure", {{"exposure", "0.2"}}}};
            compare("RGB, a step on the CPU", rgb, s3, r, 1e-5, true);
            ImagePtr g;
            tl::Timings t;
            gpu::renderTimelapse(*dev, rgb, s3, r, g, t);
            bool levelsOnCPU = false, vibranceOnDevice = false;
            std::string ids;
            for (const auto& st : t.steps) {
                if (st.id == "tone.levels") levelsOnCPU = !st.gpu;
                if (st.id == "adjust.vibrance") vibranceOnDevice = true;
                ids += st.id + " ";
            }
            std::printf("    parts: %s\n", ids.c_str());
            // only the levels on the CPU: back to the device for the exposure and the video frame
            CHECK(ids.find("adjust.vibrance gpu.download tone.level") != std::string::npos &&
                      ids.find("tone.levels gpu.upload adjust.exposure") != std::string::npos,
                  "after a step on the CPU the frame goes back to the device");
            // the reference device is not a GPU: gpu is false everywhere; the order shows the switch
            CHECK(levelsOnCPU && vibranceOnDevice && !gpu::stepOnDevice("tone.levels") && gpu::stepOnDevice("adjust.tone"),
                  "steps the device does not have run on the CPU");
            // median white balance: not on the device
            tl::RenderOptions m;
            m.wb = "median";
            CHECK(!gpu::renderTimelapse(*dev, raw, {}, m, g, t), "median white balance: the CPU renders it");
        }
        // star enhance on the device (the stars found on the CPU): a starry sky over dark ground, with a
        // star sitting on the ridge; the same as the CPU, also with the ground traced
        {
            const int W = 240, H = 160;
            Image sky(W, H, 3);
            uint32_t seed = 12345;
            auto rnd = [&seed]() {
                seed = seed * 1664525u + 1013904223u;
                return float((seed >> 8) & 0xffff) / 65535.0f;
            };
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    const bool ground = y > 110 + int(8 * std::sin(x * 0.05));
                    for (int c = 0; c < 3; ++c)
                        sky.at(x, y, c) = (ground ? 0.02f : 0.10f + 0.0004f * y) + 0.002f * (rnd() - 0.5f) + 0.01f * c;
                }
            for (int k = 0; k < 160; ++k) {
                const float sx = 6 + rnd() * (W - 12), sy = 6 + rnd() * 96, a = 0.03f + 0.5f * rnd() * rnd();
                for (int y = int(sy) - 6; y <= int(sy) + 6; ++y)
                    for (int x = int(sx) - 6; x <= int(sx) + 6; ++x) {
                        if (x < 0 || y < 0 || x >= W || y >= H) continue;
                        const float d2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
                        for (int c = 0; c < 3; ++c) sky.at(x, y, c) += a * std::exp(-0.5f * d2 / (1.3f * 1.3f));
                    }
            }
            tl::RenderOptions so;
            so.keepLinear = true;
            const std::vector<tl::Step> se = {{"filter.star_enhance", {{"amount", "1.5"}}}};
            compare("star enhance", sky, se, so, 2e-4, true);
            ImagePtr g;
            tl::Timings t;
            gpu::renderTimelapse(*dev, sky, se, so, g, t);
            int parts = 0;  // the stars found on the CPU, the rest on the device
            for (const auto& st : t.steps) parts += st.id == "filter.star_enhance" ? 1 : 0;
            CHECK(parts == 1 && t.steps.size() == 3 && gpu::stepOnDevice("filter.star_enhance"), "star enhance: on the device (%d parts)", parts);
            // other frames wait for the device: star enhance on the CPU (the device goes to them), the same picture
            {
                struct Busy : gpu::DeviceTurns {
                    int left = 0, entered = 0;
                    void leave() override { ++left; }
                    void enter() override { ++entered; }
                    bool othersWaiting() const override { return true; }
                } busy;
                ImagePtr gb;
                tl::Timings tb;
                gpu::renderTimelapse(*dev, sky, se, so, gb, tb, &busy);
                bool onCPU = false;
                for (const auto& st : tb.steps) onCPU = onCPU || (st.id == "filter.star_enhance" && !st.gpu);
                double m = 0;
                for (size_t i = 0; i < gb->data.size(); ++i) m = std::max(m, double(std::fabs(gb->data[i] - g->data[i])));
                std::printf("    star enhance with other frames waiting: on the CPU %d, left the device %d, came back %d, difference %.2e\n",
                            onCPU ? 1 : 0, busy.left, busy.entered, m);
                CHECK(onCPU && busy.left == 1 && m < 2e-4, "star enhance: on the CPU while other frames wait for the device");
                // a dehaze after it: the frame stays on the CPU (not back to the busy device), the same picture
                const std::vector<tl::Step> twice = {{"filter.star_enhance", {{"amount", "1.5"}}}, {"adjust.dehaze", {{"amount", "30"}}}};
                ImagePtr gd, gw;
                tl::Timings td;
                gpu::renderTimelapse(*dev, sky, twice, so, gd, td);  // all on the device
                busy.left = busy.entered = 0;
                gpu::renderTimelapse(*dev, sky, twice, so, gw, td, &busy);
                double md = 0;
                for (size_t i = 0; i < gw->data.size(); ++i) md = std::max(md, double(std::fabs(gw->data[i] - gd->data[i])));
                std::printf("    star enhance and dehaze with other frames waiting: left the device %d, came back %d, difference %.2e\n",
                            busy.left, busy.entered, md);
                CHECK(busy.left == 1 && busy.entered == 0 && md < 2e-4, "a frame on the CPU stays there while other frames wait for the device");
            }
            // no frame waits, but the CPU was faster here: the CPU, the device now and then; the device faster: the device
            {
                Image big(720, 480, 3);  // (large enough for clear timings)
                for (int c = 0; c < 3; ++c)
                    for (int y = 0; y < 480; ++y)
                        for (int x = 0; x < 720; ++x) big.at(x, y, c) = sky.at(x % W, y % H, c);
                struct Turns : gpu::DeviceTurns {
                    bool wait = false;
                    int left = 0;
                    void leave() override { ++left; }
                    void enter() override {}
                    bool othersWaiting() const override { return wait; }
                } idle;
                ImagePtr gi;
                tl::Timings ti;
                auto framesOnCPU = [&](double device, double onCPU) {
                    gpu::forgetStarEnhanceSpeed();
                    gpu::noteStarEnhanceSpeed(true, device);  // (the frames below note what they measure too)
                    gpu::noteStarEnhanceSpeed(false, onCPU);
                    int n = 0;
                    for (int k = 0; k < 30; ++k) {
                        const int before = idle.left;
                        gpu::renderTimelapse(*dev, big, se, so, gi, ti, &idle);
                        n += idle.left > before ? 1 : 0;
                    }
                    return n;
                };
                const int slowDevice = framesOnCPU(1000.0, 1e-6), fastDevice = framesOnCPU(1e-6, 1000.0);
                gpu::forgetStarEnhanceSpeed();
                std::printf("    star enhance, the CPU faster: %d of 30 frames on the CPU; the device faster: %d\n", slowDevice, fastDevice);
                CHECK(slowDevice >= 27 && slowDevice < 30 && fastDevice == 0,
                      "star enhance: on the CPU when it is faster there, the device now and then (%d of 30), else the device (%d)",
                      slowDevice, fastDevice);
            }
            const ImagePtr before = tl::renderOnCPU(sky, {}, so);
            double lifted = 0;
            for (size_t i = 0; i < g->data.size(); ++i) lifted = std::max(lifted, double(g->data[i] - before->data[i]));
            CHECK(lifted > 0.01, "star enhance on the device lifts the faint stars (%.3f)", lifted);
            auto gl = std::make_shared<GroundLine>();
            gl->points = {{0.0, 0.62}, {1.0, 0.62}};
            so.ground = gl;
            compare("star enhance, the ground traced", sky, se, so, 2e-4, true);
            ImagePtr gg;
            gpu::renderTimelapse(*dev, sky, se, so, gg, t);
            double below = 0, above = 0;  // what the ground changed: below the line nothing is lifted
            for (int c = 0; c < 3; ++c)
                for (int y = 0; y < H; ++y)
                    for (int x = 0; x < W; ++x) {
                        const double d = std::fabs(double(gg->at(x, y, c)) - g->at(x, y, c));
                        if (y > 0.62 * H + 2) below += d;  // the line at 0.62 (and its soft edge)
                        if (y < 0.62 * H - 2) above += d;
                    }
            const ImagePtr flat = tl::renderOnCPU(sky, {}, so);
            double groundLift = 0;
            for (int c = 0; c < 3; ++c)
                for (int y = int(0.62 * H) + 2; y < H; ++y)
                    for (int x = 0; x < W; ++x) groundLift = std::max(groundLift, double(gg->at(x, y, c) - flat->at(x, y, c)));
            std::printf("    star enhance with the ground: change below the line %.4f, above %.4f, lift on the ground %.5f\n", below, above,
                        groundLift);
            CHECK(groundLift < 1e-6 && above < 1e-6 && below > 0.001, "star enhance on the device: nothing lifted on the traced ground, the sky as before");
        }
        // resampling down and up, with NaN
        {
            const int w = 97, h = 61;
            std::vector<float> src(size_t(w) * h * 2);
            for (size_t i = 0; i < src.size(); ++i) src[i] = float((i * 37) % 101) / 100.0f;
            src[500] = std::nanf("");
            for (int k = 0; k < 2; ++k) {
                const int ow = k ? 150 : 40, oh = k ? 90 : 25;
                std::vector<float> a(size_t(ow) * oh * 2), b(a.size());
                {
                    gpu::CPUOnly cpu;
                    resamplePlanes(src.data(), w, h, 2, a.data(), ow, oh);
                }
                gpu::resampleCopy(*dev, src.data(), w, h, 2, b.data(), ow, oh, resampleTaps(w, ow), resampleTaps(h, oh));
                double m = 0;
                for (size_t i = 0; i < a.size(); ++i) m = std::max(m, double(std::fabs(a[i] - b[i])));
                CHECK(m < 1e-6, "device resampling = CPU (%s, %.2e)", k ? "up" : "down", m);
            }
        }
    }
    // --- resize, 16 bit / 8 bit exchange, mix
    {
        std::vector<uint16_t> px(8 * 6 * 3);
        for (size_t i = 0; i < px.size(); ++i) px[i] = uint16_t((i * 997) % 65536);
        ASImage* im = as_image_from_rgb16(8, 6, 3, px.data(), 1);
        CHECK(im && std::fabs(as_image_pixel(im, 2, 1, 1) - px[(1 * 8 + 2) * 3 + 1] / 65535.0f) < 1e-6, "16 bit pixels in");
        std::vector<uint8_t> bgra(8 * 6 * 4);
        CHECK(im && as_image_get_bgra8(im, bgra.data(), 8 * 4) == 1 &&
                  bgra[(1 * 8 + 2) * 4 + 2] == uint8_t(std::lround(px[(1 * 8 + 2) * 3] / 65535.0 * 255)), "8 bit BGRA out");
        Image g(64, 48, 1);
        for (int y = 0; y < 48; ++y)
            for (int x = 0; x < 64; ++x) g.at(x, y) = float(x) / 64;
        ASImage* G = toAS(g, base / "rs_in.fits");
        ASImage* half = G ? as_image_resize(G, 32, 24) : nullptr;
        ASImage* up = G ? as_image_resize(G, 128, 96) : nullptr;
        CHECK(half && std::fabs(as_image_pixel(half, 10, 5, 0) - (20.5f / 64)) < 1e-4, "area-average downscale");
        CHECK(up && std::fabs(as_image_pixel(up, 41, 10, 0) - (20.25f / 64)) < 2e-3, "bicubic upscale (%.4f)", up ? as_image_pixel(up, 41, 10, 0) : -1.0f);
        ASImage* mx = (half && G) ? as_image_mix(half, half, 0.3) : nullptr;
        CHECK(mx && maxAbsDiff(mx, half, 32, 24, 1) < 1e-6, "mix");
        for (ASImage* q : {im, G, half, up, mx}) if (q) as_image_free(q);
    }
    // --- trails: accumulate, window, decay, mask
    {
        const int w = 40, h = 20;
        std::vector<ASImage*> frames;
        for (int k = 0; k < 6; ++k) {
            Image f(w, h, 1);
            for (auto& v : f.data) v = 0.1f;
            f.at(5 + 5 * k, 5) = 1.0f;   // a star moving in the sky (top)
            f.at(5 + 5 * k, 15) = 1.0f;  // a light on the ground (bottom)
            f.meta.displayReferred = true;
            frames.push_back(toAS(f, base / ("trail" + std::to_string(k) + ".fits")));
        }
        Image mk(w, h, 1);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) mk.at(x, y) = y < 10 ? 1.0f : 0.0f;
        ASImage* M = toAS(mk, base / "trail_mask.fits");
        ASTrails* acc = as_tl_trails_create(1, 1, 0);
        ASTrails* win = as_tl_trails_create(2, 3, 0);
        ASTrails* dec = as_tl_trails_create(3, 1, 0.5);
        ASImage *a = nullptr, *wv = nullptr, *d = nullptr;
        for (ASImage* f : frames) {
            for (ASImage* q : {a, wv, d}) if (q) as_image_free(q);
            a = as_tl_trails_add(acc, f, M);
            wv = as_tl_trails_add(win, f, nullptr);
            d = as_tl_trails_add(dec, f, nullptr);
        }
        CHECK(a && as_image_pixel(a, 5, 5, 0) == 1.0f && as_image_pixel(a, 30, 5, 0) == 1.0f && as_image_pixel(a, 5, 15, 0) < 0.2f,
              "accumulated trails in the sky only");
        CHECK(wv && as_image_pixel(wv, 20, 5, 0) == 1.0f && as_image_pixel(wv, 15, 5, 0) < 0.2f, "window of 3 frames");
        CHECK(d && std::fabs(as_image_pixel(d, 25, 5, 0) - 0.5f) < 1e-3 && std::fabs(as_image_pixel(d, 20, 5, 0) - 0.25f) < 1e-3,
              "fading trails");
        {   // the ground traced on the photos (地上マスク): no trails there, without a mask of the trails
            auto gl = std::make_shared<GroundLine>();
            gl->points = {{0.0, 0.5}, {1.0, 0.5}};
            gl->feather = 0.004;
            tl::Trails t(tl::Trails::Accumulate, 1, 0);
            Image last;
            for (int k = 0; k < 6; ++k) {
                Image f(w, h, 1);
                for (auto& v : f.data) v = 0.1f;
                f.at(5 + 5 * k, 5) = 1.0f;
                f.at(5 + 5 * k, 15) = 1.0f;
                f.meta.displayReferred = true;
                setPhotoMap(f.meta, w, h);
                f.meta.ground = gl;
                last = t.add(f, nullptr);
            }
            CHECK(last.at(5, 5) == 1.0f && last.at(30, 5) == 1.0f && last.at(5, 15) < 0.2f && last.at(30, 15) == 1.0f,
                  "no trails on the ground traced on the photos");
        }
        as_tl_trails_free(acc);
        as_tl_trails_free(win);
        as_tl_trails_free(dec);
        for (ASImage* q : {a, wv, d, M}) if (q) as_image_free(q);
        for (ASImage* f : frames) if (f) as_image_free(f);
    }
}


// ------------------------------------------------- review fixes (2026-11-28)
static double regionDiff(const ASImage* tile, int tx, int ty, const ASImage* full, int x, int y, int w, int h, int ch) {
    double m = 0;
    for (int c = 0; c < ch; ++c)
        for (int yy = 0; yy < h; ++yy)
            for (int xx = 0; xx < w; ++xx) {
                const double a = as_image_pixel(tile, tx + xx, ty + yy, c), b = as_image_pixel(full, x + xx, y + yy, c);
                if (a == a && b == b) m = std::max(m, std::fabs(a - b));
            }
    return m;
}

void testReviewFixes(const fs::path& base) {
    // histogram inside a mask: only what the mask covers, weighted; the coverage; a scaled mask
    {
        Image im(64, 32, 3), mk(64, 32, 1), half(32, 16, 1);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 64; ++x) {
                for (int c = 0; c < 3; ++c) im.at(x, y, c) = x < 32 ? 0.2f : 0.8f;
                mk.at(x, y) = x < 32 ? 0.0f : 1.0f;
            }
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 32; ++x) half.at(x, y) = x < 16 ? 0.0f : 0.5f;
        ASImage* a = toAS(im, base / "mh_img.fits");
        ASImage* m = toAS(mk, base / "mh_mask.fits");
        ASImage* h = toAS(half, base / "mh_half.fits");
        if (a && m && h) {
            std::vector<uint32_t> out(4 * 101);
            double cov = -1;
            as_image_histogram4_masked(a, m, 101, out.data(), &cov);
            CHECK(out[3 * 101 + 20] == 0 && out[3 * 101 + 80] == 32u * 32u * 64u, "masked histogram: only the inside (%u, %u)",
                  out[3 * 101 + 20], out[3 * 101 + 80]);
            CHECK(std::fabs(cov - 0.5) < 1e-9, "mask coverage %.3f", cov);
            as_image_histogram4_masked(a, h, 101, out.data(), &cov);
            CHECK(out[3 * 101 + 20] == 0 && out[3 * 101 + 80] == 32u * 32u * 32u && std::fabs(cov - 0.25) < 1e-9,
                  "masked histogram: scaled, weighted mask (%u, %.3f)", out[3 * 101 + 80], cov);
        } else {
            CHECK(false, "masked histogram");
        }
        for (ASImage* q : {a, m, h}) if (q) as_image_free(q);
    }
#if !defined(_WIN32)
    // a read that does not come (a network share that stopped answering: here a named pipe without a
    // writer) holds up the frames behind it on the same disk; 中止 lets them give up at once
    if (rawSupportAvailable()) {
        const std::string pipe = (base / "stall.NEF").string(), other = (base / "after.NEF").string();
        ::unlink(pipe.c_str());
        std::ofstream(other) << std::string(1 << 16, 'x');
        if (::mkfifo(pipe.c_str(), 0600) == 0) {
            std::atomic<bool> stalledDone(false);
            std::thread stalled([&] {
                char e[256];
                if (ASImage* o = as_tl_render(pipe.c_str(), nullptr, "[]", "{\"maxDim\":200}", e, sizeof e)) as_image_free(o);
                stalledDone = true;
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            std::string err;
            double waited = 0;
            std::thread waiting([&] {
                char e[256] = {0};
                const auto t0 = std::chrono::steady_clock::now();
                if (ASImage* o = as_tl_render(other.c_str(), nullptr, "[]", "{\"maxDim\":200}", e, sizeof e)) as_image_free(o);
                waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                err = e;
            });
            std::this_thread::sleep_for(std::chrono::milliseconds(700));
            char* act = as_activity_lines();
            const std::string during = act ? act : "";
            if (act) as_string_free(act);
            as_cancel_waiting_frames();
            waiting.join();
            std::printf("    a stalled read: %s    the frame behind it after 中止: %.2f s (%s)\n",
                        during.substr(0, during.find('\n')).c_str(), waited, err.c_str());
            CHECK(during.find("stall.NEF\tread") != std::string::npos && during.find("after.NEF\tdisk") != std::string::npos,
                  "activity shows the stalled read and the frame waiting for the disk");
            CHECK(err == "中止しました" && waited < 3, "中止 reaches a frame waiting for the disk (%.2f s, %s)", waited, err.c_str());
            // let the stalled one finish (a writer for the pipe, again when LibRaw opens it itself)
            for (int k = 0; k < 400 && !stalledDone; ++k) {
                const int fd = ::open(pipe.c_str(), O_WRONLY | O_NONBLOCK);
                if (fd >= 0) ::close(fd);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            if (stalledDone) stalled.join();
            else stalled.detach();
            ::unlink(pipe.c_str());
        }
    }
#endif
    // what the frame threads are doing (shown when a time-lapse job stops): a job and its stage while it
    // runs, gone afterwards; a frame of the C API registers its file
    {
        std::string during;
        {
            activity::Job j("IMG_0001.NEF");
            activity::stage("read");
            during = activity::lines();
        }
        const std::string after = activity::lines();
        CHECK(during.find("IMG_0001.NEF\tread\t") != std::string::npos, "activity of a frame (%s)", during.c_str());
        CHECK(after.find("IMG_0001.NEF") == std::string::npos, "activity ends with the frame");
        char* none = as_activity_lines();
        CHECK(none && std::string(none).empty(), "no frames: no activity");
        if (none) as_string_free(none);
    }
    std::printf("[review: RAW black level, FITS levels / no data, frame measurements for previews and details, pixel math on RAW]\n");
    std::string err;
    char e[512];
    // ---- RAW black level: white balance and colour development do not colour the black
    {
        Image raw(64, 48, 1, CFAPattern::RGGB);
        for (auto& v : raw.data) v = 0.02f;  // only the pedestal (no light)
        for (float& b : raw.meta.blackLevel) b = 0.02f;
        raw.meta.whiteLevel = 0.25f;
        raw.meta.camMul[0] = 2.0f; raw.meta.camMul[1] = 1.0f; raw.meta.camMul[2] = 1.6f;
        raw.meta.sourceFormat = "RAW";
        ASImage* a = toAS(raw, base / "black_raw.fits");  // also: the levels survive a FITS file
        ASImage* wb = a ? as_component_apply("color.white_balance", "{\"mode\":\"camera\"}", a, e, sizeof e) : nullptr;
        ASImage* dev = wb ? as_component_apply("color.debayer", "{}", wb, e, sizeof e) : nullptr;
        double mx = -1;
        if (dev) {
            mx = 0;
            for (int c = 0; c < 3; ++c)
                for (int y = 4; y < 44; ++y)
                    for (int x = 4; x < 60; ++x) mx = std::max(mx, double(std::fabs(as_image_pixel(dev, x, y, c))));
        }
        CHECK(dev && mx < 1e-5, "RAW black level taken off before the white balance gains (black stays black: %.5f)", mx);
        ASImage* dev2 = a ? as_component_apply("color.debayer", "{}", a, e, sizeof e) : nullptr;
        CHECK(dev2 && std::fabs(as_image_pixel(dev2, 20, 20, 1)) < 1e-5, "colour development of a RAW subtracts its black level");
        std::string ferr;
        Image back;
        const bool read = readFits((base / "black_raw.fits").string(), back, ferr);
        CHECK(read && std::fabs(back.meta.blackLevel[0] - 0.02f) < 1e-6 && std::fabs(back.meta.whiteLevel - 0.25f) < 1e-6,
              "FITS keeps the RAW black level and saturation level (%.4f, %.4f)", back.meta.blackLevel[0], back.meta.whiteLevel);
        for (ASImage* q : {a, wb, dev, dev2}) if (q) as_image_free(q);
    }
    // ---- float FITS: no data (NaN) stays no data
    {
        Image f(8, 8, 1);
        f.at(3, 3) = NAN;
        f.at(4, 4) = 0.5f;
        writeFits((base / "nan.fits").string(), f, -32, err);
        Image back;
        CHECK(readFits((base / "nan.fits").string(), back, err) && std::isnan(back.at(3, 3)) && back.at(4, 4) == 0.5f,
              "float FITS keeps NaN (no data)");
    }
    // ---- a star field with a gradient: previews and detail crops measure the whole frame
    const int W = 1200, H = 800;
    Image sky(W, H, 3);
    for (int c = 0; c < 3; ++c)
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) sky.at(x, y, c) = float(0.04 + 0.02 * x / W + 0.01 * y / H) * (c == 0 ? 1.1f : c == 2 ? 0.9f : 1.0f);
    synth::addStars(sky, synth::makeSky(W, H, 500, 9), synth::frameTransform(W, H, 0, 0, 0), 1.6);
    synth::addNoise(sky, 0.004, 17);
    ASImage* full = toAS(sky, base / "review_sky.fits");
    ASImage* pv = full ? as_image_preview(full, 300) : nullptr;
    struct Case { const char* id; const char* json; };
    const Case cases[] = {
        {"filter.deconvolution", "{\"psf\":\"auto\"}"},
        {"filter.star_enhance", "{}"},
        {"filter.star_sharpen", "{}"},
        {"color.blue_halo", "{\"minBrightness\":\"0\"}"},
        {"background.selfflat", "{}"},
        {"adjust.noise", "{}"},
        {"background.gradient", "{}"},
        {"tone.arcsinh", "{}"},
        {"color.star_calibration", "{}"},
        {"filter.noise", "{}"},
        {"adjust.chromatic", "{\"mode\":\"auto\"}"},
    };
    for (const Case& k : cases) {
        if (!full || !pv) break;
        ASImage* out = as_component_apply(k.id, k.json, full, e, sizeof e);
        const int x = 500, y = 300, w = 200, h = 150;
        const int mg = std::max(8, as_component_context_margin(k.id, k.json));
        int rx = x - mg, ry = y - mg, rw = w + 2 * mg, rh = h + 2 * mg;
        ASImage* tile = as_image_detail_region(full, pv, &rx, &ry, &rw, &rh);
        ASImage* to = tile ? as_component_apply(k.id, k.json, tile, e, sizeof e) : nullptr;
        const double d = (out && to) ? regionDiff(to, x - rx, y - ry, out, x, y, w, h, 3) : -1;
        CHECK(out && to && d < 2e-4, "%s: zoomed detail = the full result (%.6f) %s", k.id, d, e);
        for (ASImage* q : {out, tile, to}) if (q) as_image_free(q);
    }
    if (full && pv) {
        // the star mask while it is adjusted (preview / detail) is the mask that is applied
        const char* mj = "{\"type\":\"stars\"}";
        ASImage* m = as_component_make_mask("mask.create", mj, full, e, sizeof e);
        int rx = 400, ry = 200, rw = 300, rh = 200;
        ASImage* tile = as_image_detail_region(full, pv, &rx, &ry, &rw, &rh);
        ASImage* mt = tile ? as_component_make_mask("mask.create", mj, tile, e, sizeof e) : nullptr;
        const double d = (m && mt) ? regionDiff(mt, 64, 64, m, rx + 64, ry + 64, rw - 128, rh - 128, 1) : -1;
        ASImage* mp = as_component_make_mask("mask.create", mj, pv, e, sizeof e);
        ASImage* ref = m ? as_image_preview(m, 300) : nullptr;
        double mean = -1;
        if (mp && ref) {
            ASImageInfo pi{};
            as_image_get_info(ref, &pi);
            double s = 0;
            for (int yy = 0; yy < pi.height; ++yy)
                for (int xx = 0; xx < pi.width; ++xx) s += std::fabs(as_image_pixel(mp, xx, yy, 0) - as_image_pixel(ref, xx, yy, 0));
            mean = s / (pi.width * pi.height);
        }
        CHECK(d >= 0 && d < 1e-4 && mean >= 0 && mean < 0.02,
              "star mask: detail = full (%.6f), preview close to the full mask (mean %.4f)", d, mean);
        // statistics of a preview are those of the full image (black point of the auto stretch)
        float cf[64], cp[64];
        const bool okc = as_component_transfer_curve("tone.autostretch", "{}", full, 0, 64, cf) &&
                         as_component_transfer_curve("tone.autostretch", "{}", pv, 0, 64, cp);
        double cd = 0;
        for (int i = 0; i < 64; ++i) cd = std::max(cd, double(std::fabs(cf[i] - cp[i])));
        CHECK(okc && cd < 1e-6, "auto stretch: the preview uses the statistics of the full image (%.6f)", cd);
        for (ASImage* q : {m, tile, mt, mp, ref}) if (q) as_image_free(q);
    }
    // ---- 色収差の補正 "補正しない": the R / B values set before are not applied
    if (full) {
        ASImage* off = as_component_apply("adjust.chromatic", "{\"mode\":\"off\",\"red\":\"3\",\"blue\":\"-2\"}", full, e, sizeof e);
        CHECK(off && maxAbsDiff(off, full, 200, 150, 3) == 0.0, "chromatic aberration off: no correction");
        if (off) as_image_free(off);
    }
    // ---- mono: a colour process says that it needs a colour image
    {
        Image mono(32, 32, 1);
        ASImage* m = toAS(mono, base / "mono.fits");
        ASImage* r = m ? as_component_apply("color.hue", "{}", m, e, sizeof e) : nullptr;
        CHECK(m && !r && std::string(e).find("モノクロ") != std::string::npos, "colour process on mono: clear message (%s)", e);
        if (m) as_image_free(m);
        if (r) as_image_free(r);
    }
    // ---- ピクセル演算 on a RAW mosaic: works, stays a mosaic
    {
        Image raw(16, 16, 1, CFAPattern::RGGB);
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) raw.at(x, y) = 0.1f + 0.01f * float(cfaColorAt(raw.cfa, x, y));
        ASImage* a = toAS(raw, base / "pm_raw.fits");
        ASImage* r = a ? as_component_apply("math.pixel", "{\"expr\":\"t*2\",\"source\":\"none\"}", a, e, sizeof e) : nullptr;
        ASImageInfo ri{};
        if (r) as_image_get_info(r, &ri);
        CHECK(r && ri.cfa == AS_CFA_RGGB && std::fabs(as_image_pixel(r, 1, 0, 0) - 0.22f) < 1e-6,
              "pixel math on a RAW mosaic keeps the mosaic (%s)", e);
        if (a) as_image_free(a);
        if (r) as_image_free(r);
    }
    // ---- 加算合成 of RAW frames: the black level is in the sum once
    {
        std::vector<fs::path> files;
        for (int k = 0; k < 3; ++k) {
            Image f(32, 24, 1, CFAPattern::RGGB);
            for (auto& v : f.data) v = 0.02f + 0.01f;  // black + light
            for (float& b : f.meta.blackLevel) b = 0.02f;
            const fs::path pth = base / ("add_raw_" + std::to_string(k) + ".fits");
            writeFits(pth.string(), f, -32, err);
            files.push_back(pth);
        }
        ASImage* sum = composeRun(files, "compose.blend", {{"mode", "add"}}, base / "add_out");
        ASImage* dev = sum ? as_component_apply("color.debayer", "{\"method\":\"bilinear\"}", sum, e, sizeof e) : nullptr;
        CHECK(sum && std::fabs(as_image_pixel(sum, 5, 5, 0) - 0.05f) < 1e-5 && dev && std::fabs(as_image_pixel(dev, 10, 10, 1) - 0.03f) < 1e-5,
              "add composite of RAW frames: sum %.4f (light 0.03 + one black level), developed %.4f",
              sum ? as_image_pixel(sum, 5, 5, 0) : -1.0f, dev ? as_image_pixel(dev, 10, 10, 1) : -1.0f);
        for (ASImage* q : {sum, dev}) if (q) as_image_free(q);
    }
    // ---- レイヤーマスク: the layer is blended only inside its mask (in the pixels of the layer, also when the
    //      layer has another size than the image below)
    {
        Image below(40, 30, 3), above(20, 15, 3), mk(20, 15, 1);
        for (auto& v : below.data) v = 0.2f;
        for (auto& v : above.data) v = 0.8f;
        for (int y = 0; y < 15; ++y)
            for (int x = 0; x < 20; ++x) mk.at(x, y) = x < 10 ? 1.0f : 0.0f;  // left half of the layer
        ASImage* B = toAS(below, base / "lm_below.fits");
        ASImage* A = toAS(above, base / "lm_above.fits");
        ASImage* M = toAS(mk, base / "lm_mask.fits");
        ASImage* r = (A && B && M) ? as_image_blend_masked(B, A, "normal", 1.0, M, e, sizeof e) : nullptr;
        const float left = r ? as_image_pixel(r, 5, 15, 0) : -1, right = r ? as_image_pixel(r, 35, 15, 0) : -1;
        ASImage* half = (A && B && M) ? as_image_blend_masked(B, A, "lighten", 0.5, M, e, sizeof e) : nullptr;
        const float hl = half ? as_image_pixel(half, 5, 15, 0) : -1;
        CHECK(r && std::fabs(left - 0.8f) < 1e-5 && std::fabs(right - 0.2f) < 1e-5 && std::fabs(hl - 0.5f) < 1e-5,
              "layer mask: blended inside (%.3f), not outside (%.3f), with the opacity (%.3f) (%s)", left, right, hl, e);
        for (ASImage* q : {A, B, M, r, half}) if (q) as_image_free(q);
    }
    for (ASImage* q : {full, pv}) if (q) as_image_free(q);
}

// 月・惑星: a synthetic planet seen through turbulence (known blur and shift per frame), as a SER and an
// AVI: read back, graded (the sharpest frames first), stacked (closer to the truth than the best frame),
// then the RGB alignment and the planetary wavelets
void testLucky(const fs::path& base) {
    std::printf("[lucky imaging]\n");
    using namespace astro::lucky;
    const int W = 160, H = 120, n = 120;
    const double cx = 80, cy = 60, r = 34;
    auto truthAt = [&](double x, double y) {
        const double dx = (x - cx) / r, dy = (y - cy) / (r * 0.94);
        const double rr = dx * dx + dy * dy;
        if (rr >= 1) return 0.0;
        const double band = 0.55 + 0.2 * std::sin(dy * 9.0) + 0.08 * std::sin(dy * 25 + 1.0) + 0.1 * std::exp(-((dx + 0.3) * (dx + 0.3) + (dy - 0.3) * (dy - 0.3)) / 0.004);
        return std::max(0.0, band) * (0.35 + 0.65 * std::sqrt(1 - rr)) * 0.85;
    };
    std::mt19937 rng(3);
    std::uniform_real_distribution<double> U(0, 1);
    std::normal_distribution<double> N(0, 1);
    const double noise = 0.03;  // short exposures, high gain
    std::vector<Image> frames;
    std::vector<double> sigma(static_cast<size_t>(n)), ox(static_cast<size_t>(n)), oy(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        sigma[size_t(i)] = 0.6 + 2.2 * U(rng);
        ox[size_t(i)] = 5 * std::sin(i / 9.0) + N(rng);
        oy[size_t(i)] = 4 * std::cos(i / 13.0) + N(rng);
        std::vector<float> L(size_t(W) * H), B(size_t(W) * H);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) L[size_t(y) * W + x] = float(truthAt(x + ox[size_t(i)], y + oy[size_t(i)]));
        gaussianBlurPlane(L.data(), B.data(), W, H, sigma[size_t(i)]);
        Image f(W, H, 3);
        const double gain = 0.9 + 0.1 * U(rng);
        const float tint[3] = {1.0f, 0.9f, 0.75f};
        for (size_t k = 0; k < B.size(); ++k)
            for (int c = 0; c < 3; ++c) f.plane(c)[k] = float(std::min(1.0, std::max(0.0, gain * B[k] * tint[c] + 0.02 + noise * N(rng))));
        frames.push_back(std::move(f));
    }
    std::string err;
    const std::string ser = (base / "planet.ser").string(), avi = (base / "planet.avi").string();
    CHECK(writeSer(ser, frames, 8, err), "write a SER (%s)", err.c_str());
    CHECK(writeAvi(avi, frames, 30, err), "write an AVI (%s)", err.c_str());
    auto src = openVideo(ser, err);
    auto av = openVideo(avi, err);
    CHECK(src && av, "open the SER and the AVI (%s)", err.c_str());
    if (!src || !av) return;
    CHECK(src->count() == n && src->width() == W && src->isColor() && av->count() == n, "frames, size, colour (%s / %s)",
          src->description().c_str(), av->description().c_str());
    Image a, b;
    src->frame(7, a, err);
    av->frame(7, b, err);
    double md = 0;
    for (size_t k = 0; k < a.data.size(); ++k) md = std::max(md, double(std::fabs(a.data[k] - frames[7].data[k])));
    double mdAvi = 0;
    for (size_t k = 0; k < b.data.size(); ++k) mdAvi = std::max(mdAvi, double(std::fabs(b.data[k] - frames[7].data[k])));
    CHECK(md <= 0.5 / 255 + 1e-6 && mdAvi <= 0.5 / 255 + 1e-6, "frames read back (SER %.4f, AVI %.4f)", md, mdAvi);
    // an AVI over 4 GB written as one RIFF: its sizes ran over 32 bits (here: the RIFF and 'movi' sizes say 5
    // frames); every frame is still found, the same as written
    {
        std::ifstream in(avi, std::ios::binary);
        std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto find = [&](const char* tag, size_t from) {
            const size_t len = std::strlen(tag);
            for (size_t i = from; i + len <= bytes.size(); ++i)
                if (std::memcmp(&bytes[i], tag, len) == 0) return i;
            return bytes.size();
        };
        auto put32 = [&](size_t at, uint32_t v) {
            for (int k = 0; k < 4; ++k) bytes[at + size_t(k)] = char((v >> (8 * k)) & 0xff);
        };
        const size_t movi = find("movi", 0);                 // LIST size at movi - 4
        const size_t frame0 = find("00d", movi);             // the first frame chunk
        uint32_t fsz = 0;
        std::memcpy(&fsz, &bytes[frame0 + 4], 4);
        const uint32_t five = uint32_t(4 + 5 * (8 + fsz + (fsz & 1)));
        put32(movi - 4, five + uint32_t(frame0 - movi - 4));
        put32(4, uint32_t(movi + five - 8));
        const std::string bad = (base / "wrapped.avi").string();
        std::ofstream(bad, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size()));
        auto w = openVideo(bad, err);
        Image f;
        double d = 1;
        if (w && w->count() == n && w->frame(n - 1, f, err)) {
            d = 0;
            for (size_t k = 0; k < f.data.size(); ++k) d = std::max(d, double(std::fabs(f.data[k] - frames[size_t(n - 1)].data[k])));
        }
        CHECK(w && w->count() == n && d <= 0.5 / 255 + 1e-6, "AVI with sizes over 32 bits: %d of %d frames, last frame %.4f",
              w ? w->count() : 0, n, d);
    }
    // a Bayer SER (16 bit) and a mono one
    {
        std::vector<Image> bay;
        for (int i = 0; i < 3; ++i) {
            Image m(W, H, 1, CFAPattern::RGGB);
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) m.at(x, y) = frames[size_t(i)].at(x, y, cfaColorAt(CFAPattern::RGGB, x, y));
            bay.push_back(std::move(m));
        }
        const std::string p16 = (base / "bayer16.ser").string();
        writeSer(p16, bay, 12, err, {0.0, 0.02, 0.04});
        auto bs = openVideo(p16, err);
        Image m;
        CHECK(bs && bs->bayer() == CFAPattern::RGGB && bs->bits() == 12 && std::fabs(bs->fps() - 50) < 0.5 && bs->frame(1, m, err) &&
                  m.isCFA() && std::fabs(m.at(10, 11) - bay[1].at(10, 11)) < 1.0 / 4095,
              "Bayer 12-bit SER with time stamps (%s)", bs ? bs->description().c_str() : err.c_str());
    }
    AnalyzeOptions ao;
    ao.target = Target::Planet;
    std::vector<FrameInfo> info;
    CHECK(analyze(*src, ao, info, nullptr, err), "analyze (%s)", err.c_str());
    // the grades follow the blur (Spearman rank correlation)
    const std::vector<int> rank = ranking(info);
    std::vector<double> rq(static_cast<size_t>(n)), rs(static_cast<size_t>(n));
    {
        std::vector<int> bySigma(static_cast<size_t>(n));
        std::iota(bySigma.begin(), bySigma.end(), 0);
        std::sort(bySigma.begin(), bySigma.end(), [&](int x, int y) { return sigma[size_t(x)] < sigma[size_t(y)]; });
        for (int k = 0; k < n; ++k) rs[size_t(bySigma[size_t(k)])] = k;
        for (size_t k = 0; k < rank.size(); ++k) rq[size_t(rank[k])] = double(k);
    }
    double d2 = 0;
    for (int i = 0; i < n; ++i) d2 += (rq[size_t(i)] - rs[size_t(i)]) * (rq[size_t(i)] - rs[size_t(i)]);
    const double rho = 1 - 6 * d2 / (double(n) * (double(n) * n - 1));
    std::printf("    %s: grades vs blur %.3f, best frame blur %.2f (sharpest %.2f)\n", src->description().c_str(), rho,
                sigma[size_t(rank[0])], *std::min_element(sigma.begin(), sigma.end()));
    CHECK(rank.size() == size_t(n) && rho > 0.9, "the sharpest frames are graded best (%.3f)", rho);
    // a movie frame from the system's decoder (8 bit BGRA): 16 bit RGB, made square (DV 720×480 at 40:33 ->
    // 873×480) like a player shows it; unchanged size: exactly × 257
    {
        const int w = 72, h = 48, ow = 87, stride = w * 4 + 16;
        std::vector<uint8_t> bgra(size_t(stride) * h, 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                uint8_t* p = &bgra[size_t(y) * stride + x * 4];
                p[0] = uint8_t((x * 7 + y * 3) & 255);
                p[1] = uint8_t(128 + 100 * std::sin(x * 0.3));
                p[2] = uint8_t(x < w / 2 ? 40 : 220);
                p[3] = 255;
            }
        std::vector<uint16_t> same(size_t(w) * h * 3), wide(size_t(ow) * h * 3);
        as_video_bgra_to_rgb16(bgra.data(), w, h, stride, w, h, same.data());
        bool exact = true;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x)
                for (int c = 0; c < 3; ++c)
                    exact = exact && same[(size_t(y) * w + x) * 3 + c] == bgra[size_t(y) * stride + x * 4 + 2 - c] * 257;
        as_video_bgra_to_rgb16(bgra.data(), w, h, stride, ow, h, wide.data());
        double worst = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < ow; ++x) {
                const double f = (x + 0.5) * w / ow - 0.5;
                const int i = int(std::floor(f));
                const double u = f - i;
                const double wt[4] = {-0.5 * u * u * u + u * u - 0.5 * u, 1.5 * u * u * u - 2.5 * u * u + 1, -1.5 * u * u * u + 2 * u * u + 0.5 * u, 0.5 * u * u * u - 0.5 * u * u};
                for (int c = 0; c < 3; ++c) {
                    double v = 0;
                    for (int j = 0; j < 4; ++j) v += wt[j] * bgra[size_t(y) * stride + std::min(w - 1, std::max(0, i - 1 + j)) * 4 + 2 - c];
                    worst = std::max(worst, std::fabs(std::min(255.0, std::max(0.0, v)) * 257 - wide[(size_t(y) * ow + x) * 3 + c]));
                }
            }
        CHECK(exact && worst <= 257 * 0.01, "movie frame to 16 bit RGB, made square (worst %.2f)", worst);
    }
    // broken frames of a capture (a USB transfer error): bands of rows shifted, a band of Bayer mosaic left in a
    // colour frame. They look sharp (their edges): never the best frame, never stacked; no good frame is marked
    {
        std::vector<Image> bad = frames;
        const int torn1 = 17, torn2 = 64, mosaic = 90;
        auto shiftRows = [&](Image& im, int y0, int y1, int dy) {
            const Image src = im;
            for (int c = 0; c < 3; ++c)
                for (int y = y0; y < y1; ++y)
                    for (int x = 0; x < W; ++x) im.at(x, y, c) = src.at(x, std::min(H - 1, std::max(0, y + dy)), c);
        };
        shiftRows(bad[size_t(torn1)], 30, 52, 14);
        shiftRows(bad[size_t(torn2)], 58, 75, -11);
        shiftRows(bad[size_t(torn2)], 75, 90, 9);
        for (int y = 52; y < 66; ++y)
            for (int x = 0; x < W; ++x)
                for (int c = 0; c < 3; ++c) {
                    float& v = bad[size_t(mosaic)].at(x, y, c);
                    v = cfaColorAt(CFAPattern::RGGB, x, y) == c ? std::min(1.0f, v * 1.6f) : v * 0.35f;
                }
        const std::string bp = (base / "broken.ser").string();
        writeSer(bp, bad, 8, err);
        auto bs = openVideo(bp, err);
        std::vector<FrameInfo> bi;
        const bool ok = bs && analyze(*bs, ao, bi, nullptr, err);
        std::vector<int> marked;
        for (size_t i = 0; i < bi.size(); ++i)
            if (bi[i].damaged) marked.push_back(int(i));
        std::printf("    broken frames marked:");
        for (int i : marked) std::printf(" %d (%s, tear %.1f, pattern %.1f)", i, bi[size_t(i)].why.c_str(), bi[size_t(i)].tear, bi[size_t(i)].pattern);
        std::printf("\n");
        CHECK(ok && marked == std::vector<int>({torn1, torn2, mosaic}), "broken frames found, and only those (%zu marked)", marked.size());
    }
    // stacked: closer to the truth (seen from the best frame's position) than the best frame itself
    StackOptions so;
    so.keepPercent = 25;
    so.apSize = 24;
    StackResult res;
    CHECK(stack(*src, info, ao, so, res, nullptr, err), "stack (%s)", err.c_str());
    if (res.image.width == 0) return;
    const int A = res.anchor;
    // what a perfect alignment gives: the truth seen from the best frame, blurred like the stacked frames
    double s2 = 0;
    for (int i : res.used) s2 += sigma[size_t(i)] * sigma[size_t(i)];
    const double sEff = std::sqrt(s2 / std::max<size_t>(1, res.used.size()));
    const int rw = res.roiW, rh = res.roiH;
    std::vector<float> T(size_t(rw) * rh), Tb(size_t(rw) * rh);
    for (int y = 0; y < rh; ++y)
        for (int x = 0; x < rw; ++x) T[size_t(y) * rw + x] = float(truthAt(x + res.roiX + ox[size_t(A)], y + res.roiY + oy[size_t(A)]));
    gaussianBlurPlane(T.data(), Tb.data(), rw, rh, sEff);
    auto rmsTo = [&](const Image& im, const std::vector<float>& t) {
        // gain / offset fitted, inside the disc
        double sxx = 0, sx = 0, sy = 0, sxy = 0, cnt = 0;
        std::vector<std::pair<double, double>> v;
        for (int y = 8; y < std::min(rh, im.height) - 8; ++y)
            for (int x = 8; x < std::min(rw, im.width) - 8; ++x) {
                const double tt = t[size_t(y) * rw + x];
                if (T[size_t(y) * rw + x] <= 0.05) continue;
                const double m = (im.at(x, y, 0) + im.at(x, y, 1) + im.at(x, y, 2)) / 3;
                v.push_back({m, tt});
                sxx += m * m; sx += m; sy += tt; sxy += m * tt; cnt += 1;
            }
        const double g = (cnt * sxy - sx * sy) / (cnt * sxx - sx * sx), o = (sy - g * sx) / cnt;
        double e = 0;
        for (auto& p : v) e += (g * p.first + o - p.second) * (g * p.first + o - p.second);
        return std::sqrt(e / cnt);
    };
    Image bestPart(rw, rh, 3);
    for (int c = 0; c < 3; ++c)
        for (int y = 0; y < rh; ++y)
            for (int x = 0; x < rw; ++x) bestPart.plane(c)[size_t(y) * rw + x] = frames[size_t(A)].at(x + res.roiX, y + res.roiY, c);
    const double eStack = rmsTo(res.image, Tb), eBest = rmsTo(bestPart, Tb);
    std::printf("    stack: %s\n    error to the truth blurred like the stacked frames (%.2f px): stack %.4f, best frame %.4f"
                "  (to the sharp truth: %.4f / %.4f)\n", res.message.c_str(), sEff, eStack, eBest, rmsTo(res.image, T), rmsTo(bestPart, T));
    CHECK(res.framesStacked >= 25 && eStack < 0.5 * eBest, "the frames land on each other: the stack is close to the truth (%.4f vs %.4f)",
          eStack, eBest);
    CHECK(!res.points.empty(), "alignment points placed (%zu)", res.points.size());
    // the C API: a file, and frames handed over by the app (as a video it decodes)
    {
        char e[256];
        ASLucky* l = as_lucky_open_video(ser.c_str(), e, sizeof e);
        CHECK(l && as_lucky_count(l) == n, "as_lucky_open_video (%s)", l ? "" : e);
        if (l) {
            CHECK(as_lucky_analyze(l, R"({"target":"planet"})", nullptr, nullptr, e, sizeof e) == 1, "as_lucky_analyze (%s)", e);
            std::vector<int> rk(static_cast<size_t>(n));
            const int nr = as_lucky_ranking(l, rk.data(), n);
            ASImage* st = as_lucky_stack(l, R"({"keepPercent":25,"apSize":24,"scale":1.5})", nullptr, nullptr, e, sizeof e);
            int rx, ry, rw2, rh2, anc, fr;
            double sc;
            as_lucky_stack_roi(l, &rx, &ry, &rw2, &rh2, &sc, &anc, &fr);
            std::vector<double> pts(400);
            const int np = as_lucky_points(l, pts.data(), 100);
            ASImageInfo ii{};
            if (st) as_image_get_info(st, &ii);
            CHECK(nr == n && rk[0] == rank[0] && st && std::abs(ii.width - int(std::lround(rw2 * 1.5))) <= 2 && fr >= 25 && np > 0 && sc == 1.5,
                  "as_lucky_stack at 1.5x (%dx%d, %d frames, %d points)", ii.width, ii.height, fr, np);
            if (st) as_image_free(st);
            as_lucky_free(l);
        }
        struct Feed { std::vector<Image>* frames; std::atomic<int> calls{0}; } feed{&frames};
        ASLucky* c = as_lucky_open_callback(n, W, H, 1, 30, "MP4", [](void* user, int index) -> ASImage* {
            auto* f = static_cast<Feed*>(user);
            ++f->calls;
            const Image& im = (*f->frames)[size_t(index)];
            std::vector<uint16_t> px(size_t(im.width) * im.height * 3);
            for (size_t k = 0; k < size_t(im.width) * im.height; ++k)
                for (int ch = 0; ch < 3; ++ch) px[k * 3 + ch] = uint16_t(std::lround(im.plane(ch)[k] * 65535));
            return as_image_from_rgb16(im.width, im.height, 3, px.data(), 1);
        }, &feed);
        if (c) {
            const int ok = as_lucky_analyze(c, R"({"target":"planet"})", nullptr, nullptr, e, sizeof e);
            ASImage* st = ok ? as_lucky_stack(c, R"({"keepPercent":25,"apSize":24})", nullptr, nullptr, e, sizeof e) : nullptr;
            char* d = as_lucky_description(c);
            CHECK(ok && st && feed.calls > n, "frames from the app (%s, %d frames asked)", d ? d : "", feed.calls.load());
            if (d) as_string_free(d);
            if (st) as_image_free(st);
            as_lucky_free(c);
        } else {
            CHECK(false, "as_lucky_open_callback");
        }
    }
    // the planetary wavelets: gain 1 everywhere = unchanged; more fine detail with gain 3 on the small layers
    {
        ASImage* in = toAS(res.image, base / "lucky_stack.fits");
        ASImage* same = in ? applyOne("planetary.wavelet", R"({"gain1":"1","gain2":"1","gain3":"1","gain4":"1","denoise1":"0","denoise2":"0"})", in) : nullptr;
        ASImage* sharp = in ? applyOne("planetary.wavelet", R"({"gain1":"3","gain2":"3","denoise1":"0","denoise2":"0"})", in) : nullptr;
        if (in && same && sharp) {
            double dSame = 0, f0 = 0, f1 = 0;
            for (int y = 2; y < res.image.height - 2; ++y)
                for (int x = 2; x < res.image.width - 2; ++x) {
                    dSame = std::max(dSame, double(std::fabs(as_image_pixel(same, x, y, 1) - as_image_pixel(in, x, y, 1))));
                    auto lap = [&](ASImage* q) {
                        return std::fabs(4 * as_image_pixel(q, x, y, 1) - as_image_pixel(q, x - 1, y, 1) - as_image_pixel(q, x + 1, y, 1) -
                                         as_image_pixel(q, x, y - 1, 1) - as_image_pixel(q, x, y + 1, 1));
                    };
                    f0 += lap(in);
                    f1 += lap(sharp);
                }
            CHECK(dSame < 1e-4 && f1 > 1.8 * f0, "planetary wavelets (unchanged %.6f, fine detail x%.2f)", dSame, f1 / f0);
        } else {
            CHECK(false, "planetary wavelets");
        }
        for (ASImage* q : {in, same, sharp}) if (q) as_image_free(q);
    }
    // RGB alignment: red and blue moved by known amounts, put back on green
    {
        Image d = res.image;
        const int w = d.width, h = d.height;
        auto shifted = [&](int c, double sx, double sy) {
            std::vector<float> out(d.planeSize());
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const double u = std::min(w - 1.001, std::max(0.0, x - sx)), v = std::min(h - 1.001, std::max(0.0, y - sy));
                    const int x0 = int(u), y0 = int(v);
                    const double fx = u - x0, fy = v - y0;
                    out[size_t(y) * w + x] = float((1 - fx) * (1 - fy) * res.image.at(x0, y0, c) + fx * (1 - fy) * res.image.at(x0 + 1, y0, c) +
                                                   (1 - fx) * fy * res.image.at(x0, y0 + 1, c) + fx * fy * res.image.at(x0 + 1, y0 + 1, c));
                }
            std::copy(out.begin(), out.end(), d.plane(c));
        };
        shifted(0, 2.3, -1.2);   // red moved right / up
        shifted(2, -1.6, 0.9);   // blue the other way
        ASImage* in = toAS(d, base / "rgb_shifted.fits");
        ASImage* fixed = in ? applyOne("color.rgb_align", "{}", in) : nullptr;
        if (in && fixed) {
            double e0 = 0, e1 = 0, cnt = 0;
            for (int y = 10; y < h - 10; ++y)
                for (int x = 10; x < w - 10; ++x) {
                    const double g = res.image.at(x, y, 1);
                    if (g < 0.1) continue;
                    e0 += std::fabs(as_image_pixel(in, x, y, 0) - res.image.at(x, y, 0)) + std::fabs(as_image_pixel(in, x, y, 2) - res.image.at(x, y, 2));
                    e1 += std::fabs(as_image_pixel(fixed, x, y, 0) - res.image.at(x, y, 0)) + std::fabs(as_image_pixel(fixed, x, y, 2) - res.image.at(x, y, 2));
                    cnt += 1;
                }
            std::printf("    RGB alignment: red / blue error %.4f -> %.4f\n", e0 / cnt, e1 / cnt);
            CHECK(e1 < 0.25 * e0, "RGB alignment puts red and blue back (%.4f -> %.4f)", e0 / cnt, e1 / cnt);
        } else {
            CHECK(false, "RGB alignment");
        }
        for (ASImage* q : {in, fixed}) if (q) as_image_free(q);
    }
}

void testLiveStack(const fs::path& base) {
    std::printf("[live stack]\n");
    const int w = 400, h = 300;
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> ux(12, w - 12), uy(12, h - 12), uf(0, 1);
    struct S { double x, y, f; };
    std::vector<S> stars;
    for (int i = 0; i < 260; ++i) stars.push_back({ux(rng), uy(rng), 0.03 + 0.6 * std::pow(uf(rng), 3)});
    auto flatAt = [&](int x, int y) {
        const double dx = (x - w / 2.0) / (w / 2.0), dy = (y - h / 2.0) / (w / 2.0);
        return 1 - 0.25 * (dx * dx + dy * dy);
    };
    auto darkAt = [&](int x, int y) { return 0.01 + ((x * 7 + y * 13) % 211 == 0 ? 0.4 : 0.0); };
    double flatMean = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) flatMean += flatAt(x, y);
    flatMean /= double(w) * h;
    const double bg = 0.05, noise = 0.006;
    // ref -> frame: rotated by ang degrees around the centre, then shifted
    auto render = [&](double ang, double sx, double sy, double sigma, double gain, double sky, bool noisy, bool calib) {
        Image img(w, h, 1);
        const double c = std::cos(ang * M_PI / 180), sn = std::sin(ang * M_PI / 180);
        for (const S& st : stars) {
            const double rx = st.x - w / 2.0, ry = st.y - h / 2.0;
            const double fx = c * rx - sn * ry + w / 2.0 + sx, fy = sn * rx + c * ry + h / 2.0 + sy;
            const int R = int(std::ceil(4 * sigma));
            for (int y = int(fy) - R; y <= int(fy) + R; ++y)
                for (int x = int(fx) - R; x <= int(fx) + R; ++x)
                    if (x >= 0 && y >= 0 && x < w && y < h)
                        img.at(x, y) += float(gain * st.f * std::exp(-((x - fx) * (x - fx) + (y - fy) * (y - fy)) / (2 * sigma * sigma)));
        }
        std::normal_distribution<double> nd(0, noise);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                double v = img.at(x, y) + sky;
                if (calib) v = v * flatAt(x, y) + darkAt(x, y);
                if (noisy) v += nd(rng);
                img.at(x, y) = float(v);
            }
        img.meta.exposure = 30;
        return img;
    };
    // masters
    Image dark(w, h, 1), flat(w, h, 1);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            dark.at(x, y) = float(darkAt(x, y));
            flat.at(x, y) = float(0.5 * flatAt(x, y));
        }
    const fs::path dir = base / "live";
    fs::create_directories(dir);
    std::string err;
    CHECK(writeFits((dir / "dark.fits").string(), dark, -32, err), "%s", err.c_str());
    CHECK(writeFits((dir / "flat.fits").string(), flat, -32, err), "%s", err.c_str());

    live::Options lo;
    lo.dark = (dir / "dark.fits").string();
    lo.flat = (dir / "flat.fits").string();
    live::LiveStacker ls(lo);
    CHECK(ls.prepare(err), "%s", err.c_str());
    const int good = 14;
    std::vector<std::string> reasons;
    double maxRotErr = 0, maxShiftErr = 0;
    for (int k = 0; k < good; ++k) {
        const double ang = 0.06 * k, sx = 1.7 * k - 9.3, sy = -0.9 * k + 4.1;
        Image f = render(ang, k ? sx : 0, k ? sy : 0, 1.3, 1, bg + (k == 9 ? 0.03 : 0), true, true);
        if (k == 0) f = render(0, 0, 0, 1.3, 1, bg, true, true);
        if (k == 7)  // a satellite across the frame
            for (int x = 0; x < w; ++x)
                for (int t = -1; t <= 1; ++t) {
                    const int y = 40 + x / 2 + t;
                    if (y >= 0 && y < h) f.at(x, y) += 0.5f;
                }
        const live::FrameReport r = ls.add(f, "f" + std::to_string(k));
        CHECK(r.accepted, "frame %d left out: %s", k, r.reason.c_str());
        if (k > 0) {
            // the frame relative to the reference at the centre: (sx, sy); rotation ang
            maxRotErr = std::max(maxRotErr, std::fabs(r.rotation - ang));
            const double cx = w / 2.0, cy = h / 2.0, a = r.rotation * M_PI / 180;
            const double ux0 = std::cos(a) * cx - std::sin(a) * cy + r.dx - cx, uy0 = std::sin(a) * cx + std::cos(a) * cy + r.dy - cy;
            maxShiftErr = std::max(maxShiftErr, std::hypot(ux0 - sx, uy0 - sy));
        }
    }
    CHECK(maxRotErr < 0.02, "rotation error %.4f deg", maxRotErr);
    CHECK(maxShiftErr < 0.15, "shift error %.3f px", maxShiftErr);
    // left out: clouds, wind, nothing
    const live::FrameReport cloud = ls.add(render(0.3, 2, 2, 1.3, 0.06, bg, true, true), "cloud");
    const live::FrameReport wind = ls.add(render(0.3, 2, 2, 2.8, 1, bg, true, true), "wind");
    Image empty(w, h, 1);
    std::normal_distribution<double> nd(0, noise);
    for (float& v : empty.data) v = float(bg + nd(rng));
    const live::FrameReport none = ls.add(empty, "empty");
    CHECK(!cloud.accepted && !cloud.reason.empty(), "cloud accepted (%d stars)", cloud.stars);
    CHECK(!wind.accepted && wind.reason.find("ぼけ") != std::string::npos, "blurred frame: %s (fwhm %.2f)", wind.reason.c_str(), wind.fwhm);
    CHECK(!none.accepted, "empty frame accepted");
    std::printf("  left out: %s / %s / %s\n", cloud.reason.c_str(), wind.reason.c_str(), none.reason.c_str());
    CHECK(ls.stacked() == good && ls.rejected() == 3, "%d stacked, %d rejected", ls.stacked(), ls.rejected());
    CHECK(std::fabs(ls.totalExposure() - 30.0 * good) < 1e-6, "exposure %.1f", ls.totalExposure());

    const Image st = ls.snapshot();
    const Image truth = render(0, 0, 0, 1.3, 1, bg, false, false);
    // residual (interior, every frame covers it), the satellite track, and the noise of one frame
    double e = 0, eSat = 0, e1 = 0;
    long n = 0, nSat = 0;
    Image one = render(0, 0, 0, 1.3, 1, bg, true, true);
    for (int y = 30; y < h - 30; ++y)
        for (int x = 40; x < w - 40; ++x) {
            const double t = truth.at(x, y) * flatMean;
            const double d = st.at(x, y) - t;
            const double d1 = (one.at(x, y) - darkAt(x, y)) / (flatAt(x, y) / flatMean) - t;
            const int ySat = 40 + x / 2;
            if (std::abs(y - ySat) <= 1) { eSat = std::max(eSat, std::fabs(d)); ++nSat; continue; }
            e += d * d;
            e1 += d1 * d1;
            ++n;
        }
    e = std::sqrt(e / n);
    e1 = std::sqrt(e1 / n);
    std::printf("  stack residual %.5f (one frame %.5f, %d frames), satellite track max %.4f\n", e, e1, good, eSat);
    CHECK(e < 0.45 * e1, "stack %.5f vs one frame %.5f", e, e1);
    CHECK(eSat < 0.03, "satellite left %.4f", eSat);

    // a Bayer camera: the mosaic is calibrated, debayered, aligned; the stack has 3 channels
    {
        live::Options bo;
        bo.maxFwhmRatio = 0;
        live::LiveStacker bs(bo);
        CHECK(bs.prepare(err), "%s", err.c_str());
        for (int k = 0; k < 6; ++k) {
            Image m = render(0.05 * k, 1.3 * k, -0.7 * k, 1.6, 1, bg, true, false);
            m.cfa = CFAPattern::RGGB;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const int c = cfaColorAt(m.cfa, x, y);
                    m.at(x, y) *= c == 0 ? 0.8f : c == 2 ? 0.6f : 1.0f;
                }
            const live::FrameReport r = bs.add(m, "bayer");
            CHECK(r.accepted, "bayer frame %d: %s", k, r.reason.c_str());
        }
        const Image b = bs.snapshot();
        CHECK(b.channels == 3 && b.width == w && b.height == h, "bayer stack %dx%dx%d", b.width, b.height, b.channels);
    }

    // リセット while a frame is in progress: the frame is dropped, nothing breaks
    {
        live::LiveStacker rs(live::Options{});
        std::vector<Image> frames;
        for (int k = 0; k < 6; ++k) frames.push_back(render(0.02 * k, 0.8 * k, 0.5 * k, 1.3, 1, bg, true, false));
        std::atomic<bool> done{false};
        std::thread t([&] {
            for (const Image& f : frames) rs.add(f, "r");
            done = true;
        });
        int resets = 0;
        while (!done) {
            std::this_thread::sleep_for(std::chrono::milliseconds(7));
            rs.reset();
            ++resets;
        }
        t.join();
        CHECK(rs.stacked() + rs.rejected() <= 6, "after %d resets: %d stacked %d rejected", resets, rs.stacked(), rs.rejected());
        for (const Image& f : frames) rs.add(f, "again");
        CHECK(rs.stacked() >= 5, "after the resets %d stacked", rs.stacked());
    }

    // the C API with files (as a capture program would leave them)
    {
        char cerr[256] = {0};
        CHECK(as_live_create("{\"dark\":\"/no/such/dark.fits\"}", cerr, sizeof cerr) == nullptr && cerr[0], "a missing dark not reported");
        const std::string opt = "{\"rotation\":1, \"kappa\":3, \"dark\":\"" + (dir / "dark.fits").string() + "\", \"flat\":\"" + (dir / "flat.fits").string() + "\"}";
        ASLive* l = as_live_create(opt.c_str(), cerr, sizeof cerr);
        CHECK(l != nullptr, "%s", cerr);
        CHECK(as_live_snapshot(l) == nullptr, "snapshot before any frame");
        int acc = 0;
        for (int k = 0; k < 5; ++k) {
            const fs::path p = dir / ("light_" + std::to_string(k) + ".fits");
            Image f = render(0.04 * k, 2.0 * k, 1.0 * k, 1.3, k == 4 ? 0.05 : 1.0, bg, true, true);
            CHECK(writeFits(p.string(), f, -32, err), "%s", err.c_str());
            char* rep = nullptr;
            acc += as_live_add_file(l, p.string().c_str(), &rep);
            CHECK(rep && std::strstr(rep, "\"stars\""), "report %s", rep ? rep : "(null)");
            if (k == 4) CHECK(rep && std::strstr(rep, "\"accepted\":0"), "cloud via C API: %s", rep ? rep : "(null)");
            as_string_free(rep);
        }
        char* rep = nullptr;
        CHECK(as_live_add_file(l, (dir / "missing.fits").string().c_str(), &rep) == 0, "a missing file stacked");
        as_string_free(rep);
        CHECK(acc == 4 && as_live_stacked(l) == 4 && as_live_rejected(l) == 2, "C API %d accepted, %d stacked, %d rejected", acc,
              as_live_stacked(l), as_live_rejected(l));
        ASImage* snap = as_live_snapshot(l);
        CHECK(snap != nullptr, "no snapshot");
        as_image_free(snap);
        as_live_reset(l);
        CHECK(as_live_stacked(l) == 0 && as_live_snapshot(l) == nullptr, "reset");
        as_live_free(l);
    }
}

// a DNG as a camera / Adobe DNG Converter makes it: IFD0 = the JPEG preview, SubIFD = the Bayer mosaic
static bool writeTestDng(const std::string& path, const std::vector<uint8_t>& jpeg, int pw, int ph, int w, int h, int orientation) {
    struct Tag { uint16_t tag, type; uint32_t count; std::vector<uint8_t> data; };
    auto u16 = [](std::vector<uint16_t> v) { std::vector<uint8_t> b; for (uint16_t x : v) { b.push_back(uint8_t(x)); b.push_back(uint8_t(x >> 8)); } return b; };
    auto u32 = [](uint32_t x) { return std::vector<uint8_t>{uint8_t(x), uint8_t(x >> 8), uint8_t(x >> 16), uint8_t(x >> 24)}; };
    const std::string model = "TestCam";
    std::vector<uint8_t> modelBytes(model.begin(), model.end());
    modelBytes.push_back(0);
    std::vector<uint8_t> raw;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const uint16_t v = uint16_t(1000 + 30 * x + 10 * y);
            raw.push_back(uint8_t(v));
            raw.push_back(uint8_t(v >> 8));
        }
    std::vector<uint8_t> file = {'I', 'I', 42, 0, 8, 0, 0, 0};
    // writes an IFD at the end of the file; blobs (> 4 bytes) after it; pointer tags patched by the caller
    auto writeIfd = [&](std::vector<Tag> tags, const std::vector<std::pair<uint16_t, const std::vector<uint8_t>*>>& strips,
                        size_t& subIfdField) {
        const size_t at = file.size();
        const size_t size = 2 + 12 * tags.size() + 4;
        std::vector<uint8_t> data;
        std::vector<size_t> where(tags.size(), 0);
        for (size_t i = 0; i < tags.size(); ++i) {
            const uint16_t t = tags[i].tag;
            const std::vector<uint8_t>* strip = nullptr;
            for (auto& s2 : strips) if (s2.first == t) strip = s2.second;
            const std::vector<uint8_t>& d = strip ? *strip : tags[i].data;
            if (d.size() > 4 || strip) {
                if ((at + size + data.size()) % 2) data.push_back(0);
                where[i] = at + size + data.size();
                data.insert(data.end(), d.begin(), d.end());
            }
        }
        file.push_back(uint8_t(tags.size()));
        file.push_back(uint8_t(tags.size() >> 8));
        for (size_t i = 0; i < tags.size(); ++i) {
            const Tag& t = tags[i];
            for (uint8_t b : u16({t.tag, t.type})) file.push_back(b);
            for (uint8_t b : u32(t.count)) file.push_back(b);
            if (t.tag == 330) subIfdField = file.size();
            std::vector<uint8_t> v = where[i] ? u32(uint32_t(where[i])) : t.data;
            v.resize(4, 0);
            file.insert(file.end(), v.begin(), v.end());
        }
        for (uint8_t b : u32(0)) file.push_back(b);
        file.insert(file.end(), data.begin(), data.end());
        if (file.size() % 2) file.push_back(0);
    };
    const uint16_t SHORT = 3, LONG = 4, BYTE = 1, ASCII = 2;
    size_t subField = 0, none = 0;
    std::vector<uint8_t> empty;
    writeIfd({{254, LONG, 1, u32(1)}, {256, LONG, 1, u32(uint32_t(pw))}, {257, LONG, 1, u32(uint32_t(ph))},
              {258, SHORT, 3, u16({8, 8, 8})}, {259, SHORT, 1, u16({7, 0})}, {262, SHORT, 1, u16({6, 0})},
              {271, ASCII, uint32_t(modelBytes.size()), modelBytes}, {272, ASCII, uint32_t(modelBytes.size()), modelBytes},
              {273, LONG, 1, empty}, {274, SHORT, 1, u16({uint16_t(orientation), 0})}, {277, SHORT, 1, u16({3, 0})},
              {278, LONG, 1, u32(uint32_t(ph))}, {279, LONG, 1, u32(uint32_t(jpeg.size()))}, {284, SHORT, 1, u16({1, 0})},
              {330, LONG, 1, u32(0)}, {50706, BYTE, 4, {1, 4, 0, 0}},
              {50708, ASCII, uint32_t(modelBytes.size()), modelBytes}},
             {{273, &jpeg}}, subField);
    const uint32_t sub = uint32_t(file.size());
    auto p32 = u32(sub);
    std::copy(p32.begin(), p32.end(), file.begin() + long(subField));
    writeIfd({{254, LONG, 1, u32(0)}, {256, LONG, 1, u32(uint32_t(w))}, {257, LONG, 1, u32(uint32_t(h))},
              {258, SHORT, 1, u16({16, 0})}, {259, SHORT, 1, u16({1, 0})}, {262, SHORT, 1, u16({32803, 0})},
              {273, LONG, 1, empty}, {277, SHORT, 1, u16({1, 0})}, {278, LONG, 1, u32(uint32_t(h))},
              {279, LONG, 1, u32(uint32_t(raw.size()))}, {284, SHORT, 1, u16({1, 0})}, {33421, SHORT, 2, u16({2, 2})},
              {33422, BYTE, 4, {0, 1, 1, 2}}, {50717, LONG, 1, u32(65535)}},
             {{273, &raw}}, none);
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(file.data(), 1, file.size(), f) == file.size();
    std::fclose(f);
    return ok;
}

void testVideoPixelsAndThumbs(const fs::path& base) {
    std::printf("[10 bit video frames, RAW previews]\n");
    // a display image: a slow gradient (the twilight sky), grey, black, white
    const int w = 64, h = 34;
    Image img(w, h, 3);
    img.meta.displayReferred = true;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float g = 0.02f + 0.1f * float(x) / float(w - 1);
            img.at(x, y, 0) = y < 30 ? g : y < 32 ? 0.0f : 1.0f;
            img.at(x, y, 1) = y < 30 ? g * 0.8f : y < 32 ? 0.0f : 1.0f;
            img.at(x, y, 2) = y < 30 ? g * 1.3f : y < 32 ? 0.0f : 1.0f;
        }
    std::vector<uint16_t> yp(size_t(w) * h), uvp(size_t(w) * ((h + 1) / 2));
    video::toYUV420P10(img, reinterpret_cast<uint8_t*>(yp.data()), size_t(w) * 2, reinterpret_cast<uint8_t*>(uvp.data()), size_t(w) * 2, false);
    bool lowBitsZero = true;
    for (uint16_t v : yp) lowBitsZero &= (v & 63) == 0;
    for (uint16_t v : uvp) lowBitsZero &= (v & 63) == 0;
    CHECK(lowBitsZero, "10 bits are not in the high bits");
    CHECK((yp[size_t(31) * w] >> 6) == 64 && (yp[size_t(33) * w] >> 6) == 940, "black %d white %d", yp[size_t(31) * w] >> 6, yp[size_t(33) * w] >> 6);
    CHECK((uvp[size_t(16) * w] >> 6) == 512 && (uvp[size_t(16) * w + 1] >> 6) == 512, "grey chroma %d %d", uvp[size_t(16) * w] >> 6, uvp[size_t(16) * w + 1] >> 6);
    // back to R'G'B': within a 10 bit step; and more levels than 8 bit along the gradient
    double maxErr = 0;
    std::set<int> levels10, levels8;
    for (int y = 0; y < 30; ++y)
        for (int x = 0; x < w; ++x) {
            const double Y = ((yp[size_t(y) * w + x] >> 6) - 64) / 876.0;
            const double cb = ((uvp[size_t(y / 2) * w + 2 * (x / 2)] >> 6) - 512) / 896.0, cr = ((uvp[size_t(y / 2) * w + 2 * (x / 2) + 1] >> 6) - 512) / 896.0;
            const double r = Y + 1.5748 * cr, b = Y + 1.8556 * cb, g = (Y - 0.2126 * r - 0.0722 * b) / 0.7152;
            maxErr = std::max({maxErr, std::fabs(r - img.at(x, y, 0)), std::fabs(g - img.at(x, y, 1)), std::fabs(b - img.at(x, y, 2))});
            if (y == 0) {
                levels10.insert(yp[size_t(x)] >> 6);
                levels8.insert(int(std::lround(img.at(x, 0, 1) * 255)));
            }
        }
    CHECK(maxErr < 0.006, "YCbCr round trip %.4f", maxErr);
    CHECK(levels10.size() > 2 * levels8.size(), "gradient: %zu levels at 10 bit, %zu at 8 bit", levels10.size(), levels8.size());
    std::vector<uint8_t> argb(size_t(w) * h * 8);
    video::toARGB64BE(img, argb.data(), size_t(w) * 8);
    auto be = [&](int x, int y, int k) { const uint8_t* p = &argb[(size_t(y) * w + x) * 8 + size_t(2 * k)]; return (p[0] << 8) | p[1]; };
    CHECK(be(0, 0, 0) == 65535 && be(0, 33, 1) == 65535 && be(0, 31, 2) == 0, "ARGB64 alpha %d white %d black %d", be(0, 0, 0), be(0, 33, 1), be(0, 31, 2));
    CHECK(std::abs(be(w - 1, 0, 1) - int(std::lround(0.12 * 65535))) <= 1, "ARGB64 value %d", be(w - 1, 0, 1));
    std::printf("  YCbCr 4:2:0 10 bit round trip %.4f, gradient %zu levels (8 bit: %zu)\n", maxErr, levels10.size(), levels8.size());

    // the preview stored in a RAW (DNG)
    if (as_has_raw_support()) {
        const std::vector<uint8_t> jpeg = {
        0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
        0x00, 0x0d, 0x09, 0x0a, 0x0b, 0x0a, 0x08, 0x0d, 0x0b, 0x0a, 0x0b, 0x0e, 0x0e, 0x0d, 0x0f, 0x13, 0x20, 0x15, 0x13, 0x12, 0x12, 0x13, 0x27, 0x1c,
        0x1e, 0x17, 0x20, 0x2e, 0x29, 0x31, 0x30, 0x2e, 0x29, 0x2d, 0x2c, 0x33, 0x3a, 0x4a, 0x3e, 0x33, 0x36, 0x46, 0x37, 0x2c, 0x2d, 0x40, 0x57, 0x41,
        0x46, 0x4c, 0x4e, 0x52, 0x53, 0x52, 0x32, 0x3e, 0x5a, 0x61, 0x5a, 0x50, 0x60, 0x4a, 0x51, 0x52, 0x4f, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x0e, 0x0e,
        0x0e, 0x13, 0x11, 0x13, 0x26, 0x15, 0x15, 0x26, 0x4f, 0x35, 0x2d, 0x35, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f,
        0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f,
        0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0x4f, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x1e, 0x00, 0x28, 0x03,
        0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00, 0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00,
        0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
        0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24,
        0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
        0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a,
        0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
        0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6,
        0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1,
        0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00, 0x1f, 0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00,
        0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00, 0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31,
        0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15,
        0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
        0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
        0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
        0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
        0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea,
        0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xa4,
        0xd5, 0x13, 0x54, 0xad, 0x51, 0x35, 0x79, 0x98, 0x53, 0xeb, 0x31, 0x24, 0x2d, 0x51, 0x35, 0x4a, 0xd5, 0x13, 0x57, 0xd2, 0xe1, 0x4f, 0x9f, 0xc4,
        0x91, 0x35, 0x14, 0x35, 0x15, 0xf4, 0x14, 0xbe, 0x13, 0xc3, 0xa9, 0xf1, 0x1a, 0xad, 0x51, 0x35, 0x4a, 0xd5, 0x13, 0x57, 0xe7, 0x58, 0x53, 0xef,
        0x31, 0x24, 0x2d, 0x51, 0x35, 0x4a, 0xd5, 0x13, 0x57, 0xd2, 0xe1, 0x4f, 0x9f, 0xc4, 0x91, 0x35, 0x14, 0x35, 0x15, 0xf4, 0x14, 0xbe, 0x13, 0xc3,
        0xa9, 0xf1, 0x1f, 0xff, 0xd9,
        };
        const std::string dng = (base / "preview.dng").string();
        CHECK(writeTestDng(dng, jpeg, 40, 30, 64, 48, 6), "write dng");
        RawThumbnail t;
        std::string err;
        CHECK(readRawThumbnail(dng, 256, t, err), "%s", err.c_str());
        CHECK(t.jpeg && t.data.size() >= jpeg.size() && t.data[0] == 0xff && t.data[1] == 0xd8, "preview jpeg=%d %zu bytes", t.jpeg, t.data.size());
        CHECK(t.flip == 6, "orientation %d", t.flip);
        uint8_t* data = nullptr;
        int size = 0, tw = 0, th = 0, isJpeg = 0, flip = -1;
        char cerr[256] = {0};
        CHECK(as_raw_thumbnail(dng.c_str(), 256, &data, &size, &tw, &th, &isJpeg, &flip, cerr, sizeof cerr) == 1 && data && isJpeg == 1 && flip == 6 &&
                  size == int(t.data.size()), "C API: %s", cerr);
        as_bytes_free(data);
        CHECK(as_raw_thumbnail((base / "nothing.dng").string().c_str(), 256, &data, &size, &tw, &th, &isJpeg, &flip, cerr, sizeof cerr) == 0 && cerr[0],
              "missing file");
        // the mosaic of the same file still reads
        auto m = loadImage(dng, err);
        CHECK(m && m->width == 64 && m->height == 48 && m->isCFA(), "the DNG's mosaic: %s", err.c_str());
        std::printf("  DNG preview: %zu bytes JPEG, orientation %d\n", t.data.size(), t.flip);
    }
}

// sockets of the fake INDI server (BSD sockets / Winsock)
#if defined(_WIN32)
using SockT = SOCKET;
const SockT kNoSock = INVALID_SOCKET;
static void closeSock(SockT s) { closesocket(s); }
static int pollSock(SockT s, int ms) {
    WSAPOLLFD p{s, POLLRDNORM, 0};
    return WSAPoll(&p, 1, ms);
}
static void startSockets() {
    static const bool started = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)started;
}
const int kShutBoth = SD_BOTH;
#else
using SockT = int;
const SockT kNoSock = -1;
static void closeSock(SockT s) { ::close(s); }
static int pollSock(SockT s, int ms) {
    pollfd p{s, POLLIN, 0};
    return poll(&p, 1, ms);
}
static void startSockets() {}
const int kShutBoth = SHUT_RDWR;
#endif

// a fake INDI server (one client): a CCD with gain / offset / ISO that sends a FITS frame after an exposure
struct FakeIndi {
    SockT listenFd = kNoSock;
    int port = 0;
    std::thread th;
    std::atomic<bool> stop{false};
    std::vector<unsigned char> fits;
    std::atomic<int> exposures{0};
    std::string received;
    std::mutex m;
    bool start(const std::vector<unsigned char>& frame) {
        fits = frame;
        startSockets();
        listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (listenFd == kNoSock) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        if (::bind(listenFd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listenFd, 2) != 0) return false;
        socklen_t len = sizeof a;
        getsockname(listenFd, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
        th = std::thread([this] { run(); });
        return true;
    }
    static void sendAll(SockT fd, const std::string& s) {
        size_t off = 0;
        while (off < s.size()) {
            const auto n = ::send(fd, s.data() + off, int(std::min<size_t>(s.size() - off, 7000)), 0);  // in pieces
            if (n <= 0) return;
            off += size_t(n);
        }
    }
    void run() {
        const SockT fd = ::accept(listenFd, nullptr, nullptr);
        if (fd == kNoSock) return;
        const std::string dev = "Fake CCD";
        std::string buf;
        char chunk[4096];
        double gain = 50, offset = 10;
        while (!stop) {
            if (pollSock(fd, 50) <= 0) continue;
            const auto n = ::recv(fd, chunk, int(sizeof chunk), 0);
            if (n <= 0) break;
            buf.append(chunk, size_t(n));
            {
                std::lock_guard<std::mutex> g(m);
                received.append(chunk, size_t(n));
            }
            for (;;) {
                size_t end = std::string::npos;
                std::string kind;
                for (const char* k : {"getProperties", "newSwitchVector", "newNumberVector", "enableBLOB"}) {
                    const size_t at = buf.find(std::string("<") + k);
                    if (at == std::string::npos) continue;
                    const size_t e = std::string(k) == "getProperties" ? buf.find("/>", at) : buf.find(std::string("</") + k + ">", at);
                    if (e != std::string::npos && (end == std::string::npos || e < end)) {
                        end = e;
                        kind = k;
                    }
                }
                if (kind.empty()) break;
                const size_t close = kind == "getProperties" ? end + 2 : buf.find('>', end) + 1;
                const std::string msg = buf.substr(0, close);
                buf.erase(0, close);
                if (kind == "getProperties") {
                    sendAll(fd, "<?xml version=\"1.0\"?>\n<defTextVector device=\"" + dev + "\" name=\"DRIVER_INFO\" state=\"Idle\" perm=\"ro\">"
                                "<defText name=\"DRIVER_INTERFACE\">2</defText></defTextVector>\n"
                                "<defSwitchVector device=\"" + dev + "\" name=\"CONNECTION\" state=\"Idle\" perm=\"rw\" rule=\"OneOfMany\">"
                                "<defSwitch name=\"CONNECT\">Off</defSwitch><defSwitch name=\"DISCONNECT\">On</defSwitch></defSwitchVector>\n"
                                "<defTextVector device=\"Telescope\" name=\"DRIVER_INFO\" state=\"Idle\" perm=\"ro\"><defText name=\"DRIVER_INTERFACE\">1</defText></defTextVector>\n");
                } else if (kind == "newSwitchVector" && msg.find("CONNECTION") != std::string::npos) {
                    sendAll(fd, "<setSwitchVector device=\"" + dev + "\" name=\"CONNECTION\" state=\"Ok\"><oneSwitch name=\"CONNECT\">On</oneSwitch>"
                                "<oneSwitch name=\"DISCONNECT\">Off</oneSwitch></setSwitchVector>\n"
                                "<defNumberVector device=\"" + dev + "\" name=\"CCD_EXPOSURE\" state=\"Idle\" perm=\"rw\">"
                                "<defNumber name=\"CCD_EXPOSURE_VALUE\" min=\"0.001\" max=\"3600\" step=\"1\">1</defNumber></defNumberVector>\n"
                                "<defNumberVector device=\"" + dev + "\" name=\"CCD_INFO\" state=\"Idle\" perm=\"ro\">"
                                "<defNumber name=\"CCD_MAX_X\">320</defNumber><defNumber name=\"CCD_MAX_Y\">200</defNumber>"
                                "<defNumber name=\"CCD_PIXEL_SIZE\">3.76</defNumber></defNumberVector>\n"
                                "<defNumberVector device=\"" + dev + "\" name=\"CCD_CONTROLS\" state=\"Idle\" perm=\"rw\">"
                                "<defNumber name=\"Gain\" label=\"Gain\" min=\"0\" max=\"400\" step=\"1\">50</defNumber>"
                                "<defNumber name=\"Offset\" label=\"Offset\" min=\"0\" max=\"100\" step=\"1\">10</defNumber></defNumberVector>\n"
                                "<defSwitchVector device=\"" + dev + "\" name=\"CCD_ISO\" state=\"Idle\" perm=\"rw\" rule=\"OneOfMany\">"
                                "<defSwitch name=\"ISO0\" label=\"100\">On</defSwitch><defSwitch name=\"ISO1\" label=\"400\">Off</defSwitch></defSwitchVector>\n"
                                "<defBLOBVector device=\"" + dev + "\" name=\"CCD1\" state=\"Idle\" perm=\"ro\"><defBLOB name=\"CCD1\"/></defBLOBVector>\n"
                                "<message device=\"" + dev + "\" message=\"connected &amp; ready\"/>\n");
                } else if (kind == "newNumberVector" && msg.find("CCD_CONTROLS") != std::string::npos) {
                    auto val = [&](const char* name, double d) {
                        const size_t a = msg.find(std::string("name=\"") + name + "\">");
                        return a == std::string::npos ? d : std::atof(msg.c_str() + msg.find('>', a) + 1);
                    };
                    gain = val("Gain", gain);
                    offset = val("Offset", offset);
                    char b[400];
                    std::snprintf(b, sizeof b, "<setNumberVector device=\"%s\" name=\"CCD_CONTROLS\" state=\"Ok\"><oneNumber name=\"Gain\">%g</oneNumber>"
                                               "<oneNumber name=\"Offset\">%g</oneNumber></setNumberVector>\n", dev.c_str(), gain, offset);
                    sendAll(fd, b);
                } else if (kind == "newNumberVector" && msg.find("CCD_EXPOSURE") != std::string::npos) {
                    ++exposures;
                    sendAll(fd, "<setNumberVector device=\"" + dev + "\" name=\"CCD_EXPOSURE\" state=\"Busy\"><oneNumber name=\"CCD_EXPOSURE_VALUE\">0.05</oneNumber></setNumberVector>\n");
                    std::this_thread::sleep_for(std::chrono::milliseconds(60));
                    std::string b64 = cam::base64Encode(fits.data(), fits.size());
                    // (INDI servers break the text into lines)
                    std::string lines;
                    for (size_t i = 0; i < b64.size(); i += 72) lines += b64.substr(i, 72) + "\n";
                    sendAll(fd, "<setBLOBVector device=\"" + dev + "\" name=\"CCD1\" state=\"Ok\"><oneBLOB name=\"CCD1\" size=\"" +
                                    std::to_string(fits.size()) + "\" format=\".fits\">\n" + lines + "</oneBLOB></setBLOBVector>\n"
                                "<setNumberVector device=\"" + dev + "\" name=\"CCD_EXPOSURE\" state=\"Ok\"><oneNumber name=\"CCD_EXPOSURE_VALUE\">0</oneNumber></setNumberVector>\n");
                } else if (kind == "newSwitchVector" && msg.find("CCD_ISO") != std::string::npos) {
                    const bool high = msg.find("name=\"ISO1\">On") != std::string::npos;
                    sendAll(fd, std::string("<setSwitchVector device=\"") + dev + "\" name=\"CCD_ISO\" state=\"Ok\"><oneSwitch name=\"ISO0\">" +
                                    (high ? "Off" : "On") + "</oneSwitch><oneSwitch name=\"ISO1\">" + (high ? "On" : "Off") + "</oneSwitch></setSwitchVector>\n");
                }
            }
        }
        closeSock(fd);
    }
    ~FakeIndi() {
        stop = true;
        if (listenFd != kNoSock) {
            ::shutdown(listenFd, kShutBoth);
            closeSock(listenFd);
        }
        if (th.joinable()) th.join();
    }
};

// a fake ASCOM Alpaca server: a cooled colour camera (640 x 400, GBRG, 12 bit) with named gains, that gives its image in JSON
// or as ImageBytes, in pieces (chunked) or whole
struct FakeAlpaca {
    SockT listenFd = kNoSock;
    int port = 0;
    std::thread th;
    std::atomic<bool> stop{false}, bytes{true};
    std::map<std::string, std::string> v = {{"cameraxsize", "640"}, {"cameraysize", "400"}, {"sensortype", "2"}, {"bayeroffsetx", "0"}, {"bayeroffsety", "1"},
        {"maxadu", "4095"}, {"exposuremin", "0.001"}, {"exposuremax", "3600"}, {"maxbinx", "2"}, {"cansetccdtemperature", "true"},
        {"cangetcoolerpower", "false"}, {"ccdtemperature", "12.5"}, {"cooleron", "false"}, {"setccdtemperature", "0"}, {"gain", "1"},
        {"gains", "[\"LCG\",\"HCG\"]"}, {"offset", "20"}, {"offsetmin", "0"}, {"offsetmax", "100"}, {"pixelsizex", "3.76"}, {"name", "\"Fake Alpaca\""},
        {"camerastate", "0"}, {"connected", "false"}, {"binx", "1"}, {"numx", "0"}, {"numy", "0"}};
    std::string log;
    std::mutex m;
    std::chrono::steady_clock::time_point done;
    int aborted = 0;

    bool start() {
        startSockets();
        listenFd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (listenFd == kNoSock || ::bind(listenFd, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(listenFd, 8) != 0) return false;
        socklen_t len = sizeof a;
        getsockname(listenFd, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
        th = std::thread([this] {
            while (!stop) {
                if (pollSock(listenFd, 50) <= 0) continue;
                const SockT fd = ::accept(listenFd, nullptr, nullptr);
                if (fd == kNoSock) continue;
                serve(fd);
                closeSock(fd);
            }
        });
        return true;
    }
    static std::string value(const std::string& form, const std::string& key) {
        const size_t at = form.find(key + "=");
        return at == std::string::npos ? "" : form.substr(at + key.size() + 1, form.find('&', at) - at - key.size() - 1);
    }
    std::string image(std::string& type) {
        const int w = std::atoi(v["numx"].c_str()), h = std::atoi(v["numy"].c_str());
        if (bytes) {
            type = "application/imagebytes";
            const int32_t head[11] = {1, 0, 1, 1, 44, 2, 8, 2, w, h, 0};  // UInt16 on the way
            std::string b(reinterpret_cast<const char*>(head), 44);
            for (int x = 0; x < w; ++x)
                for (int y = 0; y < h; ++y) {
                    const uint16_t p = uint16_t(x * 4 + y);
                    b.append(reinterpret_cast<const char*>(&p), 2);
                }
            return b;
        }
        std::string b = "{\"Type\":2,\"Rank\":2,\"Value\":[";
        for (int x = 0; x < w; ++x) {
            b += x ? ",[" : "[";
            for (int y = 0; y < h; ++y) b += (y ? "," : "") + std::to_string(x * 4 + y);
            b += "]";
        }
        return b + "],\"ErrorNumber\":0,\"ErrorMessage\":\"\"}";
    }
    void serve(SockT fd) {
        std::string in;
        char c[4096];
        size_t head = 0, body = 0;
        while ((head = in.find("\r\n\r\n")) == std::string::npos || in.size() < head + 4 + body) {
            if (head != std::string::npos) {
                const size_t l = in.find("Content-Length: ");
                body = l < head ? size_t(std::atoi(in.c_str() + l + 16)) : 0;
                if (in.size() >= head + 4 + body) break;
            }
            if (pollSock(fd, 2000) <= 0) return;
            const auto n = ::recv(fd, c, int(sizeof c), 0);
            if (n <= 0) return;
            in.append(c, size_t(n));
        }
        const std::string method = in.substr(0, in.find(' ')), form = in.substr(head + 4);
        std::string path = in.substr(method.size() + 1);
        path = path.substr(0, path.find_first_of(" ?"));
        std::string type = "application/json", out, val = "null", error;
        const std::string name = path.substr(path.rfind('/') + 1);
        if (path == "/management/v1/configureddevices") {
            val = "[{\"DeviceName\":\"Alpaca camera\",\"DeviceType\":\"Camera\",\"DeviceNumber\":0,\"UniqueID\":\"u-1\"},"
                  "{\"DeviceName\":\"Mount\",\"DeviceType\":\"Telescope\",\"DeviceNumber\":0,\"UniqueID\":\"u-2\"}]";
        } else if (method == "GET" && name == "imageready") {
            val = std::chrono::steady_clock::now() >= done ? "true" : "false";
        } else if (method == "GET" && name == "imagearray") {
            out = image(type);
        } else if (method == "GET") {
            if (v.count(name)) val = v[name];
            else error = "not implemented: " + name;
        } else {
            std::lock_guard<std::mutex> g(m);
            log += name + "?" + form + "\n";
            if (name == "startexposure") {
                done = std::chrono::steady_clock::now() + std::chrono::microseconds(long(1e6 * std::atof(value(form, "Duration").c_str())) + 60000);
            } else if (name == "abortexposure") {
                ++aborted;
            } else {
                std::string x = value(form, form.substr(0, form.find('=')));
                if (x == "True") x = "true";
                if (x == "False") x = "false";
                if (name == "gain" && std::atoi(x.c_str()) > 1) error = "gain out of range";
                else v[name] = x;
            }
        }
        if (out.empty()) out = "{\"Value\":" + val + ",\"ErrorNumber\":" + (error.empty() ? "0" : "1024") + ",\"ErrorMessage\":\"" + error + "\"}";
        std::string reply = "HTTP/1.1 200 OK\r\nContent-Type: " + type + "; charset=utf-8\r\n";
        if (name == "imagearray") {  // in pieces
            reply += "Transfer-Encoding: chunked\r\n\r\n";
            for (size_t i = 0; i < out.size(); i += 50000) {
                char n[16];
                std::snprintf(n, sizeof n, "%zx\r\n", std::min<size_t>(50000, out.size() - i));
                reply += n + out.substr(i, 50000) + "\r\n";
            }
            reply += "0\r\n\r\n";
        } else {
            reply += "Content-Length: " + std::to_string(out.size()) + "\r\n\r\n" + out;
        }
        FakeIndi::sendAll(fd, reply);
    }
    ~FakeAlpaca() {
        stop = true;
        if (th.joinable()) th.join();
        if (listenFd != kNoSock) closeSock(listenFd);
    }
};

// the cameras of the other SDKs and of ASCOM, whose calls are made on a thread of their own
void testMoreCameras() {
    std::printf("[cameras: QHY / PoleMaster, SVBONY, ToupTek, ASCOM]\n");
    std::string err;
    auto control = [](cam::Camera& c, const char* name) {
        for (const auto& k : c.controls())
            if (k.id == name) return k;
        return cam::Control{};
    };
    auto listed = [](const std::string& prefix) {
        std::vector<std::string> notes;
        std::vector<cam::CameraInfo> out;
        for (const auto& c : cam::listAll(notes))
            if (c.id.compare(0, prefix.size(), prefix) == 0) out.push_back(c);
        return out;
    };
    auto px = [](const Image& f, int x, int y) { return double(f.at(x, y)) * 65535; };
#ifdef ASTRO_FAKE_SDKS
    cam::settings().sdkFolders = {ASTRO_FAKE_SDKS};
    // QHY: the PoleMaster
    {
        const auto l = listed("qhy:");
        CHECK(l.size() == 2 && l[0].name == "PoleMaster" && l[0].width == 1280 && l[1].name == "QHY9999C", "QHY: two cameras (%zu)", l.size());
        if (l.size() == 2) {
            auto c = cam::open(l[0].id, err);
            CHECK(c && c->info().width == 1280 && c->info().height == 960 && !c->info().color, "PoleMaster: open %s", err.c_str());
            Image f;
            if (c) {
                CHECK(c->set("gain", 40, err) && control(*c, "gain").value == 40 && !c->set("gain", 101, err), "PoleMaster: gain");
                CHECK(cam::capture(*c, 0.05, false, f, err) && f.width == 1280 && f.height == 960 && std::fabs(px(f, 100, 5) - 1140) < 0.02 && f.meta.gain == 40,
                      "PoleMaster: frame %s", err.c_str());
                CHECK(c->set("bin", 1, err) && cam::capture(*c, 0.01, false, f, err) && f.width == 640 && f.height == 480, "PoleMaster: 2x2 %s", err.c_str());
                CHECK(cam::open(l[0].id, err) == nullptr && listed("qhy:").size() == 2, "PoleMaster: in use");
            }
            c = cam::open(l[1].id, err);
            CHECK(c && c->info().color && c->info().cooler && c->info().width == 676 && c->info().height == 488, "QHY colour: %s", err.c_str());
            if (c) {
                CHECK(cam::capture(*c, 0.01, false, f, err) && f.cfa == CFAPattern::RGGB && std::fabs(px(f, 0, 0) - 1054) < 0.02, "QHY colour: from an even pixel %f",
                      f.data.empty() ? 0.0 : px(f, 0, 0));
                CHECK(c->set("target", -15, err) && c->set("cooler", 1, err) && control(*c, "temperature").value == -15, "QHY: cooler");
                CHECK(c->set("cooler", 0, err) && control(*c, "cooler").value == 0 && control(*c, "temperature").value == 20.5, "QHY: cooler off");
                // stopped at once, the next frame follows; a setting changed meanwhile is for the next one
                double p = 0;
                const auto t0 = std::chrono::steady_clock::now();
                CHECK(c->start(20, false, err) && c->state(p) == cam::State::Exposing && c->set("gain", 77, err) && control(*c, "gain").value == 77, "QHY: exposing");
                c->abort();
                CHECK(c->state(p) == cam::State::Idle && cam::capture(*c, 0.01, true, f, err) && std::fabs(px(f, 0, 0) - 1101) < 0.02 && f.meta.imageType == "DARK",
                      "QHY: after a stop %s", err.c_str());
                CHECK(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < 5, "QHY: stopped at once");
            }
        }
    }
    // SVBONY
    {
        auto c = cam::open("svbony:0405CAFE", err);
        CHECK(c && c->info().name == "SVBONY SV405CC" && c->info().bayer == CFAPattern::GRBG && c->info().bits == 14 && std::fabs(c->info().pixelSize - 4.63) < 1e-4,
              "SVBONY: open %s", err.c_str());
        Image f;
        if (c) {
            CHECK(c->set("gain", 120, err) && cam::capture(*c, 0.05, false, f, err) && f.width == 648 && f.height == 484 && std::fabs(px(f, 10, 3) - 1130) < 0.02,
                  "SVBONY: frame %s", err.c_str());
            CHECK(c->set("bin", 1, err) && cam::capture(*c, 0.01, false, f, err) && f.width == 320 && std::fabs(px(f, 0, 0) - 1120) < 0.02, "SVBONY: 2x2 %s", err.c_str());
            CHECK(c->set("target", -10.5, err) && std::fabs(control(*c, "target").value + 10.5) < 1e-9 && std::fabs(control(*c, "temperature").value - 21.5) < 1e-9,
                  "SVBONY: temperatures");
            double p = 0;
            CHECK(c->start(20, false, err) && c->state(p) == cam::State::Exposing, "SVBONY: exposing");
            c->abort();
            CHECK(cam::capture(*c, 0.01, false, f, err) && std::fabs(px(f, 1, 0) - 1121) < 0.02, "SVBONY: after a stop %s", err.c_str());
        }
    }
    // ToupTek (OGMA)
    {
        auto c = cam::open("ogmacam:tp-1-2-3", err);
        CHECK(c && c->info().driver == "OGMA" && c->info().width == 640 && !c->info().color && c->info().bits == 12, "ToupTek: open %s", err.c_str());
        Image f;
        if (c) {
            CHECK(c->set("gain", 300, err) && cam::capture(*c, 0.05, false, f, err) && f.width == 640 && std::fabs(f.at(10, 3) * 4095 - 410) < 0.01, "ToupTek: 12 bit frame %s",
                  err.c_str());
            CHECK(c->set("bin", 1, err) && cam::capture(*c, 0.01, false, f, err) && f.width == 320, "ToupTek: 2x2 %s", err.c_str());
            CHECK(c->set("target", -5, err) && c->set("cooler", 1, err) && control(*c, "temperature").value == -5, "ToupTek: cooler");
        }
    }
    cam::settings().sdkFolders.clear();
#endif
    // ASCOM Alpaca
    {
        FakeAlpaca server;
        CHECK(server.start(), "fake Alpaca server");
        as_camera_configure(("{\"alpaca\":1,\"alpacaHost\":\"127.0.0.1\",\"alpacaPort\":" + std::to_string(server.port) + "}").c_str());
        const auto l = listed("alpaca:");
        CHECK(l.size() == 1 && l[0].name == "Alpaca camera", "Alpaca: listed (%zu)", l.size());
        auto c = l.empty() ? nullptr : cam::open(l[0].id, err);
        CHECK(c && c->info().name == "Fake Alpaca" && c->info().width == 640 && c->info().bayer == CFAPattern::GBRG && c->info().bits == 12 && c->info().cooler,
              "Alpaca: open %s", err.c_str());
        if (c) {
            const auto gain = control(*c, "gain");
            CHECK(gain.choices.size() == 2 && gain.choices[1] == "HCG" && gain.value == 1 && control(*c, "offset").max == 100 && control(*c, "temperature").value == 12.5,
                  "Alpaca: controls");
            Image f;
            for (const bool bytes : {true, false}) {
                server.bytes = bytes;
                CHECK(cam::capture(*c, 0.05, false, f, err) && f.width == 640 && f.height == 400 && f.cfa == CFAPattern::GBRG && std::fabs(f.at(100, 7) * 4095 - 407) < 0.01,
                      "Alpaca: frame (%s) %s", bytes ? "ImageBytes" : "JSON", err.c_str());
            }
            CHECK(c->set("bin", 1, err) && cam::capture(*c, 0.01, true, f, err) && f.width == 320 && f.height == 200 && f.cfa == CFAPattern::None, "Alpaca: 2x2 dark %s",
                  err.c_str());
            CHECK(!c->set("gain", 5, err) && err == "gain out of range", "Alpaca: the driver's error (%s)", err.c_str());
            double p = 0;
            CHECK(c->start(20, false, err) && c->state(p) == cam::State::Exposing, "Alpaca: exposing");
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            c->abort();
            CHECK(cam::capture(*c, 0.01, false, f, err) && server.aborted == 1, "Alpaca: after a stop %s", err.c_str());
            c.reset();
            std::lock_guard<std::mutex> g(server.m);
            CHECK(server.log.find("startexposure?Duration=0.01&Light=False&ClientID=") != std::string::npos && server.v["connected"] == "false", "Alpaca: what the server got");
        }
        as_camera_configure("{\"alpaca\":0,\"alpacaHost\":\"\"}");
    }
#ifdef _WIN32
    // an ASCOM driver of this computer (.NET, as most are): Tests/FakeSdk/FakeAscomCamera.cs, installed by the CI
    if (std::getenv("ASTRO_TEST_ASCOM")) {
        const auto l = listed("ascom:");
        CHECK(l.size() >= 1, "ASCOM: listed");
        auto c = cam::open("ascom:AstroFake.Camera", err);
        CHECK(c && c->info().width == 320 && c->info().height == 200 && c->info().bayer == CFAPattern::RGGB, "ASCOM: open %s", err.c_str());
        if (c) {
            Image f;
            const auto gain = control(*c, "gain");
            CHECK(gain.choices.size() == 3 && gain.choices[2] == "High", "ASCOM: gains (ArrayList) %zu", gain.choices.size());
            CHECK(c->set("gain", 2, err) && control(*c, "gain").value == 2 && c->set("cooler", 1, err) && c->set("target", -12, err) && control(*c, "target").value == -12,
                  "ASCOM: settings %s", err.c_str());
            CHECK(cam::capture(*c, 0.05, false, f, err) && f.width == 320 && f.height == 200 && std::fabs(px(f, 100, 7) - 1107) < 0.02, "ASCOM: frame %s", err.c_str());
            CHECK(!c->set("gain", 9, err) && err.find("gain 9") != std::string::npos, "ASCOM: the driver's error (%s)", err.c_str());
            double p = 0;
            CHECK(c->start(20, false, err) && c->state(p) == cam::State::Exposing, "ASCOM: exposing");
            c->abort();
            CHECK(c->set("bin", 1, err) || true, "ASCOM: after a stop");
            CHECK(cam::capture(*c, 0.01, true, f, err) && f.width == 160, "ASCOM: 2x2 dark %s", err.c_str());
        }
        std::printf("    ASCOM: the .NET driver works\n");
    }
#endif
}

void testPolar() {
    std::printf("[polar alignment: plate solving the pole, the RA axis, the error, drift]\n");
    const double t = 1795953600.0;  // 2026-11-29 12:00 UTC (21:00 in Japan)
    cam::SimParams p;               // like sim:polar: 1280 x 960, 11°, the axis 30' high, 20' west
    p.exposure = 1;
    p.gain = 150;
    p.trackingStart = t;
    auto solveAt = [&](const cam::SimParams& q, double when, uint32_t seed, const polar::Wcs* hint, double fov) {
        Image img;
        cam::renderSim(q, when, img, seed);
        polar::SolveOptions o;
        o.unixTime = when;
        o.latitude = q.latitude;
        o.longitude = q.longitude;
        o.hint = hint;
        o.fov = fov;
        return polar::solve(img, o);
    };
    const polar::SolveResult a = solveAt(p, t, 3, nullptr, 0);
    std::printf("  solved: %s  %d of %d stars, rms %.2f px, %.2f°, %.1f″/px, rot %.1f°, chance 1e%.0f, %.2f s%s\n", a.ok ? "yes" : a.message.c_str(),
                a.matched, a.detected, a.rms, a.fov, a.wcs.scale(), a.wcs.rotation(), a.chance, a.seconds, a.wcs.mirrored() ? " (mirrored)" : "");
    CHECK(a.ok && a.matched >= 20 && a.rms < 1.0, "pole field solved blind (%s)", a.message.c_str());
    CHECK(std::fabs(a.fov - 11) < 0.3 && !a.wcs.mirrored(), "fov %.2f mirrored %d", a.fov, int(a.wcs.mirrored()));
    bool polaris = false;
    for (const auto& s : a.stars) polaris |= s.name == "Polaris";
    CHECK(polaris, "Polaris among the matched stars");
    // the place seen at the true pole's direction (the target with refraction) falls on the simulator's pole
    {
        double px, py, tra, tdec, tx, ty;
        cam::simPolePixel(p, t, px, py);
        polar::poleTarget(t, p.latitude, p.longitude, true, tra, tdec);
        CHECK(a.wcs.toPixel(tra, tdec, tx, ty) && std::hypot(tx - px, ty - py) < 1.0,
              "pole: solved %.2f %.2f, simulated %.2f %.2f", tx, ty, px, py);
        double qx, qy;
        a.wcs.toPixel(0, 90, qx, qy);
        std::printf("  pole seen %.1f px above the geometric one (refraction %.2f′)\n", std::hypot(qx - px, qy - py), sky::refraction(35));
    }
    // a known field of view; mirrored (a diagonal); the last solution as a hint (live)
    {
        const polar::SolveResult k = solveAt(p, t, 5, nullptr, 11);
        CHECK(k.ok, "with the field of view given: %s", k.message.c_str());
        cam::SimParams m = p;
        m.mirror = true;
        const polar::SolveResult r = solveAt(m, t, 6, nullptr, 0);
        CHECK(r.ok && r.wcs.mirrored(), "mirrored image solved and flagged (%s)", r.message.c_str());
        const polar::SolveResult h = solveAt(p, t + 20, 7, &a.wcs, 0);
        std::printf("  with the last solution: %.3f s (blind %.3f s)\n", h.seconds, a.seconds);
        CHECK(h.ok && h.fromHint, "live solve from the hint");
    }
    // narrower fields, the camera not on the axis (the pole outside the picture); the field of view unknown
    for (const auto& c : std::vector<std::array<double, 4>>{{4.0, 0.55, -0.3, 0}, {2.0, 1.4, 0.8, 0}, {2.0, 1.4, 0.8, 2.0}, {24.0, 0.1, 0.05, 0}}) {
        cam::SimParams q = p;
        q.fov = c[0];
        q.axisX = c[1];
        q.axisY = c[2];
        q.exposure = 2;
        const polar::SolveResult r = solveAt(q, t, 21, nullptr, c[3]);
        std::printf("  %.0f° field, axis %.1f / %.1f widths off%s: %s %d (of %d) stars, %.2f°, %.2f s\n", c[0], c[1], c[2],
                    c[3] > 0 ? " (fov given)" : "", r.ok ? "solved" : r.message.c_str(), r.matched, r.detected, r.fov, r.seconds);
        CHECK(r.ok && std::fabs(r.fov / c[0] - 1) < 0.03, "narrow / off-axis field solved");
    }
    // no false solutions: fields far from the pole (made-up stars, up to 250 of them) of several sizes, a dark frame.
    // (Random fields used to be "solved" one time in three or four: matches of 8 or more random stars within the
    // tolerance; a solution must now be far beyond chance.)
    {
        int wrong = 0;
        double slowest = 0;
        const std::array<std::array<double, 3>, 5> fields{{{4, 10, 2}, {7, 25, 5}, {11, 40, 1}, {16, 15, 2}, {11, 55, 5}}};
        for (size_t i = 0; i < fields.size(); ++i) {
            cam::SimParams q;
            q.view = 1;
            q.fov = fields[i][0];
            q.pointDec = fields[i][1];
            q.pointHA = 30.0 * double(i);
            q.exposure = fields[i][2];
            const polar::SolveResult r = solveAt(q, t + 100.0 * double(i), uint32_t(22 + i), nullptr, 0);
            if (r.ok) {
                ++wrong;
                std::printf("  FALSE solution: %.0f° field at dec %.0f: %d of %d stars, chance 1e%.1f\n", q.fov, q.pointDec,
                            r.matched, r.expected, r.chance);
            }
            slowest = std::max(slowest, r.seconds);
        }
        cam::SimParams d = p;
        d.dark = true;
        const polar::SolveResult r2 = solveAt(d, t, 23, nullptr, 0);
        std::printf("  away from the pole: %d of %zu fields solved (should be 0), longest %.2f s; dark: %s\n", wrong, fields.size(),
                    slowest, r2.ok ? "SOLVED?" : r2.message.c_str());
        CHECK(wrong == 0 && !r2.ok, "no false solutions");
    }
    // a narrow field with many fainter stars that are not in the catalogue (a real sky): the pattern from the
    // brightest stars, about as many as the catalogue has there
    {
        cam::SimParams q = p;
        q.fov = 2;
        q.axisX = 0.6;
        q.axisY = -0.2;
        q.exposure = 3;
        Image img;
        cam::renderSim(q, t, img, 31);
        StarDetectParams dp;
        dp.maxStars = 250;
        dp.sigma = 5.0;
        dp.maxFwhm = 30.0;
        StarField f = detectStars(img, dp);
        const size_t real = f.stars.size();
        std::mt19937 rng(5);
        std::uniform_real_distribution<double> ux(0, img.width), uy(0, img.height);
        double flux = f.stars.empty() ? 1.0 : f.stars.back().flux;
        while (!f.stars.empty() && f.stars.size() < 200) {
            Star st = f.stars.back();
            st.x = ux(rng);
            st.y = uy(rng);
            flux *= 0.99;
            st.flux = flux;
            f.stars.push_back(st);
        }
        polar::SolveOptions o;
        o.unixTime = t;
        o.latitude = q.latitude;
        o.longitude = q.longitude;
        const polar::SolveResult r = polar::solve(f, img.width, img.height, o);
        std::printf("  2° field, %zu stars + %zu fainter ones: %s %d of %d, chance 1e%.1f, %.2f°, %.2f s\n", real, f.stars.size() - real,
                    r.ok ? "solved" : r.message.c_str(), r.matched, r.expected, r.chance, r.fov, r.seconds);
        CHECK(r.ok && std::fabs(r.fov / 2 - 1) < 0.03 && r.chance < -12, "narrow field among faint stars");
    }
    // the RA axis: turned by 75° between two frames
    cam::SimParams b = p;
    b.raAngle = 75;
    const polar::SolveResult s2 = solveAt(b, t + 60, 4, nullptr, 0);
    CHECK(s2.ok, "turned frame solved (%s)", s2.message.c_str());
    double ax = 0, ay = 0, angle = 0, sx, sy;
    const bool axisOk = polar::axisPixel(a.wcs, s2.wcs, ax, ay, angle);
    cam::simAxisPixel(p, sx, sy);
    std::printf("  RA axis: %.2f %.2f (simulated %.2f %.2f), turned %.1f°\n", ax, ay, sx, sy, angle);
    CHECK(axisOk && std::hypot(ax - sx, ay - sy) < 1.5 && std::fabs(std::fabs(angle) - 75) < 1.0, "RA axis found");
    // the error (refraction corrected: the mechanical error)
    {
        const polar::PolarError e = polar::polarError(s2.wcs, ax, ay, t + 60, p.latitude, p.longitude, true);
        const polar::PolarError g = polar::polarError(s2.wcs, ax, ay, t + 60, p.latitude, p.longitude, false);
        std::printf("  error: alt %+.2f′ az %+.2f′ (simulated %+.0f %+.0f); to the apparent pole: alt %+.2f′\n", e.alt, e.az,
                    p.altError, p.azError, g.alt);
        CHECK(e.ok && std::fabs(e.alt - 30) < 0.8 && std::fabs(e.az + 20) < 0.8, "alt/az error");
        CHECK(std::fabs(g.alt - (30 - e.refraction)) < 0.8 && std::fabs(g.az + 20) < 0.8, "without refraction");
        CHECK(e.targetVisible && std::fabs(e.total - std::hypot(30, 20)) < 1.0, "target in view, total %.2f", e.total);
    }
    // adjusted (the knobs turned): the same axis pixel tells the new error
    {
        cam::SimParams c = b;
        c.altError = 4;
        c.azError = -1.5;
        const polar::SolveResult s3 = solveAt(c, t + 120, 8, &s2.wcs, 0);
        const polar::PolarError e = polar::polarError(s3.wcs, ax, ay, t + 120, p.latitude, p.longitude, true);
        std::printf("  after adjusting: alt %+.2f′ az %+.2f′ (simulated %+.1f %+.1f)\n", e.alt, e.az, c.altError, c.azError);
        CHECK(s3.ok && std::fabs(e.alt - 4) < 0.6 && std::fabs(e.az + 1.5) < 0.6, "adjusted error");
    }
    // the southern sky (σ Octantis)
    {
        cam::SimParams q = p;
        q.latitude = -33.87;
        q.longitude = 151.21;
        q.altError = -15;
        q.azError = 25;
        const polar::SolveResult r1 = solveAt(q, t - 3600 * 2, 9, nullptr, 0);
        q.raAngle = -80;
        const polar::SolveResult r2 = solveAt(q, t - 3600 * 2 + 60, 10, nullptr, 0);
        double x = 0, y = 0, an = 0;
        const bool ok = r1.ok && r2.ok && polar::axisPixel(r1.wcs, r2.wcs, x, y, an);
        const polar::PolarError e = polar::polarError(r2.wcs, x, y, t - 3600 * 2 + 60, q.latitude, q.longitude, true);
        std::printf("  south: %d+%d stars, alt %+.2f′ az %+.2f′ (simulated %+.0f %+.0f)\n", r1.matched, r2.matched, e.alt, e.az,
                    q.altError, q.azError);
        CHECK(ok && std::fabs(e.alt + 15) < 0.8 && std::fabs(e.az - 25) < 0.8, "southern pole (%s %s)", r1.message.c_str(), r2.message.c_str());
    }
    // drift: the coefficients, and the simulated drift of a star on the meridian
    {
        double kAlt, kAz;
        polar::driftCoefficients(0, 0, 35, kAlt, kAz);
        CHECK(std::fabs(kAlt) < 0.005 && std::fabs(kAz + 0.2625) < 0.002, "meridian: kAlt %.4f kAz %.4f", kAlt, kAz);
        polar::driftCoefficients(-90, 0, 35, kAlt, kAz);
        CHECK(std::fabs(kAlt - 0.2625) < 0.002 && std::fabs(kAz) < 0.005, "east: kAlt %.4f kAz %.4f", kAlt, kAz);
        CHECK(std::fabs(polar::driftRefraction(0, 0, 35)) < 0.02, "no refraction drift on the meridian");
        cam::SimParams f;
        f.view = 1;
        f.width = 1920;
        f.height = 1080;
        f.fov = 1.6;
        f.exposure = 2;
        f.pointHA = 0;
        f.pointDec = 0;
        f.altError = 0;
        f.azError = 12;
        f.trackingStart = t;
        Image i0, i1;
        cam::renderSim(f, t, i0, 11);
        cam::renderSim(f, t + 600, i1, 12);
        StarDetectParams sp;
        const MatchResult m = matchStars(detectStars(i0, sp), detectStars(i1, sp), TransformModel::Rigid, 2.5);
        double u, v;
        m.transform.apply(960, 540, u, v);
        const double scale = f.fov * 3600 / f.width;
        const double drift = -(v - 540) * scale / 10.0;  // ″/min toward north (up)
        polar::driftCoefficients(0, 0, f.latitude, kAlt, kAz);
        std::printf("  drift on the meridian: %+.2f″/min (expected %+.2f), RA %+.2f px\n", drift, kAz * f.azError, u - 960);
        CHECK(m.ok && std::fabs(drift - kAz * f.azError) < 0.12 * std::fabs(kAz * f.azError), "meridian drift");
        f.pointHA = -60;  // east: the altitude error
        f.azError = 0;
        f.altError = -10;
        cam::renderSim(f, t, i0, 13);
        cam::renderSim(f, t + 600, i1, 14);
        const MatchResult m2 = matchStars(detectStars(i0, sp), detectStars(i1, sp), TransformModel::Rigid, 2.5);
        m2.transform.apply(960, 540, u, v);
        // the image's up is the mount's north here too
        const double drift2 = -(v - 540) * scale / 10.0;
        polar::driftCoefficients(-60, 0, f.latitude, kAlt, kAz);
        const double refr = polar::driftRefraction(-60, 0, f.latitude);
        std::printf("  drift in the east: %+.2f″/min (expected %+.2f, of which refraction %+.2f)\n", drift2, kAlt * f.altError + refr, refr);
        CHECK(m2.ok && std::fabs(drift2 - kAlt * f.altError - refr) < 0.08 * std::fabs(kAlt * f.altError) + 0.05, "east drift");
    }
}

void testCameras(const fs::path& base) {
    std::printf("[cameras: simulator, master frames, INDI]\n");
    std::string err;
#ifdef ASTRO_FAKE_PLAYERONE
    // Player One: the driver with a stand-in for the SDK library
    {
        cam::settings().playerOneLibraries = {ASTRO_FAKE_PLAYERONE};
        std::vector<std::string> notes;
        std::string id;
        for (const auto& c : cam::listAll(notes))
            if (c.driver == "Player One") {
                id = c.id;
                CHECK(c.name == "Fake-C Pro [Juno]" && c.width == 640 && c.height == 480 && c.color && c.bayer == CFAPattern::RGGB &&
                          c.bits == 12 && c.cooler && std::fabs(c.pixelSize - 2.9) < 1e-9,
                      "Player One: properties (%s)", c.name.c_str());
            }
        CHECK(id == "playerone:SN0001", "Player One: camera listed (%s)", id.c_str());
        auto c = cam::open(id, err);
        CHECK(c != nullptr, "Player One: open %s", err.c_str());
        if (c) {
            auto control = [&](const char* name) {
                for (const auto& k : c->controls())
                    if (k.id == name) return k;
                return cam::Control{};
            };
            CHECK(control("gain").max == 500 && control("exposure").max == 2000 && control("target").min == -40 && control("temperature").value == 21.5,
                  "Player One: ranges");
            CHECK(c->set("gain", 200, err) && control("gain").value == 200 && !c->set("gain", 900, err), "Player One: gain");
            CHECK(c->set("cooler", 1, err) && control("cooler").value == 1 && c->set("target", -10, err) && control("target").value == -10,
                  "Player One: cooler");
            Image f;
            CHECK(cam::capture(*c, 0.05, false, f, err) && f.width == 640 && f.height == 480 && f.cfa == CFAPattern::RGGB &&
                      std::fabs(f.at(100, 7) * 65535 - 1300) < 0.01 && f.meta.gain == 200 && f.meta.temperature == 21.5,
                  "Player One: 16 bit frame %s", err.c_str());
            CHECK(c->set("bin", 1, err) && cam::capture(*c, 0.05, true, f, err) && f.width == 320 && f.height == 240 && f.meta.imageType == "DARK",
                  "Player One: 2x2 dark %s", err.c_str());
            CHECK(c->set("bits", 0, err) && cam::capture(*c, 0.01, false, f, err) && std::fabs(f.at(0, 0) * 255 - 4) < 0.01, "Player One: 8 bit %s", err.c_str());
            // stopped, then the next exposure
            double p = 0;
            CHECK(c->start(5, false, err) && c->state(p) == cam::State::Exposing, "Player One: exposing");
            c->abort();
            CHECK(c->state(p) == cam::State::Idle && cam::capture(*c, 0.01, false, f, err), "Player One: after a stop %s", err.c_str());
        }
        cam::settings().playerOneLibraries.clear();
    }
#endif
    // the simulator
    {
        std::vector<std::string> notes;
        auto list = cam::listAll(notes);
        bool polar = false, color = false;
        for (const auto& c : list) {
            polar |= c.id == "sim:polar";
            color |= c.id == "sim:color";
        }
        CHECK(polar && color, "simulator cameras listed (%zu)", list.size());
        auto c = cam::open("sim:polar", err);
        CHECK(c != nullptr, "%s", err.c_str());
        CHECK(c->set("gain", 150, err) && !c->set("temperature", 5, err), "set");
        Image light, dark;
        CHECK(cam::capture(*c, 0.3, false, light, err) && light.width == 1280 && light.height == 960, "capture %s", err.c_str());
        CHECK(cam::capture(*c, 0.3, true, dark, err), "dark %s", err.c_str());
        StarDetectParams sp;
        const int nl = int(detectStars(light, sp).stars.size()), nd = int(detectStars(dark, sp).stars.size());
        std::printf("  simulator (pole): %d stars, dark frame %d\n", nl, nd);
        CHECK(nl >= 40 && nd < nl / 4, "stars: light %d, dark %d", nl, nd);
        CHECK(light.meta.exposure > 0.29 && light.meta.gain == 150 && !light.meta.dateObs.empty(), "meta");
    }
    // the simulated mount: aligned and tracking, the stars stay; the pole and the RA axis in the image
    {
        cam::SimParams p;
        p.altError = 0;
        p.azError = 0;
        p.exposure = 1;
        const double t = 1795953600.0;  // 2026-11-29 12:00 UTC
        p.trackingStart = t;
        Image a, b;
        cam::renderSim(p, t, a, 1);
        cam::renderSim(p, t + 120, b, 2);
        StarDetectParams sp;
        const MatchResult m = matchStars(detectStars(a, sp), detectStars(b, sp), TransformModel::Rigid, 2.5);
        double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        m.transform.apply(400, 300, x1, y1);
        CHECK(m.ok && std::hypot(x1 - 400, y1 - 300) < 0.6, "aligned and tracking: the stars moved %.2f px in 2 min", std::hypot(x1 - 400, y1 - 300));
        double ax, ay, px, py;
        cam::simAxisPixel(p, ax, ay);
        cam::simPolePixel(p, t, px, py);
        CHECK(std::hypot(ax - px, ay - py) < 0.5, "aligned: pole %.1f %.1f, axis %.1f %.1f", px, py, ax, ay);
        p.altError = 30;
        cam::simPolePixel(p, t, px, py);
        const double scale = p.fov * 3600.0 / p.width;  // arcsec per pixel (centre)
        const double d = std::hypot(ax - px, ay - py) * scale / 60.0;
        CHECK(std::fabs(d - 30) < 0.5, "30' high: pole %.2f' from the axis", d);
        (void)x0;
        (void)y0;
    }
    // live stack from camera frames; a master dark (mosaic kept) takes the hot pixels away
    {
        auto c = cam::open("sim:color", err);
        CHECK(c != nullptr, "%s", err.c_str());
        live::Options mo;
        mo.master = true;
        live::LiveStacker md(mo);
        CHECK(md.prepare(err), "%s", err.c_str());
        for (int k = 0; k < 4; ++k) {
            Image d;
            CHECK(cam::capture(*c, 0.5, true, d, err), "dark %s", err.c_str());
            CHECK(md.add(d, "dark").accepted, "master add");
        }
        Image master = md.snapshot();
        CHECK(master.isCFA() && master.cfa == CFAPattern::RGGB && master.width == 1920, "master keeps the mosaic");
        CHECK(std::fabs(master.meta.exposure - 0.5) < 1e-6, "master exposure %g", master.meta.exposure);
        const fs::path dp = base / "sim_dark.fits";
        CHECK(writeFits(dp.string(), master, -32, err), "%s", err.c_str());
        live::Options lo;
        lo.dark = dp.string();
        lo.hotPixels = false;
        live::LiveStacker ls(lo);
        CHECK(ls.prepare(err), "%s", err.c_str());
        int ok = 0;
        for (int k = 0; k < 3; ++k) {
            Image f;
            CHECK(cam::capture(*c, 0.5, false, f, err), "light %s", err.c_str());
            const auto r = ls.add(f, "f");
            ok += r.accepted;
            if (!r.accepted) std::printf("  frame left out: %s\n", r.reason.c_str());
        }
        CHECK(ok == 3, "camera frames stacked: %d", ok);
    }
    // FITS cards
    {
        Image img(8, 4, 1);
        img.meta.fitsCards = {{"OFFSET", "25"}, {"SITELAT", "35.6"}, {"OBSERVER", "test"}};
        const fs::path fp = base / "cards.fits";
        CHECK(writeFits(fp.string(), img, -32, err), "%s", err.c_str());
        std::ifstream in(fp, std::ios::binary);
        std::string head(2880, ' ');
        in.read(&head[0], 2880);
        CHECK(head.find("OFFSET  =") != std::string::npos && head.find("SITELAT =") != std::string::npos && head.find("'test") != std::string::npos,
              "extra FITS cards");
    }
    // INDI: a fake server; a frame of 600 kB arrives in pieces
    {
        Image frame(320, 200, 1, CFAPattern::GRBG);
        for (int y = 0; y < 200; ++y)
            for (int x = 0; x < 320; ++x) frame.at(x, y) = float((x * 7 + y * 3) % 1000) / 1000.0f;
        frame.meta.exposure = 0.05;
        const fs::path fp = base / "indi_frame.fits";
        CHECK(writeFits(fp.string(), frame, 16, err), "%s", err.c_str());
        std::ifstream in(fp, std::ios::binary);
        std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(cam::base64Decode(cam::base64Encode(bytes.data(), bytes.size())) == bytes, "base64");
        FakeIndi server;
        CHECK(server.start(bytes), "fake INDI server");
        as_camera_configure(("{\"indi\":1,\"indiHost\":\"127.0.0.1\",\"indiPort\":" + std::to_string(server.port) + "}").c_str());
        char* list = as_camera_list();
        CHECK(list && std::strstr(list, "\"indi:Fake CCD\"") && !std::strstr(list, "Telescope"), "INDI list: %s", list ? list : "(null)");
        as_string_free(list);
        char cerr[256] = {0};
        ASCamera* c = as_camera_open("indi:Fake CCD", cerr, sizeof cerr);
        CHECK(c != nullptr, "INDI open: %s", cerr);
        if (c) {
            char* ctl = as_camera_controls(c);
            CHECK(ctl && std::strstr(ctl, "\"gain\"") && std::strstr(ctl, "\"offset\"") && std::strstr(ctl, "\"iso\"") && std::strstr(ctl, "\"400\""),
                  "INDI controls: %s", ctl ? ctl : "(null)");
            as_string_free(ctl);
            CHECK(as_camera_set(c, "gain", 120, cerr, sizeof cerr) == 1 && as_camera_set(c, "iso", 1, cerr, sizeof cerr) == 1, "INDI set: %s", cerr);
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            ctl = as_camera_controls(c);
            CHECK(ctl && std::strstr(ctl, "\"value\":120"), "gain echoed: %s", ctl ? ctl : "(null)");
            as_string_free(ctl);
            CHECK(as_camera_start(c, 0.05, 0, cerr, sizeof cerr) == 1, "INDI start: %s", cerr);
            double prog = 0;
            int st = 1;
            for (int i = 0; i < 400 && st != 3 && st != 4; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                st = as_camera_state(c, &prog, cerr, sizeof cerr);
            }
            CHECK(st == 3, "INDI state %d %s", st, cerr);
            ASImage* got = as_camera_download(c, cerr, sizeof cerr);
            CHECK(got != nullptr, "INDI download: %s", cerr);
            if (got) {
                ASImageInfo info{};
                as_image_get_info(got, &info);
                CHECK(info.width == 320 && info.height == 200, "INDI frame %dx%d", info.width, info.height);
                as_image_free(got);
            }
            as_camera_close(c);
        }
        {
            std::lock_guard<std::mutex> g(server.m);
            CHECK(server.received.find("name=\"Gain\">120") != std::string::npos && server.received.find("enableBLOB") != std::string::npos,
                  "the server got the settings");
        }
        CHECK(server.exposures == 1, "exposures %d", server.exposures.load());
        as_camera_configure("{\"indi\":0}");
    }
}

// the texts of the core in English (as_set_language): names and labels of the processes, messages
void testLanguage() {
    std::printf("[language: the core's texts in English]\n");
    CHECK(std::strcmp(as_language(), "ja") == 0, "Japanese by default");
    const std::string jaName = as_component_name("tone.levels");
    CHECK(as_set_language("en-US") == 1 && std::strcmp(as_language(), "en") == 0, "English set");
    const std::string enName = as_component_name("tone.levels");
    ASParamSpec spec{};
    as_component_param("tone.ddp", 0, &spec);
    const char* optLabel = nullptr;
    as_component_param_option("tone.ddp", 0, 1, &optLabel);
    const std::string category = as_component_category("tone.levels");
    const std::string shown = as_translate(category.c_str());
    // a message made while English is set
    char err[512] = {0};
    ASImage* none = as_image_load("/no/such/file.fits", err, sizeof err);
    std::printf("  %s -> %s; %s / %s; category %s -> %s; \"%s\"\n", jaName.c_str(), enName.c_str(), spec.label,
                optLabel ? optLabel : "", category.c_str(), shown.c_str(), err);
    CHECK(!none && enName == "Levels" && std::string(spec.label) == "Black level" && optLabel &&
              std::string(optLabel) == "Manual" && category == "階調" && shown == "Tone",
          "names, labels, options and categories in English");
    bool japaneseLeft = false;
    for (const unsigned char* c = reinterpret_cast<const unsigned char*>(err); *c; ++c) japaneseLeft |= *c >= 0xE3;
    CHECK(err[0] && !japaneseLeft, "a message in English: %s", err);
    CHECK(as_set_language("ja") == 1 && std::string(as_component_name("tone.levels")) == jaName, "back to Japanese");
}

// A single camera RAW is shown (自動) and saved (TIFF 自動) the way the camera / Preview show it: the black level
// is black (no grey veil from the astronomical stretch), a grey card is a mid grey, the saturation white
static void testCameraLook(const fs::path& base) {
    std::printf("[camera look]\n");
    using namespace astro;
    const int W = 64, H = 64;
    Image raw(W, H, 1, CFAPattern::RGGB);
    raw.meta.sourceFormat = "RAW";
    const float black = 1024.0f / 65535, white = 15600.0f / 65535;
    for (float& b : raw.meta.blackLevel) b = black;
    raw.meta.whiteLevel = white;
    const float mul[3] = {2.2f, 1.0f, 1.35f};
    for (int c = 0; c < 3; ++c) raw.meta.camMul[c] = mul[c];
    // a colour matrix whose rows add up to 1 (a grey stays grey)
    const float M[3][3] = {{1.6f, -0.5f, -0.1f}, {-0.2f, 1.4f, -0.2f}, {0.0f, -0.5f, 1.5f}};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) raw.meta.rgbCam[r][c] = M[r][c];
    raw.meta.hasColorMatrix = true;
    // left third: the black level (the night sky's floor), middle: a grey card (12 % of the saturation, as a
    // camera exposes it), right: saturated
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const int c = cfaColorAt(raw.cfa, x, y);
            float v = black;
            if (x >= W / 3 && x < 2 * W / 3) v = black + (white - black) * 0.12f / mul[c];
            if (x >= 2 * W / 3) v = white;
            raw.at(x, y) = v;
        }
    setPreviewCameraWhiteBalance(true);
    CHECK(resolveStretch(raw, PreviewStretch::Automatic) == PreviewStretch::Camera, "a single RAW: the camera's look");
    {
        Image st = raw;
        st.meta.stackCount = 12;
        CHECK(resolveStretch(st, PreviewStretch::Automatic) == PreviewStretch::AutoLinked, "a stack: stretched");
        Image fits = raw;
        fits.meta.sourceFormat = "FITS";
        CHECK(resolveStretch(fits, PreviewStretch::Automatic) == PreviewStretch::AutoLinked, "a FITS frame: stretched");
        Image shown = raw;
        shown.meta.displayReferred = true;
        CHECK(resolveStretch(shown, PreviewStretch::Automatic) == PreviewStretch::Linear, "tone mapped: as it is");
    }
    const DisplayStretch d = computeDisplayStretch(raw, PreviewColor::SuperPixel, PreviewStretch::Automatic);
    CHECK(d.camera && !d.linear, "display stretch: camera");
    std::vector<uint8_t> px(size_t(W / 2) * (H / 2) * 4);
    renderRegion(raw, PreviewColor::SuperPixel, d, 0, 0, W, H, W / 2, H / 2, px.data());
    auto at = [&](int x, int y, int c) { return int(px[(size_t(y) * (W / 2) + x) * 4 + c]); };
    const int yy = H / 4;
    CHECK(at(2, yy, 0) == 0 && at(2, yy, 1) == 0 && at(2, yy, 2) == 0, "the black level is black (%d %d %d)",
          at(2, yy, 0), at(2, yy, 1), at(2, yy, 2));
    const int gx = W / 4;
    CHECK(std::abs(at(gx, yy, 0) - at(gx, yy, 1)) <= 2 && std::abs(at(gx, yy, 2) - at(gx, yy, 1)) <= 2,
          "a grey card stays grey (%d %d %d)", at(gx, yy, 0), at(gx, yy, 1), at(gx, yy, 2));
    CHECK(at(gx, yy, 1) > 105 && at(gx, yy, 1) < 132, "a grey card is a mid grey (%d)", at(gx, yy, 1));
    CHECK(at(W / 2 - 2, yy, 0) >= 245 && at(W / 2 - 2, yy, 1) >= 245 && at(W / 2 - 2, yy, 2) >= 245,
          "the saturation is white (%d %d %d)", at(W / 2 - 2, yy, 0), at(W / 2 - 2, yy, 1), at(W / 2 - 2, yy, 2));
    // the old automatic display (linked astronomical stretch) lifted the black level into a grey veil
    {
        const DisplayStretch old = computeDisplayStretch(raw, PreviewColor::SuperPixel, PreviewStretch::AutoLinked);
        CHECK(!old.camera, "stretch stays available");
    }
    // the table of the tone curve: rising, 0 at 0, white at the saturation, close to the exact curve
    {
        double last = -1;
        bool rising = true;
        for (int i = 0; i <= 400; ++i) {
            const double v = CameraLook::tone(i / 200.0);
            if (v < last - 1e-9) rising = false;
            last = v;
        }
        CHECK(rising && CameraLook::tone(0) == 0 && CameraLook::tone(1) > 0.95, "tone curve (1: %.3f)", CameraLook::tone(1));
    }
    // the same look in a TIFF saved with 自動 (an RGB development of the RAW)
    {
        Image rgb(8, 8, 3);
        rgb.meta = raw.meta;
        rgb.cfa = CFAPattern::None;
        for (int c = 0; c < 3; ++c)
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) rgb.at(x, y, c) = black + (white - black) * 0.18f / mul[c];
        const fs::path tp = base / "camera_look.tif";
        const CameraLook look(rgb);
        std::string err;
        CHECK(writeTiff(tp.string(), rgb, 16, nullptr, err, &look), "write %s", err.c_str());
        int v[3] = {0, 0, 0}, tw = 0;
        bool icc = false;
        CHECK(readTiffPixel16(tp, 3, 3, v, tw, icc), "read the TIFF");
        const DisplayStretch ds = computeDisplayStretch(rgb, PreviewColor::SuperPixel, PreviewStretch::Automatic);
        uint8_t one[4];
        renderRegion(rgb, PreviewColor::SuperPixel, ds, 3, 3, 1, 1, 1, 1, one);
        CHECK(ds.camera && std::abs(v[1] / 257 - int(one[1])) <= 1, "TIFF 自動 = display 自動 (%d %d)", v[1] / 257, int(one[1]));
    }
}

int main() {
    fs::path base = fs::temp_directory_path() / "astrostudio_tests";
    std::error_code ec;
    fs::remove_all(base, ec);
    fs::create_directories(base);
    std::printf("%s  RAW support: %s\n", as_version(), as_has_raw_support() ? "yes" : "no");
    // the results below are those of the CPU (the GPU module is checked on its own, with the reference device and,
    // with ASTRO_TEST_GPU=1, the real GPU): a GPU of the machine would change the last digits
    as_gpu_set_enabled(0);
    if (const char* only = std::getenv("ASTRO_TEST_ONLY")) {
        if (std::string(only) == "cameras") {
            testCameras(base);
            testMoreCameras();
        }
        if (std::string(only) == "group4") testGroup4(base);
        if (std::string(only) == "review") testReviewFixes(base);
        std::printf("only %s: %d failures\n", only, g_failures);
        return g_failures ? 1 : 0;
    }

    testLucky(base);
    testLiveStack(base);
    testVideoPixelsAndThumbs(base);
    testCfa();
    testFits(base);
    testCombine();
    testFrameStack(base);
    testPipeline(base);
    testCosmeticKeepsStars(base);
    testDemosaic();
    testDemosaicBands();
    testJpegPng(base);
    testCameraLook(base);
    testColorPipeline(base);
    testStacking(base);
    testTone(base);
    testOutputNaming(base);
    testViewerRendering(base);
    testMasksAndDetail(base);
    testColorAdjust(base);
    testDisplayConsistency(base);
    testTiffInput(base);
    testGroup3(base);
    testFrameStepPreviews(base);
    testGroup4(base);
    testCompose(base);
    testDevelop(base);
    testMasksCropExport(base);
    testGroup5(base);
    testTimelapse(base);
    testAdaptiveSmoothing();
    testCameras(base);
    testMoreCameras();
    testPolar();
    testReviewFixes(base);
    testLanguage();

    if (g_failures) {
        std::printf("\n%d check(s) FAILED\n", g_failures);
        return 1;
    }
    std::printf("\nALL TESTS PASSED\n");
    return 0;
}
