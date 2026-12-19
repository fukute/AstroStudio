#include "algo/Combine.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

#include "core/SystemInfo.hpp"
#include "core/Parallel.hpp"
#include <mutex>
#include "core/Stats.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

float medianOf(float* v, int n) {
    if (n <= 0) return 0.0f;
    int mid = n / 2;
    std::nth_element(v, v + mid, v + n);
    float m = v[mid];
    if ((n & 1) == 0) m = 0.5f * (m + *std::max_element(v, v + mid));
    return m;
}

void meanStd(const float* v, int n, double& mean, double& sd) {
    double s = 0, s2 = 0;
    for (int i = 0; i < n; ++i) { s += v[i]; s2 += double(v[i]) * v[i]; }
    mean = s / n;
    // sample standard deviation (n-1): unbiased for the small stacks used here
    double var = n > 1 ? (s2 - n * mean * mean) / (n - 1) : 0.0;
    sd = var > 0 ? std::sqrt(var) : 0.0;
}

}  // namespace

float combineStack(float* v, int n, const CombineParams& p, int& rejLow, int& rejHigh, float* scratch) {
    rejLow = rejHigh = 0;
    std::vector<float> local;
    if (!scratch) { local.resize(static_cast<size_t>(n) * 2); scratch = local.data(); }
    float* tmp = scratch;          // n floats
    float* w = scratch + n;        // n floats
    if (n <= 0) return 0.0f;
    if (n == 1) return v[0];

    switch (p.method) {
        case CombineMethod::Average: {
            double s = 0;
            for (int i = 0; i < n; ++i) s += v[i];
            return static_cast<float>(s / n);
        }
        case CombineMethod::Median:
            return medianOf(v, n);

        case CombineMethod::SigmaClip: {
            // Iterative kappa-sigma clipping around the median.
            int m = n;
            for (int it = 0; it < p.maxIterations && m > 2; ++it) {
                double mean, sd;
                meanStd(v, m, mean, sd);
                if (sd <= 0) break;
                std::copy(v, v + m, tmp);
                float med = medianOf(tmp, m);
                const double lo = med - p.sigmaLow * sd, hi = med + p.sigmaHigh * sd;
                int k = 0;
                for (int i = 0; i < m; ++i) {
                    if (v[i] < lo) ++rejLow;
                    else if (v[i] > hi) ++rejHigh;
                    else v[k++] = v[i];
                }
                if (k == m) break;
                m = k;
            }
            double mean, sd;
            meanStd(v, m, mean, sd);
            return static_cast<float>(mean);
        }

        case CombineMethod::WinsorizedSigma: {
            // Winsorized sigma clipping (robust for small stacks, as in PixInsight/Siril)
            std::copy(v, v + n, w);
            int m = n;
            for (int it = 0; it < p.maxIterations && m > 2; ++it) {
                // winsorize to estimate a robust sigma
                for (int inner = 0; inner < 10; ++inner) {
                    std::copy(w, w + m, tmp);
                    float med = medianOf(tmp, m);
                    double mean, sd;
                    meanStd(w, m, mean, sd);
                    sd *= 1.134;
                    if (sd <= 0) break;
                    const float lo = static_cast<float>(med - 1.5 * sd), hi = static_cast<float>(med + 1.5 * sd);
                    bool changed = false;
                    for (int i = 0; i < m; ++i) {
                        float c = std::min(hi, std::max(lo, w[i]));
                        if (c != w[i]) { w[i] = c; changed = true; }
                    }
                    if (!changed) break;
                }
                double mean, sd;
                meanStd(w, m, mean, sd);
                sd *= 1.134;
                std::copy(v, v + m, tmp);
                float med = medianOf(tmp, m);
                if (sd <= 0) break;
                const double lo = med - p.sigmaLow * sd, hi = med + p.sigmaHigh * sd;
                int k = 0;
                for (int i = 0; i < m; ++i) {
                    if (v[i] < lo) ++rejLow;
                    else if (v[i] > hi) ++rejHigh;
                    else v[k++] = v[i];
                }
                if (k == m) break;
                m = k;
                std::copy(v, v + m, w);
            }
            double mean, sd;
            meanStd(v, m, mean, sd);
            return static_cast<float>(mean);
        }
    }
    return v[0];
}

