#include "camera/ThreadedCamera.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "i18n/I18n.hpp"

namespace astro {
namespace cam {
namespace {

using Clock = std::chrono::steady_clock;

class ThreadedCamera : public Camera {
    struct Run : Exposure {
        std::atomic<bool> cancel{false};
        Clock::time_point start = Clock::now();
        Device* device = nullptr;
        bool cancelled() const override { return cancel; }
        double elapsed() const override { return std::chrono::duration<double>(Clock::now() - start).count(); }
        bool wait(double seconds) override {
            const auto end = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
            while (!cancel) {
                const auto now = Clock::now();
                if (now >= end) return true;
                if (device) device->idle();
                std::this_thread::sleep_for(std::min<Clock::duration>(end - now, std::chrono::milliseconds(20)));
            }
            return false;
        }
    };

public:
    ThreadedCamera(const CameraInfo& info, std::function<std::unique_ptr<Device>()> make) : info_(info), make_(std::move(make)) {}
    ~ThreadedCamera() override {
        abort();
        {
            std::lock_guard<std::mutex> g(m_);
            quit_ = true;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    bool open(std::string& error) {
        thread_ = std::thread([this] { loop(); });
        bool ok = false;
        call([&] {
            device_ = make_();
            ok = device_ && device_->open(info_, error);
            if (ok) cached_ = device_->controls();
        });
        return ok;
    }

    const CameraInfo& info() const override { return info_; }

    std::vector<Control> controls() override {
        std::vector<Control> out;
        // while a frame is taken: the values read last (the device is busy)
        if (!busy()) call([&] {
            auto c = device_->controls();
            std::lock_guard<std::mutex> g(m_);
            cached_ = std::move(c);
        });
        std::lock_guard<std::mutex> g(m_);
        out = cached_;
        for (Control& c : out)
            if (c.id == "exposure") c.value = exposure_;
        return out;
    }

    bool set(const std::string& id, double value, std::string& error) override {
        if (id == "exposure") {
            std::lock_guard<std::mutex> g(m_);
            exposure_ = std::max(0.00001, value);
            return true;
        }
        if (busy()) {  // set when the frame is done, for the next one
            std::lock_guard<std::mutex> g(m_);
            for (Control& c : cached_)
                if (c.id == id && c.writable) {
                    c.value = value;
                    pending_.emplace_back(id, value);
                    return true;
                }
            error = tr("この設定はありません: ") + id;
            return false;
        }
        bool ok = false;
        call([&] { ok = device_->set(id, value, error); });
        return ok;
    }

    bool start(double seconds, bool dark, std::string& error) override {
        std::lock_guard<std::mutex> g(m_);
        if (state_ == State::Exposing) {
            error = tr("前の露出が終わっていません");
            return false;
        }
        exposure_ = std::max(0.00001, seconds);
        state_ = State::Exposing;
        lastError.clear();
        auto run = std::make_shared<Run>();
        run_ = run;
        ++frames_;
        const double s = exposure_;
        jobs_.push_back([this, run, s, dark] {
            Image img;
            std::string e;
            run->device = device_.get();
            run->start = Clock::now();
            bool ok = false;
            try {
                ok = !run->cancel && device_->expose(s, dark, *run, img, e);
            } catch (const std::exception& x) {
                e = x.what();
            }
            // the settings changed meanwhile (for the next frame), then the values as they are now
            std::unique_lock<std::mutex> l(m_);
            do {
                std::vector<std::pair<std::string, double>> later;
                later.swap(pending_);
                l.unlock();
                for (const auto& p : later) {
                    std::string ignored;
                    device_->set(p.first, p.second, ignored);
                }
                std::vector<Control> now = device_->controls();
                l.lock();
                if (pending_.empty()) cached_ = std::move(now);
            } while (!pending_.empty());
            --frames_;
            if (run_ != run || run->cancel) return;  // stopped meanwhile
            if (ok) {
                img.meta.camera = info_.name;
                img.meta.exposure = s;
                img.meta.imageType = dark ? "DARK" : "LIGHT";
                for (const Control& c : cached_) {
                    if (c.id == "gain" && c.choices.empty()) img.meta.gain = c.value;
                    if (c.id == "temperature") img.meta.temperature = c.value;
                }
                image_ = std::move(img);
                state_ = State::Ready;
            } else {
                failure_ = e.empty() ? tr("露出に失敗しました") : e;
                state_ = State::Failed;
            }
        });
        cv_.notify_all();
        return true;
    }

    State state(double& progress) override {
        std::lock_guard<std::mutex> g(m_);
        if (state_ == State::Exposing && run_) progress = std::min(1.0, run_->elapsed() / exposure_);
        if (state_ == State::Ready) progress = 1;
        if (state_ == State::Failed) {
            lastError = failure_;
            state_ = State::Idle;
            return State::Failed;
        }
        return state_;
    }

    bool download(Image& out, std::string& error) override {
        std::lock_guard<std::mutex> g(m_);
        if (state_ != State::Ready) {
            error = tr("画像を受け取れません");
            return false;
        }
        out = std::move(image_);
        image_ = Image();
        state_ = State::Idle;
        return true;
    }

    // (returns at once: the device ends its exposure on its thread, the next one waits for that)
    void abort() override {
        std::lock_guard<std::mutex> g(m_);
        if (run_) run_->cancel = true;
        run_.reset();
        image_ = Image();
        state_ = State::Idle;
    }

private:
    bool busy() {
        std::lock_guard<std::mutex> g(m_);
        return frames_ > 0;
    }
    void call(const std::function<void()>& fn) {
        bool done = false;
        std::unique_lock<std::mutex> g(m_);
        jobs_.push_back([&] {
            fn();
            std::lock_guard<std::mutex> l(m_);
            done = true;
            done_.notify_all();
        });
        cv_.notify_all();
        done_.wait(g, [&] { return done; });
    }
    void loop() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> g(m_);
                cv_.wait_for(g, std::chrono::milliseconds(20), [&] { return quit_ || !jobs_.empty(); });
                if (!jobs_.empty()) {
                    job = std::move(jobs_.front());
                    jobs_.pop_front();
                } else if (quit_) {
                    break;
                }
            }
            if (job) job();
            else if (device_) device_->idle();
        }
        device_.reset();  // (on its thread, like all calls)
    }

    CameraInfo info_;
    std::function<std::unique_ptr<Device>()> make_;
    std::unique_ptr<Device> device_;  // the thread's
    std::thread thread_;
    std::mutex m_;  // what follows
    std::condition_variable cv_, done_;
    std::deque<std::function<void()>> jobs_;
    bool quit_ = false;
    int frames_ = 0;  // exposures asked for that the device has not finished
    std::shared_ptr<Run> run_;
    State state_ = State::Idle;
    std::string failure_;
    Image image_;
    double exposure_ = 1;
    std::vector<Control> cached_;
    std::vector<std::pair<std::string, double>> pending_;
};

}  // namespace

std::unique_ptr<Camera> openThreaded(const CameraInfo& info, std::function<std::unique_ptr<Device>()> make, std::string& error) {
    auto c = std::unique_ptr<ThreadedCamera>(new ThreadedCamera(info, std::move(make)));
    if (!c->open(error)) {
        if (error.empty()) error = tr("カメラを開けません（ほかのソフトが使っている？）: ") + info.name;
        return nullptr;
    }
    return c;
}

void onOwnThread(const std::function<void()>& fn) { std::thread(fn).join(); }

}  // namespace cam
}  // namespace astro
