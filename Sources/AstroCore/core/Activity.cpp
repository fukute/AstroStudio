#include "core/Activity.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>

namespace astro {
namespace activity {
namespace {
using clock = std::chrono::steady_clock;

struct Entry {
    std::string what, stage;
    clock::time_point started, stageStarted;
};

std::mutex& lock() {
    static std::mutex m;
    return m;
}
std::map<int, Entry>& entries() {
    static std::map<int, Entry> e;
    return e;
}
std::atomic<int> gNext{1};
std::atomic<unsigned> gCancel{0};
thread_local int tCurrent = 0;
thread_local unsigned tGeneration = 0;  // of this thread's job
}  // namespace

Job::Job(const std::string& what) : id_(gNext.fetch_add(1)), previous_(tCurrent), previousGeneration_(tGeneration) {
    tGeneration = gCancel.load();
    std::string w = what;
    for (char& c : w)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    const auto now = clock::now();
    {
        std::lock_guard<std::mutex> g(lock());
        entries()[id_] = Entry{w, "", now, now};
    }
    tCurrent = id_;
}

Job::~Job() {
    {
        std::lock_guard<std::mutex> g(lock());
        entries().erase(id_);
    }
    tCurrent = previous_;
    tGeneration = previousGeneration_;
}

void cancelWaiting() { gCancel.fetch_add(1); }

bool cancelled() { return tCurrent != 0 && tGeneration != gCancel.load(); }

void stage(const char* name) {
    if (tCurrent == 0) return;
    std::lock_guard<std::mutex> g(lock());
    auto it = entries().find(tCurrent);
    if (it == entries().end()) return;
    it->second.stage = name;
    it->second.stageStarted = clock::now();
}

std::string lines() {
    const auto now = clock::now();
    std::string out;
    std::lock_guard<std::mutex> g(lock());
    for (const auto& kv : entries()) {
        const Entry& e = kv.second;
        char buf[64];
        std::snprintf(buf, sizeof buf, "\t%.1f\t%.1f\n", std::chrono::duration<double>(now - e.stageStarted).count(),
                      std::chrono::duration<double>(now - e.started).count());
        out += e.what + "\t" + e.stage + buf;
    }
    return out;
}

}  // namespace activity
}  // namespace astro
