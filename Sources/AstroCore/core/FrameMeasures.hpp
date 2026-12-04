// Measurements of a whole frame shared by its downscaled previews and its zoomed detail crops.
//
// A process that needs the whole picture (statistics for the black point, the stars, the model of the
// background gradient …) used to measure the image it got: on a preview (downscaled: less noise,
// under-sampled stars) or a detail crop (only a part) the values differed from the full image, so the
// preview and the zoomed view did not show what "apply" gives. Now previews and crops of a frame carry
// a FrameMeasures (meta.frame): each value is computed once from the full frame and cached; the full
// image itself has none and computes the same value directly, so the result is unchanged.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "core/Image.hpp"

namespace astro {

// ---- measurements as numbers (time-lapse: recorded per frame, smoothed over the neighbouring frames)
// A measurement type T can be written as numbers when it has
//   void toNumbers(std::vector<double>& out) const;   static bool fromNumbers(const std::vector<double>&, T&);
// (or is a number, an array of numbers or a vector of doubles). fromNumbers checks the count.
namespace measure_detail {
template <class T, class = void>
struct HasNumbers : std::false_type {};
template <class T>
struct HasNumbers<T, std::void_t<decltype(std::declval<const T&>().toNumbers(std::declval<std::vector<double>&>())),
                                 decltype(T::fromNumbers(std::declval<const std::vector<double>&>(), std::declval<T&>()))>>
    : std::true_type {};
}  // namespace measure_detail

template <class T, class = void>
struct MeasureCodec {
    static constexpr bool enabled = measure_detail::HasNumbers<T>::value;
    static void put(const T& v, std::vector<double>& out) {
        if constexpr (enabled) v.toNumbers(out);
    }
    static bool get(const std::vector<double>& in, T& v) {
        if constexpr (enabled) return T::fromNumbers(in, v);
        return false;
    }
};
template <class T>
struct MeasureCodec<T, std::enable_if_t<std::is_arithmetic<T>::value>> {
    static constexpr bool enabled = true;
    static void put(const T& v, std::vector<double>& out) { out.push_back(double(v)); }
    static bool get(const std::vector<double>& in, T& v) {
        if (in.size() != 1 || !std::isfinite(in[0])) return false;
        v = static_cast<T>(std::is_integral<T>::value ? std::round(in[0]) : in[0]);
        return true;
    }
};
template <class E, size_t N>
struct MeasureCodec<std::array<E, N>, std::enable_if_t<std::is_arithmetic<E>::value>> {
    static constexpr bool enabled = true;
    static void put(const std::array<E, N>& v, std::vector<double>& out) {
        for (const E& e : v) out.push_back(double(e));
    }
    static bool get(const std::vector<double>& in, std::array<E, N>& v) {
        if (in.size() != N) return false;
        for (size_t i = 0; i < N; ++i) {
            if (!std::isfinite(in[i])) return false;
            v[i] = static_cast<E>(in[i]);
        }
        return true;
    }
};
template <>
struct MeasureCodec<std::vector<double>> {
    static constexpr bool enabled = true;
    static void put(const std::vector<double>& v, std::vector<double>& out) { out.insert(out.end(), v.begin(), v.end()); }
    static bool get(const std::vector<double>& in, std::vector<double>& v) {
        for (double x : in)
            if (!std::isfinite(x)) return false;
        v = in;
        return true;
    }
};

// ---- time-lapse: the measurements of the steps of one frame, recorded or given ----------------------
// While a frame of a time-lapse is rendered, every whole-frame measurement of a step (the model of the
// background gradient, the colour of the haze, statistics, …) is recorded as numbers ("<step>#<n>":
// the n-th measurement of the step). The app smooths them over the neighbouring frames and gives them
// back for the render of the video: a value that is measured anew in every frame (and jumps a little
// with the stars, the clouds, the noise) does not make the video flicker.
class MeasureSession {
public:
    using Values = std::map<std::string, std::vector<double>>;

    // given: values to use instead of measuring (may be null); record: keep what is measured
    MeasureSession(const Values* given, bool record) : given_(given), record_(record) {}

    static MeasureSession* current() { return slot(); }

    // the session of the calling thread while it lives
    class Scope {
    public:
        explicit Scope(MeasureSession* s) : prev_(slot()) { slot() = s; }
        ~Scope() { slot() = prev_; }
        Scope(const Scope&) = delete;
        Scope& operator=(const Scope&) = delete;

    private:
        MeasureSession* prev_;
    };
    // one step of the recipe (measurements outside a step are neither recorded nor given)
    class Step {
    public:
        explicit Step(const std::string& key) : s_(slot()) {
            if (s_) s_->begin(key);
        }
        ~Step() {
            if (s_) s_->end();
        }
        Step(const Step&) = delete;
        Step& operator=(const Step&) = delete;

    private:
        MeasureSession* s_;
    };

