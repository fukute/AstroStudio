// iPhone / iPad: the system stops the app outright when it goes beyond its share of the memory (about 2 GB on
// a 4 GB iPhone), with no error the work could handle. So large blocks (pictures and their parts) are looked
// at here, in the C++ allocation every process uses:
//  - plenty of the share left: ordinary memory (fast);
//  - the share getting short: a block backed by a temporary file (mmap of an unlinked file in the app's tmp).
//    Pages of a mapped file do not count in the share (the system writes them to the file when it needs the
//    memory and reads them back when used: slower, but the work goes on — "disk as memory");
//  - neither (no address space or disk left): std::bad_alloc, which every process already handles (the step
//    fails with "out of memory"), instead of the app disappearing.
// Nothing of this on other systems (the Mac, Windows, Linux and Android have no such hard limit).

#include "core/SystemInfo.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#if defined(__APPLE__) && TARGET_OS_IPHONE

#include <fcntl.h>
#include <mach/mach.h>
#include <os/proc.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>

namespace {
// blocks smaller than this are ordinary memory always (only pictures and their parts are this large)
constexpr std::size_t kLarge = std::size_t(16) << 20;
// a large block goes to a file when less than this would be left of the share
constexpr std::size_t kFileFrom = std::size_t(512) << 20;
// left for what cannot fail politely (the screen, the system's own work): below it a large block is refused
constexpr std::size_t kReserve = std::size_t(160) << 20;
// address space and disk kept free for everything else
constexpr std::uint64_t kAddressReserve = std::uint64_t(1) << 30;
constexpr std::uint64_t kDiskReserve = std::uint64_t(1) << 30;

// the blocks in files: (address, size); looked at only while there are any
struct Mapped {
    void* p;
    std::size_t n;
};
constexpr int kSlots = 4096;
Mapped gSlots[kSlots];
int gHigh = 0;  // slots in use are below this
std::atomic<int> gCount{0};
std::atomic<std::uint64_t> gBytes{0};
std::atomic_flag gLock = ATOMIC_FLAG_INIT;
struct Spin {
    Spin() {
        while (gLock.test_and_set(std::memory_order_acquire)) {
        }
    }
    ~Spin() { gLock.clear(std::memory_order_release); }
};

bool addressRoom(std::size_t n) {
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &count) != KERN_SUCCESS)
        return false;
    if (info.max_address <= info.min_address) return false;
    const std::uint64_t space = info.max_address - info.min_address;
    return info.virtual_size + n + kAddressReserve <= space;
}

const char* tempDir() {
    const char* d = std::getenv("TMPDIR");
    return d && *d ? d : "/tmp";
}

bool diskRoom(std::size_t n) {
    struct statfs fs;
    if (statfs(tempDir(), &fs) != 0) return false;
    return std::uint64_t(fs.f_bavail) * std::uint64_t(fs.f_bsize) >= n + kDiskReserve;
}

void* mapFile(std::size_t n) {
    if (!addressRoom(n) || !diskRoom(n)) return nullptr;
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/astrostudio_memory_XXXXXX", tempDir());
    const int fd = mkstemp(path);
    if (fd < 0) return nullptr;
    unlink(path);  // (gone with the mapping)
    void* p = MAP_FAILED;
    if (ftruncate(fd, static_cast<off_t>(n)) == 0) p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED) return nullptr;
    {
        Spin lock;
        for (int k = 0; k < kSlots; ++k) {
            if (gSlots[k].p == nullptr) {
                gSlots[k] = Mapped{p, n};
                if (k >= gHigh) gHigh = k + 1;
                gCount.fetch_add(1, std::memory_order_release);
                gBytes.fetch_add(n);
                return p;
            }
        }
    }
    munmap(p, n);  // (no slot left)
    return nullptr;
}

// a block in a file: unmapped (true); otherwise false
bool unmapFile(void* p) {
    if (gCount.load(std::memory_order_acquire) == 0) return false;
    if ((reinterpret_cast<std::uintptr_t>(p) & 0xFFF) != 0) return false;  // (mappings start on a page)
    std::size_t n = 0;
    {
        Spin lock;
        for (int k = 0; k < gHigh; ++k) {
            if (gSlots[k].p == p) {
                n = gSlots[k].n;
                gSlots[k] = Mapped{nullptr, 0};
                while (gHigh > 0 && gSlots[gHigh - 1].p == nullptr) --gHigh;
                gCount.fetch_sub(1, std::memory_order_release);
                gBytes.fetch_sub(n);
                break;
            }
        }
    }
    if (n == 0) return false;
    munmap(p, n);
    return true;
}

void* allocate(std::size_t n) {
    if (n >= kLarge) {
        // 0: no share (the simulator)
        const std::size_t left = os_proc_available_memory();
        if (left > 0 && left < n + kFileFrom) {
            if (void* p = mapFile(n)) return p;
            if (left < n + kReserve) throw std::bad_alloc();
        }
    }
    if (n == 0) n = 1;
    for (;;) {
        if (void* p = std::malloc(n)) return p;
        std::new_handler h = std::get_new_handler();
        if (!h) throw std::bad_alloc();
        h();
    }
}

void release(void* p) noexcept {
    if (!p) return;
    if (!unmapFile(p)) std::free(p);
}
}  // namespace

namespace astro {
std::uint64_t fileBackedBytes() { return gBytes.load(); }
}  // namespace astro

// (all the forms, so that every block is given back the way it was taken: a file's with munmap, others with free)
void* operator new(std::size_t n) { return allocate(n); }
void* operator new[](std::size_t n) { return allocate(n); }
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return allocate(n);
    } catch (...) {
        return nullptr;
    }
}
void* operator new[](std::size_t n, const std::nothrow_t&) noexcept {
    try {
        return allocate(n);
    } catch (...) {
        return nullptr;
    }
}
void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, std::size_t) noexcept { release(p); }
void operator delete[](void* p, std::size_t) noexcept { release(p); }
void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }
void operator delete[](void* p, const std::nothrow_t&) noexcept { release(p); }

#else

namespace astro {
std::uint64_t fileBackedBytes() { return 0; }
}  // namespace astro

#endif
