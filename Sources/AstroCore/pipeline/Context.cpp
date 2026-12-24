#include "pipeline/Context.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <new>
#include <sstream>
#include <thread>

#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "core/SystemInfo.hpp"
#include "algo/FrameStack.hpp"
#include "io/ImageIO.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace astro {

const char* roleLabel(FrameRole r) {
    switch (r) {
        case FrameRole::Light: return tr("ライト");
        case FrameRole::Dark: return tr("ダーク");
        case FrameRole::Flat: return tr("フラット");
        case FrameRole::Bias: return tr("バイアス");
        case FrameRole::DarkFlat: return tr("ダークフラット");
    }
    return "";
}

const char* roleKey(FrameRole r) {
    switch (r) {
        case FrameRole::Light: return "lights";
        case FrameRole::Dark: return "darks";
        case FrameRole::Flat: return "flats";
        case FrameRole::Bias: return "bias";
        case FrameRole::DarkFlat: return "darkflats";
    }
    return "";
}

std::string FrameRef::displayName() const { return fileName(sourcePath); }

bool ProcessContext::reserveMemory(size_t bytes) {
    std::lock_guard<std::mutex> lock(memMutex_);
    if (memoryUsed_ + mastersBytes() + bytes > memoryBudget) return false;
    memoryUsed_ += bytes;
    return true;
}

void ProcessContext::freeMemory(size_t bytes) {
    std::lock_guard<std::mutex> lock(memMutex_);
    memoryUsed_ = memoryUsed_ > bytes ? memoryUsed_ - bytes : 0;
}

size_t ProcessContext::releaseFrameMemory() noexcept {
    std::lock_guard<std::mutex> lock(memMutex_);
    size_t bytes = 0;
    for (auto& l : frames)
        for (FrameRef& f : l) {
            if (f.cached) {
                bytes += f.cached->byteSize();
                f.cached.reset();
                framesReleased_ = true;
            }
            if (f.decoded) {
                bytes += f.decoded->size() * sizeof(uint16_t);
                f.decoded.reset();
            }
        }
    memoryUsed_ = 0;
    return bytes;
}

void ProcessContext::releaseFrameCache(FrameRef& f) {
    if (f.decoded) {
        freeMemory(f.decoded->size() * sizeof(uint16_t));
        f.decoded.reset();
    }
}

ImagePtr ProcessContext::loadFrame(FrameRef& f) {
    ImagePtr img;
    size_t applied = 0;
    // the processed frame was let go (releaseFrameMemory): the file would be the frame before processing
    if (framesReleased_ && !f.cached && f.workPath.empty())
        throw ProcessError(tr("処理したフレームは、ほかの画面のメモリを空けるためにメモリから外しました（もう一度実行すると見られます）"));
    if (f.cached) {
        if (f.appliedDeferred >= deferred.size()) return f.cached;
        img = std::make_shared<Image>(*f.cached);  // keep the cached state untouched
        applied = f.appliedDeferred;
    } else if (!f.workPath.empty()) {
        std::string err;
        img = loadImage(f.workPath, err);
        if (!img) throw ProcessError(err);
        img->meta.sourcePath = f.sourcePath;
        applied = f.appliedDeferred;
    } else if (auto packed = f.decoded) {
        const ImageHeader& h = f.header;
        img = std::make_shared<Image>(h.width, h.height, h.channels, h.cfa);
        const float* lut = u16ToFloatTable();
        for (size_t i = 0; i < img->data.size(); ++i) img->data[i] = lut[(*packed)[i]];
        img->meta = h.meta;
    } else {
        std::string err;
        img = loadImage(f.sourcePath, err);
        if (!img) throw ProcessError(err);
        // cache the decoded lights (lossless 16 bit) while memory allows
        if (f.role == FrameRole::Light && isLosslessU16(*img)) {
            const size_t bytes = img->data.size() * sizeof(uint16_t);
            if (reserveMemory(bytes)) {
                auto p = std::make_shared<std::vector<uint16_t>>(img->data.size());
                for (size_t i = 0; i < p->size(); ++i) (*p)[i] = static_cast<uint16_t>(std::lround(img->data[i] * 65535.0));
                f.header.meta = img->meta;
                f.decoded = p;
            }
        }
    }
    for (size_t k = applied; k < deferred.size(); ++k) deferred[k]->apply(*img, *this);
    return img;
}

