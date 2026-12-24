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
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>

#include "i18n/I18n.hpp"

namespace {
// blocks smaller than this are ordinary memory always (only pictures and their parts are this large)
constexpr std::size_t kLarge = std::size_t(16) << 20;
// a large block goes to a file when less than this would be left of the share
constexpr std::size_t kFileFrom = std::size_t(512) << 20;
// left for what cannot fail politely (the screen, the system's own work): below it a large block is refused
constexpr std::size_t kReserve = std::size_t(160) << 20;
// address space and disk kept free for everything else (the address space is tried: a region this large must
// still be free after the block — the system's figures of an app's address space include the shared libraries
// and are no guide)
constexpr std::size_t kAddressReserve = std::size_t(256) << 20;
constexpr std::uint64_t kDiskReserve = std::uint64_t(1) << 30;

// why the last block could not go to a file (for the message of a step that ran out of memory)
enum Why : int { kNone = 0, kDisk, kFile, kAddress, kNoSlot };
std::atomic<int> gWhy{kNone};
std::atomic<int> gWhyErrno{0};
std::atomic<std::uint64_t> gWhyFreeDisk{0};
std::atomic<std::uint64_t> gRefused{0};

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

const char* tempDir() {
    const char* d = std::getenv("TMPDIR");
    return d && *d ? d : "/tmp";
}

void why(Why w, int err = 0) {
    gWhy.store(w);
    gWhyErrno.store(err);
}

bool diskRoom(std::size_t n) {
    struct statfs fs;
    if (statfs(tempDir(), &fs) != 0) {
        why(kDisk, errno);
        return false;
    }
    const std::uint64_t free = std::uint64_t(fs.f_bavail) * std::uint64_t(fs.f_bsize);
    if (free >= n + kDiskReserve) return true;
    gWhyFreeDisk.store(free);
    why(kDisk);
    return false;
}

void* mapFile(std::size_t n) {
    if (!diskRoom(n)) return nullptr;
    char path[1024];
    std::snprintf(path, sizeof(path), "%s/astrostudio_memory_XXXXXX", tempDir());
    const int fd = mkstemp(path);
    if (fd < 0) {
        why(kFile, errno);
        return nullptr;
    }
    unlink(path);  // (gone with the mapping)
    void* p = MAP_FAILED;
    int err = 0;
    if (ftruncate(fd, static_cast<off_t>(n)) != 0) {
        err = errno;
    } else {
        p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p == MAP_FAILED) err = errno;
    }
    close(fd);
    if (p == MAP_FAILED) {
        why(err == ENOMEM ? kAddress : kFile, err);
        return nullptr;
    }
    // room left in the address space for everything else (the allocator's own regions)
    void* probe = mmap(nullptr, kAddressReserve, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (probe == MAP_FAILED) {
        munmap(p, n);
        why(kAddress, errno);
        return nullptr;
    }
    munmap(probe, kAddressReserve);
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
    why(kNoSlot);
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
            if (left < n + kReserve) {
                gRefused.fetch_add(1);
                throw std::bad_alloc();
            }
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

std::string memoryGuardNote() {
    if (gRefused.load() == 0 && gWhy.load() == kNone) return {};
    std::string s = tr("一時ファイルをメモリに使えませんでした");
    char num[64];
    switch (gWhy.load()) {
        case kDisk:
            std::snprintf(num, sizeof(num), "%.1f GB", double(gWhyFreeDisk.load()) / double(1u << 30));
            s += tr("（ストレージの空きが足りません: ") + std::string(num) + tr("）");
            break;
        case kAddress: s += tr("（アドレス空間が足りません）"); break;
        case kFile:
            std::snprintf(num, sizeof(num), "%d", gWhyErrno.load());
            s += tr("（ファイルを作れません: errno ") + std::string(num) + tr("）");
            break;
        case kNoSlot: s += tr("（一時ファイルの数が上限です）"); break;
        default: break;
    }
    return s;
}

void resetMemoryGuardNote() {
    gWhy.store(kNone);
    gRefused.store(0);
}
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
std::string memoryGuardNote() { return {}; }
void resetMemoryGuardNote() {}
}  // namespace astro

#endif
