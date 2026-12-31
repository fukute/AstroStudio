// Operations made of the GPU kernels, and the time-lapse chain of one frame on a device. Every
// decision (levels, sizes, which step does what) is the one of the CPU code (tl::detail and the
// components); the arithmetic is the same per-pixel code (GpuKernels.inc).
#include "core/FrameMeasures.hpp"
#include "gpu/GpuOps.hpp"

#include <algorithm>
#include <mutex>
#include <chrono>
#include <cmath>
#include <cstring>

#include "algo/Filters.hpp"
#include "algo/Resample.hpp"
#include "algo/SeenColour.hpp"
#include "algo/ToneCurve.hpp"
#include "components/DevelopMath.hpp"
#include "components/FrameStars.hpp"
#include "core/Parallel.hpp"
#include "timelapse/TimelapseDetail.hpp"

namespace astro {
namespace gpu {
namespace {

void colorsOf(CFAPattern cfa, KP& p) {
    p.c00 = cfaColorAt(cfa, 0, 0);
    p.c10 = cfaColorAt(cfa, 1, 0);
    p.c01 = cfaColorAt(cfa, 0, 1);
    p.c11 = cfaColorAt(cfa, 1, 1);
}

template <class T>
Buffer uploadVector(Device& d, const std::vector<T>& v) {
    return Buffer::upload(d, v.data(), v.size() * sizeof(T));
}

void fill(Device& d, const Buffer& b, float v) {
    KP p = kp();
    p.n = int(b.floats());
    p.a = v;
    d.run(K::fill, {b.id()}, p, p.n);
}

// an image on the device: c planes of w x h
struct Frame {
    Buffer buf;
    int w = 0, h = 0, c = 0;
    int plane() const { return w * h; }
};

Frame newFrame(Device& d, int w, int h, int c) {
    Frame f;
    f.buf = Buffer(d, size_t(w) * h * c);
    f.w = w;
    f.h = h;
    f.c = c;
    return f;
}

// bilinear, then RCD (values >= 0: the cfa is shifted by `shift`), into planar RGB minus the shift
// RCD of the CFA plane (let go here) into a new planar RGB buffer. Working planes only while they are needed
// and the result made after they are gone: at most 7 planes on the device at a time (it was 11). A plane let
// go of is freed only after the kernels queued for it ran: the queue is finished before the next planes are
// made (without it, twice the memory: 641 MB instead of 321 MB for 12 MP)
Buffer rcdOnDevice(Device& d, Buffer& cfaBuf, int W, int H, const KP& colors, float shift) {
    const size_t N = size_t(W) * H;
    const int cfa = cfaBuf.id();
    Buffer R(d, N), G(d, N), B(d, N);
    KP p = colors;
    p.W = W;
    p.H = H;
    d.run(K::bilinear, {cfa, R.id(), G.id(), B.id()}, p, W, H);
    if (W >= 32 && H >= 32) {
        // each working plane only while it is needed: at most 7 planes at a time
        Buffer VH;
        {
            Buffer bV(d, N), bH(d, N);
            fill(d, bV, 0.0f);
            fill(d, bH, 0.0f);
            d.run(K::rcd_bvh, {cfa, bV.id(), bH.id()}, p, W - 6, H - 6);
            VH = Buffer(d, N);
            fill(d, VH, 0.5f);
            d.run(K::rcd_vh, {bV.id(), bH.id(), VH.id()}, p, W - 8, H - 8);
        }
        d.finish();
        {
            Buffer lpf(d, N);
            fill(d, lpf, 0.0f);
            d.run(K::rcd_lpf, {cfa, lpf.id()}, p, W - 2, H - 2);
            d.run(K::rcd_green, {cfa, lpf.id(), VH.id(), G.id()}, p, W - 12, H - 12);
        }
        Buffer PQ;
        d.finish();
        {
            Buffer bV(d, N), bH(d, N);
            fill(d, bV, 0.0f);
            fill(d, bH, 0.0f);
            d.run(K::rcd_bpq, {cfa, bV.id(), bH.id()}, p, W - 6, H - 6);
            cfaBuf.reset();  // the last pass that reads the CFA
            d.finish();
            PQ = Buffer(d, N);
            fill(d, PQ, 0.5f);
            d.run(K::rcd_pq, {bV.id(), bH.id(), PQ.id()}, p, W - 8, H - 8);
        }
        d.run(K::rcd_rb, {PQ.id(), R.id(), G.id(), B.id()}, p, W - 12, H - 12);
        d.run(K::rcd_rbg, {VH.id(), R.id(), G.id(), B.id()}, p, W - 12, H - 12);
    }
    cfaBuf.reset();
    d.finish();
    Buffer out(d, 3 * N);
    KP u = kp();
    u.n = int(N);
    u.a = shift;
    d.run(K::unshift, {R.id(), G.id(), B.id(), out.id()}, u, u.n);
    return out;
}

void addValue(Device& d, int buf, int n, float v) {
    KP p = kp();
    p.n = n;
    p.a = v;
    d.run(K::add, {buf}, p, n);
}

}  // namespace

// ---- operations ----------------------------------------------------------------------------------

void blurPlane(Device& d, int src, int dst, int w, int h, double sigma, int tmpId) {
    const size_t n = size_t(w) * h;
    if (sigma < 0.05) {
        KP p = kp();
        p.n = int(n);
        d.run(K::copy_plane, {src, dst}, p, p.n);
        return;
    }
    Buffer own;  // (without a temporary plane given)
    if (tmpId < 0) {
        own = Buffer(d, n);
        tmpId = own.id();
    }

    if (const WideBlur b = wideBlur(w, h, sigma)) {  // on a smaller picture (the CPU gaussianBlurPlane)
        Buffer small(d, size_t(b.w) * b.h), blurred(d, size_t(b.w) * b.h);
        resample(d, src, w, h, 1, small.id(), b.w, b.h, resampleTaps(w, b.w), resampleTaps(h, b.h));
        blurPlane(d, small.id(), blurred.id(), b.w, b.h, b.sigma);
        resample(d, blurred.id(), b.w, b.h, 1, dst, w, h, resampleTaps(b.w, w), resampleTaps(b.h, h));
        return;
    }
    if (sigma >= 6.0 && w > 8 && h > 8) {
        // three extended box passes (the CPU boxGaussian)
        const double s2 = sigma * sigma / 3;
        const int r = int(std::floor(0.5 * std::sqrt(12.0 * s2 + 1.0) - 0.5));
        const double alpha = (2 * r + 1) * (s2 - r * (r + 1) / 3.0) / (2.0 * ((r + 1.0) * (r + 1.0) - s2));
        KP p = kp(w, h);
        p.r = r;
        p.a = float(alpha);
        p.b = float(1.0 / (2 * r + 1 + 2 * alpha));
        p.k0 = std::max(64, 2 * r + 1);  // the window added up afresh (running sums)
        int from = src;
        for (int pass = 0; pass < 3; ++pass) {
            d.run(K::box_h, {from, tmpId}, p, h);  // one item per row
            d.run(K::box_v, {tmpId, dst}, p, w);   // one per column
            from = dst;
        }
        return;
    }
    const int r = std::max(1, int(std::ceil(3.0 * sigma)));
    std::vector<float> k(size_t(2 * r + 1));
    double sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[size_t(i + r)] = float(std::exp(-0.5 * i * i / (sigma * sigma)));
    for (auto& v : k) v = float(v / sum);
    Buffer kb = uploadVector(d, k);
    KP p = kp(w, h);
    p.r = r;
    d.run(K::gauss_h, {src, kb.id(), tmpId}, p, w, h);
    d.run(K::gauss_v, {tmpId, kb.id(), dst}, p, w, h);
}

Buffer resampleInto(Device& d, Buffer& src, int w, int h, int channels, int outW, int outH, const ResampleTaps& tx,
                    const ResampleTaps& ty) {
    Buffer xo = uploadVector(d, tx.offset), xi = uploadVector(d, tx.index), xw = uploadVector(d, tx.weight);
    Buffer yo = uploadVector(d, ty.offset), yi = uploadVector(d, ty.index), yw = uploadVector(d, ty.weight);
    Buffer tmp(d, size_t(outW) * h * channels);
    KP p = kp(w, h * channels);
    p.n = outW;
    d.run(K::resample_h, Bufs({src.id(), xw.id(), tmp.id()}, xo.id(), xi.id()), p, outW, h * channels);
    src.reset();
    d.finish();  // (src freed before dst is made)
    Buffer dst(d, size_t(outW) * outH * channels);
    KP q = kp(outW, h);
    q.n = outH;
    q.r = channels;
    d.run(K::resample_v, Bufs({tmp.id(), yw.id(), dst.id()}, yo.id(), yi.id()), q, outW, outH * channels);
    return dst;
}

void resample(Device& d, int src, int w, int h, int channels, int dst, int outW, int outH, const ResampleTaps& tx,
              const ResampleTaps& ty) {
    Buffer xo = uploadVector(d, tx.offset), xi = uploadVector(d, tx.index), xw = uploadVector(d, tx.weight);
    Buffer yo = uploadVector(d, ty.offset), yi = uploadVector(d, ty.index), yw = uploadVector(d, ty.weight);
    Buffer tmp(d, size_t(outW) * h * channels);
    KP p = kp(w, h * channels);
    p.n = outW;
    d.run(K::resample_h, Bufs({src, xw.id(), tmp.id()}, xo.id(), xi.id()), p, outW, h * channels);
    KP q = kp(outW, h);
    q.n = outH;
    q.r = channels;
    d.run(K::resample_v, Bufs({tmp.id(), yw.id(), dst}, yo.id(), yi.id()), q, outW, outH * channels);
}

Image demosaicRCD(Device& d, const Image& in, float givenShift) {
    const int W = in.width, H = in.height;
    const size_t N = size_t(W) * H;
    float shift = 0.0f;
    if (W >= 32 && H >= 32) {  // small images: bilinear only (like the CPU), no shift
        if (givenShift >= 0.0f) {
            shift = givenShift;
        } else {
            float mn = 0.0f;
            for (float v : in.data) mn = std::min(mn, v);
            shift = -mn;
        }
    }
    Buffer cfa = Buffer::upload(d, in.data.data(), N * sizeof(float));
    if (shift != 0.0f) addValue(d, cfa.id(), int(N), shift);
    KP colors = kp();
    colorsOf(in.cfa, colors);
    Buffer out = rcdOnDevice(d, cfa, W, H, colors, shift);
    d.finish();
    Image o(W, H, 3);
    std::memcpy(o.data.data(), out.data(), 3 * N * sizeof(float));
    o.meta = in.meta;
    return o;
}

void blurPlaneCopy(Device& d, const float* src, float* dst, int w, int h, double sigma) {
    const size_t n = size_t(w) * h;
    Buffer s = Buffer::upload(d, src, n * sizeof(float)), o(d, n);
    blurPlane(d, s.id(), o.id(), w, h, sigma);
    d.finish();
    std::memcpy(dst, o.data(), n * sizeof(float));
}

void resampleCopy(Device& d, const float* src, int w, int h, int channels, float* dst, int outW, int outH,
                  const ResampleTaps& tx, const ResampleTaps& ty) {
    Buffer s = Buffer::upload(d, src, size_t(w) * h * channels * sizeof(float));
    Buffer o(d, size_t(outW) * outH * channels);
    resample(d, s.id(), w, h, channels, o.id(), outW, outH, tx, ty);
    d.finish();
    std::memcpy(dst, o.data(), size_t(outW) * outH * channels * sizeof(float));
}

// ---- the time-lapse chain ------------------------------------------------------------------------

bool stepOnDevice(const std::string& id) {
    static const char* const ids[] = {"adjust.white_balance", "adjust.exposure", "tone.display",  "adjust.tone",
                                      "tone.curves",          "adjust.vibrance", "filter.sharpen", "adjust.clarity",
                                      "adjust.dehaze",        "filter.star_enhance"};
    for (const char* s : ids)
        if (id == s) return true;
    return false;
}

namespace {

struct Run {
    Device& d;
    tl::detail::StepClock ck;
    ImageMeta meta;
    Frame f;

