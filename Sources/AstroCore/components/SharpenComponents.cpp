// Group 4: sharpening and star processes
//  シャープ（アンシャープマスク）, マルチバンド・シャープ（ウェーブレット）, スターシャープ,
//  スターエンハンス（微光星の強調）, 青ハロ除去, デコンボリューション（Richardson-Lucy）
#include <cstdlib>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <sstream>

#include "algo/Align.hpp"
#include "algo/Filters.hpp"
#include "algo/SeenColour.hpp"
#include "algo/StarDetect.hpp"
#include "algo/ToneCurve.hpp"
#include "algo/Wavelet.hpp"
#include "components/FrameStars.hpp"
#include "core/FrameMeasures.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

std::string f3(double v) {
    std::ostringstream os;
    os.precision(3);
    os << std::fixed << v;
    return os.str();
}

// luminance of the colours as they look (Balance)
std::vector<float> balancedLuminance(const Image& img, const Balance& b) {
    if (!b.on) return luminancePlane(img);
    const size_t n = img.planeSize();
    std::vector<float> L(n);
    const float* R = img.plane(0);
    const float* G = img.plane(1);
    const float* B = img.plane(2);
    parallelFor(0, img.height, [&](int y) {
        for (size_t i = size_t(y) * img.width, e = i + img.width; i < e; ++i)
            L[i] = luminance((R[i] - b.black[0]) * b.gain[0], (G[i] - b.black[1]) * b.gain[1], (B[i] - b.black[2]) * b.gain[2]);
    }, 32);
    return L;
}

// The plane the process works on: luminance (keeping colors: the change is added to R, G, B, so
// that it is neutral in the colours as they look) or each channel. `fn` gets a plane and returns
// the processed plane.
template <class F>
void processPlanes(Image& img, bool luminanceOnly, F&& fn) {
    const size_t n = img.planeSize();
    if (luminanceOnly && img.channels == 3) {
        const Balance bal(img.meta);
        std::vector<float> L = balancedLuminance(img, bal);
        std::vector<float> out = fn(L);
        for (int c = 0; c < 3; ++c) {
            float* p = img.plane(c);
            const float k = 1.0f / bal.gain[c];
            for (size_t i = 0; i < n; ++i) p[i] += (out[i] - L[i]) * k;
        }
        return;
    }
    for (int c = 0; c < img.channels; ++c) {
        std::vector<float> p(img.plane(c), img.plane(c) + n);
        std::vector<float> out = fn(p);
        std::copy(out.begin(), out.end(), img.plane(c));
    }
}

bool luminanceMode(const ParamSet& p) { return p.get("colorMode") == "luminance"; }

// how far a sharpening of this blur radius reaches (the dark ring around a star)
int ringRadius(double blurRadius) { return std::max(2, int(std::ceil(2.5 * blurRadius))); }

ParamSpec colorModeParam() {
    return paramEnum("colorMode", tr("適用"), {{"luminance", tr("明るさだけ（色ノイズを増やさない）")}, {"rgb", tr("R・G・B それぞれ")}},
                     "luminance");
}

// The sky level around each pixel: medians of blocks (a star hardly changes the median of a block
// many times its size), smoothly between the block centres. The blocks are fixed in the frame
// (ox, oy: position of a detail crop), so a crop gets the same blocks as the whole image.
std::vector<float> skyLevel(const std::vector<float>& d, int w, int h, int block, int ox = 0, int oy = 0) {
    const int bx0 = ox / block, by0 = oy / block;  // first block (frame index)
    const int bw = std::max(1, (ox + w - 1) / block - bx0 + 1), bh = std::max(1, (oy + h - 1) / block - by0 + 1);
    std::vector<float> med(size_t(bw) * bh, 0.0f);
    parallelFor(0, bh, [&](int by) {
        std::vector<float> v;
        const int ya = std::max(0, (by0 + by) * block - oy), yb = std::min(h, (by0 + by + 1) * block - oy);
        for (int bx = 0; bx < bw; ++bx) {
            v.clear();
            const int xa = std::max(0, (bx0 + bx) * block - ox), xb = std::min(w, (bx0 + bx + 1) * block - ox);
            for (int y = ya; y < yb; ++y)
                for (int x = xa; x < xb; ++x) {
                    const float s = d[size_t(y) * w + x];
                    if (s == s) v.push_back(s);
                }
            if (v.empty()) continue;
            std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
            med[size_t(by) * bw + bx] = v[v.size() / 2];
        }
    }, 1);
    std::vector<float> out(d.size());
    parallelFor(0, h, [&](int y) {
        const float fy = std::min(float(bh - 1), std::max(0.0f, (oy + y + 0.5f) / block - 0.5f - by0));
        const int y0 = int(fy), y1 = std::min(bh - 1, y0 + 1);
        const float ty = fy - y0;
        for (int x = 0; x < w; ++x) {
            const float fx = std::min(float(bw - 1), std::max(0.0f, (ox + x + 0.5f) / block - 0.5f - bx0));
            const int x0 = int(fx), x1 = std::min(bw - 1, x0 + 1);
            const float tx = fx - x0;
            out[size_t(y) * w + x] = (1 - ty) * ((1 - tx) * med[size_t(y0) * bw + x0] + tx * med[size_t(y0) * bw + x1]) +
                                     ty * ((1 - tx) * med[size_t(y1) * bw + x0] + tx * med[size_t(y1) * bw + x1]);
        }
    }, 16);
    return out;
}

// soft disc mask around stars (radius = factor * FWHM, larger for brighter stars)
std::vector<float> starMask(const Image& img, const StarField& field, double factor, double minPeakFrac = 0) {
    std::vector<float> m(img.planeSize(), 0.0f);
    double maxPeak = 1e-9;
    for (const Star& s : field.stars) maxPeak = std::max(maxPeak, s.peak);
    for (const Star& s : field.stars) {
        if (s.peak < minPeakFrac * maxPeak) continue;
        if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.fwhm)) continue;
        const double r = std::max(1.0, factor * s.fwhm * (0.7 + 0.8 * std::sqrt(std::max(0.0, s.peak / maxPeak))));
        const int x0 = std::max(0, int(s.x - r - 2)), x1 = std::min(img.width - 1, int(s.x + r + 2));
        const int y0 = std::max(0, int(s.y - r - 2)), y1 = std::min(img.height - 1, int(s.y + r + 2));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double d = std::hypot(x - s.x, y - s.y);
                const float v = static_cast<float>(std::min(1.0, std::max(0.0, (r - d) / std::max(1.0, 0.35 * r))));
                float& t = m[size_t(y) * img.width + x];
                t = std::max(t, v);
            }
    }
    return m;
}

// the stars of the whole frame (a preview / detail crop: those of the full image, in its pixels)
StarField findStars(const Image& img, double sigma, int maxStars) {
    StarDetectParams sp;
    sp.sigma = sigma;
    sp.maxStars = maxStars;
    sp.minRoundness = 0.25;
    return frameStars(img, sp);
}

