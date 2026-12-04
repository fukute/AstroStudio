// Frames of the Moon, the Sun and planets: a video (SER, uncompressed AVI) or a series of photos,
// read frame by frame (random access, the same size). Videos compressed for viewing (MP4, MOV) are
// decoded by the app and handed over frame by frame (CallbackSource).
#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/Image.hpp"

namespace astro {
namespace lucky {

class FrameSource {
public:
    virtual ~FrameSource() = default;
    virtual int count() const = 0;
    int width() const { return width_; }
    int height() const { return height_; }
    // a frame as an image 0..1 (mono, Bayer mosaic or RGB); thread-safe
    virtual bool frame(int index, Image& out, std::string& error) = 0;
    // "SER  640×480  モノクロ 8 bit  5000 フレーム"
    virtual std::string description() const;

    // the camera's mosaic of a mono stream (an AVI or SER recorded as "mono" from a colour camera)
    void setBayer(CFAPattern p) { bayer_ = p; }
    CFAPattern bayer() const { return bayer_; }
    bool isColor() const { return color_; }
    int bits() const { return bits_; }
    double fps() const { return fps_; }
    // seconds from the first frame (SER with time stamps); empty when unknown
    const std::vector<double>& times() const { return times_; }
    const std::string& kind() const { return kind_; }

protected:
    int width_ = 0, height_ = 0, bits_ = 8;
    bool color_ = false;
    double fps_ = 0;
    std::vector<double> times_;
    CFAPattern bayer_ = CFAPattern::None;
    std::string kind_;
    void finish(Image& img) const;  // the mosaic of a mono frame
};

// .ser / .avi (uncompressed: 8-bit mono / palette, Y800, Y16, RGB 24 / 32, YUY2, UYVY)
std::unique_ptr<FrameSource> openVideo(const std::string& path, std::string& error);

// photos (FITS, TIFF, PNG, JPEG, RAW …) of the same size
std::unique_ptr<FrameSource> imageSource(const std::vector<std::string>& paths, std::string& error);

// frames handed over by the app (a video it decodes); frame(index) must return a new image or false
std::unique_ptr<FrameSource> callbackSource(int count, int width, int height, bool color, double fps,
                                            std::function<bool(int, Image&, std::string&)> frame,
                                            const std::string& kind);

// a SER file (tests, and saving the frames of a video): mono / Bayer (channels 1) or RGB, 8 or 16 bit
bool writeSer(const std::string& path, const std::vector<Image>& frames, int bits, std::string& error,
              const std::vector<double>& times = {});
// an uncompressed AVI: 8-bit mono (Y800) or 24-bit RGB (tests)
bool writeAvi(const std::string& path, const std::vector<Image>& frames, double fps, std::string& error);

}  // namespace lucky
}  // namespace astro
