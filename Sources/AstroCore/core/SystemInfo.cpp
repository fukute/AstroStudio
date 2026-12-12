#include "core/SystemInfo.hpp"

#include <algorithm>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#include <sys/types.h>
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>

#include <cstdio>
#include <cstring>
#endif

namespace astro {

uint64_t physicalMemoryBytes() {
#if defined(__APPLE__)
    uint64_t mem = 0;
    size_t len = sizeof(mem);
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0) return mem;
    return uint64_t(8) << 30;
#elif defined(_WIN32)
    MEMORYSTATUSEX st;
    st.dwLength = sizeof(st);
    if (GlobalMemoryStatusEx(&st)) return st.ullTotalPhys;
    return uint64_t(8) << 30;
#else
    long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && page > 0) return uint64_t(pages) * uint64_t(page);
    return uint64_t(8) << 30;
#endif
}

uint64_t availableMemoryBytes() {
#if defined(__APPLE__)
    return 0;
#elif defined(_WIN32)
    MEMORYSTATUSEX st;
    st.dwLength = sizeof(st);
    if (!GlobalMemoryStatusEx(&st)) return 0;
    return std::min<uint64_t>(st.ullAvailPhys, st.ullAvailPageFile);
#else
    uint64_t kb = 0;
    if (FILE* f = std::fopen("/proc/meminfo", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            unsigned long long v = 0;
            if (std::sscanf(line, "MemAvailable: %llu kB", &v) == 1) {
                kb = v;
                break;
            }
        }
        std::fclose(f);
    }
    return kb << 10;
#endif
}

size_t autoMemoryBudget() {
    const uint64_t phys = physicalMemoryBytes();
    const uint64_t gb = uint64_t(1) << 30;
    uint64_t b = std::min<uint64_t>(phys * 6 / 10, phys > 4 * gb ? phys - 4 * gb : phys / 2);
    b = std::max<uint64_t>(b, gb);
    return static_cast<size_t>(b);
}

}  // namespace astro
