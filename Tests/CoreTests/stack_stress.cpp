// Large-count test: N darks / flats / dark-flats / lights (16-bit FITS, like a
// camera) are calibrated with three memory budgets:
//   memory : automatic budget (everything that fits stays in RAM)
//   hybrid : budget so small that part of the frames go to temporary files
//   disk   : 1 MB budget (all frames through temporary files / strip reading)
// The master dark, master flat and calibrated lights must be bit-identical.
//
//   stack_stress [N=200] [width=2000] [height=1500] [workdir]
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#include "AstroCore.h"
#include "core/FileUtil.hpp"
#include "core/Image.hpp"
#include "core/Parallel.hpp"
#include "io/FitsIO.hpp"
#include "SyntheticSky.hpp"
#include <fstream>

using namespace astro;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static int failures = 0;

struct Rng {  // xorshift64*, fast approximate Gaussian
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed * 2654435761ull + 1) {}
    uint64_t next() { s ^= s >> 12; s ^= s << 25; s ^= s >> 27; return s * 2685821657736338717ull; }
    double uni() { return (next() >> 11) * (1.0 / 9007199254740992.0); }
    double gauss() { double a = 0; for (int i = 0; i < 4; ++i) a += uni(); return (a - 2.0) * 1.7320508; }
};

enum Kind { DARK, FLAT, DARKFLAT, LIGHT };

void writeFrame(const std::string& path, Kind k, int W, int H, int seed) {
    Image img(W, H, 1, CFAPattern::RGGB);
    const double col[3] = {0.35, 0.5, 0.3}, sky[3] = {0.04, 0.06, 0.03};
    parallelFor(0, H, [&](int y) {
        Rng r(uint64_t(seed) * 100003 + y + k * 7919);
        for (int x = 0; x < W; ++x) {
            const int c = cfaColorAt(CFAPattern::RGGB, x, y);
            const double dx = (x - W / 2.0) / W, dy = (y - H / 2.0) / W;
            const double vig = 1.0 - 1.6 * (dx * dx + dy * dy);
            double v = 0.03 + 0.0015 * r.gauss();
            if (k == DARK || k == LIGHT) v += 0.004 + 0.01 * std::exp(-(x * x + y * y) / (2.0 * W * W * 0.01));
            if (k == FLAT) v += vig * col[c] * (1.0 + 0.05 * ((seed % 7) - 3) / 3.0);
            if (k == LIGHT) v += vig * sky[c];
            if ((k == DARK || k == LIGHT) && ((x * 7919 + y * 104729) % 50021) == 0) v += 0.3;  // hot pixels
            img.at(x, y) = static_cast<float>(std::round(std::min(1.0, std::max(0.0, v)) * 65535.0) / 65535.0);
        }
    }, 16);
    if (k == DARK && seed % 17 == 0) img.at(W / 3, H / 3) = 1.0f;  // cosmic rays
    img.meta.exposure = (k == DARK || k == LIGHT) ? 180 : 2;
    img.meta.iso = 800;
    img.meta.camera = "StressCam";
    std::string err;
    if (!writeFits(path, img, 16, err)) { std::printf("write failed %s\n", err.c_str()); std::exit(2); }
}

std::string makeSet(const fs::path& dir, const char* name, Kind k, int n, int W, int H) {
    std::string list;
    for (int i = 0; i < n; ++i) {
        fs::path p = dir / (std::string(name) + "_" + std::to_string(i) + ".fits");
        if (!fs::exists(p)) writeFrame(p.string(), k, W, H, i);
        if (!list.empty()) list += "\n";
        list += p.string();
    }
    return list;
}

struct LogState { bool print = true; double t0 = 0; };
void logCb(void* u, int level, const char* m) {
    auto* s = static_cast<LogState*>(u);
    if (s->print || level > 0) {
        double t = std::chrono::duration<double>(Clock::now().time_since_epoch()).count() - s->t0;
        std::printf("  [%7.1fs] %s%s\n", t, level == 1 ? "[warn] " : (level == 2 ? "[error] " : ""), m);
    }
}
int progressCb(void*, double, const char*) { return 0; }

struct RunResult {
    double seconds = 0;
    std::vector<float> dark, flat, light0, lightLast;
};