    Run(Device& dev, tl::Timings& t) : d(dev), ck(t, dev.isGPU()) {}

    // everything queued is done: the time of this part
    void mark(const std::string& id, double tl::Timings::*stage) {
        d.finish();
        ck.mark(id, stage);
    }

    ImagePtr download() {
        d.finish();
        auto img = std::make_shared<Image>(f.w, f.h, f.c);
        std::memcpy(img->data.data(), f.buf.data(), size_t(f.plane()) * f.c * sizeof(float));
        img->meta = meta;
        return img;
    }

    void resizeTo(int w, int h) {
        w = std::max(1, w);
        h = std::max(1, h);
        const ResampleTaps tx = resampleTaps(f.w, w), ty = resampleTaps(f.h, h);
        Buffer g = resampleInto(d, f.buf, f.w, f.h, f.c, w, h, tx, ty);
        tl::detail::resizeMeta(meta, f.w, f.h, w, h);
        f.buf = std::move(g);
        f.w = w;
        f.h = h;
    }

    // luminance (as it is, or of the balanced colours: black, gains)
    Buffer luminance(const float* black = nullptr, const float* gain = nullptr) {
        Buffer L(d, size_t(f.plane()));
        KP p = kp();
        p.n = f.plane();
        p.m0 = p.m1 = p.m2 = 1.0f;
        if (black && gain) {
            p.a = black[0];
            p.b = black[1];
            p.c = black[2];
            p.m0 = gain[0];
            p.m1 = gain[1];
            p.m2 = gain[2];
        }
        d.run(K::luma, {f.buf.id(), L.id()}, p, p.n);
        return L;
    }

