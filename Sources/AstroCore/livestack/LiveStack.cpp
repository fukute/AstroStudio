#include "livestack/LiveStack.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "algo/Demosaic.hpp"
#include "algo/StarDetect.hpp"
#include "algo/Warp.hpp"
#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "io/ImageIO.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace live {
namespace {

// median of a sample of a plane (every k-th value)
float sampleMedian(const float* p, size_t n, size_t want = 200000) {
    std::vector<float> s;
    const size_t step = std::max<size_t>(1, n / want);
    s.reserve(n / step + 1);
    for (size_t i = 0; i < n; i += step)
        if (p[i] == p[i]) s.push_back(p[i]);
    if (s.empty()) return 0;
    std::nth_element(s.begin(), s.begin() + long(s.size() / 2), s.end());
    return s[s.size() / 2];
}

std::string fmt1(double v) {
    char b[32];
    std::snprintf(b, sizeof b, "%.1f", v);
    return b;
}

// single hot pixels and cosmic-ray hits replaced by the median of their neighbours of the same colour.
// A star spreads its light to the 8 nearest pixels (in a mosaic: of all colours); a hot pixel does not, so
// a pixel is hot when it is far above the sky and its nearest pixels are almost at the sky.
void removeHotPixels(Image& img) {
    const int w = img.width, h = img.height;
    if (w < 8 || h < 8) return;
    const bool cfa = img.isCFA();
    const int groups = cfa ? 3 : 1;
    const int d = cfa ? 2 : 1;  // the nearest pixels of the same colour
    for (int c = 0; c < img.channels; ++c) {
        float* p = img.plane(c);
        const std::vector<float> src(p, p + img.planeSize());
        auto group = [&](int x, int y) { return cfa ? cfaColorAt(img.cfa, x, y) : 0; };
        // sky and noise of each colour (median; MAD of the difference to the next pixel of the same colour)
        float sky[3] = {0, 0, 0}, sigma[3] = {1e-5f, 1e-5f, 1e-5f};
        for (int g = 0; g < groups; ++g) {
            std::vector<float> v, dv;
            for (int y = 0; y < h; y += 3)
                for (int x = 0; x + d < w; x += 5) {
                    if (group(x, y) != g) continue;
                    const float a = src[size_t(y) * w + x], b = src[size_t(y) * w + x + d];
                    if (a == a && b == b) { v.push_back(a); dv.push_back(std::fabs(a - b)); }
                }
            if (v.size() < 16) continue;
            std::nth_element(v.begin(), v.begin() + long(v.size() / 2), v.end());
            std::nth_element(dv.begin(), dv.begin() + long(dv.size() / 2), dv.end());
            sky[g] = v[v.size() / 2];
            sigma[g] = std::max(1e-5f, 1.4826f * dv[dv.size() / 2] / std::sqrt(2.0f));
        }
        parallelFor(d, h - d, [&](int y) {
            float n[8];
            for (int x = d; x < w - d; ++x) {
                const int g = group(x, y);
                const float a = src[size_t(y) * w + x] - sky[g];
                if (!(a > 8 * sigma[g])) continue;
                float near = -1e30f;
                for (int yy = -1; yy <= 1; ++yy)
                    for (int xx = -1; xx <= 1; ++xx) {
                        if (xx == 0 && yy == 0) continue;
                        const int gg = group(x + xx, y + yy);
                        near = std::max(near, (src[size_t(y + yy) * w + (x + xx)] - sky[gg]) * (sigma[g] / sigma[gg]));
                    }
                if (near > 0.2f * a) continue;  // a star (or something larger)
                int k = 0;
                for (int yy = -d; yy <= d; yy += d)
                    for (int xx = -d; xx <= d; xx += d)
                        if (xx != 0 || yy != 0) n[k++] = src[size_t(y + yy) * w + (x + xx)];
                std::nth_element(n, n + 4, n + 8);
                p[size_t(y) * w + x] = n[4];
            }
        }, 16);
    }
}
}  // namespace

LiveStacker::LiveStacker(const Options& o) : o_(o) {}

