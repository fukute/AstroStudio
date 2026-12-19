// iPhone / iPad: the system stops the app outright when it goes beyond its share of the memory (about 2 GB on
// a 4 GB iPhone), with no error the work could handle. Large blocks (the pictures) are refused here before that
// happens: std::bad_alloc, which every process already handles (the step fails with "out of memory", a frame
// is read again alone, the app says so), instead of the app disappearing.
// Nothing here on other systems (the Mac, Windows, Linux and Android have no such hard limit).

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__APPLE__) && TARGET_OS_IPHONE

#include <os/proc.h>

#include <cstdlib>
#include <new>

namespace {
// blocks smaller than this are never refused (only pictures and their parts are this large)
constexpr std::size_t kLarge = std::size_t(16) << 20;
// left for what cannot fail politely: the screen, the GPU, the system's own work
constexpr std::size_t kReserve = std::size_t(160) << 20;

void* allocate(std::size_t n) {
    if (n >= kLarge) {
        // 0: no share (the simulator)
        const std::size_t left = os_proc_available_memory();
        if (left > 0 && left < n + kReserve) throw std::bad_alloc();
    }
    if (n == 0) n = 1;
    for (;;) {
        if (void* p = std::malloc(n)) return p;
        std::new_handler h = std::get_new_handler();
        if (!h) throw std::bad_alloc();
        h();
    }
}
}  // namespace

// (the standard operator delete frees with std::free, like these allocate with std::malloc)
void* operator new(std::size_t n) { return allocate(n); }
void* operator new[](std::size_t n) { return allocate(n); }

#endif