void ProcessContext::storeFrame(FrameRef& f, const ImagePtr& img, size_t index, bool async) {
    const size_t bytes = img->byteSize();
    releaseFrameCache(f);  // the stored state replaces the decoded source
    f.appliedDeferred = deferred.size();
    if (f.cached) {
        freeMemory(f.cached->byteSize());
        f.cached.reset();
    }
    bool keep = true;
#if defined(__APPLE__) && TARGET_OS_IPHONE
    // iPhone / iPad: the system stops the app beyond its share of the memory. A frame stays in memory only when
    // the next ones still have room to be read and developed beside it (36 MP colour frames: none, they go to
    // the work folder); a write waits for its file when there is no room for a frame waiting to be written.
    const uint64_t avail = availableMemoryBytes();
    const uint64_t margin = uint64_t(512) << 20;
    if (avail > 0) {
        keep = avail > uint64_t(bytes) * 3 + margin;
        if (avail < uint64_t(bytes) * 2 + margin) async = false;
    }
#endif
    if (keep && reserveMemory(bytes)) {
        f.cached = img;
        return;
    }
    std::string err;
    const std::string dir = joinPath(workDir, "frames");
    if (!makeDirectories(dir, err)) throw ProcessError(err);
    char prefix[16];
    std::snprintf(prefix, sizeof(prefix), "%04zu_", index);
    std::string path = joinPath(dir, std::string(prefix) + fileStem(f.sourcePath) + ".fits");
    f.workPath = path;
    auto write = [img, path]() {
        std::string e;
        if (!writeFits(path, *img, -32, e)) throw ProcessError(e);
    };
    if (!async) {
        while (!pendingWrites_.empty()) {  // (their frames first: memory)
            pendingWrites_.front().get();
            pendingWrites_.pop_front();
        }
        write();
        return;
    }
    while (pendingWrites_.size() >= 2) {  // bound the memory held by queued writes
        pendingWrites_.front().get();
        pendingWrites_.pop_front();
    }
    pendingWrites_.push_back(std::async(std::launch::async, write));
}

void ProcessContext::flushWrites() {
    std::string error;
    while (!pendingWrites_.empty()) {
        try {
            pendingWrites_.front().get();
        } catch (const std::exception& e) {
            if (error.empty()) error = e.what();
        }
        pendingWrites_.pop_front();
    }
    if (!error.empty()) throw ProcessError(error);
}

int ProcessContext::decodeThreads() const {
    unsigned n = workerCount();
    return static_cast<int>(std::min(4u, std::max(2u, n / 2)));
}

size_t ProcessContext::mastersBytes() const {
    size_t b = 0;
    for (const auto& m : masters)
        if (m) b += m->byteSize();
    return b;
}

size_t ProcessContext::stackBudget(size_t frameBytes) const {
    // keep room for: decode buffers (~1.5 frames per thread), the result, read buffers
    const size_t reserve = frameBytes * (static_cast<size_t>(decodeThreads()) * 3 / 2 + 2) + (size_t(512) << 20);
    const size_t used = memoryUsed_ + mastersBytes() + reserve;
    return memoryBudget > used ? memoryBudget - used : 0;
}

