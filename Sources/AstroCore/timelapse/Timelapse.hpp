// Time-lapse rendering: every frame is developed (RAW -> linear RGB), processed with the steps of
// the recipe (parameters resolved per frame by the app from its keyframes), cropped / rotated and
// resized to the video size. Light trails are accumulated over the frames.
#pragma once

#include <deque>
#include <map>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/Image.hpp"

namespace astro {
namespace tl {

struct Step {
    std::string id;
    std::vector<std::pair<std::string, std::string>> params;
    std::string uid;  // the step of the recipe (the same in every frame: its measurements are smoothed)

    Step() = default;
    Step(std::string i, std::vector<std::pair<std::string, std::string>> p, std::string u = std::string())
        : id(std::move(i)), params(std::move(p)), uid(std::move(u)) {}
    // the key of the measurements of the step (MeasureSession)
    std::string measureKey(size_t index) const { return uid.empty() ? std::to_string(index) + ":" + id : uid; }
};

// whole-frame measurements of the steps ("<step>#<n>" -> numbers), see core/FrameMeasures.hpp
using Measures = std::map<std::string, std::vector<double>>;

struct RenderOptions {
    std::string debayer = "rcd";   // rcd / bilinear / superpixel
    std::string wb = "camera";     // camera / median / none
    bool cameraMatrix = true;
    double ev = 0.0;               // exposure offset (deflicker, exposure leveling), linear light
    int maxDim = 0;                // > 0: small fast render (analysis, preview)
    std::vector<std::pair<std::string, std::string>> crop;  // geometry.crop parameters (empty: none)
    // the ground of a landscape (the ridge traced on the photo): star enhance and gradient removal leave it
    std::shared_ptr<const GroundLine> ground;
    double memoryMB = 0;  // the app's estimate of the memory of one frame (FrameMemory; 0: not known)
    int width = 0, height = 0;     // output size (0: as it is)
    // exposure differences per area (deflicker by areas): EV at the centres of cols x rows cells
    // of the whole photo, smoothly interpolated, added to `ev`
    int gridCols = 0, gridRows = 0;
    std::vector<double> grid;
    bool keepLinear = false;       // true: no display rendering at the end (developed base images)
    // quick development (2 x 2 super pixels, no demosaic) when the video needs at most half the
    // pixels of the photo: the same detail in the video, several times faster
    bool fast = true;
    // blown highlights (the sensor full) stay white after the white balance (no magenta)
    bool clipHighlights = true;
    // the whole-frame measurements of the steps to use (smoothed over the frames by the app) instead of
    // measuring this frame; recordMeasures: measure anyway and keep them (lastMeasures)
    Measures measures;
    bool recordMeasures = true;
};

// parses the JSON of the C API: steps [{"id":..,"params":{..}}], options {...}
std::vector<Step> parseSteps(const std::string& json);
RenderOptions parseOptions(const std::string& json);

// RAW (Bayer): black / white level, white balance, demosaic, camera matrix -> linear sRGB.
// Other images are returned as they are (copied).
ImagePtr develop(const Image& in, const RenderOptions& o);

// the whole chain for one frame (the result is display referred unless keepLinear). On the GPU when
// it is on (gpu::enabled()), else / when the GPU cannot on the CPU.
ImagePtr render(const Image& source, const std::vector<Step>& steps, const RenderOptions& o);
// the same; the photo is let go as soon as it is developed (when nobody else holds it)
ImagePtr render(ImagePtr photo, const std::vector<Step>& steps, const RenderOptions& o);
ImagePtr renderOnCPU(const Image& source, const std::vector<Step>& steps, const RenderOptions& o);

// true when the photo is developed quickly (super pixels): small renders, or a video of at most
// half the size of the (cropped) photo
bool quickDevelopment(const Image& source, const RenderOptions& o);

// seconds spent in the last render on this thread (where the time goes)
struct StepTime {
    std::string id;     // develop.levels / develop.demosaic / ... / the id of a step / finish.resize ...
    double seconds = 0;
    bool gpu = false;
    double amount = 0;  // load.read: bytes read
};
struct Timings {
    double load = 0;     // reading / decoding the file (set by the C API)
    double develop = 0;  // black / white level, white balance, demosaic, colour matrix, exposure, crop
    double adjust = 0;   // the steps of the recipe
    double finish = 0;   // resize to the video, display rendering
    bool quick = false;  // developed with super pixels
    bool gpu = false;    // rendered on the GPU
    std::string gpuProblem;  // the GPU is on but could not do this frame (the CPU did): why
    std::vector<StepTime> steps;  // each part, in order
};
Timings& lastTimings();

// the measurements of the steps in the last render on this thread (recorded), how many given values
// were used and how many measurements could not be recorded (not smoothable)
struct MeasureReport {
    Measures recorded;
    int given = 0;
    int unsmoothable = 0;
};
MeasureReport& lastMeasures();

// the measurements of many frames smoothed over `window` frames (a trimmed mean of each number over the
// neighbouring frames that have the same measurement). frames[i] null: not measured (gets the value of
// its neighbours when they have one; between two measured frames at most a window apart, the values on the
// line between them first: the app may measure only every few frames).
std::vector<Measures> smoothMeasures(const std::vector<const Measures*>& frames, int window);

// how many whole-frame measurements the step makes (0: none), tried on a small test picture;
// unsmoothable: those that cannot be smoothed
int stepMeasures(const Step& step, int& unsmoothable);

// area-average downscale / bicubic upscale to exactly w x h
Image resize(const Image& in, int w, int h);

// mean luminance in linear light (display images are linearized), the brightest `trim` fraction
// (stars, lights) left out
double luminance(const Image& img, double trim);

// the same for each of cols x rows areas (row by row), in out[cols * rows]
void luminanceGrid(const Image& img, double trim, int cols, int rows, double* out);

// exposure change in linear light: 2^ev, plus the area grid of the options (when given)
void applyExposure(Image& img, double ev, int cols, int rows, const std::vector<double>& grid);

// light trails
class Trails {
public:
    enum Mode { Accumulate = 1, Window = 2, Decay = 3 };
    Trails(int mode, int length, double decay) : mode_(mode), length_(std::max(1, length)), decay_(decay) {}
    // returns the frame with the trails; mask (one plane, same size, optional): trails only where 1
    Image add(const Image& frame, const Image* mask);

private:
    int mode_, length_;
    double decay_;
    std::shared_ptr<Image> acc_;
    std::deque<std::vector<uint16_t>> window_;
};

// ---- frames in memory -----------------------------------------------------------------------------------
// Frames of time-lapses rendered at the same time (export, video preview, measurements: as_tl_render on several
// threads). A frame starts when the memory can take it: the memory free now (memoryForWork) must hold what it
// needs (RenderOptions::memoryMB), half of what the frames already in need (they may not have taken it all
// yet) and a reserve (1/16 of the memory, at least 512 MB). One frame always runs. A frame that runs out of
// memory (std::bad_alloc) is done again alone once the others have finished, and from then on one frame fewer
// runs at a time (for the rest of the session): slower, but the export goes on.
class FrameMemory {
public:
    static FrameMemory& instance();
    // a frame in (waits until it may start); alone: no other frame at the same time
    class Ticket {
    public:
        Ticket(uint64_t need, bool alone);
        ~Ticket();
        Ticket(const Ticket&) = delete;
        Ticket& operator=(const Ticket&) = delete;
        double waited = 0;  // seconds waited to start
        void ranOut();      // this frame ran out of memory (while it is in): fewer frames from now on

    private:
        uint64_t need_;
        bool alone_;
    };
    struct State {
        int failures = 0;   // frames that ran out of memory
        int retried = 0;    // of them done again alone (and finished)
        int maxFrames = 0;  // frames at a time from now on (0: not limited)
    };
    State state();
    void noteRetried();
    void reset();  // (tests)
    // The memory while frames were rendered (sampled as frames start and end): the free memory first and at its
    // lowest, the most this process used (bytes; 0 = not known). restart: from now on (an export starts).
    struct Watch {
        uint64_t freeFirst = 0, freeLowest = 0, appMost = 0;
    };
    Watch watch(bool restart);

private:
    FrameMemory() = default;
    struct Impl;
    Impl& impl();
};

}  // namespace tl
}  // namespace astro
