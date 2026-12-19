// Operations made of GPU kernels, on any Device (the GPU, or the reference device in the tests):
// blur, resample, colour development, and the whole time-lapse chain of one frame.
#pragma once

#include <vector>

#include "core/Image.hpp"
#include "gpu/GpuDevice.hpp"
#include "timelapse/Timelapse.hpp"

namespace astro {
struct ResampleTaps;

namespace gpu {

// Gaussian blur of one plane (the same steps as astro::gaussianBlurPlane); dst != src
// How fast star enhance was on the device and on the CPU (seconds per million pixels): the time-lapse chain
// notes its frames and does it where it is faster (tests set the speeds)
void noteStarEnhanceSpeed(bool onDevice, double secondsPerMpx);
void forgetStarEnhanceSpeed();

// tmpId: a plane of the same size for the passes (-1: one of its own)
void blurPlane(Device& d, int src, int dst, int w, int h, double sigma, int tmpId = -1);

// planes (channels x h x w) -> (channels x outH x outW), the taps of algo/Resample
void resample(Device& d, int src, int w, int h, int channels, int dst, int outW, int outH, const ResampleTaps& tx,
              const ResampleTaps& ty);
// the same into a new buffer, letting the source go after the first pass (less memory at a time)
Buffer resampleInto(Device& d, Buffer& src, int w, int h, int channels, int outW, int outH, const ResampleTaps& tx,
                    const ResampleTaps& ty);

// RCD colour development of a Bayer image (the same as algo/Demosaic rcd()); givenShift < 0: the image's own
// value shift (a piece of a larger image: the whole image's)
Image demosaicRCD(Device& d, const Image& cfa, float givenShift = -1.0f);

// Gaussian blur of a plane on the device, copied back
void blurPlaneCopy(Device& d, const float* src, float* dst, int w, int h, double sigma);

// resampling on the device, copied back
void resampleCopy(Device& d, const float* src, int w, int h, int channels, float* dst, int outW, int outH,
                  const ResampleTaps& tx, const ResampleTaps& ty);

// The frame's place on the GPU (shared with other frames): let go while the frame is on the CPU in the middle
// of the chain, taken again for the rest
struct DeviceTurns {
    virtual ~DeviceTurns() = default;
    virtual void leave() = 0;
    virtual void enter() = 0;  // may wait for other frames
    // other frames wait for the device (it is busy): a step the CPU does about as well (star enhance) is
    // done there, and the device goes to them
    virtual bool othersWaiting() const { return false; }
};

// tl::render on the device: the frame stays on the device from the RAW to the video frame. Steps
// the device does not have are done on the CPU, and the frame goes back to the device for the rest
// (turns: its place there meanwhile). false: the source is not for the device (the CPU renders it).
// Throws Failure when the device fails.
bool renderTimelapse(Device& d, const Image& source, const std::vector<tl::Step>& steps, const tl::RenderOptions& o,
                     ImagePtr& out, tl::Timings& t, DeviceTurns* turns = nullptr);

// the steps of a recipe the device does itself
bool stepOnDevice(const std::string& id);

}  // namespace gpu
}  // namespace astro
