#pragma once

#include <cstddef>
#include <cstdint>

namespace astro {

uint64_t physicalMemoryBytes();
// Default memory budget: 60% of RAM, leaving at least 4 GB for the system.
size_t autoMemoryBudget();
// Memory that can be used now (Windows: free RAM and commit; Linux: MemAvailable); 0 = not known (macOS, where
// compressed and swapped memory make "free" meaningless). Windows does not overcommit: an allocation past it fails.
uint64_t availableMemoryBytes();

}  // namespace astro
