#pragma once

#include <cstddef>
#include <cstdint>

namespace astro {

uint64_t physicalMemoryBytes();
// Default memory budget: 60% of RAM, leaving at least 4 GB for the system.
size_t autoMemoryBudget();

}  // namespace astro
