// The parts of the GPU module that do not depend on the platform: the setting, the single steps used
// by the CPU code, the time-lapse frames, and the self test (the real GPU against the CPU).
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <map>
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

Slots gJobs(2);  // single steps of the CPU code

struct SlotGuard {
    Slots& s;
    explicit SlotGuard(Slots& slots) : s(slots) { s.acquire(); }
    ~SlotGuard() { s.release(); }
};

// Time-lapse frames on the GPU: as many at the same time as its memory holds (at most 3: while one waits
// for the GPU, another is prepared on the CPU). What a frame needs is learnt from the first frame of its
// kind, which runs alone; a frame that runs out of memory next to others is done again alone, and from
// then on fewer frames share the GPU.
class FrameGate {
public:
    static constexpr int kMaxFrames = 3;

    // a time-lapse frame. bytes: what it needs (0: not known); alone: no other frame and no job on the GPU
    // meanwhile
    void enter(uint64_t bytes, bool alone) {
        std::unique_lock<std::mutex> l(m_);
        setLimit();
        if (alone) ++aloneWaiting_;
        struct Waiting {
            int& n;
            explicit Waiting(int& w) : n(w) { ++n; }
            ~Waiting() { --n; }
        } waiting(waiting_);
        for (;;) {
            const bool ok = alone ? count_ == 0 && jobs_ == 0
                                  : !aloneIn_ && aloneWaiting_ == 0 && count_ < kMaxFrames &&
                                        ((count_ == 0 && jobs_ == 0) || limit_ == 0 || used_ + bytes <= limit_);
            if (ok) break;
            if (activity::cancelled()) {
                if (alone) --aloneWaiting_;
                throw std::runtime_error(tr("中止しました"));
            }
            cv_.wait_for(l, std::chrono::milliseconds(250));
        }
        if (alone) {
            --aloneWaiting_;
            aloneIn_ = true;
        }
        ++count_;
        used_ += bytes;
    }
    void leave(uint64_t bytes, bool alone) {
        {
            std::lock_guard<std::mutex> l(m_);
            --count_;
            used_ -= bytes;
            if (alone) aloneIn_ = false;
        }
        cv_.notify_all();
    }
    // a single step of the CPU code on the GPU (a blur inside star enhance …): only when its memory fits next
    // to the frames on the GPU (false: the CPU does it, no waiting). They used the GPU's memory unseen and
    // a frame on a 1 GB GPU ran out next to them.
    // A job (one blur, a resampling, an RCD for a step of the CPU): not while frames of a time-lapse are on the
    // GPU or wait for it. The frames have the GPU: a step done on the CPU because the GPU is busy (star enhance)
    // sent its ten blurs back to the busy GPU, through the transfers (on a 1 GB GPU: 6.5 s instead of about 1 s)
    bool tryJob(uint64_t bytes) {
        std::lock_guard<std::mutex> l(m_);
        setLimit();
        const bool ok = !aloneIn_ && aloneWaiting_ == 0 && count_ == 0 && waiting_ == 0 &&
                        (jobs_ == 0 || limit_ == 0 || used_ + bytes <= limit_);
        if (ok) {
            ++jobs_;
            used_ += bytes;
        }
        return ok;
    }
    void leaveJob(uint64_t bytes) {
        {
            std::lock_guard<std::mutex> l(m_);
            --jobs_;
            used_ -= bytes;
        }
        cv_.notify_all();
    }
    // frames waiting to enter (the GPU is busy)
    int waiting() {
        std::lock_guard<std::mutex> l(m_);
        return waiting_;
    }
    // the memory ran out with other frames or jobs on the GPU: from now on less than what they used together
    void ranOut() {
        std::lock_guard<std::mutex> l(m_);
        if ((count_ > 1 || jobs_ > 0) && used_ > 1 && (limit_ == 0 || used_ - 1 < limit_)) limit_ = used_ - 1;
    }

private:
    void setLimit() {
        if (limitSet_) return;
        // the rest for the screen, this app's own display and other programs: 30 %, at least 512 MB
        // (a 1 GB GPU: one frame at a time)
        const uint64_t mem = platform::memoryBytes();
        const uint64_t keep = std::max<uint64_t>(mem / 10 * 3, uint64_t(512) << 20);
        limit_ = mem == 0 ? 0 : (mem > keep ? mem - keep : 1);
        limitSet_ = true;
    }
    std::mutex m_;
    std::condition_variable cv_;
    int count_ = 0, jobs_ = 0, aloneWaiting_ = 0, waiting_ = 0;
    bool aloneIn_ = false, limitSet_ = false;
    uint64_t used_ = 0, limit_ = 0;
};
FrameGate gFrames;

