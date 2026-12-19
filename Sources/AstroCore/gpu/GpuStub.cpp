// Platforms without a GPU implementation (no Metal, built without OpenCL): everything runs on the CPU.
#if !defined(ASTRO_HAVE_METAL) && !defined(ASTRO_HAVE_OPENCL)

#include "gpu/GpuPlatform.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace gpu {
namespace platform {

bool available() { return false; }
std::string deviceName() { return std::string(); }
std::string error() { return tr("この環境では GPU 処理（Metal）は使えません（CPU で処理します）"); }
std::unique_ptr<Device> makeDevice() { return nullptr; }
uint64_t memoryBytes() { return 0; }
uint64_t allocatedBytes() { return 0; }

}  // namespace platform
}  // namespace gpu
}  // namespace astro

#endif