bool LiveStacker::prepare(std::string& error) {
    if (!o_.dark.empty()) {
        dark_ = loadImage(o_.dark, error);
        if (!dark_) { error = tr("ダークを読めません: ") + error; return false; }
    }
    if (!o_.flat.empty()) {
        flat_ = loadImage(o_.flat, error);
        if (!flat_) { error = tr("フラットを読めません: ") + error; return false; }
        if (!o_.bias.empty()) {
            // the offset of the camera taken from the flat (else the flat corrects too little)
            ImagePtr b = loadImage(o_.bias, error);
            if (!b) { error = tr("バイアスを読めません: ") + error; return false; }
            if (b->width == flat_->width && b->height == flat_->height && b->channels == flat_->channels) {
                auto f = std::make_shared<Image>(*flat_);
                for (size_t i = 0; i < f->data.size(); ++i) f->data[i] = std::max(1e-6f, f->data[i] - b->data[i]);
                flat_ = f;
            }
        }
        // the mean of each colour of the mosaic (or channel): the flat as a correction around 1
        const Image& f = *flat_;
        if (f.isCFA()) {
            flatNorm_.assign(3, 0.0f);
            double s[3] = {0, 0, 0};
            long n[3] = {0, 0, 0};
            for (int y = 0; y < f.height; y += 2)
                for (int x = 0; x < f.width; x += 2)
                    for (int dy = 0; dy < 2 && y + dy < f.height; ++dy)
                        for (int dx = 0; dx < 2 && x + dx < f.width; ++dx) {
                            const int c = cfaColorAt(f.cfa, x + dx, y + dy);
                            s[c] += f.at(x + dx, y + dy);
                            ++n[c];
                        }
            for (int c = 0; c < 3; ++c) flatNorm_[size_t(c)] = n[c] ? float(s[c] / n[c]) : 1.0f;
        } else {
            for (int c = 0; c < f.channels; ++c) {
                double s = 0;
                for (size_t i = 0; i < f.planeSize(); ++i) s += f.plane(c)[i];
                flatNorm_.push_back(float(s / std::max<size_t>(1, f.planeSize())));
            }
        }
    }
    return true;
}

void LiveStacker::calibrate(Image& img) const {
    if (dark_ && dark_->width == img.width && dark_->height == img.height && dark_->channels == img.channels)
        for (size_t i = 0; i < img.data.size(); ++i) img.data[i] -= dark_->data[i];
    if (flat_ && flat_->width == img.width && flat_->height == img.height && flat_->channels == img.channels) {
        const Image& f = *flat_;
        for (int c = 0; c < img.channels; ++c)
            for (int y = 0; y < img.height; ++y)
                for (int x = 0; x < img.width; ++x) {
                    const int k = img.isCFA() ? cfaColorAt(img.cfa, x, y) : c;
                    const float n = flatNorm_.empty() ? 1.0f : flatNorm_[size_t(std::min<int>(k, int(flatNorm_.size()) - 1))];
                    const float fv = f.at(x, y, c) / std::max(1e-6f, n);
                    if (fv > 0.05f) img.at(x, y, c) /= fv;
                }
    }
}

FrameReport LiveStacker::addFile(const std::string& path) {
    std::string err;
    ImagePtr p = loadImage(path, err);
    if (!p) {
        FrameReport r;
        r.name = fileName(path);
        r.reason = tr("読めません: ") + err;
        std::lock_guard<std::mutex> g(m_);
        ++rejected_;
        return r;
    }
    return add(*p, fileName(path));
}

