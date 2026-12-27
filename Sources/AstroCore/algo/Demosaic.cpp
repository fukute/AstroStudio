#include "algo/Demosaic.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/Parallel.hpp"
#include "core/Progress.hpp"
#include "gpu/Gpu.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

Image superPixel(const Image& in) {
    const int W = in.width / 2, H = in.height / 2;
    Image out(W, H, 3);
    parallelFor(0, H, [&](int y) {
        for (int x = 0; x < W; ++x) {
            float sum[3] = {0, 0, 0};
            int cnt[3] = {0, 0, 0};
            for (int dy = 0; dy < 2; ++dy)
                for (int dx = 0; dx < 2; ++dx) {
                    const int sx = 2 * x + dx, sy = 2 * y + dy;
                    const int c = cfaColorAt(in.cfa, sx, sy);
                    sum[c] += in.at(sx, sy);
                    ++cnt[c];
                }
            for (int c = 0; c < 3; ++c) out.at(x, y, c) = sum[c] / cnt[c];
        }
    }, 16);
    return out;
}

// Bilinear: average of same-colored pixels in the 3x3 neighbourhood
void bilinearRows(const Image& in, Image& out, int y0, int y1) {
    const int W = in.width, H = in.height;
    for (int y = y0; y < y1; ++y) {
        for (int x = 0; x < W; ++x) {
            const int own = cfaColorAt(in.cfa, x, y);
            float sum[3] = {0, 0, 0};
            int cnt[3] = {0, 0, 0};
            for (int dy = -1; dy <= 1; ++dy) {
                const int yy = y + dy;
                if (yy < 0 || yy >= H) continue;
                const float* r = in.row(yy);
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx;
                    if (xx < 0 || xx >= W) continue;
                    const int c = cfaColorAt(in.cfa, xx, yy);
                    if (c == own) continue;
                    sum[c] += r[xx];
                    ++cnt[c];
                }
            }
            for (int c = 0; c < 3; ++c)
                out.at(x, y, c) = (c == own) ? in.at(x, y) : (cnt[c] ? sum[c] / cnt[c] : in.at(x, y));
        }
    }
}

Image bilinear(const Image& in) {
    Image out(in.width, in.height, 3);
    parallelFor(0, in.height, [&](int y) { bilinearRows(in, out, y, y + 1); }, 16);
    return out;
}

inline float sq(float v) { return v * v; }

// Ratio Corrected Demosaicing v2.3 (Luis Sanz Rodriguez).
// Borders (6 px) use bilinear interpolation. Data is shifted to be >= 0 for
// the ratio based green estimation and shifted back afterwards (no clipping).
// the smallest value (at most 0), negated: the shift that makes every value >= 0
float minShift(const Image& in) {
    const int H = in.height, W = in.width;
    std::vector<float> rowMin(static_cast<size_t>(std::max(1, H)), 0.0f);
    parallelFor(0, H, [&](int y) {
        float m = 0.0f;
        const float* r = in.row(y);
        for (int x = 0; x < W; ++x) m = std::min(m, r[x]);
        rowMin[static_cast<size_t>(y)] = m;
    }, 32);
    return -*std::min_element(rowMin.begin(), rowMin.end());
}