int ProcessContext::loadFramesParallel(std::vector<FrameRef>& list,
                                       const std::function<void(int, FrameRef&, ImagePtr)>& sink,
                                       const std::string& label) {
    std::vector<size_t> idx;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].enabled) idx.push_back(i);
    const int n = static_cast<int>(idx.size());
    if (n == 0) return 0;

    std::atomic<int> next{0}, done{0};
    std::mutex errMutex;
    std::string error;
    std::atomic<bool> failed{false}, noMemory{false};
    std::vector<char> loaded(size_t(n), 0);  // (each written by one thread, read after they end)
    auto worker = [&]() {
        for (;;) {
            if (failed.load() || (progress && progress->isCancelled())) return;
            const int k = next.fetch_add(1);
            if (k >= n) return;
            try {
                FrameRef& f = list[idx[k]];
                ImagePtr img = loadFrame(f);
                sink(k, f, std::move(img));
                loaded[size_t(k)] = 1;
                const int d = ++done;
                if (progress)
                    progress->report(double(d) / n, label + tr(" 読み込み ") + std::to_string(d) + "/" + std::to_string(n));
            } catch (const std::bad_alloc&) {
                noMemory.store(true);
                failed.store(true);
            } catch (const std::exception& e) {
                std::lock_guard<std::mutex> lock(errMutex);
                if (error.empty()) error = e.what();
                failed.store(true);
            }
        }
    };
    int threads = std::min(n, decodeThreads());
    // every frame being read holds several copies of itself at once (the RAW decoder's buffers, the frame,
    // its development, the aligned copy): no more at the same time than the memory free now allows
    {
        const ImageHeader& h = list[idx[0]].header;
        // about 32 bytes a pixel for a Bayer / mono frame, more for colour (3 planes in every copy)
        const uint64_t bytesPerPixel = 20 + 12 * uint64_t(std::max(1, h.channels));
        const uint64_t perFrame = uint64_t(std::max(0, h.width)) * uint64_t(std::max(0, h.height)) * bytesPerPixel;
        const uint64_t avail = availableMemoryBytes();
        if (perFrame > 0 && avail > 0 && threads > 1) {
            const uint64_t gb = uint64_t(1) << 30;
            const uint64_t usable = avail > 2 * gb ? avail - gb : avail / 2;
            const int fit = static_cast<int>(std::max<uint64_t>(1, usable / perFrame));
            if (fit < threads) {
                threads = fit;
                std::ostringstream os;
                os.precision(1);
                os << std::fixed << tr("  メモリの空き（") << double(avail) / gb << tr(" GB）に合わせて、同時に読み込むのは ")
                   << threads << tr(" 枚にします");
                info(os.str());
            }
        }
    }
    std::vector<std::thread> pool;
    try {
        for (int t = 1; t < threads; ++t) pool.emplace_back(worker);
    } catch (...) {
        // no more threads now (memory, system limits): the started ones do the work
    }
    worker();
    for (auto& th : pool) th.join();
    if (!error.empty()) throw ProcessError(error);
    if (noMemory.load()) {
        // out of memory with several at the same time: the rest one at a time (each frame's copies are free
        // again); out of memory with one: the step fails
        if (threads <= 1) throw std::bad_alloc();
        info(tr("  メモリが足りなくなったため、残りは 1 枚ずつ読み込みます"));
        // (tests that make allocations fail: the memory is free again now)
        struct Spare {
            Spare() { testing::spare(true); }
            ~Spare() { testing::spare(false); }
        } spare;
        for (int k = 0; k < n; ++k) {
            if (loaded[size_t(k)]) continue;
            if (progress) progress->throwIfCancelled();
            FrameRef& f = list[idx[k]];
            ImagePtr img = loadFrame(f);
            sink(k, f, std::move(img));
            const int d = ++done;
            if (progress)
                progress->report(double(d) / n, label + tr(" 読み込み ") + std::to_string(d) + "/" + std::to_string(n));
        }
    }
    if (progress) progress->throwIfCancelled();
    return n;
}

std::string ProcessContext::outputPath(const std::string& name, bool folder) const {
    if (outputDir.empty()) throw ProcessError(tr("出力フォルダが設定されていません"));
    std::string n = name;
    if (numberOutputs && runNumber > 0 && !n.empty()) {
        char num[16];
        std::snprintf(num, sizeof(num), "_%04d", runNumber);
        if (folder) {
            n += num;
        } else {
            const auto p = u8path(n);
            n = pathToUtf8(p.stem()) + num + pathToUtf8(p.extension());
        }
    }
    const std::string full = n.empty() ? outputDir : joinPath(outputDir, n);
    std::string err;
    if (!makeDirectories(folder ? full : outputDir, err)) throw ProcessError(err);
    return full;
}

void ProcessContext::reset() {
    try { flushWrites(); } catch (...) {}
    for (auto& l : frames) l.clear();
    deferred.clear();
    referenceFrame = -1;
    for (auto& m : masters) m.reset();
    darkIncludesBias = true;
    hotPixels.clear();
    hotPixelMapValid = false;
    result.reset();
    mask.reset();
    imageStage = false;
    warnings.clear();
    memoryUsed_ = 0;
    framesReleased_ = false;
}

}  // namespace astro