Image combineFrames(const std::vector<const Image*>& frames, const CombineParams& params,
                    Progress* progress, CombineReport* report) {
    if (frames.empty()) throw ProcessError(tr("合成するフレームがありません"));
    const Image& ref = *frames.front();
    FrameStack stack(ref.width, ref.height, ref.channels, ref.cfa, 0, std::string());
    stack.setComputeMedians(params.normalization != CombineNormalization::None);
    stack.reserve(static_cast<int>(frames.size()));
    for (size_t i = 0; i < frames.size(); ++i) stack.putView(static_cast<int>(i), frames[i]);
    return combineFrameStack(stack, params, progress, report);
}

Image combineFrameStack(const FrameStack& stack, const CombineParams& params, Progress* progress,
                        CombineReport* report, size_t stripBudget, std::vector<uint16_t>* coverage) {
    const int n = stack.size();
    if (n == 0) throw ProcessError(tr("合成するフレームがありません"));
    for (int i = 0; i < n; ++i)
        if (stack.slot(i).kind == FrameStack::Kind::Empty) throw ProcessError(tr("フレームが読み込まれていません"));

    const int W = stack.width(), H = stack.height(), C = stack.channels();
    const int groups = stack.groupCount();
    const float* lut = u16ToFloatTable();
    const float* hlut = halfToFloatTable();
    const Image* offset = stack.offset();

    // ---- normalization factors (frame 0 is the reference)
    std::vector<float> mul(static_cast<size_t>(n) * 3, 1.0f), add(static_cast<size_t>(n) * 3, 0.0f);
    if (params.normalization != CombineNormalization::None && n > 1) {
        if (!stack.mediansValid()) throw ProcessError(tr("正規化に必要な統計値がありません"));
        for (int i = 0; i < n; ++i)
            for (int g = 0; g < groups; ++g) {
                const double r = stack.slot(0).median[g], m = stack.slot(i).median[g];
                if (params.normalization == CombineNormalization::Multiplicative)
                    mul[i * 3 + g] = static_cast<float>(m != 0 ? r / m : 1.0);
                else
                    add[i * 3 + g] = static_cast<float>(r - m);
            }
    }

    // ---- strip layout: only spilled frames need read buffers (no more than a quarter of the memory free now:
    // a phone's share, an old computer; smaller strips only mean more reads, the same result)
    if (const uint64_t avail = availableMemoryBytes())
        stripBudget = std::min<size_t>(stripBudget, std::max<size_t>(size_t(64) << 20, static_cast<size_t>(avail / 4)));
    std::vector<int> disk;
    size_t diskRowBytes = 0;
    for (int i = 0; i < n; ++i) {
        auto k = stack.slot(i).kind;
        if (FrameStack::isDisk(k)) {
            disk.push_back(i);
            diskRowBytes += static_cast<size_t>(W) * FrameStack::bytesPerSample(k);
        }
    }
    int stripRows = H;
    if (!disk.empty()) {
        stripRows = static_cast<int>(std::max<size_t>(1, stripBudget / std::max<size_t>(1, diskRowBytes)));
        stripRows = std::min(stripRows, H);
        if (stripRows >= 2 && (stripRows & 1)) --stripRows;  // keep CFA row parity aligned (cosmetic)
    }
    std::vector<std::vector<uint8_t>> buffers(disk.size());
    std::vector<int> bufferOf(n, -1);
    for (size_t k = 0; k < disk.size(); ++k) {
        const auto kind = stack.slot(disk[k]).kind;
        buffers[k].resize(static_cast<size_t>(stripRows) * W * FrameStack::bytesPerSample(kind));
        bufferOf[disk[k]] = static_cast<int>(k);
    }

    if (coverage) coverage->assign(static_cast<size_t>(W) * H * C, 0);
    Image out(W, H, C, stack.cfa());
    out.meta = stack.firstMeta();
    out.meta.stackCount = n;
    out.meta.sourcePath.clear();

    std::atomic<size_t> rejLo{0}, rejHi{0};
    std::atomic<int> rowsDone{0};
    const int totalRows = H * C;

    for (int c = 0; c < C; ++c) {
        for (int y0 = 0; y0 < H; y0 += stripRows) {
            const int rows = std::min(stripRows, H - y0);
            if (progress) progress->throwIfCancelled();

            // read the strip of every spilled frame (parallel I/O)
            if (!disk.empty()) {
                std::mutex errMutex;
                std::string error;
                parallelFor(0, static_cast<int>(disk.size()), [&](int k) {
                    try {
                        stack.readDiskRows(disk[k], c, y0, rows, buffers[k].data());
                    } catch (const std::exception& e) {
                        std::lock_guard<std::mutex> lock(errMutex);
                        if (error.empty()) error = e.what();
                    }
                });
                if (!error.empty()) throw ProcessError(error);
            }

            parallelFor(y0, y0 + rows, [&](int y) {
                if (progress && progress->isCancelled()) return;
                std::vector<const float*> f32(n, nullptr);
                std::vector<const uint16_t*> u16(n, nullptr);
                std::vector<const float*> tab(n, lut);
                const size_t planeOff = (static_cast<size_t>(c) * H + y) * W;
                for (int i = 0; i < n; ++i) {
                    const FrameStack::Slot& s = stack.slot(i);
                    switch (s.kind) {
                        case FrameStack::Kind::MemF32: f32[i] = s.view->row(y, c); break;
                        case FrameStack::Kind::MemU16: u16[i] = s.u16.data() + planeOff; break;
                        case FrameStack::Kind::MemF16: u16[i] = s.u16.data() + planeOff; tab[i] = hlut; break;
                        case FrameStack::Kind::DiskU16:
                        case FrameStack::Kind::DiskF16:
                            u16[i] = reinterpret_cast<const uint16_t*>(buffers[bufferOf[i]].data()) +
                                     static_cast<size_t>(y - y0) * W;
                            if (s.kind == FrameStack::Kind::DiskF16) tab[i] = hlut;
                            break;
                        case FrameStack::Kind::DiskF32:
                            f32[i] = reinterpret_cast<const float*>(buffers[bufferOf[i]].data()) +
                                     static_cast<size_t>(y - y0) * W;
                            break;
                        case FrameStack::Kind::Empty: break;
                    }
                }
                const float* off = offset ? offset->row(y, c) : nullptr;
                std::vector<float> values(n), scratch(static_cast<size_t>(n) * 2);
                float* dst = out.row(y, c);
                size_t lo = 0, hi = 0;
                uint16_t* cov = coverage ? coverage->data() + planeOff : nullptr;
                for (int x = 0; x < W; ++x) {
                    const int g = stack.groupOf(x, y, c);
                    const float o = off ? off[x] : 0.0f;
                    int k = 0;
                    for (int i = 0; i < n; ++i) {
                        const float v = (u16[i] ? tab[i][u16[i][x]] : f32[i][x]) - o;
                        if (v != v) continue;  // NaN = no data (outside the warped frame)
                        values[k++] = v * mul[i * 3 + g] + add[i * 3 + g];
                    }
                    int rl = 0, rh = 0;
                    dst[x] = k > 0 ? combineStack(values.data(), k, params, rl, rh, scratch.data()) : 0.0f;
                    if (cov) cov[x] = static_cast<uint16_t>(std::min(k, 65535));
                    lo += rl;
                    hi += rh;
                }
                rejLo += lo;
                rejHi += hi;
                int done = ++rowsDone;
                if (progress && (done % 32 == 0)) progress->report(double(done) / totalRows);
            }, 2);
        }
    }

    if (progress) progress->throwIfCancelled();
    if (report) {
        report->rejectedLow = rejLo;
        report->rejectedHigh = rejHi;
        report->samples = static_cast<size_t>(n) * W * H * C;
    }
    return out;
}

}  // namespace astro
