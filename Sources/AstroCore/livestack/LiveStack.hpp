// Live stacking (like SharpCap): frames arriving one by one (from a capture program that saves them into
// a folder) are calibrated, aligned on the stars of the first frame (also rotated: an alt-az mount), and
// added to a running stack that is shown as it grows. Frames with too few stars (clouds), blurred stars
// (wind, focus) or that cannot be aligned are left out, with the reason.
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "algo/Registration.hpp"
#include "core/Image.hpp"

namespace astro {
namespace live {

struct Options {
    bool align = true;
    bool rotation = true;          // rotation too (alt-az mounts); otherwise translation only
    double starSigma = 5.0;        // star detection threshold (noise sigmas)
    int maxStars = 300;
    bool sigmaClip = true;         // satellites, planes, hot pixels left out (else a plain mean)
    double kappa = 2.5;            // sigma clipping: how far from the mean (sigmas)
    double maxFwhmRatio = 1.6;     // left out: stars this much wider than in the reference (0 = off)
    double minStarsRatio = 0.4;    // left out: fewer stars than this part of the reference's (0 = off)
    bool matchBackground = true;   // the sky of each frame made equal to the reference's (twilight, Moon)
    bool hotPixels = true;         // single hot pixels replaced before debayer
    std::string dark, flat;        // master frames (optional)
    std::string bias;              // a master bias (or dark of the flats' exposure): taken from the flat
    // making a master (dark / flat / bias): the raw frames as they come (mosaic, no calibration, no alignment),
    // a sigma-clipped mean
    bool master = false;
};

struct FrameReport {
    bool accepted = false;
    std::string reason;   // why it was left out
    std::string name;
    int stars = 0;
    double fwhm = 0;      // px
    double dx = 0, dy = 0, rotation = 0;  // where the frame is relative to the reference (px, degrees)
    double background = 0;
    double seconds = 0;   // time to process
    double exposure = 0;  // of the frame (s)
};

class LiveStacker {
public:
    explicit LiveStacker(const Options& o);
    // false: the dark / flat could not be read (error)
    bool prepare(std::string& error);

    // one frame (calibrated, aligned, stacked); one at a time
    FrameReport add(const Image& frame, const std::string& name);
    FrameReport addFile(const std::string& path);

    // the stack so far (a copy; 0 where no frame covers); empty before the first frame
    Image snapshot() const;
    int stacked() const;
    int rejected() const;
    double totalExposure() const;
    void reset();

private:
    void calibrate(Image& img) const;
    FrameReport addMaster(const Image& frame, const std::string& name);
    Options o_;
    ImagePtr dark_, flat_;
    std::vector<float> flatNorm_;  // per CFA colour / channel
    mutable std::mutex m_;
    bool haveRef_ = false;
    StarField ref_;
    int W_ = 0, H_ = 0, C_ = 0;
    std::vector<float> refMedian_;  // per channel (background matching)
    std::vector<float> mean_, m2_;
    std::vector<uint16_t> count_;
    ImageMeta meta_;
    CFAPattern cfa_ = CFAPattern::None;  // (master)
    int stacked_ = 0, rejected_ = 0;
    double exposure_ = 0;
    unsigned long epoch_ = 0;  // + 1 by reset (a frame in progress across a reset is dropped)
};

}  // namespace live
}  // namespace astro