    // the frame to the colours as they look and back (SeenColour)
    void seen(const SeenColour& sc, bool to) {
        if (!sc.active()) return;
        KP p = kp();
        p.n = f.plane();
        p.k0 = sc.bal.on ? 1 : 0;
        p.k1 = sc.matrix ? 1 : 0;
        p.a = sc.bal.black[0];
        p.b = sc.bal.black[1];
        p.c = sc.bal.black[2];
        p.d = sc.bal.gain[0];
        p.e = sc.bal.gain[1];
        p.f = sc.bal.gain[2];
        const float* m = to ? sc.M : sc.Mi;
        p.m0 = m[0]; p.m1 = m[1]; p.m2 = m[2];
        p.m3 = m[3]; p.m4 = m[4]; p.m5 = m[5];
        p.m6 = m[6]; p.m7 = m[7]; p.m8 = m[8];
        d.run(to ? K::seen_to : K::seen_from, {f.buf.id()}, p, p.n);
    }

    // minimum / maximum over the square of radius r (the CPU minFilterPlane, maxFilterPlane): src -> dst
    // through tmp (planes of the frame's size)
    void minMax(bool maxima, int src, int dst, int tmp, int r) {
        KP q = kp(f.w, f.h);
        q.r = r;
        d.run(maxima ? K::max_h : K::min_h, {src, tmp}, q, f.w, f.h);
        d.run(maxima ? K::max_v : K::min_v, {tmp, dst}, q, f.w, f.h);
    }
    Buffer minimum(const Buffer& src, int r) {
        Buffer tmp(d, size_t(f.plane())), out(d, size_t(f.plane()));
        minMax(false, src.id(), out.id(), tmp.id(), r);
        return out;
    }

    // a plane of the device as a picture of the CPU (with the frame's description)
    Image planeImage(const Buffer& b) {
        d.finish();
        Image img(f.w, f.h, 1);
        std::memcpy(img.data.data(), b.data(), size_t(f.plane()) * sizeof(float));
        img.meta = meta;
        return img;
    }

    // the CPU smoothOpeningPlane (half the size): src -> dst
    void smoothOpening(int src, int dst, int r) {
        const int hw = (f.w + 1) / 2, hh = (f.h + 1) / 2;
        const size_t N = size_t(hw) * hh;
        Buffer a(d, N), b(d, N), t(d, N);
        resample(d, src, f.w, f.h, 1, a.id(), hw, hh, resampleTaps(f.w, hw), resampleTaps(f.h, hh));
        blurPlane(d, a.id(), b.id(), hw, hh, kHalfSigma, t.id());
        KP q = kp(hw, hh);
        q.r = std::max(1, (r + 1) / 2);
        d.run(K::min_h, {b.id(), t.id()}, q, hw, hh);
        d.run(K::min_v, {t.id(), a.id()}, q, hw, hh);
        d.run(K::max_h, {a.id(), t.id()}, q, hw, hh);
        d.run(K::max_v, {t.id(), b.id()}, q, hw, hh);
        resample(d, b.id(), hw, hh, 1, dst, f.w, f.h, resampleTaps(hw, f.w), resampleTaps(hh, f.h));
    }