// givenShift < 0: the image's own (minShift)
Image rcd(const Image& in, float givenShift = -1.0f) {
    const int W = in.width, H = in.height;
    if (W < 32 || H < 32) return bilinear(in);

    Image out = bilinear(in);
    const size_t N = static_cast<size_t>(W) * H;
    const float shift = givenShift >= 0.0f ? givenShift : minShift(in);

    std::vector<float> cfa(N);
    std::vector<float> rgb[3];
    for (int c = 0; c < 3; ++c) rgb[c].resize(N);
    parallelFor(0, H, [&](int y) {
        const size_t a = static_cast<size_t>(y) * W, e = a + W;
        for (size_t i = a; i < e; ++i) cfa[i] = in.data[i] + shift;
        for (int c = 0; c < 3; ++c) {
            const float* p = out.plane(c);
            for (size_t i = a; i < e; ++i) rgb[c][i] = p[i] + shift;
        }
    }, 32);
    auto color = [&](int x, int y) { return cfaColorAt(in.cfa, x, y); };

    const long w1 = W, w2 = 2L * W, w3 = 3L * W, w4 = 4L * W;
    const float eps = 1e-5f, epssq = 1e-10f;
    const int m = 6;  // interior margin

    // ---- Step 1: vertical / horizontal local discrimination
    std::vector<float> VH(N, 0.5f);
    {
        std::vector<float> bV(N, 0.0f), bH(N, 0.0f);
        parallelFor(3, H - 3, [&](int y) {
            for (int x = 3; x < W - 3; ++x) {
                const long i = static_cast<long>(y) * W + x;
                bV[i] = sq((cfa[i - w3] - cfa[i - w1] - cfa[i + w1] + cfa[i + w3]) - 3.0f * (cfa[i - w2] + cfa[i + w2]) +
                           6.0f * cfa[i]);
                bH[i] = sq((cfa[i - 3] - cfa[i - 1] - cfa[i + 1] + cfa[i + 3]) - 3.0f * (cfa[i - 2] + cfa[i + 2]) +
                           6.0f * cfa[i]);
            }
        }, 16);
        parallelFor(4, H - 4, [&](int y) {
            for (int x = 4; x < W - 4; ++x) {
                const long i = static_cast<long>(y) * W + x;
                const float v = std::max(epssq, bV[i - w1] + bV[i] + bV[i + w1]);
                const float h = std::max(epssq, bH[i - 1] + bH[i] + bH[i + 1]);
                VH[i] = v / (v + h);
            }
        }, 16);
    }

    // ---- Step 2: low pass filter (needed at R/B positions)
    std::vector<float> lpf(N, 0.0f);
    parallelFor(1, H - 1, [&](int y) {
        for (int x = 1; x < W - 1; ++x) {
            if (color(x, y) == 1) continue;
            const long i = static_cast<long>(y) * W + x;
            lpf[i] = cfa[i] + 0.5f * (cfa[i - w1] + cfa[i + w1] + cfa[i - 1] + cfa[i + 1]) +
                     0.25f * (cfa[i - w1 - 1] + cfa[i - w1 + 1] + cfa[i + w1 - 1] + cfa[i + w1 + 1]);
        }
    }, 16);

    auto vhDisc = [&](long i) {
        const float central = VH[i];
        const float neigh = 0.25f * (VH[i - w1 - 1] + VH[i - w1 + 1] + VH[i + w1 - 1] + VH[i + w1 + 1]);
        return std::fabs(0.5f - central) < std::fabs(0.5f - neigh) ? neigh : central;
    };

    // ---- Step 3: green at R/B positions
    parallelFor(m, H - m, [&](int y) {
        for (int x = m; x < W - m; ++x) {
            if (color(x, y) == 1) continue;
            const long i = static_cast<long>(y) * W + x;
            const float c0 = cfa[i];
            const float nG = eps + std::fabs(cfa[i - w1] - cfa[i + w1]) + std::fabs(c0 - cfa[i - w2]) +
                             std::fabs(cfa[i - w1] - cfa[i - w3]) + std::fabs(cfa[i - w2] - cfa[i - w4]);
            const float sG = eps + std::fabs(cfa[i - w1] - cfa[i + w1]) + std::fabs(c0 - cfa[i + w2]) +
                             std::fabs(cfa[i + w1] - cfa[i + w3]) + std::fabs(cfa[i + w2] - cfa[i + w4]);
            const float wG = eps + std::fabs(cfa[i - 1] - cfa[i + 1]) + std::fabs(c0 - cfa[i - 2]) +
                             std::fabs(cfa[i - 1] - cfa[i - 3]) + std::fabs(cfa[i - 2] - cfa[i - 4]);
            const float eG = eps + std::fabs(cfa[i - 1] - cfa[i + 1]) + std::fabs(c0 - cfa[i + 2]) +
                             std::fabs(cfa[i + 1] - cfa[i + 3]) + std::fabs(cfa[i + 2] - cfa[i + 4]);
            const float l = lpf[i];
            const float nE = cfa[i - w1] * 2.0f * l / (eps + l + lpf[i - w2]);
            const float sE = cfa[i + w1] * 2.0f * l / (eps + l + lpf[i + w2]);
            const float wE = cfa[i - 1] * 2.0f * l / (eps + l + lpf[i - 2]);
            const float eE = cfa[i + 1] * 2.0f * l / (eps + l + lpf[i + 2]);
            const float vEst = (sG * nE + nG * sE) / (nG + sG);
            const float hEst = (wG * eE + eG * wE) / (eG + wG);
            const float d = vhDisc(i);
            rgb[1][i] = d * hEst + (1.0f - d) * vEst;
        }
    }, 8);
    lpf.clear();
    lpf.shrink_to_fit();

    // ---- Step 4.1: diagonal (P / Q) discrimination
    std::vector<float> PQ(N, 0.5f);
    {
        std::vector<float> bP(N, 0.0f), bQ(N, 0.0f);
        parallelFor(3, H - 3, [&](int y) {
            for (int x = 3; x < W - 3; ++x) {
                const long i = static_cast<long>(y) * W + x;
                bP[i] = sq((cfa[i - w3 - 3] - cfa[i - w1 - 1] - cfa[i + w1 + 1] + cfa[i + w3 + 3]) -
                           3.0f * (cfa[i - w2 - 2] + cfa[i + w2 + 2]) + 6.0f * cfa[i]);
                bQ[i] = sq((cfa[i - w3 + 3] - cfa[i - w1 + 1] - cfa[i + w1 - 1] + cfa[i + w3 - 3]) -
                           3.0f * (cfa[i - w2 + 2] + cfa[i + w2 - 2]) + 6.0f * cfa[i]);
            }
        }, 16);
        parallelFor(4, H - 4, [&](int y) {
            for (int x = 4; x < W - 4; ++x) {
                const long i = static_cast<long>(y) * W + x;
                const float p = std::max(epssq, bP[i - w1 - 1] + bP[i] + bP[i + w1 + 1]);
                const float q = std::max(epssq, bQ[i - w1 + 1] + bQ[i] + bQ[i + w1 - 1]);
                PQ[i] = p / (p + q);
            }
        }, 16);
    }

    // ---- Step 4.2: R at B and B at R
    parallelFor(m, H - m, [&](int y) {
        for (int x = m; x < W - m; ++x) {
            const int own = color(x, y);
            if (own == 1) continue;
            const int c = 2 - own;
            const long i = static_cast<long>(y) * W + x;
            const float central = PQ[i];
            const float neigh = 0.25f * (PQ[i - w1 - 1] + PQ[i - w1 + 1] + PQ[i + w1 - 1] + PQ[i + w1 + 1]);
            const float d = std::fabs(0.5f - central) < std::fabs(0.5f - neigh) ? neigh : central;
            const std::vector<float>& C = rgb[c];
            const std::vector<float>& G = rgb[1];
            const float nwG = eps + std::fabs(C[i - w1 - 1] - C[i + w1 + 1]) + std::fabs(C[i - w1 - 1] - C[i - w3 - 3]) +
                              std::fabs(G[i] - G[i - w2 - 2]);
            const float neG = eps + std::fabs(C[i - w1 + 1] - C[i + w1 - 1]) + std::fabs(C[i - w1 + 1] - C[i - w3 + 3]) +
                              std::fabs(G[i] - G[i - w2 + 2]);
            const float swG = eps + std::fabs(C[i + w1 - 1] - C[i - w1 + 1]) + std::fabs(C[i + w1 - 1] - C[i + w3 - 3]) +
                              std::fabs(G[i] - G[i + w2 - 2]);
            const float seG = eps + std::fabs(C[i + w1 + 1] - C[i - w1 - 1]) + std::fabs(C[i + w1 + 1] - C[i + w3 + 3]) +
                              std::fabs(G[i] - G[i + w2 + 2]);
            const float nwE = C[i - w1 - 1] - G[i - w1 - 1];
            const float neE = C[i - w1 + 1] - G[i - w1 + 1];
            const float swE = C[i + w1 - 1] - G[i + w1 - 1];
            const float seE = C[i + w1 + 1] - G[i + w1 + 1];
            const float pEst = (nwG * seE + seG * nwE) / (nwG + seG);
            const float qEst = (neG * swE + swG * neE) / (neG + swG);
            rgb[c][i] = G[i] + (1.0f - d) * pEst + d * qEst;
        }
    }, 8);

    // ---- Step 4.3: R and B at G positions
    parallelFor(m, H - m, [&](int y) {
        for (int x = m; x < W - m; ++x) {
            if (color(x, y) != 1) continue;
            const long i = static_cast<long>(y) * W + x;
            const float d = vhDisc(i);
            const std::vector<float>& G = rgb[1];
            for (int c = 0; c <= 2; c += 2) {
                const std::vector<float>& C = rgb[c];
                const float nG = eps + std::fabs(G[i] - G[i - w2]) + std::fabs(C[i - w1] - C[i + w1]) +
                                 std::fabs(C[i - w1] - C[i - w3]);
                const float sG = eps + std::fabs(G[i] - G[i + w2]) + std::fabs(C[i + w1] - C[i - w1]) +
                                 std::fabs(C[i + w1] - C[i + w3]);
                const float wG = eps + std::fabs(G[i] - G[i - 2]) + std::fabs(C[i - 1] - C[i + 1]) +
                                 std::fabs(C[i - 1] - C[i - 3]);
                const float eG = eps + std::fabs(G[i] - G[i + 2]) + std::fabs(C[i + 1] - C[i - 1]) +
                                 std::fabs(C[i + 1] - C[i + 3]);
                const float nE = C[i - w1] - G[i - w1];
                const float sE = C[i + w1] - G[i + w1];
                const float wE = C[i - 1] - G[i - 1];
                const float eE = C[i + 1] - G[i + 1];
                const float vEst = (nG * sE + sG * nE) / (nG + sG);
                const float hEst = (eG * wE + wG * eE) / (eG + wG);
                rgb[c][i] = G[i] + (1.0f - d) * vEst + d * hEst;
            }
        }
    }, 8);
    // (writing rgb[0]/rgb[2] at G positions only reads R/B positions: no race)

    parallelFor(0, H, [&](int y) {
        const size_t a = static_cast<size_t>(y) * W, e = a + W;
        for (int c = 0; c < 3; ++c) {
            float* p = out.plane(c);
            for (size_t i = a; i < e; ++i) p[i] = rgb[c][i] - shift;
        }
    }, 32);
    return out;
}