std::vector<float> grab(ASPipeline* p, int target, int index, int W, int H) {
    char err[256];
    ASImage* img = as_pipeline_get_image(p, target, index, err, sizeof(err));
    std::vector<float> v;
    if (!img) { std::printf("  get image failed: %s\n", err); ++failures; return v; }
    v.resize(size_t(W) * H);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) v[size_t(y) * W + x] = as_image_pixel(img, x, y, 0);
    as_image_free(img);
    return v;
}

RunResult run(const char* label, int budgetMB, const std::string (&lists)[4], const fs::path& out, int N, int W, int H) {
    std::printf("\n=== %s (memory budget %s) ===\n", label,
                budgetMB == 0 ? ("auto " + std::to_string(as_auto_memory_budget_mb()) + " MB").c_str()
                              : (std::to_string(budgetMB) + " MB").c_str());
    ASPipeline* p = as_pipeline_create(0);
    int s = as_pipeline_add_step(p, "input.files", -1);
    as_pipeline_set_param(p, s, "darks", lists[0].c_str());
    as_pipeline_set_param(p, s, "flats", lists[1].c_str());
    as_pipeline_set_param(p, s, "darkflats", lists[2].c_str());
    as_pipeline_set_param(p, s, "lights", lists[3].c_str());
    for (const char* id : {"master.darkflat", "master.dark", "master.flat", "calib.dark", "calib.flat", "calib.cosmetic"})
        as_pipeline_add_step(p, id, -1);
    as_pipeline_set_output_dir(p, out.string().c_str());
    as_pipeline_set_output_mode(p, "overwrite");  // fixed names checked below
    as_pipeline_set_memory_budget(p, budgetMB);

    LogState ls;
    ls.t0 = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    char err[512] = {0};
    auto t0 = Clock::now();
    int rc = as_pipeline_run(p, progressCb, logCb, &ls, err, sizeof(err));
    RunResult r;
    r.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    if (rc != AS_RUN_OK) { std::printf("  RUN FAILED: %s\n", err); ++failures; }
    std::printf("  total %.1f s\n", r.seconds);
    r.dark = grab(p, AS_ROLE_DARK, 0, W, H);
    r.flat = grab(p, AS_ROLE_FLAT, 0, W, H);
    r.light0 = grab(p, AS_ROLE_LIGHT, 0, W, H);
    r.lightLast = grab(p, AS_ROLE_LIGHT, N - 1, W, H);
    as_pipeline_destroy(p);
    return r;
}

void compare(const char* what, const std::vector<float>& a, const std::vector<float>& b) {
    bool same = a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
    std::printf("  %-22s %s\n", what, same ? "identical" : "DIFFERENT");
    if (!same) ++failures;
}

