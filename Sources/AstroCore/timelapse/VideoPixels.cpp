#include "timelapse/VideoPixels.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "algo/ColorSpace.hpp"
#include "core/Parallel.hpp"

namespace astro {
namespace video {
namespace {

// the shown value of channel c at (x, y): 0..1
inline float shown(const Image& img, int x, int y, int c, bool disp) {
    float v = img.at(x, y, img.channels >= 3 ? c : 0);
    if (v != v) v = 0;
    v = std::min(1.0f, std::max(0.0f, v));
    return disp ? v : linearToSrgb(v);
}

inline uint16_t word10(double v, double lo, double range) {
    const long q = std::lround(lo + range * v);
    return uint16_t(std::min<long>(1023, std::max<long>(0, q)) << 6);
}

// BT.709
constexpr double kR = 0.2126, kB = 0.0722, kG = 1 - kR - kB;

}  // namespace

void toARGB64BE(const Image& img, uint8_t* out, size_t stride) {
    const bool disp = img.meta.displayReferred;
    parallelFor(0, img.height, [&](int y) {
        uint8_t* row = out + size_t(y) * stride;
        for (int x = 0; x < img.width; ++x) {
            uint8_t* p = row + size_t(x) * 8;
            p[0] = 0xff;
            p[1] = 0xff;
            for (int c = 0; c < 3; ++c) {
                const uint16_t v = uint16_t(std::lround(shown(img, x, y, c, disp) * 65535.0f));
                p[2 + 2 * c] = uint8_t(v >> 8);
                p[3 + 2 * c] = uint8_t(v & 0xff);
            }
        }
    }, 16);
}

void toYUV420P10(const Image& img, uint8_t* yPlane, size_t yStride, uint8_t* uvPlane, size_t uvStride, bool full) {
    const bool disp = img.meta.displayReferred;
    const int w = img.width, h = img.height;
    // video range: Y 64..940, C 64..960 (centre 512); full range: 0..1023
    const double yLo = full ? 0 : 64, yRange = full ? 1023 : 876, cRange = full ? 1023 : 896;
    parallelFor(0, (h + 1) / 2, [&](int by) {
        for (int bx = 0; bx < (w + 1) / 2; ++bx) {
            double sr = 0, sg = 0, sb = 0;
            int n = 0;
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) {
                    const int x = std::min(w - 1, 2 * bx + dx), y = std::min(h - 1, 2 * by + dy);
                    const double r = shown(img, x, y, 0, disp), g = shown(img, x, y, 1, disp), b = shown(img, x, y, 2, disp);
                    if (2 * bx + dx < w && 2 * by + dy < h) {
                        const double Y = kR * r + kG * g + kB * b;
                        uint16_t* py = reinterpret_cast<uint16_t*>(yPlane + size_t(2 * by + dy) * yStride);
                        py[2 * bx + dx] = word10(Y, yLo, yRange);
                    }
                    sr += r;
                    sg += g;
                    sb += b;
                    ++n;
                }
            sr /= n;
            sg /= n;
            sb /= n;
            const double Y = kR * sr + kG * sg + kB * sb;
            const double cb = (sb - Y) / (2 * (1 - kB)), cr = (sr - Y) / (2 * (1 - kR));
            uint16_t* puv = reinterpret_cast<uint16_t*>(uvPlane + size_t(by) * uvStride);
            puv[2 * bx] = word10(cb, 512, cRange);
            puv[2 * bx + 1] = word10(cr, 512, cRange);
        }
    }, 8);
}

namespace {
struct Tap {
    int i[4];
    float w[4];
};

// Catmull-Rom taps of each output position along one direction (from n to m samples)
std::vector<Tap> taps(int n, int m) {
    std::vector<Tap> t(static_cast<size_t>(m));
    const double k = double(n) / double(m);
    for (int x = 0; x < m; ++x) {
        const double f = (x + 0.5) * k - 0.5;
        const int i = int(std::floor(f));
        const double u = f - i, u2 = u * u, u3 = u2 * u;
        Tap& a = t[size_t(x)];
        a.w[0] = float(-0.5 * u3 + u2 - 0.5 * u);
        a.w[1] = float(1.5 * u3 - 2.5 * u2 + 1);
        a.w[2] = float(-1.5 * u3 + 2 * u2 + 0.5 * u);
        a.w[3] = float(0.5 * u3 - 0.5 * u2);
        for (int j = 0; j < 4; ++j) a.i[j] = std::min(n - 1, std::max(0, i - 1 + j));
    }
    return t;
}
}  // namespace

void fromBGRA8(const uint8_t* src, int width, int height, size_t stride, int outWidth, int outHeight, uint16_t* out) {
    if (!src || !out || width <= 0 || height <= 0 || outWidth <= 0 || outHeight <= 0) return;
    // rows of RGB (float), resampled across when the width changes
    const std::vector<Tap> tx = outWidth != width ? taps(width, outWidth) : std::vector<Tap>();
    std::vector<float> rows(size_t(height) * outWidth * 3);
    parallelFor(0, height, [&](int y) {
        const uint8_t* row = src + size_t(y) * stride;
        float* d = &rows[size_t(y) * outWidth * 3];
        if (tx.empty()) {
            for (int x = 0; x < width; ++x) {
                d[x * 3] = row[x * 4 + 2];
                d[x * 3 + 1] = row[x * 4 + 1];
                d[x * 3 + 2] = row[x * 4];
            }
            return;
        }
        for (int x = 0; x < outWidth; ++x) {
            const Tap& a = tx[size_t(x)];
            for (int c = 0; c < 3; ++c) {
                const int ch = 2 - c;  // B G R A
                d[x * 3 + c] = a.w[0] * row[a.i[0] * 4 + ch] + a.w[1] * row[a.i[1] * 4 + ch] + a.w[2] * row[a.i[2] * 4 + ch] +
                               a.w[3] * row[a.i[3] * 4 + ch];
            }
        }
    }, 16);
    auto put = [](float v) { return uint16_t(std::lround(std::min(255.0f, std::max(0.0f, v)) * 257.0f)); };
    if (outHeight == height) {
        parallelFor(0, height, [&](int y) {
            const float* s = &rows[size_t(y) * outWidth * 3];
            uint16_t* d = out + size_t(y) * outWidth * 3;
            for (int k = 0; k < outWidth * 3; ++k) d[k] = put(s[k]);
        }, 16);
        return;
    }
    const std::vector<Tap> ty = taps(height, outHeight);
    parallelFor(0, outHeight, [&](int y) {
        const Tap& a = ty[size_t(y)];
        const float* r0 = &rows[size_t(a.i[0]) * outWidth * 3];
        const float* r1 = &rows[size_t(a.i[1]) * outWidth * 3];
        const float* r2 = &rows[size_t(a.i[2]) * outWidth * 3];
        const float* r3 = &rows[size_t(a.i[3]) * outWidth * 3];
        uint16_t* d = out + size_t(y) * outWidth * 3;
        for (int k = 0; k < outWidth * 3; ++k) d[k] = put(a.w[0] * r0[k] + a.w[1] * r1[k] + a.w[2] * r2[k] + a.w[3] * r3[k]);
    }, 16);
}

}  // namespace video
}  // namespace astro
