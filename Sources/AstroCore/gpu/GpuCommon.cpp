// The parts of the GPU module that do not depend on the platform: the setting, the single steps used
// by the CPU code, the time-lapse frames, and the self test (the real GPU against the CPU).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <vector>

#include "algo/Demosaic.hpp"
#include "core/Activity.hpp"
#include "algo/Filters.hpp"
#include "algo/Resample.hpp"
#include "gpu/Gpu.hpp"
#include "gpu/GpuOps.hpp"
#include "gpu/GpuPlatform.hpp"
#include "timelapse/Timelapse.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace gpu {

namespace {
thread_local bool tlsCPUOnly = false;
std::atomic<bool> gSetting{true};
std::once_flag gTestOnce;
bool gTestOK = false;
std::string gTestReport;

std::mutex gErrorLock;
std::string gLastError;

void setError(const std::string& e) {
    std::lock_guard<std::mutex> l(gErrorLock);
    gLastError = e;
}

// a limit of jobs on the GPU at the same time (its memory; the GPU runs them one after the other)
class Slots {
public:
    explicit Slots(int n) : max_(n) {}
    void acquire() {
        std::unique_lock<std::mutex> l(m_);
        // a time-lapse frame waiting for its turn gives up on 中止
        while (used_ >= max_) {
            if (activity::cancelled()) throw std::runtime_error(tr("中止しました"));
            cv_.wait_for(l, std::chrono::milliseconds(250));
        }
        ++used_;
    }
    void release() {
        {
            std::lock_guard<std::mutex> l(m_);
            --used_;
        }
        cv_.notify_one();
    }

private:
    std::mutex m_;
    std::condition_variable cv_;
    int used_ = 0;
    const int max_;
};

Slots gJobs(2);    // single steps of the CPU code
Slots gFrames(3);  // time-lapse frames (while one waits for the GPU, another is prepared on the CPU)

struct SlotGuard {
    Slots& s;
    explicit SlotGuard(Slots& slots) : s(slots) { s.acquire(); }
    ~SlotGuard() { s.release(); }
};
}  // namespace

CPUOnly::CPUOnly() : previous(tlsCPUOnly) { tlsCPUOnly = true; }
CPUOnly::~CPUOnly() { tlsCPUOnly = previous; }

void setEnabled(bool on) { gSetting = on; }

bool available() { return platform::available(); }

std::string deviceName() { return platform::deviceName(); }

std::unique_ptr<Device> makeDevice() { return platform::available() ? platform::makeDevice() : nullptr; }

bool enabled() {
    if (tlsCPUOnly || !gSetting.load() || !platform::available()) return false;
    std::call_once(gTestOnce, [] { gTestOK = selfTest(gTestReport); });
    return gTestOK;
}

std::string status() {
    if (!platform::available()) {
        const std::string e = platform::error();
        return e.empty() ? tr("GPU（Metal）は使えません") : e;
    }
    if (!gSetting.load()) return deviceName() + tr("（オフ）");
    enabled();
    if (!gTestOK) return deviceName() + tr("（使いません: ") + gTestReport + tr("）");
    std::string s = deviceName() + tr("（GPU の検査に合格・使用中）");
    std::lock_guard<std::mutex> l(gErrorLock);
    if (!gLastError.empty()) s += tr(" 最後の問題: ") + gLastError;
    return s;
}

// ---- single steps of the CPU code ------------------------------------------------------------

bool demosaicRCD(const Image& cfa, Image& out) {
    std::unique_ptr<Device> d = makeDevice();
    if (!d) return false;
    SlotGuard g(gJobs);
    try {
        out = demosaicRCD(*d, cfa);
        return true;
    } catch (const Failure& e) {
        setError(e.what());
        return false;
    }
}

bool gaussianBlurPlane(const float* src, float* dst, int w, int h, double sigma) {
    std::unique_ptr<Device> d = makeDevice();
    if (!d) return false;
    SlotGuard g(gJobs);
    try {
        blurPlaneCopy(*d, src, dst, w, h, sigma);
        return true;
    } catch (const Failure& e) {
        setError(e.what());
        return false;
    }
}