// ---------------------------------------------------------------------------
// シャープ（アンシャープマスク）
// ---------------------------------------------------------------------------
class UnsharpMask : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return static_cast<int>(4 * params.getFloat("radius")) + 8; }

    void apply(Image& img, ProcessContext&) override {
        const double radius = std::max(0.3, params.getFloat("radius") * img.meta.previewScale);
        const float amount = static_cast<float>(params.getFloat("amount"));
        const float thr = static_cast<float>(params.getFloat("threshold"));
        const bool dering = params.getBool("deringing");
        const int w = img.width, h = img.height;
        processPlanes(img, luminanceMode(params), [&](const std::vector<float>& L) {
            std::vector<float> blur(L.size()), out(L.size()), floorV;
            gaussianBlurPlane(L.data(), blur.data(), w, h, radius);
            // dark rings: around a bright star the sharpening would go below the sky; not below
            // the smoothed darkest value nearby (a pixel darker than that is kept as it is)
            if (dering) minFilterPlane(blur, floorV, w, h, ringRadius(radius));
            for (size_t i = 0; i < L.size(); ++i) {
                const float d = L[i] - blur[i];
                // threshold: small differences (noise) are not sharpened (soft transition)
                const float g = thr > 0 ? std::min(1.0f, std::max(0.0f, (std::fabs(d) - thr) / thr)) : 1.0f;
                out[i] = L[i] + amount * d * g;
                if (dering) out[i] = std::max(out[i], std::min(L[i], floorV[i]));
            }
            return out;
        });
        img.meta.history.push_back("unsharp mask");
    }
};

// ---------------------------------------------------------------------------
// マルチバンド・シャープ（ウェーブレット）: 構造の大きさごとに強調・抑制
// ---------------------------------------------------------------------------
class WaveletSharpen : public Component {
public:
    using Component::Component;
    static constexpr int kLayers = 6;
    int contextMargin() const override { return 4 * (1 << kLayers) + 8; }

    void apply(Image& img, ProcessContext&) override {
        double gain[kLayers];
        for (int j = 0; j < kLayers; ++j) gain[j] = params.getFloat("layer" + std::to_string(j + 1));
        const double k = params.getFloat("noise");
        const int w = img.width, h = img.height;
        processPlanes(img, luminanceMode(params), [&](const std::vector<float>& L) {
            std::vector<float> c(L), next, out(L.size(), 0.0f);
            double sigma = -1;
            for (int j = 0; j < kLayers; ++j) {
                starletSmooth(c, next, w, h, 1 << j);
                if (j == 0) {
                    std::vector<float> d0(L.size());
                    for (size_t i = 0; i < L.size(); ++i) d0[i] = c[i] - next[i];
                    sigma = starletNoiseSigma(d0);
                }
                const float t = static_cast<float>(k * sigma * starletNoiseFactor(j));
                const float g = static_cast<float>(gain[j]);
                parallelFor(0, h, [&](int y) {
                    const size_t a = size_t(y) * w, e = a + w;
                    for (size_t i = a; i < e; ++i) {
                        const float v = c[i] - next[i];
                        // coefficients at the noise level are not amplified (only reduced)
                        const float sig = t > 0 ? std::min(1.0f, std::fabs(v) / t) : 1.0f;
                        const float gg = g > 0 ? g * sig * sig : g;
                        out[i] += v * (1.0f + gg);
                    }
                }, 16);
                c.swap(next);
            }
            for (size_t i = 0; i < L.size(); ++i) out[i] += c[i];
            return out;
        });
        img.meta.history.push_back("multiscale sharpen");
    }
};

// ---------------------------------------------------------------------------
// 月・惑星のウェーブレット（RegiStax の流れ）: 重ねた画像の細かい構造を大きさごとに強く引き出す。
// 層 j（1, 2, 4 … 32 px）を「倍率」倍（1 = そのまま）にし、「ノイズ除去」でその層の小さな係数を
// 先に削る（ソフトしきい値、ノイズの大きさ × 3 × ノイズ除去）。強く上げても粒が目立たないように。
// ---------------------------------------------------------------------------
class PlanetWavelet : public Component {
public:
    using Component::Component;
    static constexpr int kLayers = 6;
    int contextMargin() const override { return 4 * (1 << kLayers) + 8; }

    void apply(Image& img, ProcessContext&) override {
        double gain[kLayers], den[kLayers];
        for (int j = 0; j < kLayers; ++j) {
            gain[j] = params.getFloat("gain" + std::to_string(j + 1));
            den[j] = params.getFloat("denoise" + std::to_string(j + 1));
        }
        const int w = img.width, h = img.height;
        processPlanes(img, luminanceMode(params), [&](const std::vector<float>& L) {
            std::vector<float> c(L), next, out(L.size(), 0.0f);
            double sigma = 0;
            for (int j = 0; j < kLayers; ++j) {
                starletSmooth(c, next, w, h, 1 << j);
                if (j == 0) {
                    std::vector<float> d0(L.size());
                    for (size_t i = 0; i < L.size(); ++i) d0[i] = c[i] - next[i];
                    sigma = starletNoiseSigma(d0);
                }
                const float t = static_cast<float>(3.0 * den[j] * sigma * starletNoiseFactor(j));
                const float g = static_cast<float>(gain[j]);
                parallelFor(0, h, [&](int y) {
                    const size_t a = size_t(y) * w, e = a + w;
                    for (size_t i = a; i < e; ++i) {
                        float v = c[i] - next[i];
                        if (t > 0) v = v > t ? v - t : v < -t ? v + t : 0.0f;  // the noise of this layer away
                        out[i] += g * v;
                    }
                }, 16);
                c.swap(next);
            }
            for (size_t i = 0; i < L.size(); ++i) out[i] += c[i];
            return out;
        });
        img.meta.history.push_back("planetary wavelets");
    }
};