// RCD of a whole image (GPU when it is on: the same algorithm, checked against the CPU code)
Image rcdWhole(const Image& in, float shift) {
    Image out;
    if (!(gpu::enabled() && gpu::demosaicRCD(in, out, shift))) out = rcd(in, shift);
    return out;
}

// the margin of a piece beyond the part it is for: more than RCD's reach (its steps read up to about 15 px
// away, its edge rows are bilinear) and the bicubic warp's (2 px)
constexpr int kPieceMargin = 32;
// rows of a band: pieces of about this many pixels (RCD holds about 14 planes of a piece at a time)
constexpr size_t kBandPixels = size_t(4) << 20;

}  // namespace

float rcdShift(const Image& cfa) {
    return cfa.width >= 32 && cfa.height >= 32 ? minShift(cfa) : 0.0f;
}

Image rcdPiece(const Image& in, int x0, int y0, int x1, int y1, float shift, int& ox, int& oy) {
    const int W = in.width, H = in.height;
    int px0 = std::max(0, x0 - kPieceMargin) & ~1, py0 = std::max(0, y0 - kPieceMargin) & ~1;
    int px1 = std::min(W, x1 + kPieceMargin), py1 = std::min(H, y1 + kPieceMargin);
    // RCD needs 32 x 32 (smaller: bilinear)
    if (px1 - px0 < 32) { px1 = std::min(W, px0 + 32); px0 = std::max(0, px1 - 32) & ~1; }
    if (py1 - py0 < 32) { py1 = std::min(H, py0 + 32); py0 = std::max(0, py1 - 32) & ~1; }
    ox = px0;
    oy = py0;
    if (px0 == 0 && py0 == 0 && px1 == W && py1 == H) return rcdWhole(in, shift);
    Image piece(px1 - px0, py1 - py0, 1, in.cfa);  // (even offset: the same pattern)
    parallelFor(py0, py1, [&](int y) {
        std::copy(in.row(y) + px0, in.row(y) + px1, piece.row(y - py0));
    }, 32);
    return rcdWhole(piece, shift);
}