// the memory a kind of frame needed (largest seen), and kinds that do not fit on the GPU (why)
std::mutex gKindsLock;
std::map<std::string, uint64_t> gNeeds;
std::map<std::string, std::string> gTooBig;
// kinds that fitted before but ran out alone (the screen, other programs use the GPU's memory too): the next
// frames on the CPU, then the GPU again
constexpr int kRestFrames = 2;
struct Rest {
    int frames = 0;
    std::string why;
};
std::map<std::string, Rest> gRest;
// kinds that ran out alone before ever fitting: given up (gTooBig) after a few tries, not at the first (the
// memory may be in use elsewhere just then)
constexpr int kTriesBeforeGivingUp = 3;
std::map<std::string, int> gAloneFailures;

// (not the crop, which may move from frame to frame: it only makes the frame smaller after the development,
// where most of the memory is needed)
std::string frameKind(const Image& source, const tl::RenderOptions& o) {
    std::ostringstream os;
    os << source.width << 'x' << source.height << 'x' << source.channels << (source.isCFA() ? 'b' : 'c') << ' '
       << o.width << 'x' << o.height << ' ' << (tl::quickDevelopment(source, o) ? 'q' : 'f');
    return os.str();
}

// a device that adds up the memory of its buffers
class Counted : public Device {
public:
    explicit Counted(Device& d) : d_(d) {}
    bool isGPU() const override { return d_.isGPU(); }
    int alloc(size_t floats) override { return note(d_.alloc(floats), uint64_t(std::max<size_t>(floats, 4)) * 4); }
    int upload(const void* data, size_t bytes) override {
        return note(d_.upload(data, bytes), uint64_t(std::max<size_t>((bytes + 3) / 4, 4)) * 4);
    }
    void release(int b) override {
        if (b >= 0 && size_t(b) < size_.size()) {
            now_ -= size_[size_t(b)];
            size_[size_t(b)] = 0;
        }
        d_.release(b);
    }
    float* data(int b) override { return d_.data(b); }
    void run(K k, const Bufs& b, const KP& p, int gx, int gy) override { d_.run(k, b, p, gx, gy); }
    void finish() override { d_.finish(); }
    uint64_t peak() const { return peak_; }

private:
    int note(int id, uint64_t bytes) {
        if (id < 0) return id;
        if (size_t(id) >= size_.size()) size_.resize(size_t(id) + 1, 0);
        now_ += bytes - size_[size_t(id)];
        size_[size_t(id)] = bytes;
        peak_ = std::max(peak_, now_);
        return id;
    }
    Device& d_;
    std::vector<uint64_t> size_;
    uint64_t now_ = 0, peak_ = 0;
};

Refusal& refusalSlot() {
    static thread_local Refusal r;
    return r;
}
}  // namespace

const Refusal& lastRefusal() { return refusalSlot(); }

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

// a job's place in the GPU's memory (none: the CPU does it)
struct JobGuard {
    uint64_t bytes;
    bool in;
    explicit JobGuard(uint64_t b) : bytes(b), in(gFrames.tryJob(b)) {}
    ~JobGuard() {
        if (in) gFrames.leaveJob(bytes);
    }
};

