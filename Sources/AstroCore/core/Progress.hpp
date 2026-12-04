// Progress / cancellation / logging shared by all processing components.
#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include "i18n/I18n.hpp"

namespace astro {

struct CancelledError : std::runtime_error {
    CancelledError() : std::runtime_error(tr("処理がキャンセルされました")) {}
};

struct ProcessError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

enum class LogLevel : int { Info = 0, Warning = 1, Error = 2 };

// Thread-safe progress sink. Callbacks may be invoked from worker threads.
class Progress {
public:
    using ProgressFn = std::function<bool(double, const std::string&)>;  // return false = cancel
    using LogFn = std::function<void(LogLevel, const std::string&)>;

    Progress() = default;
    Progress(ProgressFn p, LogFn l) : progressFn_(std::move(p)), logFn_(std::move(l)) {}

    // Sub-range mapping so that each step reports 0..1 locally.
    void setRange(double base, double span) { base_ = base; span_ = span; }
    double rangeBase() const { return base_; }
    double rangeSpan() const { return span_; }

    // RAII helper: narrows the current range to [from, to] (local fractions)
    class SubRange {
    public:
        SubRange(Progress& p, double from, double to) : p_(p), b_(p.base_), s_(p.span_) {
            p_.setRange(b_ + s_ * from, s_ * (to - from));
        }
        ~SubRange() { p_.setRange(b_, s_); }
    private:
        Progress& p_;
        double b_, s_;
    };

    void report(double localFraction, const std::string& message = std::string()) {
        if (cancelled_.load()) return;
        std::lock_guard<std::mutex> lock(mutex_);
        if (!message.empty()) lastMessage_ = message;
        if (progressFn_) {
            double f = base_ + span_ * std::min(1.0, std::max(0.0, localFraction));
            if (!progressFn_(f, lastMessage_)) cancelled_.store(true);
        }
    }

    void log(LogLevel level, const std::string& message) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (logFn_) logFn_(level, message);
    }
    void info(const std::string& m) { log(LogLevel::Info, m); }
    void warn(const std::string& m) { log(LogLevel::Warning, m); }

    bool isCancelled() const { return cancelled_.load(); }
    void cancel() { cancelled_.store(true); }
    void throwIfCancelled() const {
        if (cancelled_.load()) throw CancelledError();
    }

private:
    ProgressFn progressFn_;
    LogFn logFn_;
    std::mutex mutex_;
    std::atomic<bool> cancelled_{false};
    std::string lastMessage_;
    double base_ = 0.0, span_ = 1.0;
};

}  // namespace astro