// ---------------------------------------------------------------------------
// RGB のずれ補正（大気による分散）: 低い空の惑星・月は、大気がプリズムになって赤と青がずれて写る。
// 赤と青の面を緑に合わせて動かす（自動：画像全体で測る／数値で指定）
// ---------------------------------------------------------------------------
class RgbAlign : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 40; }

    void apply(Image& img, ProcessContext& ctx) override {
        if (img.channels != 3) throw ProcessError(tr("RGB のずれ補正はカラー画像に使います（「カラー現像」の後に）"));
        std::array<double, 4> s{};  // R dx, dy; B dx, dy (pixels of the whole picture)
        double f = 1.0;
        if (params.get("mode") == "manual") {
            s = {params.getFloat("rx"), params.getFloat("ry"), params.getFloat("bx"), params.getFloat("by")};
        } else {
            // measured on the whole picture (a preview, a zoomed tile: the same shifts)
            s = *frameMeasure<std::array<double, 4>>(img, "rgbalign", [](const Image& ref) {
                std::array<double, 4> r{};
                Image g(ref.width, ref.height, 1), p(ref.width, ref.height, 1);
                std::copy(ref.plane(1), ref.plane(1) + ref.planeSize(), g.plane(0));
                for (int k = 0; k < 2; ++k) {
                    const int c = k == 0 ? 0 : 2;
                    std::copy(ref.plane(c), ref.plane(c) + ref.planeSize(), p.plane(0));
                    double dx = 0, dy = 0;
                    if (estimateShift(g, p, dx, dy, 24)) {
                        r[size_t(2 * k)] = dx;
                        r[size_t(2 * k + 1)] = dy;
                    }
                }
                return r;
            });
            if (img.meta.frame) f = frameScale(img);
        }
        const int w = img.width, h = img.height;
        for (int k = 0; k < 2; ++k) {
            const double dx = s[size_t(2 * k)] * f, dy = s[size_t(2 * k + 1)] * f;
            if (std::fabs(dx) < 1e-3 && std::fabs(dy) < 1e-3) continue;
            float* pl = img.plane(k == 0 ? 0 : 2);
            const std::vector<float> src(pl, pl + img.planeSize());
            // plane(x) = plane(x + d): bicubic (Catmull-Rom), the edge repeated
            auto at = [&](int x, int y) {
                return src[size_t(std::min(h - 1, std::max(0, y))) * w + std::min(w - 1, std::max(0, x))];
            };
            auto wts = [](double t, double k4[4]) {
                const double t2 = t * t, t3 = t2 * t;
                k4[0] = -0.5 * t3 + t2 - 0.5 * t;
                k4[1] = 1.5 * t3 - 2.5 * t2 + 1.0;
                k4[2] = -1.5 * t3 + 2.0 * t2 + 0.5 * t;
                k4[3] = 0.5 * t3 - 0.5 * t2;
            };
            const int ix = int(std::floor(dx)), iy = int(std::floor(dy));
            double kx[4], ky[4];
            wts(dx - ix, kx);
            wts(dy - iy, ky);
            parallelFor(0, h, [&](int y) {
                for (int x = 0; x < w; ++x) {
                    double v = 0;
                    for (int j = 0; j < 4; ++j) {
                        const int yy = y + iy - 1 + j;
                        v += ky[j] * (kx[0] * at(x + ix - 1, yy) + kx[1] * at(x + ix, yy) + kx[2] * at(x + ix + 1, yy) +
                                      kx[3] * at(x + ix + 2, yy));
                    }
                    pl[size_t(y) * w + x] = float(v);
                }
            }, 16);
        }
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("RGB のずれ補正: 赤 (") + f3(s[0]) + ", " + f3(s[1]) + tr(") 青 (") + f3(s[2]) + ", " + f3(s[3]) + ") px");
        img.meta.history.push_back("rgb align");
    }
};

// ---------------------------------------------------------------------------
// スターシャープ: 星の部分だけを細かくシャープにして星像を引き締める
// ---------------------------------------------------------------------------
class StarSharpen : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 96; }

    void apply(Image& img, ProcessContext& ctx) override {
        const StarField field = findStars(img, params.getFloat("sigma"), params.getInt("maxStars"));
        if (field.stars.empty()) { ctx.warn(tr("スターシャープ: 星が見つかりません")); return; }
        const std::vector<float> mask = starMask(img, field, params.getFloat("size"));
        const double radius = std::max(0.3, 0.5 * (field.medianFwhm > 0 ? field.medianFwhm : 2.0));
        const float amount = static_cast<float>(params.getFloat("amount"));
        const bool dering = params.getBool("deringing");
        const int w = img.width, h = img.height;
        processPlanes(img, luminanceMode(params), [&](const std::vector<float>& L) {
            std::vector<float> blur(L.size()), out(L.size()), floorV;
            gaussianBlurPlane(L.data(), blur.data(), w, h, radius);
            if (dering) minFilterPlane(blur, floorV, w, h, ringRadius(radius));
            for (size_t i = 0; i < L.size(); ++i) {
                out[i] = L[i] + amount * mask[i] * (L[i] - blur[i]);
                if (dering) out[i] = std::max(out[i], std::min(L[i], floorV[i]));
            }
            return out;
        });
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("スターシャープ: 星 ") + std::to_string(field.stars.size()) + tr(" 個  FWHM ") + f3(field.medianFwhm) + " px");
        img.meta.history.push_back("star sharpen");
    }
};

// ---------------------------------------------------------------------------
// スターエンハンス: 暗い星ほど強く持ち上げて、微光星を見やすくする
// ---------------------------------------------------------------------------
}  // namespace

StarEnhanceShape starEnhanceShape(const StarField& field, double size) {
    StarEnhanceShape s;
    std::vector<float> peaks;
    for (const Star& st : field.stars) peaks.push_back(static_cast<float>(st.peak));
    if (!peaks.empty()) {
        std::nth_element(peaks.begin(), peaks.begin() + long(peaks.size() * 0.9), peaks.end());
        s.ref = std::max(1e-6, double(peaks[size_t(peaks.size() * 0.9)]));
    }
    s.fwhm = field.medianFwhm > 0 ? field.medianFwhm : 2.0;
    s.openR = std::max(3, int(std::ceil(2.0 * size * s.fwhm)));
    s.bgRadius = std::max(2.0, 3.0 * size * s.fwhm);
    return s;
}

namespace {

// Light that is not of stars: the glow of a town or twilight just above a ridge is too narrow for the opening and
// stands above it like a star does (it was amplified into a bright rim). A star is a point: on a ring around it the
// light is that of the sky; in a glow the ring stands above the opening too. The middle of the ring (smoothed
// brightness - opening); dark points of the ring are the ground (they say nothing of the glow).
double ringAbove(const std::vector<float>& smoothL, const std::vector<float>& openL, int W, int H, double sx, double sy,
                 double fwhm) {
    const int cx = std::min(W - 1, std::max(0, int(std::lround(sx))));
    const int cy = std::min(H - 1, std::max(0, int(std::lround(sy))));
    const float dark = 0.6f * openL[size_t(cy) * W + cx];
    const double reach = std::max(4.0, 2.0 * fwhm);
    float v[24];
    int n = 0;
    for (int k = 0; k < 24; ++k) {
        const double a = k * (2.0 * 3.14159265358979 / 24);
        const int x = int(std::lround(sx + reach * std::cos(a))), y = int(std::lround(sy + reach * std::sin(a)));
        if (x < 0 || y < 0 || x >= W || y >= H) continue;
        const size_t i = size_t(y) * W + x;
        if (smoothL[i] >= dark) v[n++] = smoothL[i] - openL[i];
    }
    std::sort(v, v + n);
    return n ? v[n / 2] : 0.0;
}

// the noise alone stands a little above its opening: what the rings of the clearest places have (not the middle
// one: in a wide glow most of the "stars" can be its own)
double ringFloor(std::vector<double> rings) {
    if (rings.empty()) return 0;
    std::nth_element(rings.begin(), rings.begin() + long(rings.size() / 10), rings.end());
    return std::max(0.0, rings[rings.size() / 10]);
}

// the mean of the colours smoothed by a Gaussian of 1 px, and its opening
void smoothAndOpening(const Image& img, int radius, std::vector<float>& smoothL, std::vector<float>& openL) {
    const int W = img.width, H = img.height;
    std::vector<float> lum(img.planeSize());
    smoothL.resize(lum.size());
    const float* R = img.plane(0);
    const float* G = img.channels >= 3 ? img.plane(1) : R;
    const float* B = img.channels >= 3 ? img.plane(2) : R;
    parallelFor(0, H, [&](int y) {
        for (size_t i = size_t(y) * W, e = i + W; i < e; ++i) lum[i] = (R[i] + G[i] + B[i]) / 3.0f;
    }, 64);
    gaussianBlurPlane(lum.data(), smoothL.data(), W, H, 1.0);
    openingPlane(smoothL, openL, W, H, radius);
}

}  // namespace