    bool inStep() const { return !step_.empty(); }
    std::string next() { return step_ + "#" + std::to_string(n_++); }
    const std::vector<double>* given(const std::string& key) const {
        if (!given_) return nullptr;
        auto it = given_->find(key);
        return it == given_->end() ? nullptr : &it->second;
    }
    bool recording() const { return record_; }
    void record(const std::string& key, std::vector<double> v) { recorded[key] = std::move(v); }
    void noteGiven(const std::string& key) { used.push_back(key); }
    void noteUnsmoothable() { ++unsmoothable; }

    Values recorded;                // what was measured (when recording)
    std::vector<std::string> used;  // the keys of the given values that were used
    int unsmoothable = 0;           // measurements that cannot be written as numbers (not smoothed)

private:
    void begin(const std::string& key) {
        step_ = key;
        n_ = 0;
    }
    void end() { step_.clear(); }
    static MeasureSession*& slot() {
        static thread_local MeasureSession* s = nullptr;
        return s;
    }

    const Values* given_;
    bool record_;
    std::string step_;
    int n_ = 0;
};

// a whole-frame measurement through the session of the thread (if any): the given value, else make()
// (recorded). make() returns a T.
template <class T, class F>
std::shared_ptr<const T> sessionMeasure(F&& make) {
    MeasureSession* s = MeasureSession::current();
    if (!s || !s->inStep()) return std::make_shared<const T>(make());
    if constexpr (!MeasureCodec<T>::enabled) {
        s->noteUnsmoothable();
        return std::make_shared<const T>(make());
    } else {
        const std::string key = s->next();
        T given{};
        const std::vector<double>* g = s->given(key);
        const bool haveGiven = g && MeasureCodec<T>::get(*g, given);
        if (haveGiven && !s->recording()) {
            s->noteGiven(key);
            return std::make_shared<const T>(std::move(given));
        }
        T v = make();
        if (s->recording()) {
            std::vector<double> nums;
            MeasureCodec<T>::put(v, nums);
            s->record(key, std::move(nums));
        }
        if (haveGiven) {
            s->noteGiven(key);
            return std::make_shared<const T>(std::move(given));
        }
        return std::make_shared<const T>(std::move(v));
    }
}

class FrameMeasures {
public:
    explicit FrameMeasures(std::weak_ptr<const Image> full) : full_(std::move(full)) {}

    std::shared_ptr<const Image> full() const { return full_.lock(); }

    // the value for `key`: make(full frame) the first time, then cached; nullptr when the full frame
    // is no longer there
    template <class T, class F>
    std::shared_ptr<const T> get(const std::string& key, F&& make) {
        const auto frame = full_.lock();
        if (!frame) return nullptr;
        {
            std::lock_guard<std::mutex> g(m_);
            auto it = values_.find(key);
            if (it != values_.end()) return std::static_pointer_cast<const T>(it->second);
        }
        auto v = std::make_shared<const T>(make(*frame));  // computed outside the lock (may take a while)
        std::lock_guard<std::mutex> g(m_);
        auto ins = values_.emplace(key, v);
        return std::static_pointer_cast<const T>(ins.first->second);
    }

private:
    std::weak_ptr<const Image> full_;
    std::mutex m_;
    std::map<std::string, std::shared_ptr<const void>> values_;
};

// The whole-frame measurement for img: from the full frame when img is a preview / detail crop of one
// (cached), otherwise make(statsImage(img)) (img is the whole frame, or has only a statistics image).
// In a time-lapse frame (MeasureSession) the value is recorded / given (see sessionMeasure).
template <class T, class F>
std::shared_ptr<const T> frameMeasure(const Image& img, const std::string& key, F&& make) {
    auto direct = [&]() -> std::shared_ptr<const T> {
        if (img.meta.frame)
            if (auto v = img.meta.frame->template get<T>(key, make)) return v;
        return std::make_shared<const T>(make(statsImage(img)));
    };
    MeasureSession* s = MeasureSession::current();
    if (s && s->inStep()) return sessionMeasure<T>([&]() -> T { return *direct(); });
    return direct();
}

// How pixels of the full frame map to pixels of img: x_img = (x_full + 0.5) * sx - 0.5 - ox
// (a preview is scaled, a detail crop shifted). Identity when img is the whole frame.
struct FrameMapping {
    double sx = 1, sy = 1, ox = 0, oy = 0;
    double toX(double xf) const { return (xf + 0.5) * sx - 0.5 - ox; }
    double toY(double yf) const { return (yf + 0.5) * sy - 0.5 - oy; }
    double scale() const { return 0.5 * (sx + sy); }
};

inline FrameMapping frameMapping(const Image& img, const Image& full) {
    FrameMapping m;
    if (img.meta.fullWidth > 0) {  // detail crop of the full frame
        m.ox = img.meta.originX;
        m.oy = img.meta.originY;
    } else {  // preview: box averages of f x f pixels (previewScale = 1 / f)
        m.sx = m.sy = img.meta.previewScale / std::max(1e-9, full.meta.previewScale);
    }
    return m;
}

}  // namespace astro
