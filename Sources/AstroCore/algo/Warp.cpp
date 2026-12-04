#include "algo/Warp.hpp"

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

Image warpImage(const Image& in, const Transform2D& T, int outW, int outH, WarpKernel kernel) {
    if (T.isIdentity() && outW == in.width && outH == in.height) return in;
    if (in.isCFA() && kernel == WarpKernel::CFADemosaic) {
        const Image rgb = demosaic(in, DemosaicMethod::RCD);
        const Image w = warpImage(rgb, T, outW, outH, WarpKernel::Bicubic);
        Image out(outW, outH, 1, in.cfa);
        out.meta = in.meta;
        parallelFor(0, outH, [&](int y) {
            for (int x = 0; x < outW; ++x) out.at(x, y) = w.at(x, y, cfaColorAt(in.cfa, x, y));
        }, 16);
        return out;
    }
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