std::vector<float> starEnhanceGain(const StarField& field, const StarEnhanceShape& shape, const std::vector<float>& smoothL,
                                   const std::vector<float>& openL, const Image& img, double amount, double size, int& skipped) {
    const int W = img.width, H = img.height;
    // "stars" on the edge of the ground or of lit trees (small bright points along a ridge, leaves) are not
    // enhanced: their background a little way off is much darker or brighter than at the star
    auto onEdge = [&](const Star& s) {
        const int cx = std::min(W - 1, std::max(0, int(std::lround(s.x))));
        const int cy = std::min(H - 1, std::max(0, int(std::lround(s.y))));
        const double here = openL[size_t(cy) * W + cx];
        const double reach = 2.0 * shape.openR;
        double lo = here, hi = here;
        for (int k = 0; k < 16; ++k) {
            const double a = k * (2.0 * 3.14159265358979 / 16);
            const int x = int(std::lround(s.x + reach * std::cos(a))), y = int(std::lround(s.y + reach * std::sin(a)));
            if (x < 0 || y < 0 || x >= W || y >= H) continue;
            const double v = openL[size_t(y) * W + x];
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        const double limit = std::max(10.0 * field.noise, 0.25 * std::fabs(here));
        return here - lo > limit || hi - here > limit;
    };
    // a "star" in a glow is enhanced only as far as it rises above the ring around it
    std::vector<double> rings;
    for (const Star& st : field.stars) rings.push_back(ringAbove(smoothL, openL, W, H, st.x, st.y, st.fwhm));
    double level = 0;
    std::shared_ptr<const double> whole;
    if (img.meta.fullWidth > 0 && img.meta.frame) {
        // a zoomed detail: the level of the whole frame (the stars out of sight have no ring here)
        const std::string key = "star rings " + std::to_string(field.stars.size()) + " " + std::to_string(shape.openR);
        whole = img.meta.frame->get<double>(key, [&](const Image& F) {
            std::vector<float> s, o;
            smoothAndOpening(F, shape.openR, s, o);
            std::vector<double> r;
            for (const Star& st : field.stars)
                r.push_back(ringAbove(s, o, F.width, F.height, st.x + img.meta.originX, st.y + img.meta.originY, st.fwhm));
            return ringFloor(std::move(r));
        });
    }
    level = whole ? *whole : ringFloor(rings);
    // per-star gain painted into a map (the brightest gain where stars overlap)
    std::vector<float> gain(size_t(W) * H, 0.0f);
    skipped = 0;
    for (size_t k = 0; k < field.stars.size(); ++k) {
        const Star& s = field.stars[k];
        double g = amount * std::max(0.0, 1.0 - s.peak / shape.ref);
        const size_t at = size_t(std::min(H - 1, std::max(0, int(std::lround(s.y))))) * W + std::min(W - 1, std::max(0, int(std::lround(s.x))));
        const double glow = std::max(0.0, rings[k] - level), own = std::max(1e-9, smoothL[at] - openL[at] - level);
        g *= std::min(1.0, std::max(0.0, 1.2 - 3.5 * glow / own));  // (a little: the noise of the ring)
        if (g <= 0) continue;
        if (onEdge(s)) {
            ++skipped;
            continue;
        }
        const double r = std::max(1.5, size * s.fwhm);
        const int x0 = std::max(0, int(s.x - r - 2)), x1 = std::min(W - 1, int(s.x + r + 2));
        const int y0 = std::max(0, int(s.y - r - 2)), y1 = std::min(H - 1, int(s.y + r + 2));
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double d = std::hypot(x - s.x, y - s.y);
                const float v = static_cast<float>(g * std::min(1.0, std::max(0.0, (r - d) / std::max(1.0, 0.4 * r))));
                float& t = gain[size_t(y) * W + x];
                t = std::max(t, v);
            }
    }
    // the ground of a landscape (traced in the time-lapse): no stars there
    const std::vector<float> groundW = groundWeights(img);
    if (!groundW.empty())
        for (size_t i = 0; i < gain.size(); ++i) gain[i] *= 1.0f - groundW[i];
    return gain;
}

namespace {

class StarEnhance : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 96; }

    void apply(Image& img, ProcessContext& ctx) override {
        const StarField field = findStars(img, params.getFloat("sigma"), params.getInt("maxStars"));
        if (field.stars.empty()) { ctx.warn(tr("スターエンハンス: 星が見つかりません")); return; }
        const double amount = params.getFloat("amount");
        const double size = params.getFloat("size");
        const StarEnhanceShape shape = starEnhanceShape(field, size);
        const int W = img.width, H = img.height;
        // the background without the stars (opening of the lightly smoothed luminance): keeps the sky, the
        // ground and lit trees up to their edges
        std::vector<float> openL, smoothL;
        smoothAndOpening(img, shape.openR, smoothL, openL);
        int skipped = 0;
        const std::vector<float> gain = starEnhanceGain(field, shape, smoothL, openL, img, amount, size, skipped);
        // star signal = value - local background. The background is a wide blur of the star-clipped image,
        // but not below the opening of the (lightly smoothed) image: a blur takes dark ground into the
        // background of the sky just above a ridge or a tree line, and the sky there was lifted as if it were
        // star light (a bright band along the ridge). The opening takes the stars away and keeps the sky up to
        // the edge; in the open sky it is below the blur (the minimum of the noise), so nothing changes there.
        std::vector<float> &a = smoothL, &open = openL, bg(img.planeSize());  // (planes used again)
        for (int c = 0; c < img.channels; ++c) {
            float* p = img.plane(c);
            gaussianBlurPlane(p, a.data(), W, H, shape.bgRadius);
            parallelFor(0, H, [&](int y) {
                for (size_t i = size_t(y) * W, e = i + W; i < e; ++i) a[i] = std::min(p[i], a[i]);
            }, 64);
            gaussianBlurPlane(a.data(), bg.data(), W, H, shape.bgRadius);
            gaussianBlurPlane(p, a.data(), W, H, 1.0);
            openingPlane(a, open, W, H, shape.openR);
            parallelFor(0, H, [&](int y) {
                for (size_t i = size_t(y) * W, e = i + W; i < e; ++i)
                    if (gain[i] > 0) p[i] += gain[i] * std::max(0.0f, p[i] - std::max(bg[i], open[i]));
            }, 64);
        }
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("スターエンハンス: 星 ") + std::to_string(field.stars.size()) + tr(" 個") +
                     (skipped > 0 ? tr("（地上や木の縁の ") + std::to_string(skipped) + tr(" 個は強調しません）") : std::string()));
        img.meta.history.push_back("star enhance");
    }
};