    // filter.star_enhance (the CPU StarEnhance): the stars are found and their gains painted on the CPU
    // (from the mean of the colours, one plane), the backgrounds and the lifting are done here. Four planes
    // of work, used again for each colour (planes let go of while their kernels are still queued are not
    // freed at once: the GPU's memory ran out on a 1 GB GPU)
    void starEnhance(const ParamSet& P) {
        const int n = f.plane();
        const size_t N = static_cast<size_t>(n);
        Buffer X(d, N), A(d, N), B(d, N), T(d, N);
        KP p = kp();
        p.n = n;
        d.run(K::mean3, {f.buf.id(), X.id()}, p, n);
        const Image lum = planeImage(X);
        StarDetectParams sp;
        sp.sigma = P.getFloat("sigma");
        sp.maxStars = P.getInt("maxStars");
        sp.minRoundness = 0.25;
        const StarField field = frameStars(lum, sp);
        if (field.stars.empty()) return;
        const double amount = P.getFloat("amount"), size = P.getFloat("size");
        const StarEnhanceShape shape = starEnhanceShape(field, size);
        // the opening of the lightly smoothed mean (edges of the ground and of lit trees)
        blurPlane(d, X.id(), A.id(), f.w, f.h, 1.0, T.id());
        d.finish();
        std::vector<float> openL(N), smoothL(N);
        std::memcpy(smoothL.data(), A.data(), N * sizeof(float));
        smoothOpening(X.id(), A.id(), shape.openR);
        d.finish();
        std::memcpy(openL.data(), A.data(), N * sizeof(float));
        int skipped = 0;
        const std::vector<float> gain = starEnhanceGain(field, shape, smoothL, openL, lum, amount, size, skipped);
        Buffer G = Buffer::upload(d, gain.data(), N * sizeof(float));
        for (int k = 0; k < 3; ++k) {
            KP cp = kp();
            cp.n = n;
            cp.k0 = k;
            cp.k1 = 0;
            d.run(K::copy_plane, {f.buf.id(), X.id()}, cp, n);
            // the local background (B): a wide blur of the star-clipped plane
            blurPlane(d, X.id(), A.id(), f.w, f.h, shape.bgRadius, T.id());
            d.run(K::min2, {X.id(), A.id()}, cp, n);
            blurPlane(d, A.id(), B.id(), f.w, f.h, shape.bgRadius, T.id());
            // not below the opening (A) of the lightly smoothed plane
            smoothOpening(X.id(), A.id(), shape.openR);
            d.run(K::star_add, {f.buf.id(), B.id(), A.id(), G.id()}, cp, n);
        }
    }

    // geometry.crop (false: the CPU does it)
    bool crop(const std::vector<std::pair<std::string, std::string>>& params) {
        std::unique_ptr<Component> c = tl::detail::prepareStep("geometry.crop", params);
        if (!c) return true;
        const auto& P = c->params;
        const int W = f.w, H = f.h;
        const double cx = P.getFloat("cx") * W, cy = P.getFloat("cy") * H;
        const int ow = std::max(1, int(std::lround(P.getFloat("w") * W)));
        const int oh = std::max(1, int(std::lround(P.getFloat("h") * H)));
        double angle = std::fmod(P.getFloat("angle"), 360.0);
        if (angle < 0) angle += 360.0;
        const bool fh = P.getBool("flipH"), fv = P.getBool("flipV");
        if (ow > 40000 || oh > 40000) return false;  // the CPU reports it
        const double x0 = cx - ow / 2.0, y0 = cy - oh / 2.0;
        const bool aligned = angle == 0.0 && std::fabs(x0 - std::round(x0)) < 1e-6 && std::fabs(y0 - std::round(y0)) < 1e-6;
        const double th = angle * 3.14159265358979323846 / 180.0;
        Frame g = newFrame(d, ow, oh, f.c);
        KP p = kp(W, H);
        p.r = f.c;
        p.k0 = ow;
        p.k1 = oh;
        p.k2 = aligned ? 1 : 0;
        p.k3 = (fh ? 1 : 0) | (fv ? 2 : 0);
        p.c00 = int(std::lround(x0));
        p.c10 = int(std::lround(y0));
        p.a = float(cx);
        p.b = float(cy);
        p.c = float(std::cos(th));
        p.d = float(std::sin(th));
        d.run(K::crop, {f.buf.id(), g.buf.id()}, p, ow, oh * f.c);
        meta.originX = meta.originY = 0;
        meta.fullWidth = meta.fullHeight = 0;
        cropPhotoMap(meta, cx, cy, ow, oh, std::cos(th), std::sin(th), fh, fv, aligned, int(std::lround(x0)),
                     int(std::lround(y0)));
        f = std::move(g);
        return true;
    }