// ---------------------------------------------------------------- stack mode
// N lights with field rotation and drift + darks + flats; full sequence
// (deferred calibration, registration, Bayer stack) with memory and 1 MB budget.
int stackMode(int N, int W, int H, fs::path base) {
    fs::create_directories(base / "data");
    std::printf("%s\nSTACK MODE: %d lights %dx%d (%.1f MP), %u threads, RAM %d MB\n", as_version(), N, W, H,
                W * double(H) / 1e6, std::thread::hardware_concurrency(), as_physical_memory_mb());
    auto t0 = Clock::now();
    auto sky = synth::makeSky(W, H, std::max(300, W * H / 6000), 99);
    std::string lights, darks, flats;
    std::vector<astro::Transform2D> truth;
    for (int k = 0; k < N; ++k) {
        const double rot = 3.0 * k / std::max(1, N - 1) - 1.5;            // field rotation
        const double dx = 40.0 * k / std::max(1, N - 1) + 2 * std::sin(k * 0.37), dy = -25.0 * k / std::max(1, N - 1);
        truth.push_back(synth::frameTransform(W, H, rot, dx, dy));
        fs::path p = base / "data" / ("light_" + std::to_string(k) + ".fits");
        if (!lights.empty()) lights += "\n";
        lights += p.string();
        if (fs::exists(p)) continue;
        Image img(W, H, 1, CFAPattern::RGGB);
        parallelFor(0, H, [&](int y) {
            for (int x = 0; x < W; ++x) {
                const double dxn = (x - W / 2.0) / W, dyn = (y - H / 2.0) / W;
                img.at(x, y) = static_cast<float>(0.03 + 0.004 + (0.05 * (1.0 - 1.6 * (dxn * dxn + dyn * dyn))));
            }
        }, 16);
        synth::addStars(img, sky, truth.back(), 1.3);
        synth::addNoise(img, 0.003, 1000 + k);
        for (auto& v : img.data) v = static_cast<float>(std::round(std::min(1.0f, std::max(0.0f, v)) * 65535.0) / 65535.0);
        std::string err;
        img.meta.exposure = 120;
        writeFits(p.string(), img, 16, err);
    }
    for (int k = 0; k < 20; ++k) {
        fs::path pd = base / "data" / ("dark_" + std::to_string(k) + ".fits");
        fs::path pf = base / "data" / ("flat_" + std::to_string(k) + ".fits");
        darks += (darks.empty() ? "" : "\n") + pd.string();
        flats += (flats.empty() ? "" : "\n") + pf.string();
        if (!fs::exists(pd)) writeFrame(pd.string(), DARK, W, H, k);
        if (!fs::exists(pf)) writeFrame(pf.string(), FLAT, W, H, k);
    }
    std::printf("test data ready (%.1f s)\n", std::chrono::duration<double>(Clock::now() - t0).count());

    std::vector<std::vector<float>> results;
    for (int budget : {0, 1}) {
        std::printf("\n=== %s ===\n", budget ? "memory budget 1 MB (temporary files)" : "automatic memory budget");
        ASPipeline* p = as_pipeline_create(0);
        int s = as_pipeline_add_step(p, "input.files", -1);
        as_pipeline_set_param(p, s, "lights", lights.c_str());
        as_pipeline_set_param(p, s, "darks", darks.c_str());
        as_pipeline_set_param(p, s, "flats", flats.c_str());
        for (const char* id : {"master.dark", "master.flat", "calib.dark", "calib.flat", "calib.cosmetic"}) as_pipeline_add_step(p, id, -1);
        s = as_pipeline_add_step(p, "register.stars", -1);
        as_pipeline_set_param(p, s, "reference", "first");
        s = as_pipeline_add_step(p, "stack.integrate", -1);
        as_pipeline_set_param(p, s, "crop", "none");
        // (the temporary files go to a folder with a Japanese name and a space: Windows paths in UTF-8)
        const fs::path out = base / fs::u8path(budget ? "作業 フォルダ_disk" : "out_mem");
        as_pipeline_set_output_dir(p, pathToUtf8(out).c_str());
        as_pipeline_set_output_mode(p, "overwrite");  // fixed names checked below
        as_pipeline_set_memory_budget(p, budget);
        LogState ls;
        ls.t0 = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
        char err[512];
        auto t = Clock::now();
        int rc = as_pipeline_run(p, progressCb, logCb, &ls, err, sizeof(err));
        std::printf("  total %.1f s\n", std::chrono::duration<double>(Clock::now() - t).count());
        if (rc != AS_RUN_OK) { std::printf("  RUN FAILED: %s\n", err); ++failures; }
        results.push_back(grab(p, AS_TARGET_RESULT, 0, W, H));
        // registration accuracy from the report
        std::ifstream in(out / "registration.csv");
        std::string line;
        std::getline(in, line);
        double worst = 0;
        int k = 0, used = 0;
        while (std::getline(in, line) && k < N) {
            std::vector<std::string> c;
            std::string cur;
            bool q = false;
            for (char ch : line) {
                if (ch == '"') q = !q;
                else if (ch == ',' && !q) { c.push_back(cur); cur.clear(); }
                else cur += ch;
            }
            c.push_back(cur);
            double u, v;
            truth[k].apply(W / 2.0, H / 2.0, u, v);
            if (c.size() > 9) {
                worst = std::max(worst, std::hypot(std::atof(c[8].c_str()) - (u - W / 2.0), std::atof(c[9].c_str()) - (v - H / 2.0)));
                used += std::atoi(c[1].c_str());
            }
            ++k;
        }
        std::printf("  registration: %d/%d used, worst shift error %.3f px\n", used, N, worst);
        if (worst > 0.2 || used != N) ++failures;
        as_pipeline_destroy(p);
    }
    std::printf("\n=== comparison ===\n");
    compare("stack mem/disk", results[0], results[1]);
    std::printf(failures ? "\n%d FAILURE(S)\n" : "\nSTACK STRESS TEST PASSED\n", failures);
    return failures ? 1 : 0;
}

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "stack") {
        const int n = argc > 2 ? std::atoi(argv[2]) : 200;
        const int w = argc > 3 ? std::atoi(argv[3]) : 2000;
        const int h = argc > 4 ? std::atoi(argv[4]) : 1500;
        fs::path b = argc > 5 ? fs::path(argv[5]) : fs::temp_directory_path() / "astrostudio_stack_stress";
        return stackMode(n, w, h, b);
    }
    const int N = argc > 1 ? std::atoi(argv[1]) : 200;
    const int W = argc > 2 ? std::atoi(argv[2]) : 2000;
    const int H = argc > 3 ? std::atoi(argv[3]) : 1500;
    fs::path base = argc > 4 ? fs::path(argv[4]) : fs::temp_directory_path() / "astrostudio_stress";
    fs::create_directories(base / "data");
    std::printf("%s\nN=%d frames per type, %dx%d (%.1f MP), %u threads, RAM %d MB\n", as_version(), N, W, H,
                W * double(H) / 1e6, std::thread::hardware_concurrency(), as_physical_memory_mb());

    auto t0 = Clock::now();
    std::string lists[4] = {
        makeSet(base / "data", "dark", DARK, N, W, H),
        makeSet(base / "data", "flat", FLAT, N, W, H),
        makeSet(base / "data", "darkflat", DARKFLAT, std::max(10, N / 4), W, H),
        makeSet(base / "data", "light", LIGHT, N, W, H),
    };
    std::printf("test data ready (%.1f s)\n", std::chrono::duration<double>(Clock::now() - t0).count());

    const size_t frameU16MB = size_t(W) * H * 2 >> 20;
    const int hybridMB = static_cast<int>(std::max<size_t>(64, frameU16MB * N / 3 + 600));

    RunResult a = run("memory", 0, lists, base / "out_memory", N, W, H);
    RunResult b = run("hybrid", hybridMB, lists, base / "out_hybrid", N, W, H);
    RunResult c = run("disk", 1, lists, base / "out_disk", N, W, H);

    std::printf("\n=== comparison ===\n");
    compare("master dark  mem/hyb", a.dark, b.dark);
    compare("master dark  mem/disk", a.dark, c.dark);
    compare("master flat  mem/hyb", a.flat, b.flat);
    compare("master flat  mem/disk", a.flat, c.flat);
    compare("light #1     mem/hyb", a.light0, b.light0);
    compare("light #1     mem/disk", a.light0, c.light0);
    compare("light #N     mem/hyb", a.lightLast, b.lightLast);
    compare("light #N     mem/disk", a.lightLast, c.lightLast);

    // sanity: calibrated light is flat (vignetting removed)
    if (!a.light0.empty()) {
        auto box = [&](int x0, int y0) {
            double s = 0; int n = 0;
            for (int y = y0; y < y0 + 64; ++y)
                for (int x = x0; x < x0 + 64; ++x)
                    if (cfaColorAt(CFAPattern::RGGB, x, y) == 1) { s += a.light0[size_t(y) * W + x]; ++n; }
            return s / n;
        };
        double ratio = box(8, 8) / box(W / 2 - 32, H / 2 - 32);
        std::printf("  corner/center (G)      %.4f %s\n", ratio, std::fabs(ratio - 1) < 0.03 ? "ok" : "NG");
        if (std::fabs(ratio - 1) > 0.03) ++failures;
    }
    std::printf("\ntime: memory %.1f s / hybrid %.1f s / disk %.1f s\n", a.seconds, b.seconds, c.seconds);
    std::printf(failures ? "\n%d FAILURE(S)\n" : "\nSTRESS TEST PASSED\n", failures);
    return failures ? 1 : 0;
}