// ---------------------------------------------------------------------------
// 青ハロ除去: 明るい星のまわりの青（紫）のにじみを抑える
//  Only the light the star adds is judged: the sky around each star (median of a ring just outside
//  its halo) is subtracted first, so a bluish sky inside the halo disc stays as it is (no dark disc).
//  The blue the star adds beyond the colour line of stars (B/G = G/R: a blue star is bluer, a red one
//  redder, none greener than both) is removed: a blue star keeps its blue around the core (cutting
//  blue to the green would leave it cyan), its halo is still far above the line. Where the star's
//  light is near the noise the line is not trusted (blue down to the higher of red / green). The
//  excess is judged on a small average (the noise of single pixels would otherwise take blue out of
//  every disc), the core of every star keeps its own colour.
// ---------------------------------------------------------------------------
class BlueHaloRemoval : public Component {
public:
    using Component::Component;
    // the halo disc, the sky ring around it and the averaging window (stars up to ~8 px FWHM)
    int contextMargin() const override {
        return std::max(160, static_cast<int>(std::ceil(30 * params.getFloat("size"))) + 40);
    }

    void apply(Image& img, ProcessContext& ctx) override {
        if (img.channels != 3) throw ProcessError(tr("青ハロ除去はRGB画像に適用します（「カラー現像」の後に配置してください）"));
        const StarField field = findStars(img, params.getFloat("sigma"), params.getInt("maxStars"));
        if (field.stars.empty()) { ctx.warn(tr("青ハロ除去: 星が見つかりません")); return; }
        const double size = params.getFloat("size");
        const double minFrac = params.getFloat("minBrightness");
        const float amount = static_cast<float>(params.getFloat("amount"));
        const bool purple = params.get("color") == "purple";
        const int w = img.width, h = img.height;
        const size_t n = img.planeSize();
        float* P[3] = {img.plane(0), img.plane(1), img.plane(2)};
        // judged and corrected in the colours as they look: a RAW developed with カラー現像 only
        // still has the camera's balance and colour space (the blue of a halo is weaker than the
        // green there); then back (affine: differences to the sky are converted the same way)
        const SeenColour tc(img.meta);
        // sampling grid of the sky rings fixed in the frame (a detail crop samples the same pixels)
        const int ox = img.meta.fullWidth > 0 ? img.meta.originX : 0, oy = img.meta.fullWidth > 0 ? img.meta.originY : 0;
        auto finite3 = [](const float* c) { return c[0] == c[0] && c[1] == c[1] && c[2] == c[2]; };

        double maxPeak = 1e-9;
        for (const Star& st : field.stars) maxPeak = std::max(maxPeak, st.peak);
        struct Target {
            double x, y, r;
            float bg[3];
            float noise;  // of the sky (one pixel)
            int win;
            bool ok;
        };
        std::vector<Target> t;
        for (const Star& st : field.stars) {
            if (st.peak < minFrac * maxPeak) continue;
            if (!std::isfinite(st.x) || !std::isfinite(st.y) || !std::isfinite(st.fwhm)) continue;
            const double r = std::max(1.0, size * st.fwhm * (0.7 + 0.8 * std::sqrt(std::max(0.0, st.peak / maxPeak))));
            t.push_back({st.x, st.y, r, {0, 0, 0}, 0.0f, std::min(3, std::max(1, int(std::lround(0.5 * st.fwhm)))), false});
            if (t.size() >= 0xFFFE) break;
        }
        // the sky around each star: medians of a ring just outside its halo
        parallelFor(0, int(t.size()), [&](int k) {
            Target& T = t[size_t(k)];
            const double r0 = T.r, r1 = 1.5 * T.r + 2;
            const int step = std::max(1, int(std::sqrt(3.14159 * (r1 * r1 - r0 * r0) / 1500.0)));
            const int x0 = std::max(0, int(std::floor(T.x - r1))), x1 = std::min(w - 1, int(std::ceil(T.x + r1)));
            const int y0 = std::max(0, int(std::floor(T.y - r1))), y1 = std::min(h - 1, int(std::ceil(T.y + r1)));
            std::vector<float> v[3];
            for (int y = y0; y <= y1; ++y) {
                if ((y + oy) % step) continue;
                for (int x = x0; x <= x1; ++x) {
                    if ((x + ox) % step) continue;
                    const double d = std::hypot(x - T.x, y - T.y);
                    if (d < r0 || d > r1) continue;
                    const size_t i = size_t(y) * w + x;
                    float c[3] = {P[0][i], P[1][i], P[2][i]};
                    if (!finite3(c)) continue;
                    tc.to(c);
                    for (int ch = 0; ch < 3; ++ch) v[ch].push_back(c[ch]);
                }
            }
            if (v[0].size() < 8) return;  // (almost) outside the image
            for (int ch = 0; ch < 3; ++ch) {
                std::nth_element(v[ch].begin(), v[ch].begin() + long(v[ch].size() / 2), v[ch].end());
                T.bg[ch] = v[ch][v[ch].size() / 2];
            }
            for (float& g : v[1]) g = std::fabs(g - T.bg[1]);
            std::nth_element(v[1].begin(), v[1].begin() + long(v[1].size() / 2), v[1].end());
            T.noise = 1.4826f * v[1][v[1].size() / 2];
            T.ok = true;
        }, 4);
        // the halo discs (the strongest one at each pixel decides whose sky is used)
        std::vector<float> m(n, 0.0f);
        std::vector<uint16_t> owner(n, 0xFFFF);
        for (size_t k = 0; k < t.size(); ++k) {
            const Target& T = t[k];
            if (!T.ok) continue;
            const int x0 = std::max(0, int(T.x - T.r - 2)), x1 = std::min(w - 1, int(T.x + T.r + 2));
            const int y0 = std::max(0, int(T.y - T.r - 2)), y1 = std::min(h - 1, int(T.y + T.r + 2));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const double d = std::hypot(x - T.x, y - T.y);
                    const float v = static_cast<float>(std::min(1.0, std::max(0.0, (T.r - d) / std::max(1.0, 0.35 * T.r))));
                    const size_t i = size_t(y) * w + x;
                    if (v > m[i]) { m[i] = v; owner[i] = uint16_t(k); }
                }
        }
        // the cores of all stars keep their colour (fully within half the FWHM, corrected from the FWHM)
        for (const Star& st : field.stars) {
            if (!std::isfinite(st.x) || !std::isfinite(st.y) || !std::isfinite(st.fwhm)) continue;
            const double c0 = 0.5 * st.fwhm, c1 = std::max(c0 + 0.5, st.fwhm);
            const int x0 = std::max(0, int(st.x - c1 - 1)), x1 = std::min(w - 1, int(st.x + c1 + 1));
            const int y0 = std::max(0, int(st.y - c1 - 1)), y1 = std::min(h - 1, int(st.y + c1 + 1));
            for (int y = y0; y <= y1; ++y)
                for (int x = x0; x <= x1; ++x) {
                    const size_t i = size_t(y) * w + x;
                    if (m[i] <= 0) continue;
                    const double d = std::hypot(x - st.x, y - st.y);
                    if (d >= c1) continue;
                    const double f = d <= c0 ? 0.0 : (d - c0) / (c1 - c0);
                    m[i] *= static_cast<float>(f * f * (3 - 2 * f));
                }
        }
        // the corrections (written after all pixels are judged: the averages read the original)
        struct Fix {
            size_t i;
            float v[3];
        };
        std::vector<std::vector<Fix>> fixes(static_cast<size_t>(h));
        parallelFor(0, h, [&](int y) {
            for (int x = 0; x < w; ++x) {
                const size_t i = size_t(y) * w + x;
                if (m[i] <= 0 || owner[i] == 0xFFFF) continue;
                const Target& T = t[owner[i]];
                float v[3] = {P[0][i], P[1][i], P[2][i]};
                if (!finite3(v)) continue;
                double sum[3] = {0, 0, 0};
                int cnt = 0;
                for (int yy = std::max(0, y - T.win); yy <= std::min(h - 1, y + T.win); ++yy)
                    for (int xx = std::max(0, x - T.win); xx <= std::min(w - 1, x + T.win); ++xx) {
                        const size_t j = size_t(yy) * w + xx;
                        const float c[3] = {P[0][j], P[1][j], P[2][j]};
                        if (!finite3(c)) continue;
                        for (int ch = 0; ch < 3; ++ch) sum[ch] += c[ch];
                        ++cnt;
                    }
                if (cnt == 0) continue;
                float a[3] = {float(sum[0] / cnt), float(sum[1] / cnt), float(sum[2] / cnt)};
                tc.to(a);
                float e[3];
                for (int ch = 0; ch < 3; ++ch) e[ch] = a[ch] - T.bg[ch];  // what the star adds here
                float ref;
                if (purple) {
                    ref = std::max(0.0f, e[1]);
                } else {
                    // how far the red / green of the star stand above the noise of the average
                    const float sw = T.noise / float(2 * T.win + 1);
                    const float lo = std::min(e[0], e[1]);
                    const float trust = sw > 0 ? std::min(1.0f, std::max(0.0f, (lo - 2 * sw) / (4 * sw))) : (lo > 0 ? 1.0f : 0.0f);
                    float line = std::max(e[0], e[1]);
                    if (trust > 0 && e[0] > 0 && e[1] > 0)
                        line = e[1] * std::min(2.0f, std::max(0.5f, e[1] / e[0]));  // B/G = G/R
                    ref = std::max(0.0f, (1 - trust) * std::max(e[0], e[1]) + trust * line);
                }
                const float k = amount * m[i];
                tc.to(v);
                bool changed = false;
                if (e[2] > ref) { v[2] -= k * (e[2] - ref); changed = true; }
                if (purple && e[0] > e[1] && e[2] > e[1]) { v[0] -= k * (e[0] - std::max(0.0f, e[1])); changed = true; }
                if (!changed) continue;
                tc.from(v);
                fixes[size_t(y)].push_back({i, {v[0], v[1], v[2]}});
            }
        }, 8);
        size_t touched = 0;
        for (const auto& row : fixes) {
            touched += row.size();
            for (const Fix& f : row)
                for (int ch = 0; ch < 3; ++ch) P[ch][f.i] = f.v[ch];
        }
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("青ハロ除去: 星 ") + std::to_string(t.size()) + tr(" 個のまわり ") + std::to_string(touched) + tr(" 画素"));
        img.meta.history.push_back("blue halo removal");
    }
};