bool resample(const float* src, int w, int h, int channels, float* dst, int outW, int outH, const ResampleTaps& tx,
              const ResampleTaps& ty) {
    std::unique_ptr<Device> d = makeDevice();
    if (!d) return false;
    SlotGuard g(gJobs);
    try {
        resampleCopy(*d, src, w, h, channels, dst, outW, outH, tx, ty);
        return true;
    } catch (const Failure& e) {
        setError(e.what());
        return false;
    }
}

bool renderTimelapse(const Image& source, const std::vector<tl::Step>& steps, const tl::RenderOptions& o, ImagePtr& out,
                     tl::Timings& t) {
    std::unique_ptr<Device> d = makeDevice();
    if (!d) return false;
    const auto w0 = std::chrono::steady_clock::now();
    activity::stage("gpu-wait");
    SlotGuard g(gFrames);
    activity::stage("gpu");
    // waiting for the GPU (other frames on it): shown in the report, not part of a stage
    const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
    try {
        if (!renderTimelapse(*d, source, steps, o, out, t)) return false;
        if (waited > 1e-4) {
            tl::StepTime st;
            st.id = "gpu.wait";
            st.seconds = waited;
            st.gpu = true;
            t.steps.insert(t.steps.begin(), st);
        }
        return true;
    } catch (const Failure& e) {
        setError(e.what());
        return false;
    }
}

// ---- the kernels on the CPU ------------------------------------------------------------------

Image referenceRCD(const Image& in) {
    auto d = makeReferenceDevice();
    return demosaicRCD(*d, in);
}

void referenceBlur(const float* src, float* dst, int w, int h, double sigma) {
    auto d = makeReferenceDevice();
    blurPlaneCopy(*d, src, dst, w, h, sigma);
}

// ---- self test: the GPU against the CPU ------------------------------------------------------

namespace {
double maxDiff(const float* a, const float* b, size_t n, double& scale) {
    double d = 0;
    scale = 1e-6;
    for (size_t i = 0; i < n; ++i) {
        d = std::max(d, double(std::fabs(a[i] - b[i])));
        scale = std::max(scale, double(std::fabs(b[i])));
    }
    return d;
}

float pattern(int x, int y) {
    // smooth gradients, edges and fine detail
    const float base = 0.15f + 0.1f * std::sin(x * 0.07f) * std::cos(y * 0.05f);
    const float edge = ((x / 17 + y / 23) % 2) ? 0.2f : 0.0f;
    const float fine = 0.03f * float(((x * 73 + y * 151) % 29)) / 29.0f;
    return base + edge + fine;
}
}  // namespace

void testFrame(Image& raw, std::vector<tl::Step>& steps, tl::RenderOptions& o) {
    raw = Image(176, 132, 1, CFAPattern::RGGB);
    for (int y = 0; y < raw.height; ++y)
        for (int x = 0; x < raw.width; ++x) {
            float v = 0.03f + 0.8f * pattern(x, y) * (x % 2 == y % 2 ? 0.55f : 1.0f);
            if (x >= 120 && x < 140 && y >= 20 && y < 44) v = 0.9f;  // a blown light
            raw.at(x, y) = v;
        }
    for (float& b : raw.meta.blackLevel) b = 0.03f;
    raw.meta.whiteLevel = 0.9f;
    raw.meta.camMul[0] = 2.0f;
    raw.meta.camMul[1] = 1.0f;
    raw.meta.camMul[2] = 1.6f;
    const float M[3][3] = {{1.6f, -0.4f, -0.2f}, {-0.2f, 1.4f, -0.2f}, {0.0f, -0.5f, 1.5f}};
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) raw.meta.rgbCam[r][c] = M[r][c];
    raw.meta.hasColorMatrix = true;
    steps = {
        {"adjust.white_balance", {{"temperature", "5200"}, {"tint", "8"}}},
        {"adjust.exposure", {{"exposure", "0.4"}, {"contrast", "15"}}},
        {"adjust.tone", {{"highlights", "-30"}, {"shadows", "25"}, {"whites", "10"}, {"blacks", "-5"}, {"radius", "20"}}},
        {"adjust.dehaze", {{"amount", "20"}, {"radius", "8"}}},
        {"adjust.clarity", {{"amount", "25"}, {"radius", "12"}}},
        {"tone.display", {{"shoulder", "40"}}},
        {"tone.curves", {{"curve", "0,0;0.3,0.25;0.7,0.78;1,1"}, {"curveB", "0,0;0.5,0.47;1,1"}, {"colorMode", "luminance"}}},
        {"adjust.vibrance", {{"saturation", "10"}, {"vibrance", "20"}}},
        {"filter.sharpen", {{"radius", "1.2"}, {"amount", "0.8"}, {"threshold", "0.01"}}},
    };
    o = tl::RenderOptions();
    o.width = 120;
    o.height = 90;
    o.ev = 0.2;
    o.crop = {{"cx", "0.5"}, {"cy", "0.5"}, {"w", "0.9"}, {"h", "0.9"}};
    o.gridCols = 2;
    o.gridRows = 2;
    o.grid = {0.1, -0.05, 0.0, 0.15};
}

