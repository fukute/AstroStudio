// What a GPU platform provides (Metal: GpuMetal.mm; elsewhere GpuStub.cpp). Used by GpuCommon.cpp.
#pragma once

#include <memory>
#include <string>

#include "gpu/GpuDevice.hpp"

namespace astro {
namespace gpu {
namespace platform {

bool available();
std::string deviceName();
std::string error();                     // why the GPU is not available
std::unique_ptr<Device> makeDevice();    // a device for one job (nullptr: none)

}  // namespace platform
}  // namespace gpu
}  // namespace astro