Image demosaicRows(int W, int H, CFAPattern cfa, DemosaicMethod method, float shift, int y0, int y1,
                   const std::function<void(int y, float* dst)>& row, int& oy) {
    int a, b;  // the rows of the mosaic needed (from an even row: the pattern stays)
    if (method == DemosaicMethod::SuperPixel) {
        a = 2 * y0;
        b = 2 * y1;
        oy = y0;
    } else {
        const int margin = method == DemosaicMethod::RCD ? kPieceMargin : 2;
        a = std::max(0, y0 - margin) & ~1;
        b = std::min(H, y1 + margin);
        if (method == DemosaicMethod::RCD && b - a < 32) {  // RCD needs 32 rows (fewer: bilinear)
            b = std::min(H, a + 32);
            a = std::max(0, b - 32) & ~1;
        }
        oy = a;
    }
    Image piece(W, b - a, 1, cfa);
    parallelFor(a, b, [&](int y) { row(y, piece.row(y - a)); }, 16);
    switch (method) {
        case DemosaicMethod::SuperPixel: return superPixel(piece);
        case DemosaicMethod::Bilinear: return bilinear(piece);
        case DemosaicMethod::RCD: break;
    }
    return rcdWhole(piece, shift);
}

Image demosaicRCDWhole(const Image& in) {
    if (!in.isCFA()) throw ProcessError(tr("ベイヤー配列の画像ではありません"));
    Image out = rcdWhole(in, rcdShift(in));
    out.meta = in.meta;
    out.cfa = CFAPattern::None;
    return out;
}

