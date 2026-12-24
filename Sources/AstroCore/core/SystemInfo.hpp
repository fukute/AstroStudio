#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace astro {

uint64_t physicalMemoryBytes();
// Default memory budget: 60% of RAM, leaving at least 4 GB for the system.
size_t autoMemoryBudget();
// Memory that can be used now (Windows: free RAM and commit; Linux: MemAvailable); 0 = not known (macOS, where
// compressed and swapped memory make "free" meaningless). Windows does not overcommit: an allocation past it fails.
uint64_t availableMemoryBytes();
// Memory a new piece of work can count on now, for pacing work (time-lapse frames): availableMemoryBytes, on
// macOS an estimate from the free, inactive, purgeable and speculative pages, on Linux at most what the
// address-space limit of the process leaves (ulimit -v / prlimit: tests of a small computer). 0 = not known.
uint64_t memoryForWork();
// Memory this process uses now (Windows: private bytes, macOS: physical footprint, Linux: resident). 0 = not known.
uint64_t processMemoryBytes();
// iPhone / iPad: large blocks backed by temporary files now (the share of the memory was short; MemoryGuard).
// 0 elsewhere.
uint64_t fileBackedBytes();
// iPhone / iPad: why large blocks could not go to temporary files since the last reset (for the message of a
// step that ran out of memory); empty when they could, and elsewhere
std::string memoryGuardNote();
void resetMemoryGuardNote();
// Apple: the address space this process uses and may use (false: not known)
bool addressSpace(uint64_t& used, uint64_t& total);

}  // namespace astro
