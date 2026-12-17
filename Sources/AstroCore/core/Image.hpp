// AstroStudio core - image container
// Portable C++17 (macOS / Windows / Linux). No platform headers here.
#pragma once

#include <utility>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <atomic>
#include <vector>

namespace astro {

// ---------------------------------------------------------------------------
// Bayer (CFA) pattern. The name describes the 2x2 cell starting at (x=0, y=0)
// in the stored row order (row 0 = first row of the data buffer).
// ---------------------------------------------------------------------------
enum class CFAPattern : int { None = 0, RGGB = 1, BGGR = 2, GRBG = 3, GBRG = 4 };

// Color index: 0 = R, 1 = G, 2 = B
inline int cfaColorAt(CFAPattern p, int x, int y) {
    // order of cells: (0,0) (1,0) (0,1) (1,1)
    static const int table[5][4] = {
        {1, 1, 1, 1},  // None (treated as single group)
        {0, 1, 1, 2},  // RGGB
        {2, 1, 1, 0},  // BGGR
        {1, 0, 2, 1},  // GRBG
        {1, 2, 0, 1},  // GBRG
    };
    return table[static_cast<int>(p)][((y & 1) << 1) | (x & 1)];
}

CFAPattern cfaFromColors(int c00, int c10, int c01, int c11);
// Pattern seen when the image origin is moved by (dx, dy) (e.g. crop or FITS XBAYROFF)
CFAPattern cfaShift(CFAPattern p, int dx, int dy);
// Pattern after a vertical flip of an image with the given height
CFAPattern cfaFlipVertical(CFAPattern p, int height);
const char* cfaName(CFAPattern p);
CFAPattern cfaFromName(const std::string& name);

namespace testing {
// Tests of running out of memory: every n-th picture of 1 MB or more fails as if the memory had run out
// (std::bad_alloc; 0: never). ASTRO_FAIL_ALLOC=n in the environment, or as_test_fail_allocations.
extern std::atomic<int> failEvery;
void allocating(size_t bytes);
// a frame done again alone after running out of memory: not failed again (the memory is free then)
void spare(bool on);
}  // namespace testing

class Image;
class FrameMeasures;  // core/FrameMeasures.hpp

// ---------------------------------------------------------------------------
// Metadata carried with every frame
// ---------------------------------------------------------------------------
// The ground of a landscape (time-lapse: the ridge traced once on the photo). Processes meant for the sky
// (star enhance, gradient removal) leave it alone.
struct GroundLine {
    std::vector<std::pair<double, double>> points;  // the ridge: (x, y) fractions of the photo, by x
    double feather = 0.004;                         // its soft edge (fraction of the photo height)
    double lineY(double x) const;                   // the ridge at x (beyond the ends: level)
    double weight(double px, double py) const;      // 0 (sky) .. 1 (ground) at a photo position
};

struct ImageMeta {
    std::string sourcePath;
    std::string sourceFormat;  // "FITS", "RAW", "DNG"
    std::string camera;
    std::string dateObs;       // ISO 8601
    std::string filter;
    std::string imageType;     // LIGHT / DARK / FLAT / BIAS ...
    std::string rowOrder;      // FITS ROWORDER as read ("TOP-DOWN" / "BOTTOM-UP" / "")
    double exposure = 0.0;     // seconds
    double iso = 0.0;
    double gain = NAN;
    double temperature = NAN;  // sensor temperature (deg C)
    float blackLevel[3] = {0, 0, 0};  // normalized [0..1], per color R,G,B
    float whiteLevel = 1.0f;          // normalized saturation level
    float camMul[3] = {1, 1, 1};      // as-shot white balance multipliers (G = 1)
    float rgbCam[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};  // camera -> sRGB (linear)
    bool hasColorMatrix = false;
    int stackCount = 1;
    // true after a tone stretch (auto stretch, curves, levels with a midtone ...): the values are
    // meant to be looked at as they are. Linear data (false) is stretched for display only.
    bool displayReferred = false;
    // 1 = full resolution; < 1 for downscaled previews (spatial filters scale their radii)
    double previewScale = 1.0;
    // Position of this image in the full-resolution frame (detail crops). fullWidth == 0: the image
    // is the whole frame. Used by processes whose result depends on the position (gradient model,
    // local histogram tiles) so that a crop is processed exactly like that part of the whole image.
    int originX = 0, originY = 0, fullWidth = 0, fullHeight = 0;
    // For crops used by detail previews: the whole image (downscaled). Components that
    // need global statistics (auto black point, background, star colors) use it.
    std::shared_ptr<const Image> statsSource;
    // Previews and detail crops: measurements of the whole frame they come from (FrameMeasures.hpp),
    // so that global values (statistics, stars, background model) are the same as on the full image
    std::shared_ptr<FrameMeasures> frame;
    // Where this image lies on the photo it was made from (time-lapse; for the ground): the photo position
    // (fractions of its width / height) of the point (X, Y) of this image (the centre of pixel x is x + 0.5)
    // is (photoMap[0] X + photoMap[1] Y + photoMap[2], photoMap[3] X + photoMap[4] Y + photoMap[5]).
    // Kept by the resizes and the crop. hasPhotoMap false: not known.
    bool hasPhotoMap = false;
    double photoMap[6] = {1, 0, 0, 0, 1, 0};
    std::shared_ptr<const GroundLine> ground;
    std::vector<std::string> history;
    // more FITS keywords to write (key, value: a number or text), e.g. OFFSET, SITELAT, XPIXSZ
    std::vector<std::pair<std::string, std::string>> fitsCards;
};

// ---------------------------------------------------------------------------
// Image: float32, planar storage. Values are normalized so that the full
// range of the sensor ADC (16 bit) maps to [0..1]. Calibrated data may go
// slightly negative; that is intentional (no clipping during processing).
//   channels == 1 && cfa != None : Bayer mosaic (un-debayered)
//   channels == 1 && cfa == None : monochrome
//   channels == 3               : RGB planes
// ---------------------------------------------------------------------------
class Image {
public:
    int width = 0;
    int height = 0;
    int channels = 1;
    CFAPattern cfa = CFAPattern::None;
    ImageMeta meta;
    std::vector<float> data;

