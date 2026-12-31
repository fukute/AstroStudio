// The decisions of the time-lapse chain shared by the CPU render (Timelapse.cpp) and the GPU render
// (gpu/GpuOps.cpp), so both make exactly the same choices (levels, sizes, which steps run).
#pragma once

#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/Image.hpp"
#include "pipeline/Component.hpp"
#include "timelapse/Timelapse.hpp"

namespace astro {
namespace tl {
namespace detail {

// RAW (Bayer): black / white level, white balance of the camera and the clip of blown highlights
struct RawLevels {
    float black[3] = {0, 0, 0};
    float den[3] = {1, 1, 1};     // white - black
    float gain[3] = {1, 1, 1};    // white balance (G = 1)
    bool cameraWB = false;        // the camera white balance is applied
    bool clip = false;            // values above `level` are clipped (highlights stay white)
    float level = 1.0f;
    float minimum = 0.0f;         // the smallest developed value (RCD works on values >= 0)
};
RawLevels rawLevels(const Image& raw, const RenderOptions& o);
// the developed Bayer value of one sample
inline float developSample(float v, int c, const RawLevels& L) {
    v = (v - L.black[c]) / L.den[c];
    v = v * L.gain[c];
    return L.clip ? (v < L.level ? v : L.level) : v;
}

// the size of the downscale before the crop (false: none)
bool preResize(int w, int h, const RenderOptions& o, int& outW, int& outH);

// a step ready to apply (prepared, parameters set); nullptr when it does nothing (off / a mask)
std::unique_ptr<Component> prepareStep(const std::string& id, const std::vector<std::pair<std::string, std::string>>& params);
void runStep(const std::string& id, const std::vector<std::pair<std::string, std::string>>& params, Image& img);

// the time of each part of a render (StepTime), added to the stage (develop / adjust / finish)
struct StepClock {
    using clock = std::chrono::steady_clock;
    Timings& t;
    bool gpu;
    clock::time_point last = clock::now();
    StepClock(Timings& tt, bool onGPU) : t(tt), gpu(onGPU) {}
    void mark(const std::string& id, double Timings::*stage, bool onGPU) {
        const auto now = clock::now();
        const double s = std::chrono::duration<double>(now - last).count();
        last = now;
        t.*stage += s;
        StepTime st;
        st.id = id;
        st.seconds = s;
        st.gpu = onGPU;
        t.steps.push_back(st);
    }
    void mark(const std::string& id, double Timings::*stage) { mark(id, stage, gpu); }
    // parts measured by the caller (several, taking turns)
    void add(const std::string& id, double Timings::*stage, double seconds) {
        last = clock::now();
        t.*stage += seconds;
        StepTime st;
        st.id = id;
        st.seconds = seconds;
        st.gpu = gpu;
        t.steps.push_back(st);
    }
};

// what tl::resize does to the description of the image
void resizeMeta(ImageMeta& meta, int inW, int inH, int outW, int outH);
// The colour noise of a RAW: red and blue come from a quarter of the pixels each, so single pixels of a dark sky are
// red, green and blue. The colour is averaged over the pixels around (sigma: as wide as the colours are apart on the
// sensor), the brightness keeps all its detail, and what stands far above its surroundings (stars, lights) its own
// colour. calmSigma: for a development of `width` pixels of a photo of photoWidth (0: small enough already).
double calmSigma(int photoWidth, int width);
void calmColour(Image& img, double sigma);
constexpr float kCalmLevel = 0.002f;
// the developed photo (w x h, all of it): where its pixels are on the photo, and the ground of the options
void startPhotoMap(ImageMeta& meta, int w, int h, const RenderOptions& o);

}  // namespace detail
}  // namespace tl
}  // namespace astro