bool demosaicRCD(const Image& cfa, Image& out) {
    JobGuard job(uint64_t(cfa.width) * uint64_t(cfa.height) * 4 * 10);  // the CFA, R G B, working planes, the result
    if (!job.in) return false;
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
    JobGuard job(uint64_t(w) * uint64_t(h) * 4 * 4);  // the plane, the result and two working planes
    if (!job.in) return false;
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
    JobGuard job((uint64_t(w) * h + uint64_t(outW) * h + uint64_t(outW) * outH) * uint64_t(channels) * 4);
    if (!job.in) return false;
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
                     tl::Timings& t, bool alone) {
    Refusal& refusal = refusalSlot();
    refusal = Refusal();
    const std::string kind = frameKind(source, o);
    uint64_t need = 0;
    {
        std::lock_guard<std::mutex> l(gKindsLock);
        const auto big = gTooBig.find(kind);
        if (big != gTooBig.end()) {
            refusal.reason = big->second;
            return false;
        }
        const auto rest = gRest.find(kind);
        if (rest != gRest.end() && rest->second.frames > 0) {
            --rest->second.frames;
            refusal.reason = rest->second.why;
            return false;
        }
        const auto n = gNeeds.find(kind);
        if (n != gNeeds.end()) need = n->second + n->second / 10;
    }
    std::unique_ptr<Device> d = makeDevice();
    if (!d) {
        refusal.reason = tr("GPU に処理を送れません");
        return false;
    }
    const bool single = alone || need == 0;  // not known yet: the first frame of its kind runs alone
    // the frame's place on the GPU: let go while the chain is on the CPU (steps the GPU does not have)
    struct Turns : DeviceTurns {
        uint64_t bytes;
        bool alone, in = false;
        double waited = 0;  // for the GPU (other frames on it): shown in the report, not part of a stage
        Turns(uint64_t b, bool a) : bytes(b), alone(a) {}
        void enter() override {
            if (in) return;
            const auto w0 = std::chrono::steady_clock::now();
            activity::stage("gpu-wait");
            gFrames.enter(bytes, alone);
            in = true;
            activity::stage("gpu");
            waited += std::chrono::duration<double>(std::chrono::steady_clock::now() - w0).count();
        }
        void leave() override {
            if (!in) return;
            gFrames.leave(bytes, alone);
            in = false;
            activity::stage("develop");  // the steps on the CPU
        }
        bool othersWaiting() const override { return gFrames.waiting() > 0; }
        ~Turns() override { leave(); }
    } turns(need, single);
    turns.enter();
    {
        // found too big while this frame waited
        std::lock_guard<std::mutex> l(gKindsLock);
        const auto big = gTooBig.find(kind);
        if (big != gTooBig.end()) {
            refusal.reason = big->second;
            return false;
        }
    }
    Counted counted(*d);
    try {
        if (!renderTimelapse(counted, source, steps, o, out, t, &turns)) return false;  // a frame the GPU does not do
        {
            std::lock_guard<std::mutex> l(gKindsLock);
            uint64_t& n = gNeeds[kind];
            n = std::max(n, counted.peak());
        }
        if (turns.waited > 1e-4) {
            tl::StepTime st;
            st.id = "gpu.wait";
            st.seconds = turns.waited;
            st.gpu = true;
            t.steps.insert(t.steps.begin(), st);
        }
        return true;
    } catch (const OutOfMemory& e) {
        refusal.reason = e.what();
        if (!single) {
            gFrames.ranOut();
            refusal.tryAlone = true;  // next to other frames: alone it may fit (not a problem to report yet)
        } else {
            setError(e.what());
            std::lock_guard<std::mutex> l(gKindsLock);
            if (gNeeds.count(kind) || ++gAloneFailures[kind] < kTriesBeforeGivingUp)
                gRest[kind] = Rest{kRestFrames, e.what()};  // the memory is in use elsewhere for now: again later
            else
                gTooBig[kind] = e.what();  // never fitted, alone, a few times: the frames of this kind on the CPU
        }
        return false;
    } catch (const Failure& e) {
        setError(e.what());
        refusal.reason = e.what();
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