// ---------------------------------------------------------------------------
// デコンボリューション（Richardson-Lucy、ガウス PSF）
// ---------------------------------------------------------------------------
class Deconvolution : public Component {
public:
    using Component::Component;
    // reach of the iterations (and of the sky level blocks of the deringing); the automatic PSF is
    // measured on the image, so a generous size is assumed for it
    int contextMargin() const override {
        const double fw = params.get("psf") == "manual" ? std::max(0.5, params.getFloat("fwhm"))
                                                        : std::max(6.0, params.getFloat("fwhm"));
        const double sigma = fw / 2.3548;
        const int iter = static_cast<int>(3.0 * sigma * std::max(1, params.getInt("iterations"))) + 16;
        const int blocks = 2 * std::max(16, static_cast<int>(std::ceil(10 * fw))) + 16;
        return std::min(1024, std::max(iter, blocks));
    }

    // PSF FWHM in pixels of `img` (auto: median FWHM of the stars of the whole frame, measured at full
    // resolution: on a preview the stars are under-sampled and look much wider)
    double psfFwhm(const Image& img, ProcessContext& ctx) const {
        if (params.get("psf") == "manual") return params.getFloat("fwhm") * frameScale(img);
        const StarField field = findStars(img, 8.0, 300);
        if (field.stars.size() < 5 || field.medianFwhm <= 0) {
            ctx.warn(tr("デコンボリューション: 星が少ないため指定の FWHM を使います"));
            return params.getFloat("fwhm") * frameScale(img);
        }
        return field.medianFwhm;  // pixels of img
    }