FrameReport LiveStacker::addMaster(const Image& frame, const std::string& name) {
    const auto t0 = std::chrono::steady_clock::now();
    FrameReport r;
    r.name = name;
    r.exposure = frame.meta.exposure;
    std::lock_guard<std::mutex> g(m_);
    if (!haveRef_) {
        haveRef_ = true;
        W_ = frame.width;
        H_ = frame.height;
        C_ = frame.channels;
        cfa_ = frame.cfa;
        meta_ = frame.meta;
        const size_t n = frame.data.size();
        mean_.assign(n, 0.0f);
        m2_.assign(n, 0.0f);
        count_.assign(n, 0);
    } else if (frame.width != W_ || frame.height != H_ || frame.channels != C_) {
        r.reason = tr("大きさがほかのフレームと違います");
        ++rejected_;
        return r;
    }
    const float kappa = float(o_.kappa);
    parallelFor(0, C_ * H_, [&](int row) {
        const size_t base = size_t(row) * W_;
        for (int x = 0; x < W_; ++x) {
            const size_t k = base + size_t(x);
            const float v = frame.data[k];
            if (v != v) continue;
            const unsigned n = count_[k];
            if (n >= 5) {
                const float sd = std::max(std::sqrt(m2_[k] / float(n - 1)), 1e-4f);
                if (std::fabs(v - mean_[k]) > kappa * sd) continue;  // a cosmic ray
            }
            if (n >= 65535) continue;
            const float d = v - mean_[k];
            mean_[k] += d / float(n + 1);
            m2_[k] += d * (v - mean_[k]);
            count_[k] = uint16_t(n + 1);
        }
    }, 4);
    ++stacked_;
    exposure_ += frame.meta.exposure;
    r.accepted = true;
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

FrameReport LiveStacker::add(const Image& frame, const std::string& name) {
    if (o_.master) return addMaster(frame, name);
    const auto t0 = std::chrono::steady_clock::now();
    FrameReport r;
    r.name = name;
    r.exposure = frame.meta.exposure;
    // the state this frame is measured against (copied: reset may run meanwhile)
    unsigned long epoch;
    bool first;
    StarField ref;
    int W, H, C;
    std::vector<float> refMedian;
    {
        std::lock_guard<std::mutex> g(m_);
        epoch = epoch_;
        first = !haveRef_;
        ref = ref_;
        W = W_;
        H = H_;
        C = C_;
        refMedian = refMedian_;
    }
    auto finish = [&](bool ok, const std::string& why) {  // m_ held by the caller
        r.accepted = ok;
        r.reason = why;
        r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (ok) {
            ++stacked_;
            exposure_ += frame.meta.exposure;
        } else {
            ++rejected_;
        }
        return r;
    };
    auto reject = [&](const std::string& why) {
        std::lock_guard<std::mutex> g(m_);
        if (epoch != epoch_) return r;  // reset meanwhile: not counted
        return finish(false, why);
    };

    Image img = frame;
    calibrate(img);
    if (o_.hotPixels) removeHotPixels(img);
    if (img.isCFA()) img = demosaic(img, DemosaicMethod::RCD);
    for (float& v : img.data)
        if (v != v) v = 0;
    StarDetectParams sp;
    sp.sigma = o_.starSigma;
    sp.maxStars = o_.maxStars;
    const StarField field = detectStars(img, sp);
    r.stars = int(field.stars.size());
    r.fwhm = field.medianFwhm;
    r.background = field.background;

    if (!first && (img.width != W || img.height != H || img.channels != C))
        return reject(tr("大きさ・色がほかのフレームと違います"));
    if (o_.align && r.stars < 8) return reject(tr("星が少なすぎます（") + std::to_string(r.stars) + tr(" 個。雲・ピンぼけ？）"));
    if (!first) {
        if (o_.minStarsRatio > 0 && r.stars < o_.minStarsRatio * double(ref.stars.size()))
            return reject(tr("星が少ない（") + std::to_string(r.stars) + tr(" 個、基準 ") + std::to_string(ref.stars.size()) + tr(" 個。雲？）"));
        if (o_.maxFwhmRatio > 0 && ref.medianFwhm > 0 && r.fwhm > o_.maxFwhmRatio * ref.medianFwhm)
            return reject(tr("星がぼけています（FWHM ") + fmt1(r.fwhm) + tr(" px、基準 ") + fmt1(ref.medianFwhm) + tr(" px）"));
    }
    Image aligned;
    if (!first && o_.align) {
        const MatchResult m = matchStars(ref, field, TransformModel::Rigid, 2.5);
        if (!m.ok) return reject(tr("位置を合わせられません") + (m.message.empty() ? std::string() : tr("（") + m.message + tr("）")));
        Transform2D t = m.transform;
        if (!o_.rotation) {  // translation only: the shift at the centre
            double u, v;
            t.apply(W / 2.0, H / 2.0, u, v);
            t = Transform2D();
            t.c = u - W / 2.0;
            t.f = v - H / 2.0;
        }
        r.dx = t.c;
        r.dy = t.f;
        r.rotation = t.rotationDeg();
        aligned = warpImage(img, t, W, H, WarpKernel::Bicubic);
    } else {
        aligned = std::move(img);
    }
    const int ac = aligned.channels;
    std::vector<float> median(size_t(ac), 0.0f);
    for (int c = 0; c < ac; ++c) median[size_t(c)] = sampleMedian(aligned.plane(c), aligned.planeSize());

    std::lock_guard<std::mutex> g(m_);
    if (epoch != epoch_) return r;  // reset meanwhile: dropped, not counted
    if (!haveRef_) {
        // the first good frame: the reference (its stars, its size, its sky)
        haveRef_ = true;
        ref_ = field;
        W_ = aligned.width;
        H_ = aligned.height;
        C_ = ac;
        meta_ = frame.meta;
        refMedian_ = median;
        const size_t n = size_t(W_) * H_ * C_;
        mean_.assign(n, 0.0f);
        m2_.assign(o_.sigmaClip ? n : 0, 0.0f);
        count_.assign(n, 0);
    } else if (aligned.width != W_ || aligned.height != H_ || ac != C_) {
        return finish(false, tr("大きさ・色がほかのフレームと違います"));
    }
    // the sky made equal to the reference's (an offset per channel)
    std::vector<float> off(size_t(C_), 0.0f);
    if (o_.matchBackground)
        for (int c = 0; c < C_; ++c) off[size_t(c)] = refMedian_[size_t(c)] - median[size_t(c)];
    // into the stack (Welford: mean and variance per pixel; sigma clipping after a few frames)
    const float noise = float(std::max(1e-4, field.noise));
    const bool clip = o_.sigmaClip;
    const float kappa = float(o_.kappa);
    const size_t plane = size_t(W_) * H_;
    parallelFor(0, C_, [&](int c) {
        const float* s = aligned.plane(c);
        for (size_t i = 0; i < plane; ++i) {
            const float v0 = s[i];
            if (v0 != v0) continue;  // outside the frame
            const float v = v0 + off[size_t(c)];
            const size_t k = size_t(c) * plane + i;
            const unsigned n = count_[k];
            if (clip && n >= 5) {
                const float sd = std::max(std::sqrt(m2_[k] / float(n - 1)), noise);
                if (std::fabs(v - mean_[k]) > kappa * sd) continue;  // a satellite, a plane, a cosmic ray
            }
            if (n >= 65535) continue;
            const float d = v - mean_[k];
            mean_[k] += d / float(n + 1);
            if (clip) m2_[k] += d * (v - mean_[k]);
            count_[k] = uint16_t(n + 1);
        }
    }, 1);
    return finish(true, "");
}

Image LiveStacker::snapshot() const {
    std::lock_guard<std::mutex> g(m_);
    if (!haveRef_) return Image();
    Image out(W_, H_, C_);
    out.meta = meta_;
    out.cfa = o_.master ? cfa_ : CFAPattern::None;
    out.meta.exposure = o_.master ? exposure_ / std::max(1, stacked_) : exposure_;  // (a master: the exposure of one)
    out.meta.stackCount = stacked_;
    out.meta.history.push_back("live stack " + std::to_string(stacked_) + " frames");
    for (size_t k = 0; k < mean_.size(); ++k) out.data[k] = count_[k] ? mean_[k] : 0.0f;
    return out;
}

int LiveStacker::stacked() const {
    std::lock_guard<std::mutex> g(m_);
    return stacked_;
}
int LiveStacker::rejected() const {
    std::lock_guard<std::mutex> g(m_);
    return rejected_;
}
double LiveStacker::totalExposure() const {
    std::lock_guard<std::mutex> g(m_);
    return exposure_;
}

void LiveStacker::reset() {
    std::lock_guard<std::mutex> g(m_);
    ++epoch_;
    haveRef_ = false;
    refMedian_.clear();
    ref_ = StarField();
    mean_.clear();
    m2_.clear();
    count_.clear();
    stacked_ = rejected_ = 0;
    exposure_ = 0;
}

}  // namespace live
}  // namespace astro
