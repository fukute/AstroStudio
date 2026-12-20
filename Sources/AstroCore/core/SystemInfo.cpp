#include "core/SystemInfo.hpp"

#include <algorithm>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif
#elif defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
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
#if TARGET_OS_IPHONE
    // iPhone / iPad: what this app may still take (the system stops an app beyond its share of the memory,
    // about 2 GB on a 4 GB iPhone; 0 in the simulator, which has no share). The checks that use this (frames
    // in memory, frames read at the same time) are off on the Mac, which swaps instead.
    return uint64_t(os_proc_available_memory());
#else
    return 0;
#endif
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

uint64_t memoryForWork() {
#if defined(__APPLE__)
#if TARGET_OS_IPHONE
    // iPhone / iPad: the system stops an app that uses more than its share; what it can still take
    // (0 in the simulator, which has no share: then the free memory of the computer)
    if (const uint64_t left = uint64_t(os_proc_available_memory())) return left;
#endif
    vm_statistics64_data_t vm;
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm), &n) != KERN_SUCCESS) return 0;
    vm_size_t page = 0;
    if (host_page_size(mach_host_self(), &page) != KERN_SUCCESS || page == 0) page = 4096;
    return (uint64_t(vm.free_count) + vm.inactive_count + vm.purgeable_count + vm.speculative_count) * uint64_t(page);
#elif defined(_WIN32)
    return availableMemoryBytes();
#else
    uint64_t avail = availableMemoryBytes();
    struct rlimit rl;
    if (getrlimit(RLIMIT_AS, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY) {
        unsigned long long pages = 0;  // the address space used now (VmSize)
        if (FILE* f = std::fopen("/proc/self/statm", "r")) {
            if (std::fscanf(f, "%llu", &pages) != 1) pages = 0;
            std::fclose(f);
        }
        const uint64_t used = uint64_t(pages) * uint64_t(sysconf(_SC_PAGE_SIZE));
        const uint64_t left = uint64_t(rl.rlim_cur) > used ? uint64_t(rl.rlim_cur) - used : 1;
        avail = avail ? std::min(avail, left) : left;
    }
    return avail;
#endif
}

bool addressSpace(uint64_t& used, uint64_t& total) {
#if defined(__APPLE__)
    task_vm_info_data_t info;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &n) != KERN_SUCCESS) return false;
    if (info.max_address <= info.min_address) return false;
    used = info.virtual_size;
    total = info.max_address - info.min_address;
    return true;
#else
    used = total = 0;
    return false;
#endif
}

uint64_t processMemoryBytes() {
#if defined(__APPLE__)
    task_vm_info_data_t info;
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &n) != KERN_SUCCESS) return 0;
    return uint64_t(info.phys_footprint);
#elif defined(_WIN32)
    PROCESS_MEMORY_COUNTERS_EX pmc;
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) return 0;
    return uint64_t(pmc.PrivateUsage);
#else
    unsigned long long size = 0, resident = 0;
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%llu %llu", &size, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return uint64_t(resident) * uint64_t(sysconf(_SC_PAGE_SIZE));
#endif
}

size_t autoMemoryBudget() {
    const uint64_t gb = uint64_t(1) << 30;
#if defined(__APPLE__) && TARGET_OS_IPHONE
    {
        // iPhone / iPad: half of what the app may use (its share of the memory, not the device's memory)
        const uint64_t left = uint64_t(os_proc_available_memory());  // (0: the simulator)
        if (left > 0) return static_cast<size_t>(std::max<uint64_t>((processMemoryBytes() + left) / 2, gb / 2));
    }
#endif
    const uint64_t phys = physicalMemoryBytes();
    uint64_t b = std::min<uint64_t>(phys * 6 / 10, phys > 4 * gb ? phys - 4 * gb : phys / 2);
    b = std::max<uint64_t>(b, gb);
    return static_cast<size_t>(b);
}

}  // namespace astro
