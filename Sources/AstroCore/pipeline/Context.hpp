// Shared state passed through the processing sequence.
#pragma once

#include <array>
#include <map>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "algo/Registration.hpp"
#include "core/Image.hpp"
#include "core/Progress.hpp"
#include "io/FitsIO.hpp"

namespace astro {

class Component;

enum class FrameRole : int { Light = 0, Dark = 1, Flat = 2, Bias = 3, DarkFlat = 4 };
constexpr int kRoleCount = 5;
const char* roleLabel(FrameRole r);  // Japanese UI label
const char* roleKey(FrameRole r);    // parameter key: lights, darks, flats, bias, darkflats

struct FrameQuality {
    int stars = 0;
    double fwhm = 0, roundness = 0, background = 0, noise = 0;
};

struct FrameRegistration {
    bool valid = false;
    Transform2D refToFrame;   // reference coordinates -> this frame
    int inliers = 0;
    double rms = 0;
};

struct FrameRef {
    FrameRole role = FrameRole::Light;
    std::string sourcePath;   // original file (never modified)
    std::string workPath;     // intermediate FITS in the work folder (empty = not yet processed)
    ImagePtr cached;          // processed frame kept in memory
    // decoded source data kept as lossless 16 bit (lights only), so that frames
    // are not decoded again for registration / stacking
    std::shared_ptr<std::vector<uint16_t>> decoded;
    size_t appliedDeferred = 0;  // number of deferred transforms contained in cached / workPath
    ImageHeader header;       // geometry + metadata from the source file
    bool enabled = true;
    FrameQuality quality;
    FrameRegistration reg;

    std::string displayName() const;
};

class ProcessContext {
public:
    // ---- configuration ---------------------------------------------------
    std::string outputDir;     // where save components write
    bool numberOutputs = false; // add the run number "_NNNN" to every output name
    int runNumber = 0;
    std::string workDir;       // intermediate frames
    size_t memoryBudget = size_t(4096) << 20;
    Progress* progress = nullptr;

    // ---- data ------------------------------------------------------------
    std::array<std::vector<FrameRef>, kRoleCount> frames;
    std::array<ImagePtr, kRoleCount> masters;   // index by FrameRole (Light unused)
    bool darkIncludesBias = true;               // false if master dark had bias subtracted
    std::vector<uint32_t> hotPixels;            // pixel indices (plane 0) from the master dark
    bool hotPixelMapValid = false;

    // Per-frame transforms whose application is postponed until a frame is
    // loaded (dark / flat / cosmetic before registration): nothing is written.
    std::vector<Component*> deferred;
    int referenceFrame = -1;    // index into the light list after registration

    ImagePtr result;            // single image (after stacking / single-image input)
    // Selection mask (1 plane, same size as `result`, 0..1). While set, the image
    // transforms are blended: out = in + mask * (processed - in).
    ImagePtr mask;
    bool imageStage = false;    // true: transforms apply to `result` instead of frames
    // スナップショット taken during this run (image blend / pixel math look here first)
    std::map<std::string, ImagePtr> snapshots;

    std::vector<std::string> warnings;

    std::vector<FrameRef>& list(FrameRole r) { return frames[static_cast<int>(r)]; }
    const std::vector<FrameRef>& list(FrameRole r) const { return frames[static_cast<int>(r)]; }
    ImagePtr& master(FrameRole r) { return masters[static_cast<int>(r)]; }
    ImagePtr master(FrameRole r) const { return masters[static_cast<int>(r)]; }

    // Load the current state of a frame (memory, decode cache, work file or
    // source) with all pending deferred transforms applied. Thread-safe for
    // different frames. The returned image may be modified by the caller.
    ImagePtr loadFrame(FrameRef& f);
    // Drop the in-memory copies of a frame (it is decoded again if needed).
    void releaseFrameCache(FrameRef& f);
    // Keep the processed frame in memory or spill it to the work folder.
    // async: spilled frames are written in the background (call flushWrites()).
    void storeFrame(FrameRef& f, const ImagePtr& img, size_t index, bool async = false);
    void flushWrites();

    // Decodes the enabled frames of a list with several threads (RAW decoding
    // is single threaded inside LibRaw) and hands them to sink(denseIndex, img).
    // sink is called from worker threads. Returns the number of frames.
    int loadFramesParallel(std::vector<FrameRef>& list, const std::function<void(int, FrameRef&, ImagePtr)>& sink,
                           const std::string& label);
    int decodeThreads() const;

    size_t memoryUsed() const { return memoryUsed_; }
    size_t mastersBytes() const;
    // memory still available for a new FrameStack of frames of `frameBytes`
    size_t stackBudget(size_t frameBytes) const;

    // Full path of an output (name relative to the output folder, e.g. "result.fits"
    // or the folder "calibrated"). With numbering: result_0003.fits / calibrated_0003.
    // Creates the output folder (and the folder itself when folder = true).
    std::string outputPath(const std::string& name, bool folder) const;

    void reset();
    // lets go of the frames a run kept in memory (processed and decoded): they hold gigabytes another screen
    // may need (Image Adjustment …). A new run starts again from the files, a run that reuses the stacked
    // image starts after the frames; only a processed frame shown after the run is no longer there (loadFrame
    // says so instead of showing the unprocessed file). Returns the bytes let go.
    size_t releaseFrameMemory() noexcept;
    bool framesReleased() const { return framesReleased_; }
    void info(const std::string& m) { if (progress) progress->info(m); }
    void warn(const std::string& m) {
        warnings.push_back(m);
        if (progress) progress->warn(m);
    }

private:
    bool reserveMemory(size_t bytes);  // thread-safe accounting of frame caches
    void freeMemory(size_t bytes);
    std::mutex memMutex_;
    size_t memoryUsed_ = 0;
    bool framesReleased_ = false;  // releaseFrameMemory since the last reset
    std::deque<std::future<void>> pendingWrites_;
};

}  // namespace astro
