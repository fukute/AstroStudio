// Minimal portable thread pool helper (std::thread only).
#pragma once

#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

namespace astro {

inline unsigned workerCount() {
    unsigned n = std::thread::hardware_concurrency();
    return n == 0 ? 4u : n;
}

// Calls f(i) for i in [begin, end) from several threads.
// f must not throw (catch inside and record errors if necessary).
template <class F>
void parallelFor(int begin, int end, F&& f, int grain = 1) {
    const int count = end - begin;
    if (count <= 0) return;
    grain = std::max(1, grain);
    unsigned threads = std::min<unsigned>(workerCount(), static_cast<unsigned>((count + grain - 1) / grain));
    if (threads <= 1) {
        for (int i = begin; i < end; ++i) f(i);
        return;
    }
    std::atomic<int> next(begin);
    auto worker = [&]() {
        for (;;) {
            int start = next.fetch_add(grain);
            if (start >= end) break;
            int stop = std::min(end, start + grain);
            for (int i = start; i < stop; ++i) f(i);
        }
    };
    std::vector<std::thread> pool;
    pool.reserve(threads - 1);
    for (unsigned t = 0; t + 1 < threads; ++t) pool.emplace_back(worker);
    worker();
    for (auto& th : pool) th.join();
}

}  // namespace astro