    // one step of the recipe (false: not on the device; nothing was done)
    bool step(const tl::Step& s) {
        if (!stepOnDevice(s.id) || f.c != 3) return false;
        std::unique_ptr<Component> c = tl::detail::prepareStep(s.id, s.params);
        if (!c) return true;  // off
        const auto& P = c->params;
        const int n = f.plane();
        const int F = f.buf.id();
        const int disp = meta.displayReferred ? 1 : 0;
        if (s.id == "adjust.white_balance") {
            const auto g = whiteBalanceGains(P.getFloat("temperature"), P.getFloat("tint"));
            if (std::fabs(g[0] - 1) < 1e-6 && std::fabs(g[1] - 1) < 1e-6 && std::fabs(g[2] - 1) < 1e-6) return true;
            KP p = kp();
            p.n = n;
            p.m0 = float(g[0]);
            p.m1 = float(g[1]);
            p.m2 = float(g[2]);
            p.k0 = disp;
            d.run(K::wb_gain, {F}, p, n);
        } else if (s.id == "adjust.exposure") {
            const float mul = static_cast<float>(std::pow(2.0, P.getFloat("exposure")));
            const float k = static_cast<float>(P.getFloat("contrast") / 100.0);
            if (mul == 1.0f && k == 0.0f) return true;
            KP p = kp();
            p.n = n;
            p.r = f.c;
            p.a = mul;
            p.b = k;
            p.k0 = disp;
            d.run(K::expo, {F}, p, n * f.c);
        } else if (s.id == "tone.display") {
            if (meta.displayReferred) return true;
            KP p = kp();
            p.n = n;
            p.r = f.c;
            p.a = static_cast<float>(1.0 - 0.6 * std::min(1.0, std::max(0.0, P.getFloat("shoulder") / 100.0)));
            p.b = static_cast<float>(P.getFloat("black") / 1000.0);
            d.run(K::display, {F}, p, n);
            meta.displayReferred = true;
        } else if (s.id == "adjust.tone") {
            const float hi = static_cast<float>(P.getFloat("highlights") / 100.0);
            const float sh = static_cast<float>(P.getFloat("shadows") / 100.0);
            const float wl = static_cast<float>(P.getFloat("whites") / 100.0);
            const float bl = static_cast<float>(P.getFloat("blacks") / 100.0);
            if (hi == 0 && sh == 0 && wl == 0 && bl == 0) return true;
            const float black = -0.06f * bl, white = 1.0f - 0.2f * wl;
            const bool local = hi != 0 || sh != 0;
            Buffer L = luminance(), out(d, size_t(n)), base;
            if (local) {
                base = Buffer(d, size_t(n));
                blurPlane(d, L.id(), base.id(), f.w, f.h, std::max(1.0, P.getFloat("radius") * meta.previewScale));
            }
            KP p = kp();
            p.n = n;
            p.a = hi;
            p.b = sh;
            p.c = black;
            p.d = std::max(0.05f, white - black);
            p.k0 = local ? 1 : 0;
            d.run(K::tone_out, {L.id(), local ? base.id() : L.id(), out.id()}, p, n);
            d.run(K::tone_apply, {F, L.id(), out.id()}, p, n);
        } else if (s.id == "tone.curves") {
            const ToneCurve ch[3] = {ToneCurve::parse(P.get("curveR")), ToneCurve::parse(P.get("curveG")),
                                     ToneCurve::parse(P.get("curveB"))};
            const ToneCurve master = ToneCurve::parse(P.get("curve"));
            const bool perChannel = !ch[0].isIdentity() || !ch[1].isIdentity() || !ch[2].isIdentity();
            if (!perChannel && master.isIdentity()) return true;
            const bool keepColor = P.get("colorMode") == "luminance";
            std::vector<float> tables(4 * 4097);
            for (int t = 0; t < 4; ++t) {
                const ToneCurve& cv = t < 3 ? ch[t] : master;
                const std::vector<float>& tab = cv.table();
                for (size_t k = 0; k < 4097; ++k)
                    tables[size_t(t) * 4097 + k] = tab.size() == 4097 ? tab[k] : float(k / 4096.0);
            }
            Buffer T = uploadVector(d, tables);
            KP p = kp();
            p.n = n;
            if (perChannel)
                for (int k = 0; k < 3; ++k) {
                    p.k0 = k;
                    p.k1 = k;
                    d.run(K::lut_plane, {F, T.id()}, p, n);
                }
            if (!master.isIdentity() || !keepColor) {
                p.k0 = 3;
                if (keepColor) {
                    d.run(K::lut_keep, {F, T.id()}, p, n);
                } else {
                    for (int k = 0; k < 3; ++k) {
                        p.k1 = k;
                        d.run(K::lut_plane, {F, T.id()}, p, n);
                    }
                }
            }
            if (!master.isIdentity() || perChannel) meta.displayReferred = true;
        } else if (s.id == "adjust.vibrance") {
            const float sat = static_cast<float>(P.getFloat("saturation") / 100.0);
            const float vib = static_cast<float>(P.getFloat("vibrance") / 100.0);
            if (sat == 0 && vib == 0) return true;
            KP p = kp();
            p.n = n;
            p.a = sat;
            p.b = vib;
            d.run(K::vibrance, {F}, p, n);
        } else if (s.id == "filter.sharpen") {
            const double radius = std::max(0.3, P.getFloat("radius") * meta.previewScale);
            const bool dering = P.getBool("deringing");
            const int ring = std::max(2, int(std::ceil(2.5 * radius)));  // the CPU ringRadius
            KP p = kp();
            p.n = n;
            p.a = static_cast<float>(P.getFloat("amount"));
            p.b = static_cast<float>(P.getFloat("threshold"));
            if (P.get("colorMode") == "luminance") {
                // the balanced colours (the CPU Balance of SharpenComponents)
                const float* cm = meta.camMul;
                const bool bal = !meta.displayReferred && !(cm[0] == 1.0f && cm[1] == 1.0f && cm[2] == 1.0f) && cm[1] > 0;
                float black[3] = {0, 0, 0}, gain[3] = {1, 1, 1};
                if (bal)
                    for (int k = 0; k < 3; ++k) {
                        gain[k] = cm[k] / cm[1];
                        black[k] = meta.blackLevel[k];
                    }
                Buffer L = bal ? luminance(black, gain) : luminance(), B(d, size_t(n));
                blurPlane(d, L.id(), B.id(), f.w, f.h, radius);
                Buffer Fl = dering ? minimum(B, ring) : Buffer();
                p.k0 = dering ? 1 : 0;
                p.m0 = 1.0f / gain[0];
                p.m1 = 1.0f / gain[1];
                p.m2 = 1.0f / gain[2];
                d.run(K::sharpen_l, {F, L.id(), B.id(), dering ? Fl.id() : B.id()}, p, n);
            } else {
                for (int k = 0; k < 3; ++k) {
                    Buffer plane(d, size_t(n)), B(d, size_t(n));
                    KP cp = kp();
                    cp.n = n;
                    cp.k0 = k;
                    cp.k1 = 0;
                    d.run(K::copy_plane, {F, plane.id()}, cp, n);
                    blurPlane(d, plane.id(), B.id(), f.w, f.h, radius);
                    Buffer Fl = dering ? minimum(B, ring) : Buffer();
                    p.k0 = k;
                    p.k1 = dering ? 1 : 0;
                    d.run(K::sharpen_p, {F, B.id(), dering ? Fl.id() : B.id()}, p, n);
                }
            }
        } else if (s.id == "adjust.clarity") {
            const double amount = P.getFloat("amount") / 100.0;
            if (std::fabs(amount) < 1e-4) return true;
            Buffer L = luminance(), B(d, size_t(n));
            blurPlane(d, L.id(), B.id(), f.w, f.h, std::max(1.0, P.getFloat("radius") * meta.previewScale));
            KP p = kp();
            p.n = n;
            p.r = f.c;
            p.a = static_cast<float>(amount * 1.2);
            d.run(K::clarity, {F, L.id(), B.id()}, p, n);
        } else if (s.id == "filter.star_enhance") {
            starEnhance(P);
        } else if (s.id == "adjust.dehaze") {
            // the steps of the CPU Dehaze (DevelopComponents)
            const double amount = P.getFloat("amount") / 100.0;
            if (std::fabs(amount) < 1e-4) return true;
            if (meta.statsSource && meta.statsSource->channels != 3) return false;
            const double radius = P.getFloat("radius");
            const SeenColour sc(meta);
            seen(sc, true);
            double A[3];
            // (the same measurement as the CPU Dehaze: through the session of a time-lapse frame)
            const auto measured = sessionMeasure<std::array<double, 3>>([&] {
                std::array<double, 3> v{};
                if (meta.statsSource) {
                    Image ref = *meta.statsSource;
                    float* Q[3] = {ref.plane(0), ref.plane(1), ref.plane(2)};
                    seenColours(Q, ref.planeSize(), SeenColour(ref.meta), true);
                    hazeColour(Q[0], Q[1], Q[2], ref.width, ref.height, ref.meta.previewScale, radius, v.data());
                } else {
                    d.finish();
                    const float* base = f.buf.data();
                    hazeColour(base, base + n, base + 2 * size_t(n), f.w, f.h, meta.previewScale, radius, v.data());
                }
                return v;
            });
            for (int c = 0; c < 3; ++c) A[c] = (*measured)[c];
            KP p = kp();
            p.n = n;
            p.m0 = float(A[0]);
            p.m1 = float(A[1]);
            p.m2 = float(A[2]);
            if (amount < 0) {  // add haze
                p.a = static_cast<float>(-amount * 0.6);
                d.run(K::dehaze_add, {F}, p, 3 * n);
            } else {
                const double sigma = std::max(0.5, radius / 3.0 * meta.previewScale);
                const int r = std::max(1, int(std::lround(radius * meta.previewScale)));
                // the smoothed planes (S), their dark channel, its minimum and blur: planes of work kept to the
                // end (let go of while their kernels are queued, they are not freed at once)
                Buffer S(d, 3 * size_t(n)), X(d, size_t(n)), Y(d, size_t(n)), T(d, size_t(n));
                for (int k = 0; k < 3; ++k) {
                    KP cp = kp();
                    cp.n = n;
                    cp.k0 = k;
                    cp.k1 = 0;
                    d.run(K::copy_plane, {F, X.id()}, cp, n);
                    blurPlane(d, X.id(), Y.id(), f.w, f.h, sigma, T.id());
                    cp.k0 = 0;
                    cp.k1 = k;
                    d.run(K::copy_plane, {Y.id(), S.id()}, cp, n);
                }
                d.run(K::dark, {S.id(), X.id()}, p, n);
                minMax(false, X.id(), Y.id(), T.id(), r);
                blurPlane(d, Y.id(), X.id(), f.w, f.h, 2.0 * r, T.id());
                p.a = static_cast<float>(0.95 * amount);
                d.run(K::dehaze_apply, {F, X.id()}, p, 3 * n);
            }
            seen(sc, false);
        }
        return true;
    }
};

}  // namespace

// How fast star enhance is here on the device and on the CPU (seconds per million pixels, the frames of the
// exports so far, the last ones counting most). A small GPU can be much slower than the CPU: GeForce GT 650M
// (1 GB) at 4K, 3.5 s on the GPU. When the CPU is faster, the CPU does it; every 24th frame the device again
// (it may have been busy when it was measured).
namespace {
class StepSpeed {
public:
    bool preferCPU() {
        std::lock_guard<std::mutex> l(m_);
        if (gpu_ < 0 || cpu_ < 0 || gpu_ <= cpu_) return false;
        return ++skipped_ % 24 != 0;
    }
    void note(bool onDevice, double secondsPerMpx) {
        if (!(secondsPerMpx > 0) || !std::isfinite(secondsPerMpx)) return;
        std::lock_guard<std::mutex> l(m_);
        double& v = onDevice ? gpu_ : cpu_;
        v = v < 0 ? secondsPerMpx : 0.7 * v + 0.3 * secondsPerMpx;
    }
    void forget() {
        std::lock_guard<std::mutex> l(m_);
        gpu_ = cpu_ = -1;
        skipped_ = 0;
    }

private:
    std::mutex m_;
    double gpu_ = -1, cpu_ = -1;
    int skipped_ = 0;
};
StepSpeed gStarSpeed;

}  // namespace

void noteStarEnhanceSpeed(bool onDevice, double secondsPerMpx) { gStarSpeed.note(onDevice, secondsPerMpx); }
void forgetStarEnhanceSpeed() { gStarSpeed.forget(); }

bool renderTimelapse(Device& d, const Image& source, const std::vector<tl::Step>& steps, const tl::RenderOptions& o,
                     ImagePtr& out, tl::Timings& t, DeviceTurns* turns) {
    const bool raw = source.isCFA();
    if (raw ? (source.channels != 1 || o.wb == "median") : source.channels != 3) return false;
    if (source.width < 2 || source.height < 2) return false;
    Run r(d, t);
    t.gpu = d.isGPU();
    r.meta = source.meta;
    const int W = source.width, H = source.height;
    bool matrixPending = false;

    // ---- development
    if (raw) {
        const tl::detail::RawLevels L = tl::detail::rawLevels(source, o);
        KP colors = kp(W, H);
        colorsOf(source.cfa, colors);
        Buffer cfa(d, size_t(W) * H);
        {
            Buffer in = Buffer::upload(d, source.data.data(), size_t(W) * H * sizeof(float));
            KP p = colors;
            p.a = L.black[0];
            p.b = L.black[1];
            p.c = L.black[2];
            p.d = L.den[0];
            p.e = L.den[1];
            p.f = L.den[2];
            p.m0 = L.gain[0];
            p.m1 = L.gain[1];
            p.m2 = L.gain[2];
            p.k0 = L.clip ? 1 : 0;
            p.g = L.level;
            d.run(K::develop_cfa, {in.id(), cfa.id()}, p, W, H);
        }
        for (float& b : r.meta.blackLevel) b = 0;
        r.meta.whiteLevel = 1.0f;
        if (L.cameraWB) {
            for (float& v : r.meta.camMul) v = 1.0f;
            r.meta.history.push_back("WB camera (highlights kept white)");
        }
        r.mark("develop.levels", &tl::Timings::develop);
        const std::string method = tl::quickDevelopment(source, o) ? "superpixel" : o.debayer;
        if (method == "superpixel") {
            r.f = newFrame(d, W / 2, H / 2, 3);
            d.run(K::superpixel, {cfa.id(), r.f.buf.id()}, colors, W / 2, H / 2);
            r.meta.previewScale *= double(W / 2) / W;
        } else if (method == "bilinear") {
            const size_t N = size_t(W) * H;
            Buffer R(d, N), G(d, N), B(d, N);
            d.run(K::bilinear, {cfa.id(), R.id(), G.id(), B.id()}, colors, W, H);
            r.f = newFrame(d, W, H, 3);
            KP u = kp();
            u.n = int(N);
            d.run(K::unshift, {R.id(), G.id(), B.id(), r.f.buf.id()}, u, u.n);
        } else {
            const float shift = (W >= 32 && H >= 32) ? -L.minimum : 0.0f;
            if (shift != 0.0f) addValue(d, cfa.id(), W * H, shift);
            r.f.buf = rcdOnDevice(d, cfa, W, H, colors, shift);
            r.f.w = W;
            r.f.h = H;
            r.f.c = 3;
        }
        r.meta.history.push_back("debayer " + method);
        cfa.reset();
        r.mark("develop.demosaic", &tl::Timings::develop);
        matrixPending = o.cameraMatrix && r.meta.hasColorMatrix;
    } else {
        r.f.buf = Buffer::upload(d, source.data.data(), source.data.size() * sizeof(float));
        r.f.w = W;
        r.f.h = H;
        r.f.c = 3;
        r.mark("develop.copy", &tl::Timings::develop);
    }

    // where the pixels are on the photo (the ground)
    tl::detail::startPhotoMap(r.meta, r.f.w, r.f.h, o);

    // ---- smaller first, colour matrix, exposure, crop
    int w = 0, h = 0;
    if (tl::detail::preResize(r.f.w, r.f.h, o, w, h)) {
        r.resizeTo(w, h);
        r.mark("develop.resize", &tl::Timings::develop);
    }
    const double calm = raw && r.f.w < W ? tl::detail::calmSigma(W, r.f.w) : 0.0;
    if (calm > 0) {  // the colour noise (tl::detail::calmColour)
        const size_t N = size_t(r.f.plane());
        Buffer X(d, N), Y(d, N), T(d, N), B(d, 3 * N);
        KP p = kp();
        p.n = int(N);
        for (int c = 0; c < 3; ++c) {
            p.k0 = c;
            p.k1 = 0;
            d.run(K::copy_plane, {r.f.buf.id(), X.id()}, p, p.n);
            blurPlane(d, X.id(), Y.id(), r.f.w, r.f.h, calm, T.id());
            p.k0 = 0;
            p.k1 = c;
            d.run(K::copy_plane, {Y.id(), B.id()}, p, p.n);
        }
        p.a = tl::detail::kCalmLevel;
        d.run(K::calm, {r.f.buf.id(), B.id()}, p, p.n);
        r.mark("develop.calm", &tl::Timings::develop);
    }
    if (matrixPending && r.meta.hasColorMatrix && !r.meta.displayReferred) {
        KP p = kp();
        p.n = r.f.plane();
        const auto& M = r.meta.rgbCam;
        p.m0 = M[0][0]; p.m1 = M[0][1]; p.m2 = M[0][2];
        p.m3 = M[1][0]; p.m4 = M[1][1]; p.m5 = M[1][2];
        p.m6 = M[2][0]; p.m7 = M[2][1]; p.m8 = M[2][2];
        d.run(K::matrix, {r.f.buf.id()}, p, p.n);
        r.meta.hasColorMatrix = false;
        r.meta.history.push_back("camera color matrix applied (strength 1.000)");
        r.mark("develop.matrix", &tl::Timings::develop);
    }
    const bool useGrid = o.gridCols > 0 && o.gridRows > 0 && int(o.grid.size()) == o.gridCols * o.gridRows;
    if (o.ev != 0.0 || useGrid) {
        std::vector<float> grid;  // EV of each tile (double → float for the GPU)
        grid.reserve(o.grid.size());
        for (const double v : o.grid) grid.push_back(float(v));
        if (grid.empty()) grid.push_back(0.0f);
        Buffer g = uploadVector(d, grid);
        KP p = kp(r.f.w, r.f.h);
        p.r = r.f.c;
        p.a = float(o.ev);
        p.k0 = o.gridCols;
        p.k1 = o.gridRows;
        p.k2 = useGrid ? 1 : 0;
        p.k3 = r.meta.displayReferred ? 1 : 0;
        d.run(K::exposure, {r.f.buf.id(), g.id()}, p, r.f.w, r.f.h);
        r.mark("develop.exposure", &tl::Timings::develop);
    }

    // the rest on the CPU (a step the device does not have)
    // Steps the device does not have run on the CPU; meanwhile the frame lets its place on the device go
    // (other frames use it) and comes back for the rest when there is something to do there
    ImagePtr cpu;  // the frame while it is on the CPU
    auto toCPU = [&] {
        cpu = r.download();
        r.ck.mark("gpu.download", &tl::Timings::finish);
        r.f.buf.reset();
        if (turns) turns->leave();
    };
    auto toDevice = [&] {
        if (turns) {
            turns->enter();
            r.ck.last = tl::detail::StepClock::clock::now();  // the waiting is not part of a step (gpu.wait)
        }
        r.f.buf = Buffer::upload(d, cpu->data.data(), cpu->data.size() * sizeof(float));
        r.f.w = cpu->width;
        r.f.h = cpu->height;
        r.f.c = cpu->channels;
        r.meta = cpu->meta;
        cpu.reset();
        r.mark("gpu.upload", &tl::Timings::finish);
    };
    // Star enhance: on the CPU when other frames wait for the device (on a small GPU, one frame at a time, it
    // held the GPU for seconds while the CPU had nothing to do), or when it is faster there on this computer
    // (the frames of an export: gStarSpeed). Decided once, when the frame comes to the step.
    auto starOnCPU = [&](const tl::Step& s) {
        return s.id == "filter.star_enhance" && turns && (turns->othersWaiting() || gStarSpeed.preferCPU());
    };
    // A frame on the CPU stays there while other frames wait for the device: the GPU (the busy side) goes to
    // them, and this frame does not wait for it, send itself and come back again for one step (on a 1 GB GPU,
    // three frames at a time: star enhance on the CPU, then back to the GPU for a dehaze, 0.3 s on the GPU and
    // about 0.6 s of waiting and transfers)
    auto stayOnCPU = [&]() { return turns && turns->othersWaiting(); };
    // something the device has (not off)
    auto forDevice = [&](const tl::Step& s) {
        return cpu->channels == 3 && stepOnDevice(s.id) && tl::detail::prepareStep(s.id, s.params) != nullptr;
    };

    if (!o.crop.empty()) {
        if (r.crop(o.crop)) {
            r.mark("develop.crop", &tl::Timings::develop);
        } else {
            toCPU();
            tl::detail::runStep("geometry.crop", o.crop, *cpu);
            r.ck.mark("develop.crop", &tl::Timings::develop, false);
        }
    }

    // ---- the recipe
    for (size_t i = 0; i < steps.size(); ++i) {
        const bool learn = steps[i].id == "filter.star_enhance" && turns;  // (how fast each side is)
        const bool onCPU = starOnCPU(steps[i]);
        const auto t0 = tl::detail::StepClock::clock::now();
        const double mpx = double(cpu ? cpu->planeSize() : size_t(r.f.plane())) / 1e6;
        if (cpu && !onCPU && forDevice(steps[i]) && !stayOnCPU()) toDevice();
        if (!cpu) {
            bool done = false;
            if (!onCPU) {
                MeasureSession::Step ms(steps[i].measureKey(i));  // (its measurements: the same keys as on the CPU)
                done = r.step(steps[i]);
            }
            if (done) {
                r.mark(steps[i].id, &tl::Timings::adjust);
                if (learn) gStarSpeed.note(true, std::chrono::duration<double>(tl::detail::StepClock::clock::now() - t0).count() / mpx);
                continue;
            }
            toCPU();
        }
        {
            MeasureSession::Step ms(steps[i].measureKey(i));
            tl::detail::runStep(steps[i].id, steps[i].params, *cpu);
        }
        r.ck.mark(steps[i].id, &tl::Timings::adjust, false);
        if (learn) gStarSpeed.note(false, std::chrono::duration<double>(tl::detail::StepClock::clock::now() - t0).count() / mpx);
    }

    if (cpu) {
        const bool resize = o.width > 0 && o.height > 0 && (cpu->width != o.width || cpu->height != o.height);
        const bool display = !o.keepLinear && !cpu->meta.displayReferred;
        if (cpu->channels == 3 && (resize || display) && !stayOnCPU()) {
            toDevice();  // the video frame on the device
        } else {
            if (resize) {
                *cpu = tl::resize(*cpu, o.width, o.height);
                r.ck.mark("finish.resize", &tl::Timings::finish, false);
            }
            if (display) {
                tl::detail::runStep("tone.display", {{"shoulder", "0"}}, *cpu);
                r.ck.mark("finish.display", &tl::Timings::finish, false);
            }
            out = cpu;
            return true;
        }
    }

    // ---- the video frame
    if (o.width > 0 && o.height > 0 && (r.f.w != o.width || r.f.h != o.height)) {
        r.resizeTo(o.width, o.height);
        r.mark("finish.resize", &tl::Timings::finish);
    }
    if (!o.keepLinear && !r.meta.displayReferred) {
        KP p = kp();
        p.n = r.f.plane();
        p.r = r.f.c;
        p.a = 1.0f;  // shoulder 0
        p.b = 0.0f;
        d.run(K::display, {r.f.buf.id()}, p, p.n);
        r.meta.displayReferred = true;
        r.mark("finish.display", &tl::Timings::finish);
    }
    out = r.download();
    r.ck.mark("gpu.download", &tl::Timings::finish);
    return true;
}

}  // namespace gpu
}  // namespace astro
