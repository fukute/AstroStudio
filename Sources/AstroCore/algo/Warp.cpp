#include "algo/Warp.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

#include "algo/Demosaic.hpp"
#include "core/Parallel.hpp"

namespace astro {
namespace {

const float kNaN = std::numeric_limits<float>::quiet_NaN();

inline double cubic(double t) {  // Catmull-Rom (a = -0.5)
    t = std::fabs(t);
    if (t < 1) return 1.5 * t * t * t - 2.5 * t * t + 1;
    if (t < 2) return -0.5 * t * t * t + 2.5 * t * t - 4 * t + 2;
    return 0;
}

}  // namespace

// Bayer frame moved through its colours: RCD, a bicubic move of the colour planes, and of each output pixel the
// colour of its place in the pattern. In bands of output rows: each band develops only the part of the frame
// it reads (rcdPiece, the whole frame's value shift), so a frame needs a band's colour planes, not the whole
// frame's twice (36 MP: about 0.9 GB, and RCD's working planes about 2 GB). The same pixels as developing and
// moving the whole frame (only the colour that is kept is computed).
static Image warpCFADemosaic(const Image& in, const Transform2D& T, int outW, int outH) {
    Image out(outW, outH, 1, in.cfa);
    out.meta = in.meta;
    const int W = in.width, H = in.height;
    const float shift = rcdShift(in);
    // output rows of a band: pieces of a few MP (more rows when the move turns the band across the frame)
    const int band = std::max(64, static_cast<int>((size_t(4) << 20) / size_t(std::max(1, outW))));
    for (int y0 = 0; y0 < outH; y0 += band) {
        const int y1 = std::min(outH, y0 + band);
        // the part of the frame these rows read (the move is affine: the corners bound it), with the bicubic's
        // reach (-1 .. +2)
        double minU = 1e300, maxU = -1e300, minV = 1e300, maxV = -1e300;
        for (int k = 0; k < 4; ++k) {
            double u, v;
            T.apply((k & 1) ? outW - 1 : 0, (k & 2) ? y1 - 1 : y0, u, v);
            minU = std::min(minU, u); maxU = std::max(maxU, u);
            minV = std::min(minV, v); maxV = std::max(maxV, v);
        }
        const int rx0 = std::max(0, static_cast<int>(std::floor(minU)) - 2);
        const int rx1 = std::min(W, static_cast<int>(std::ceil(maxU)) + 3);
        const int ry0 = std::max(0, static_cast<int>(std::floor(minV)) - 2);
        const int ry1 = std::min(H, static_cast<int>(std::ceil(maxV)) + 3);
        if (rx1 <= rx0 || ry1 <= ry0) {  // the band is outside the frame
            for (int y = y0; y < y1; ++y) std::fill(out.row(y), out.row(y) + outW, kNaN);
            continue;
        }
        int ox = 0, oy = 0;
        const Image rgb = rcdPiece(in, rx0, ry0, rx1, ry1, shift, ox, oy);
        const int pw = rgb.width, ph = rgb.height;
        parallelFor(y0, y1, [&](int y) {
            float* o = out.row(y);
            for (int x = 0; x < outW; ++x) {
                double u, v;
                T.apply(x, y, u, v);
                const bool inside = u >= -0.5 && v >= -0.5 && u <= W - 0.5 && v <= H - 0.5;
                if (!inside) {
                    o[x] = kNaN;
                    continue;
                }
                const int c = cfaColorAt(in.cfa, x, y);
                const int ix = static_cast<int>(std::floor(u)), iy = static_cast<int>(std::floor(v));
                const double fx = u - ix, fy = v - iy;
                double wx[4], wy[4];
                int xs[4], ys[4];
                for (int k = 0; k < 4; ++k) {
                    wx[k] = cubic(fx - (k - 1));
                    wy[k] = cubic(fy - (k - 1));
                    // the whole frame's edge as before, then the piece's place (inside it by the margin)
                    xs[k] = std::max(0, std::min(pw - 1, std::max(0, std::min(W - 1, ix + k - 1)) - ox));
                    ys[k] = std::max(0, std::min(ph - 1, std::max(0, std::min(H - 1, iy + k - 1)) - oy));
                }
                double s = 0;
                for (int j = 0; j < 4; ++j) {
                    const float* row = rgb.row(ys[j], c);
                    double r = 0;
                    for (int i = 0; i < 4; ++i) r += wx[i] * row[xs[i]];
                    s += wy[j] * r;
                }
                o[x] = static_cast<float>(s);
            }
        }, 4);
    }
    return out;
}

Image warpImage(const Image& in, const Transform2D& T, int outW, int outH, WarpKernel kernel) {
    if (T.isIdentity() && outW == in.width && outH == in.height) return in;
    if (in.isCFA() && kernel == WarpKernel::CFADemosaic) return warpCFADemosaic(in, T, outW, outH);
    Image out(outW, outH, in.channels, in.isCFA() ? in.cfa : CFAPattern::None);
    out.meta = in.meta;
    const int W = in.width, H = in.height;
    const bool cfa = in.isCFA();
    if (cfa) kernel = WarpKernel::CFA;
    else if (kernel == WarpKernel::CFA || kernel == WarpKernel::CFADemosaic) kernel = WarpKernel::Bicubic;

    parallelFor(0, outH, [&](int y) {
        for (int x = 0; x < outW; ++x) {
            double u, v;
            T.apply(x, y, u, v);
            const bool inside = u >= -0.5 && v >= -0.5 && u <= W - 0.5 && v <= H - 0.5;
            if (!inside) {
                for (int c = 0; c < out.channels; ++c) out.at(x, y, c) = kNaN;
                continue;
            }
            const int ix = static_cast<int>(std::floor(u)), iy = static_cast<int>(std::floor(v));
            if (kernel == WarpKernel::CFA) {
                // same-color samples within a tent of radius 2 (= bilinear on the R/B lattice)
                const int color = cfaColorAt(in.cfa, x, y);
                double s = 0, sw = 0;
                for (int j = iy - 1; j <= iy + 2; ++j) {
                    if (j < 0 || j >= H) continue;
                    const double wy = 1.0 - std::fabs(j - v) * 0.5;
                    if (wy <= 0) continue;
                    const float* row = in.row(j);
                    for (int i = ix - 1; i <= ix + 2; ++i) {
                        if (i < 0 || i >= W || cfaColorAt(in.cfa, i, j) != color) continue;
                        const double wx = 1.0 - std::fabs(i - u) * 0.5;
                        if (wx <= 0) continue;
                        s += wx * wy * row[i];
                        sw += wx * wy;
                    }
                }
                out.at(x, y) = sw > 1e-9 ? static_cast<float>(s / sw) : kNaN;
            } else if (kernel == WarpKernel::Bilinear) {
                const double fx = u - ix, fy = v - iy;
                const int x0 = std::max(0, std::min(W - 1, ix)), x1 = std::max(0, std::min(W - 1, ix + 1));
                const int y0 = std::max(0, std::min(H - 1, iy)), y1 = std::max(0, std::min(H - 1, iy + 1));
                for (int c = 0; c < in.channels; ++c) {
                    const double a = in.at(x0, y0, c), b = in.at(x1, y0, c), cc = in.at(x0, y1, c), d = in.at(x1, y1, c);
                    out.at(x, y, c) = static_cast<float>((a * (1 - fx) + b * fx) * (1 - fy) + (cc * (1 - fx) + d * fx) * fy);
                }
            } else {
                const double fx = u - ix, fy = v - iy;
                double wx[4], wy[4];
                int xs[4], ys[4];
                for (int k = 0; k < 4; ++k) {
                    wx[k] = cubic(fx - (k - 1));
                    wy[k] = cubic(fy - (k - 1));
                    xs[k] = std::max(0, std::min(W - 1, ix + k - 1));
                    ys[k] = std::max(0, std::min(H - 1, iy + k - 1));
                }
                for (int c = 0; c < in.channels; ++c) {
                    double s = 0;
                    for (int j = 0; j < 4; ++j) {
                        const float* row = in.row(ys[j], c);
                        double r = 0;
                        for (int i = 0; i < 4; ++i) r += wx[i] * row[xs[i]];
                        s += wy[j] * r;
                    }
                    out.at(x, y, c) = static_cast<float>(s);
                }
            }
        }
    }, 4);
    return out;
}

}  // namespace astro