namespace {
// RCD in bands of rows: a band's piece at a time instead of the whole image's working planes
Image rcdBands(const Image& in) {
    const int W = in.width, H = in.height;
    const int band = std::max(64, static_cast<int>(kBandPixels / size_t(std::max(1, W))));
    if (H <= band + band / 2) return rcdWhole(in, rcdShift(in));
    const float shift = rcdShift(in);
    Image out(W, H, 3);
    for (int y0 = 0; y0 < H; y0 += band) {
        const int y1 = std::min(H, y0 + band);
        int ox = 0, oy = 0;
        const Image p = rcdPiece(in, 0, y0, W, y1, shift, ox, oy);
        parallelFor(y0, y1, [&](int y) {
            for (int c = 0; c < 3; ++c) std::copy(p.row(y - oy, c) + (0 - ox), p.row(y - oy, c) + (W - ox), out.row(y, c));
        }, 16);
    }
    return out;
}
}  // namespace

Image demosaic(const Image& in, DemosaicMethod method) {
    if (!in.isCFA()) throw ProcessError(tr("ベイヤー配列の画像ではありません"));
    Image out;
    switch (method) {
        case DemosaicMethod::SuperPixel: out = superPixel(in); break;
        case DemosaicMethod::Bilinear: out = bilinear(in); break;
        case DemosaicMethod::RCD: out = rcdBands(in); break;
    }
    out.meta = in.meta;
    out.cfa = CFAPattern::None;
    return out;
}

}  // namespace astro
