#include "core/Image.hpp"
#include "core/Parallel.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <new>

namespace astro {

namespace testing {
namespace {
int fromEnvironment() {
    const char* v = std::getenv("ASTRO_FAIL_ALLOC");
    return v ? std::max(0, std::atoi(v)) : 0;
}
std::atomic<long long> counted{0};
thread_local bool spared = false;
}  // namespace
std::atomic<int> failEvery{fromEnvironment()};
void allocating(size_t bytes) {
    const int every = failEvery.load(std::memory_order_relaxed);
    if (every <= 0 || spared || bytes < (size_t(1) << 20)) return;
    if (++counted % every == 0) throw std::bad_alloc();
}
void spare(bool on) { spared = on; }
}  // namespace testing


CFAPattern cfaFromColors(int c00, int c10, int c01, int c11) {
    for (int p = 1; p <= 4; ++p) {
        auto pat = static_cast<CFAPattern>(p);
        if (cfaColorAt(pat, 0, 0) == c00 && cfaColorAt(pat, 1, 0) == c10 &&
            cfaColorAt(pat, 0, 1) == c01 && cfaColorAt(pat, 1, 1) == c11)
            return pat;
    }
    return CFAPattern::None;
}

CFAPattern cfaShift(CFAPattern p, int dx, int dy) {
    if (p == CFAPattern::None) return p;
    auto c = [&](int x, int y) { return cfaColorAt(p, x + dx, y + dy); };
    // use (dx & 1) semantics also for negative offsets
    return cfaFromColors(c(0, 0), c(1, 0), c(0, 1), c(1, 1));
}

CFAPattern cfaFlipVertical(CFAPattern p, int height) {
    if (p == CFAPattern::None) return p;
    // new row y corresponds to old row (height-1-y)
    auto c = [&](int x, int y) { return cfaColorAt(p, x, height - 1 - y); };
    return cfaFromColors(c(0, 0), c(1, 0), c(0, 1), c(1, 1));
}

const char* cfaName(CFAPattern p) {
    switch (p) {
        case CFAPattern::RGGB: return "RGGB";
        case CFAPattern::BGGR: return "BGGR";
        case CFAPattern::GRBG: return "GRBG";
        case CFAPattern::GBRG: return "GBRG";
        default: return "NONE";
    }
}

CFAPattern cfaFromName(const std::string& name) {
    std::string s;
    for (char ch : name)
        if (!std::isspace(static_cast<unsigned char>(ch))) s += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (s == "RGGB") return CFAPattern::RGGB;
    if (s == "BGGR") return CFAPattern::BGGR;
    if (s == "GRBG") return CFAPattern::GRBG;
    if (s == "GBRG") return CFAPattern::GBRG;
    return CFAPattern::None;
}

Image cropImage(const Image& img, int x, int y, int w, int h) {
    x = std::max(0, std::min(x, img.width));
    y = std::max(0, std::min(y, img.height));
    w = std::max(0, std::min(w, img.width - x));
    h = std::max(0, std::min(h, img.height - y));
    Image out(w, h, img.channels, img.cfa == CFAPattern::None ? CFAPattern::None : cfaShift(img.cfa, x, y));
    for (int c = 0; c < img.channels; ++c)
        for (int yy = 0; yy < h; ++yy) {
            const float* s = img.row(y + yy, c) + x;
            std::copy(s, s + w, out.row(yy, c));
        }
    out.meta = img.meta;
    return out;
}

bool subtractBlackLevel(Image& img) {
    float* bl = img.meta.blackLevel;
    if (bl[0] == 0.0f && bl[1] == 0.0f && bl[2] == 0.0f) return false;
    const int groups = img.groupCount();
    for (int c = 0; c < img.channels; ++c)
        for (int y = 0; y < img.height; ++y) {
            float* r = img.row(y, c);
            if (img.isCFA()) {
                const float b0 = bl[cfaColorAt(img.cfa, 0, y)], b1 = bl[cfaColorAt(img.cfa, 1, y)];
                for (int x = 0; x + 1 < img.width; x += 2) { r[x] -= b0; r[x + 1] -= b1; }
                if (img.width & 1) r[img.width - 1] -= b0;
            } else {
                const float b = bl[std::min(c, groups - 1)];
                for (int x = 0; x < img.width; ++x) r[x] -= b;
            }
        }
    const float mean = (bl[0] + bl[1] + bl[2]) / 3.0f;
    img.meta.whiteLevel = std::max(1e-6f, img.meta.whiteLevel - mean);
    for (int k = 0; k < 3; ++k) bl[k] = 0.0f;
    img.meta.history.push_back("black level subtracted");
    return true;
}

// ---- the photo map and the ground ------------------------------------------------------------

double GroundLine::lineY(double x) const {
    if (points.empty()) return 2.0;
    if (x <= points.front().first) return points.front().second;
    if (x >= points.back().first) return points.back().second;
    const auto it = std::lower_bound(points.begin(), points.end(), x,
                                     [](const std::pair<double, double>& p, double v) { return p.first < v; });
    const auto& b = *it;
    const auto& a = *(it - 1);
    const double t = b.first > a.first ? (x - a.first) / (b.first - a.first) : 0.0;
    return a.second + t * (b.second - a.second);
}

double GroundLine::weight(double px, double py) const {
    const double f = std::max(1e-6, feather);
    const double t = std::min(1.0, std::max(0.0, 0.5 + (py - lineY(px)) / f));
    return t * t * (3.0 - 2.0 * t);  // smooth across the edge
}

void setPhotoMap(ImageMeta& m, int w, int h) {
    m.hasPhotoMap = w > 0 && h > 0;
    const double M[6] = {1.0 / std::max(1, w), 0, 0, 0, 1.0 / std::max(1, h), 0};
    std::copy(M, M + 6, m.photoMap);
}

void scalePhotoMap(ImageMeta& m, int inW, int inH, int outW, int outH) {
    if (!m.hasPhotoMap || outW <= 0 || outH <= 0) return;
    const double sx = double(inW) / outW, sy = double(inH) / outH;
    m.photoMap[0] *= sx;
    m.photoMap[3] *= sx;
    m.photoMap[1] *= sy;
    m.photoMap[4] *= sy;
}

void composePhotoMap(ImageMeta& m, const double A[4], const double t[2]) {
    if (!m.hasPhotoMap) return;
    const double* M = m.photoMap;
    const double out[6] = {M[0] * A[0] + M[1] * A[2], M[0] * A[1] + M[1] * A[3], M[0] * t[0] + M[1] * t[1] + M[2],
                           M[3] * A[0] + M[4] * A[2], M[3] * A[1] + M[4] * A[3], M[3] * t[0] + M[4] * t[1] + M[5]};
    std::copy(out, out + 6, m.photoMap);
}

void cropPhotoMap(ImageMeta& m, double cx, double cy, int ow, int oh, double cs, double sn, bool flipH, bool flipV,
                  bool aligned, int x0, int y0) {
    // the point (u, v) of the result: mirrored u' = s u + o; then input = (cx, cy) + R (u' - ow/2, v' - oh/2)
    const double sh = flipH ? -1 : 1, sv = flipV ? -1 : 1, oh_ = flipH ? ow : 0, ov = flipV ? oh : 0;
    double A[4], t[2];
    if (aligned) {
        A[0] = sh, A[1] = 0, A[2] = 0, A[3] = sv;
        t[0] = x0 + oh_;
        t[1] = y0 + ov;
    } else {
        A[0] = cs * sh, A[1] = -sn * sv, A[2] = sn * sh, A[3] = cs * sv;
        const double lx = oh_ - ow / 2.0, ly = ov - oh / 2.0;
        t[0] = cx + cs * lx - sn * ly;
        t[1] = cy + sn * lx + cs * ly;
    }
    composePhotoMap(m, A, t);
}

std::vector<float> groundWeights(const Image& img) {
    std::vector<float> w;
    if (!hasGround(img)) return w;
    w.resize(img.planeSize());
    const GroundLine& g = *img.meta.ground;
    const double* M = img.meta.photoMap;
    const bool crop = img.meta.fullWidth > 0;  // a detail crop: its place in the frame
    const double ox = crop ? img.meta.originX : 0, oy = crop ? img.meta.originY : 0;
    parallelFor(0, img.height, [&](int y) {
        for (int x = 0; x < img.width; ++x) {
            const double X = ox + x + 0.5, Y = oy + y + 0.5;
            w[size_t(y) * img.width + x] =
                float(g.weight(M[0] * X + M[1] * Y + M[2], M[3] * X + M[4] * Y + M[5]));
        }
    }, 32);
    return w;
}

}  // namespace astro