    void apply(Image& img, ProcessContext& ctx) override {
        const double fwhm = psfFwhm(img, ctx);
        const double sigma = std::max(0.3, fwhm / 2.3548);
        const int iterations = std::max(1, params.getInt("iterations"));
        const float amount = static_cast<float>(params.getFloat("amount"));
        const double damping = params.getFloat("damping");
        const bool dering = params.getBool("deringing");
        const int w = img.width, h = img.height;
        // the brightest value of each plane over the whole frame (saturated stars: a crop or preview
        // decides with the same level as the full image)
        const bool lumOnly = luminanceMode(params) && img.channels == 3;
        const auto frameMax = frameMeasure<std::array<float, 3>>(img, lumOnly ? "deconv max L" : "deconv max c", [&](const Image& ref) {
            std::array<float, 3> m = {-1e30f, -1e30f, -1e30f};
            if (lumOnly && ref.channels == 3) {
                for (float v : balancedLuminance(ref, Balance(ref.meta))) if (v == v) m[0] = std::max(m[0], v);
            } else {
                for (int c = 0; c < std::min(3, ref.channels); ++c)
                    for (size_t i = 0; i < ref.planeSize(); ++i) {
                        const float v = ref.plane(c)[i];
                        if (v == v) m[c] = std::max(m[c], v);
                    }
            }
            return m;
        });
        // the noise (for the damping) of each plane of the whole frame: a detail crop (full resolution)
        // uses the one of the full image; a preview has less noise and measures its own
        std::shared_ptr<const std::array<double, 3>> frameNoise;
        if (damping > 0 && img.meta.fullWidth > 0 && img.meta.frame) {
            frameNoise = frameMeasure<std::array<double, 3>>(img, lumOnly ? "deconv noise L" : "deconv noise c", [&](const Image& ref) {
                std::array<double, 3> nz = {0, 0, 0};
                auto planeNoise = [&](std::vector<float> d) {
                    float lo = 0;
                    for (float v : d) if (v == v) lo = std::min(lo, v);
                    for (float& v : d) v = (v == v ? v : 0.0f) + 1e-3f - lo;
                    std::vector<std::vector<float>> layers;
                    std::vector<float> res;
                    starletDecompose(d.data(), ref.width, ref.height, 1, layers, res);
                    return starletNoiseSigma(layers[0]);
                };
                if (lumOnly && ref.channels == 3) nz[0] = planeNoise(balancedLuminance(ref, Balance(ref.meta)));
                else
                    for (int c = 0; c < std::min(3, ref.channels); ++c)
                        nz[c] = planeNoise(std::vector<float>(ref.plane(c), ref.plane(c) + ref.planeSize()));
                return nz;
            });
        }
        int planeIndex = 0;
        processPlanes(img, luminanceMode(params), [&](const std::vector<float>& L) {
            const size_t n = L.size();
            const int pl = std::min(2, planeIndex++);
            // positive data for RL
            float lo = 0;
            for (float v : L) if (v == v) lo = std::min(lo, v);
            const float off = 1e-3f - lo;
            std::vector<float> d(n), u(n), est(n), ratio(n), corr(n);
            for (size_t i = 0; i < n; ++i) d[i] = (L[i] == L[i] ? L[i] : 0.0f) + off;
            // noise for damping (first wavelet layer)
            double noise = 0;
            if (frameNoise) {
                noise = (*frameNoise)[pl];
            } else if (damping > 0) {
                std::vector<std::vector<float>> layers;
                std::vector<float> res;
                starletDecompose(d.data(), w, h, 1, layers, res);
                noise = starletNoiseSigma(layers[0]);
            }
            const float dampT = static_cast<float>(damping * noise);
            // deringing: around a star the solution may not go below the sky level there (a dark
            // ring); applied in every iteration so that RL keeps the flux balanced. A pixel darker
            // than the sky (noise) is kept as it is.
            std::vector<float> floorV, keep;
            if (dering) {
                const bool crop = img.meta.fullWidth > 0;
                floorV = skyLevel(d, w, h, std::max(16, int(std::ceil(10 * fwhm))), crop ? img.meta.originX : 0,
                                  crop ? img.meta.originY : 0);
                for (size_t i = 0; i < n; ++i) floorV[i] = std::min(floorV[i], d[i]);
                // saturated stars (a flat top at the brightest value: the sensor was full) are left
                // as they are: no blur explains a cut-off top, the result would get a bright ring
                float mx = (*frameMax)[pl];
                if (!(mx > -1e29f)) for (float v : L) if (v == v) mx = std::max(mx, v);
                size_t top = 0;
                for (float v : L) top += v >= 0.98f * mx;
                if (mx > 0 && top >= 4 && top < n / 50) {
                    std::vector<float> neg(n), near, m(n);
                    for (size_t i = 0; i < n; ++i) neg[i] = L[i] >= 0.98f * mx ? -1.0f : 0.0f;
                    minFilterPlane(neg, near, w, h, std::max(2, int(std::ceil(2.5 * fwhm))));  // -1 near them
                    for (size_t i = 0; i < n; ++i) m[i] = -near[i];
                    keep.resize(n);
                    gaussianBlurPlane(m.data(), keep.data(), w, h, std::max(1.0, fwhm));
                    for (float& k : keep) k = 1.0f - std::min(1.0f, 1.5f * k);
                }
            }
            u = d;
            for (int it = 0; it < iterations; ++it) {
                gaussianBlurPlane(u.data(), est.data(), w, h, sigma);
                parallelFor(0, h, [&](int y) {
                    for (size_t i = size_t(y) * w, e = i + w; i < e; ++i) {
                        const float diff = d[i] - est[i];
                        ratio[i] = (dampT > 0 && std::fabs(diff) < dampT) ? 1.0f : d[i] / std::max(1e-7f, est[i]);
                    }
                }, 32);
                gaussianBlurPlane(ratio.data(), corr.data(), w, h, sigma);
                parallelFor(0, h, [&](int y) {
                    for (size_t i = size_t(y) * w, e = i + w; i < e; ++i) {
                        u[i] = std::max(1e-7f, u[i] * corr[i]);
                        if (dering) u[i] = std::max(u[i], floorV[i]);
                    }
                }, 32);
            }
            std::vector<float> out(n);
            for (size_t i = 0; i < n; ++i) out[i] = L[i] + amount * (keep.empty() ? 1.0f : keep[i]) * ((u[i] - off) - L[i]);
            return out;
        });
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0)
            ctx.info(tr("デコンボリューション: PSF FWHM ") + f3(fwhm) + " px  " + std::to_string(iterations) + tr(" 回"));
        img.meta.history.push_back("Richardson-Lucy deconvolution");
    }
};

}  // namespace