    Image() = default;
    Image(int w, int h, int c, CFAPattern p = CFAPattern::None) { resize(w, h, c, p); }

    void resize(int w, int h, int c, CFAPattern p = CFAPattern::None) {
        width = w; height = h; channels = c; cfa = p;
        const size_t n = static_cast<size_t>(w) * h * c;
        if (testing::failEvery.load(std::memory_order_relaxed) > 0) testing::allocating(n * sizeof(float));
        data.assign(n, 0.0f);
    }

    size_t planeSize() const { return static_cast<size_t>(width) * height; }
    float* plane(int c) { return data.data() + planeSize() * c; }
    const float* plane(int c) const { return data.data() + planeSize() * c; }
    float* row(int y, int c = 0) { return plane(c) + static_cast<size_t>(y) * width; }
    const float* row(int y, int c = 0) const { return plane(c) + static_cast<size_t>(y) * width; }
    float& at(int x, int y, int c = 0) { return plane(c)[static_cast<size_t>(y) * width + x]; }
    float at(int x, int y, int c = 0) const { return plane(c)[static_cast<size_t>(y) * width + x]; }

    bool isCFA() const { return channels == 1 && cfa != CFAPattern::None; }
    bool empty() const { return data.empty(); }

    // Number of statistic groups: 3 colors for CFA, otherwise one per plane.
    int groupCount() const { return isCFA() ? 3 : channels; }
    // Group of a sample (plane c, pixel x,y)
    int groupOf(int x, int y, int c) const { return isCFA() ? cfaColorAt(cfa, x, y) : c; }

    bool sameGeometry(const Image& o) const {
        return width == o.width && height == o.height && channels == o.channels;
    }
    size_t byteSize() const { return data.size() * sizeof(float); }
};

using ImagePtr = std::shared_ptr<Image>;

// Copy of the region (x, y, w, h), clamped to the image. The Bayer pattern is adjusted.
Image cropImage(const Image& img, int x, int y, int w, int h);

// RAW: takes the black level (pedestal of the sensor, meta.blackLevel per colour) off the data once
// and records that it is gone (blackLevel = 0, whiteLevel lowered by it). Colour development, white
// balance, colour matrix and flat correction need the data without it (gains would colour the black).
// Returns false when there was none.
bool subtractBlackLevel(Image& img);

// Normalized frame coordinates (-1 .. 1 over the whole frame) of the centre of pixel (x, y)
inline void frameCoord(const Image& img, double x, double y, double& u, double& v) {
    const bool crop = img.meta.fullWidth > 0;
    const double W = crop ? img.meta.fullWidth : img.width, H = crop ? img.meta.fullHeight : img.height;
    const double X = (crop ? img.meta.originX : 0) + x + 0.5, Y = (crop ? img.meta.originY : 0) + y + 0.5;
    u = 2.0 * X / W - 1.0;
    v = 2.0 * Y / H - 1.0;
}

// ---- the photo map and the ground (see ImageMeta::photoMap, ::ground)
// the image covers the whole photo (w x h pixels)
void setPhotoMap(ImageMeta& m, int w, int h);
// resized from inW x inH to outW x outH (the same part of the photo)
void scalePhotoMap(ImageMeta& m, int inW, int inH, int outW, int outH);
// cropped: the point P of the result is A P + t of the input (pixel units)
void composePhotoMap(ImageMeta& m, const double A[4], const double t[2]);
// cropped like geometry.crop: an ow x oh rectangle centred at (cx, cy) of the input, turned by the angle
// (cos, sin), mirrored; aligned: whole pixels from (x0, y0)
void cropPhotoMap(ImageMeta& m, double cx, double cy, int ow, int oh, double cs, double sn, bool flipH, bool flipV,
                  bool aligned, int x0, int y0);
// the ground weight (0 sky .. 1 ground) of each pixel; empty when the image has no ground line or no photo map
std::vector<float> groundWeights(const Image& img);
inline bool hasGround(const Image& img) {
    return img.meta.ground && img.meta.hasPhotoMap && img.meta.ground->points.size() >= 2;
}

// Image to take global statistics from (see ImageMeta::statsSource)
inline const Image& statsImage(const Image& img) { return img.meta.statsSource ? *img.meta.statsSource : img; }

}  // namespace astro
