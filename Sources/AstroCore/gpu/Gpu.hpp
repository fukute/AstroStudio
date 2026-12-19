// GPU acceleration (Metal on macOS). The time-lapse chain of a frame runs on the GPU from the RAW to
// the video frame (renderTimelapse), and single heavy steps of the CPU code (RCD colour development,
// Gaussian blurs, resampling) use it too. Every function returns false when the GPU did not do the
// work; the caller then uses the CPU code, so results never depend on a GPU being there. The GPU is
// only used after a self test on the real device gave the same results as the CPU (otherwise it
// stays off and status() says why).
#pragma once

#include <string>
#include <vector>

#include "core/Image.hpp"

namespace astro {
struct ResampleTaps;
namespace tl {
struct Step;
struct RenderOptions;
struct Timings;
}  // namespace tl

namespace gpu {

bool available();             // a usable GPU (Metal) exists
void setEnabled(bool on);     // the user setting
bool enabled();               // setting on, GPU available and self test passed (false on a CPUOnly thread)
std::string deviceName();
std::string status();         // for the app: device and self test result, or why the GPU is not used
uint64_t allocatedBytes();    // what the GPU holds for this app now, its pool of buffers too (0: not known)

bool demosaicRCD(const Image& cfa, Image& out, float shift = -1.0f);  // shift < 0: the image's own (rcdShift)
bool gaussianBlurPlane(const float* src, float* dst, int w, int h, double sigma);
bool resample(const float* src, int w, int h, int channels, float* dst, int outW, int outH, const ResampleTaps& tx,
              const ResampleTaps& ty);

// tl::render of one frame on the GPU (as many frames at the same time as the GPU's memory holds; alone: no
// other frame on the GPU meanwhile). false: the CPU does it; why in lastRefusal()
bool renderTimelapse(const Image& source, const std::vector<tl::Step>& steps, const tl::RenderOptions& o, ImagePtr& out,
                     tl::Timings& t, bool alone = false);

// why the last renderTimelapse on this thread returned false
struct Refusal {
    std::string reason;     // empty: a frame the GPU does not do (nothing to report)
    bool tryAlone = false;  // the memory ran out next to other frames: alone it may fit
};
const Refusal& lastRefusal();

// forces the CPU on this thread while it lives (self test, comparisons)
struct CPUOnly {
    CPUOnly();
    ~CPUOnly();
    bool previous;
};

// the GPU kernels executed on the CPU (tests of the kernel code without a GPU)
Image referenceRCD(const Image& cfa);
void referenceBlur(const float* src, float* dst, int w, int h, double sigma);

// a small RAW frame and a recipe using every step the GPU has (self test, tests)
void testFrame(Image& raw, std::vector<tl::Step>& steps, tl::RenderOptions& o);

// GPU against CPU on small synthetic images and a whole frame; false + report when something differs
bool selfTest(std::string& report);

}  // namespace gpu
}  // namespace astro
