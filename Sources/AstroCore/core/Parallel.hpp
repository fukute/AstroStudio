// Minimal portable thread pool helper (std::thread only).
#pragma once

#include <algorithm>
#include <atomic>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace astro {

inline unsigned workerCount() {
    unsigned n = std::thread::hardware_concurrency();
    return n == 0 ? 4u : n;
}

// Calls f(i) for i in [begin, end) from several threads.
// An exception thrown by f (out of memory, an error of the GPU …) stops the loop: the other threads finish the
// block they are in, and the exception is thrown again on the calling thread (an exception left in a thread of
// its own would end the program: std::terminate). When no more threads can be started (memory, system limits)
// the ones started do the work.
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
    std::exception_ptr failure;
    std::mutex failureLock;
    auto worker = [&]() noexcept {
        try {
            for (;;) {
                int start = next.fetch_add(grain);
                if (start >= end) break;
                int stop = std::min(end, start + grain);
                for (int i = start; i < stop; ++i) f(i);
            }
        } catch (...) {
            std::lock_guard<std::mutex> lock(failureLock);
            if (!failure) failure = std::current_exception();
            next.store(end);  // the others stop after their block
        }
    };
    std::vector<std::thread> pool;
    try {
        pool.reserve(threads - 1);
        for (unsigned t = 0; t + 1 < threads; ++t) pool.emplace_back(worker);
    } catch (...) {
        // no more threads now: the started ones (and this one) do the work
    }
    worker();
    for (auto& th : pool) th.join();
    if (failure) std::rethrow_exception(failure);
}

}  // namespace astro