void registerSharpenComponents(Registry& r) {
    {
        ComponentInfo i;
        i.id = "filter.sharpen";
        i.name = tr("シャープ（アンシャープマスク）");
        i.category = ASTRO_TR_KEY("シャープ・星");
        i.description = tr("ぼかした画像との差を足して輪郭を強調します。しきい値以下の小さな差（ノイズ）は強調しません。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("radius", tr("半径 (px)"), 2.0, 0.3, 50.0),
            paramFloat("amount", tr("強さ"), 0.8, 0.0, 5.0),
            paramFloat("threshold", tr("しきい値"), 0.0, 0.0, 0.1),
            colorModeParam(),
            paramBool("deringing", tr("星のまわりの暗い輪を抑える"), true),
        };
        registerComponent<UnsharpMask>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "filter.wavelet_sharpen";
        i.name = tr("マルチバンド・シャープ（ウェーブレット）");
        i.category = ASTRO_TR_KEY("シャープ・星");
        i.description = tr("ウェーブレットで構造を大きさごと（1, 2, 4, 8, 16, 32 px）に分け、層ごとに強調（+）・抑制（−）します。"
                        "ノイズの大きさの成分は強調しないので、ノイズを増やさずに星雲の構造を引き出せます。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("layer1", tr("1 px の構造"), 0.0, -1.0, 3.0),
            paramFloat("layer2", tr("2 px の構造"), 0.5, -1.0, 3.0),
            paramFloat("layer3", tr("4 px の構造"), 0.5, -1.0, 3.0),
            paramFloat("layer4", tr("8 px の構造"), 0.3, -1.0, 3.0),
            paramFloat("layer5", tr("16 px の構造"), 0.0, -1.0, 3.0),
            paramFloat("layer6", tr("32 px の構造"), 0.0, -1.0, 3.0),
            paramFloat("noise", tr("ノイズとみなす大きさ（σ倍）"), 3.0, 0.0, 10.0),
            colorModeParam(),
        };
        registerComponent<WaveletSharpen>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "planetary.wavelet";
        i.name = tr("ウェーブレット（月・惑星）");
        i.category = ASTRO_TR_KEY("月・惑星");
        i.description = tr("重ねた月・惑星の画像の細かい模様を、大きさ（1, 2, 4, 8, 16, 32 px）ごとに強く引き出します（RegiStax の"
                        "ウェーブレットと同じ考え方）。倍率 1 で元のまま、2 で 2 倍。ノイズ除去で、その層の小さな粒を先に取り除きます。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("gain1", tr("1 px の倍率"), 2.0, 0.0, 30.0),
            paramFloat("denoise1", tr("1 px のノイズ除去"), 0.25, 0.0, 1.0),
            paramFloat("gain2", tr("2 px の倍率"), 2.0, 0.0, 30.0),
            paramFloat("denoise2", tr("2 px のノイズ除去"), 0.1, 0.0, 1.0),
            paramFloat("gain3", tr("4 px の倍率"), 1.5, 0.0, 30.0),
            paramFloat("denoise3", tr("4 px のノイズ除去"), 0.0, 0.0, 1.0),
            paramFloat("gain4", tr("8 px の倍率"), 1.2, 0.0, 30.0),
            paramFloat("denoise4", tr("8 px のノイズ除去"), 0.0, 0.0, 1.0),
            paramFloat("gain5", tr("16 px の倍率"), 1.0, 0.0, 30.0),
            paramFloat("denoise5", tr("16 px のノイズ除去"), 0.0, 0.0, 1.0),
            paramFloat("gain6", tr("32 px の倍率"), 1.0, 0.0, 30.0),
            paramFloat("denoise6", tr("32 px のノイズ除去"), 0.0, 0.0, 1.0),
            colorModeParam(),
        };
        registerComponent<PlanetWavelet>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.rgb_align";
        i.name = tr("RGB のずれ補正（大気の分散）");
        i.category = ASTRO_TR_KEY("月・惑星");
        i.description = tr("低い空の惑星や月で、大気がプリズムのように働いて赤と青がずれて写った（縁が赤・青になる）のを、"
                        "赤と青を緑に合わせて直します。自動では画像全体で測ります。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramEnum("mode", tr("合わせ方"), {{"auto", tr("自動（測る）")}, {"manual", tr("数値で指定")}}, "auto"),
            paramFloat("rx", tr("赤 横（px）"), 0.0, -20.0, 20.0),
            paramFloat("ry", tr("赤 縦（px）"), 0.0, -20.0, 20.0),
            paramFloat("bx", tr("青 横（px）"), 0.0, -20.0, 20.0),
            paramFloat("by", tr("青 縦（px）"), 0.0, -20.0, 20.0),
        };
        registerComponent<RgbAlign>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "filter.star_sharpen";
        i.name = tr("スターシャープ");
        i.category = ASTRO_TR_KEY("シャープ・星");
        i.description = tr("検出した星の部分だけを細かくシャープにして、星像を引き締めます（背景のノイズは強調しません）。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("amount", tr("強さ"), 1.0, 0.0, 5.0),
            paramFloat("size", tr("星の範囲（FWHM比）"), 1.5, 0.5, 5.0),
            paramFloat("sigma", tr("星の検出しきい値 (σ)"), 5.0, 2.0, 50.0),
            paramInt("maxStars", tr("星の数（最大）"), 5000, 10, 50000),
            colorModeParam(),
            paramBool("deringing", tr("星のまわりの暗い輪を抑える"), true),
        };
        registerComponent<StarSharpen>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "filter.star_enhance";
        i.name = tr("スターエンハンス（微光星の強調）");
        i.category = ASTRO_TR_KEY("シャープ・星");
        i.description = tr("暗い星ほど強く持ち上げて、微光星を見やすくします。明るい星はほとんど変わりません。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("amount", tr("強さ"), 1.0, 0.0, 5.0),
            paramFloat("size", tr("星の範囲（FWHM比）"), 1.5, 0.5, 5.0),
            paramFloat("sigma", tr("星の検出しきい値 (σ)"), 4.0, 2.0, 50.0),
            paramInt("maxStars", tr("星の数（最大）"), 10000, 10, 50000),
        };
        registerComponent<StarEnhance>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "color.blue_halo";
        i.name = tr("青ハロ除去");
        i.category = ASTRO_TR_KEY("シャープ・星");
        i.description = tr("屈折式望遠鏡やレンズの色収差で明るい星のまわりに出る青（または紫）のにじみを、"
                        "星のまわりだけで抑えます。星が空に加えた青だけを取るので、空の色と星の中心の色はそのままです。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramFloat("amount", tr("強さ"), 1.0, 0.0, 1.0),
            paramFloat("size", tr("ハロの範囲（FWHM比）"), 4.0, 1.0, 15.0),
            paramFloat("minBrightness", tr("対象にする星の明るさ（最大比）"), 0.05, 0.0, 1.0),
            paramEnum("color", tr("にじみの色"), {{"blue", tr("青")}, {"purple", tr("紫（青と赤）")}}, "blue"),
            paramFloat("sigma", tr("星の検出しきい値 (σ)"), 8.0, 2.0, 50.0),
            paramInt("maxStars", tr("星の数（最大）"), 2000, 10, 50000),
        };
        registerComponent<BlueHaloRemoval>(r, i);
    }
    {
        ComponentInfo i;
        i.id = "filter.deconvolution";
        i.name = tr("デコンボリューション");
        i.category = ASTRO_TR_KEY("シャープ・星");
        i.description = tr("大気のゆらぎや光学系による星像のぼけ（ガウス形の PSF）を Richardson-Lucy 法で戻します。"
                        "PSF の大きさは星から自動で測れます。リニア画像に使うのが基本です。");
        i.kind = ComponentKind::Transform;
        i.params = {
            paramEnum("psf", tr("PSF（ぼけの大きさ）"), {{"auto", tr("自動（星の FWHM）")}, {"manual", tr("指定")}}, "auto"),
            paramFloat("fwhm", tr("PSF の FWHM（指定, px）"), 2.5, 0.5, 15.0),
            paramInt("iterations", tr("反復回数"), 20, 1, 200),
            paramFloat("amount", tr("強さ"), 1.0, 0.0, 1.0),
            paramFloat("damping", tr("ノイズの抑制（σ倍）"), 2.0, 0.0, 10.0, tr("この差より小さい部分は戻さない（ノイズの増加を防ぐ）")),
            paramBool("deringing", tr("星のまわりの暗い輪を抑える"), true),
            colorModeParam(),
        };
        registerComponent<Deconvolution>(r, i);
    }
}

}  // namespace astro