bool selfTest(std::string& report) {
    CPUOnly cpu;  // the CPU results below; the device is used directly
    const tl::Timings saved = tl::lastTimings();
    std::ostringstream os;
    bool ok = true;
    std::unique_ptr<Device> d = platform::available() ? platform::makeDevice() : nullptr;
    if (!d) {
        report = platform::error();
        return false;
    }
    try {
        // colour development
        {
            Image raw(180, 132, 1, CFAPattern::RGGB);
            for (int y = 0; y < raw.height; ++y)
                for (int x = 0; x < raw.width; ++x) raw.at(x, y) = pattern(x, y);
            Image ref = demosaic(raw, DemosaicMethod::RCD), g = demosaicRCD(*d, raw);
            double s = 0;
            const double e = maxDiff(g.data.data(), ref.data.data(), ref.data.size(), s);
            if (e > 2e-4 * s) {
                os << tr("カラー現像の結果が違います (") << e << ")";
                ok = false;
            }
        }
        // blurs (direct and box) and resampling
        const int w = 320, h = 240;
        std::vector<float> src(size_t(w) * h), a(src.size()), b(src.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) src[size_t(y) * w + x] = pattern(x, y);
        for (double sigma : {1.2, 3.0, 12.0}) {
            if (!ok) break;
            astro::gaussianBlurPlane(src.data(), a.data(), w, h, sigma);
            blurPlaneCopy(*d, src.data(), b.data(), w, h, sigma);
            double s = 0;
            const double e = maxDiff(b.data(), a.data(), a.size(), s);
            if (e > 2e-4 * s) {
                os << tr("ぼかしの結果が違います (σ ") << sigma << ", " << e << ")";
                ok = false;
            }
        }
        if (ok) {
            const int ow = 211, oh = 157;
            std::vector<float> ra(size_t(ow) * oh), rb(ra.size());
            resamplePlanes(src.data(), w, h, 1, ra.data(), ow, oh);
            resampleCopy(*d, src.data(), w, h, 1, rb.data(), ow, oh, resampleTaps(w, ow), resampleTaps(h, oh));
            double s = 0;
            const double e = maxDiff(rb.data(), ra.data(), ra.size(), s);
            if (e > 2e-5 * s) {
                os << tr("縮小の結果が違います (") << e << ")";
                ok = false;
            }
        }
        // a whole time-lapse frame: RAW -> video frame with every step the GPU has
        if (ok) {
            Image raw;
            std::vector<tl::Step> steps;
            tl::RenderOptions o;
            testFrame(raw, steps, o);
            ImagePtr ref = tl::renderOnCPU(raw, steps, o), g;
            tl::Timings t;
            if (!renderTimelapse(*d, raw, steps, o, g, t) || !g || g->width != ref->width || g->height != ref->height ||
                g->channels != ref->channels) {
                os << tr("タイムラプスの 1 枚を作れません");
                ok = false;
            } else {
                double s = 0;
                const double e = maxDiff(g->data.data(), ref->data.data(), ref->data.size(), s);
                if (e > 1e-3) {
                    os << tr("タイムラプスの 1 枚の結果が違います (") << e << ")";
                    ok = false;
                }
            }
        }
    } catch (const std::exception& e) {
        os << e.what();
        ok = false;
    }
    tl::lastTimings() = saved;
    report = ok ? tr("合格") : os.str();
    return ok;
}

}  // namespace gpu
}  // namespace astro
