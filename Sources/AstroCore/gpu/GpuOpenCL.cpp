// OpenCL implementation of the GPU module (Windows, Linux): GPUs of NVIDIA, AMD and Intel. The OpenCL library
// comes with the graphics driver (OpenCL.dll, libOpenCL.so.1) and is loaded when first needed, so the app needs
// nothing more and runs on the CPU when there is none. The program is the text of GpuKernels.inc compiled as
// OpenCL C, one __kernel per shared kernel (like the Metal wrappers in GpuMetal.mm).
//
// Buffers live in the GPU's memory. data() copies a buffer to the CPU (after finishing the queued kernels) and
// keeps that copy; a kernel that uses the buffer later first sends the copy back (the CPU may have changed it).
//
// Environment: ASTRO_OPENCL=off (no OpenCL), ASTRO_OPENCL_DEVICE=<part of the name> (choose a device),
// ASTRO_OPENCL_CPU=1 (also CPU devices: tests without a GPU), ASTRO_OPENCL_MEMORY=<MB> (behave like a device
// with that much memory: tests of a small GPU).
#if defined(ASTRO_HAVE_OPENCL) && !defined(ASTRO_HAVE_METAL)

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "gpu/GpuPlatform.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace gpu {
namespace platform {
namespace ocl {

// The part of the OpenCL 1.2 API used here (cl.h of Khronos; checked against it below when it is installed)
using cl_int = int32_t;
using cl_uint = uint32_t;
using cl_ulong = uint64_t;
using cl_bool = cl_uint;
using cl_bitfield = cl_ulong;
using cl_device_type = cl_bitfield;
using cl_mem_flags = cl_bitfield;
using cl_command_queue_properties = cl_bitfield;
using cl_platform_info = cl_uint;
using cl_device_info = cl_uint;
using cl_program_build_info = cl_uint;
using cl_context_properties = intptr_t;
using cl_platform_id = struct _cl_platform_id*;
using cl_device_id = struct _cl_device_id*;
using cl_context = struct _cl_context*;
using cl_command_queue = struct _cl_command_queue*;
using cl_mem = struct _cl_mem*;
using cl_program = struct _cl_program*;
using cl_kernel = struct _cl_kernel*;
using cl_event = struct _cl_event*;

constexpr cl_int kSuccess = 0;
constexpr cl_bool kTrue = 1;
constexpr cl_device_type kDeviceTypeCPU = 1 << 1;
constexpr cl_device_type kDeviceTypeGPU = 1 << 2;
constexpr cl_device_type kDeviceTypeAll = 0xFFFFFFFF;
constexpr cl_platform_info kPlatformName = 0x0902;
constexpr cl_device_info kDeviceType = 0x1000;
constexpr cl_device_info kDeviceMaxMemAllocSize = 0x1010;
constexpr cl_device_info kDeviceGlobalMemSize = 0x101F;
constexpr cl_device_info kDeviceAvailable = 0x1027;
constexpr cl_device_info kDeviceName = 0x102B;
constexpr cl_device_info kDeviceVendor = 0x102C;
constexpr cl_device_info kDeviceHostUnifiedMemory = 0x1035;
constexpr cl_program_build_info kProgramBuildLog = 0x1183;
constexpr cl_uint kKernelWorkGroupSize = 0x11B0;
constexpr cl_mem_flags kMemReadWrite = 1 << 0;

#if defined(_WIN32)
#define ASCL_CALL __stdcall
#else
#define ASCL_CALL
#endif

struct Api {
    cl_int(ASCL_CALL* GetPlatformIDs)(cl_uint, cl_platform_id*, cl_uint*);
    cl_int(ASCL_CALL* GetPlatformInfo)(cl_platform_id, cl_platform_info, size_t, void*, size_t*);
    cl_int(ASCL_CALL* GetDeviceIDs)(cl_platform_id, cl_device_type, cl_uint, cl_device_id*, cl_uint*);
    cl_int(ASCL_CALL* GetDeviceInfo)(cl_device_id, cl_device_info, size_t, void*, size_t*);
    cl_context(ASCL_CALL* CreateContext)(const cl_context_properties*, cl_uint, const cl_device_id*,
                                         void(ASCL_CALL*)(const char*, const void*, size_t, void*), void*, cl_int*);
    cl_command_queue(ASCL_CALL* CreateCommandQueue)(cl_context, cl_device_id, cl_command_queue_properties, cl_int*);
    cl_program(ASCL_CALL* CreateProgramWithSource)(cl_context, cl_uint, const char**, const size_t*, cl_int*);
    cl_int(ASCL_CALL* BuildProgram)(cl_program, cl_uint, const cl_device_id*, const char*,
                                    void(ASCL_CALL*)(cl_program, void*), void*);
    cl_int(ASCL_CALL* GetProgramBuildInfo)(cl_program, cl_device_id, cl_program_build_info, size_t, void*, size_t*);
    cl_kernel(ASCL_CALL* CreateKernel)(cl_program, const char*, cl_int*);
    cl_int(ASCL_CALL* GetKernelWorkGroupInfo)(cl_kernel, cl_device_id, cl_uint, size_t, void*, size_t*);
    cl_int(ASCL_CALL* SetKernelArg)(cl_kernel, cl_uint, size_t, const void*);
    cl_int(ASCL_CALL* EnqueueNDRangeKernel)(cl_command_queue, cl_kernel, cl_uint, const size_t*, const size_t*,
                                            const size_t*, cl_uint, const cl_event*, cl_event*);
    cl_mem(ASCL_CALL* CreateBuffer)(cl_context, cl_mem_flags, size_t, void*, cl_int*);
    cl_int(ASCL_CALL* EnqueueWriteBuffer)(cl_command_queue, cl_mem, cl_bool, size_t, size_t, const void*, cl_uint,
                                          const cl_event*, cl_event*);
    cl_int(ASCL_CALL* EnqueueReadBuffer)(cl_command_queue, cl_mem, cl_bool, size_t, size_t, void*, cl_uint,
                                         const cl_event*, cl_event*);
    cl_int(ASCL_CALL* EnqueueFillBuffer)(cl_command_queue, cl_mem, const void*, size_t, size_t, size_t, cl_uint,
                                         const cl_event*, cl_event*);
    cl_int(ASCL_CALL* Finish)(cl_command_queue);
    cl_int(ASCL_CALL* ReleaseMemObject)(cl_mem);
    cl_int(ASCL_CALL* ReleaseCommandQueue)(cl_command_queue);
};

}  // namespace ocl

// the constants above are those of cl.h (where the headers are installed: Linux CI, developers)
#if defined(__has_include)
#if __has_include(<CL/cl.h>)
}  // namespace platform
}  // namespace gpu
}  // namespace astro
#ifndef CL_TARGET_OPENCL_VERSION
#define CL_TARGET_OPENCL_VERSION 120
#endif
#include <CL/cl.h>
namespace astro {
namespace gpu {
namespace platform {
static_assert(ocl::kSuccess == CL_SUCCESS, "CL_SUCCESS");
static_assert(ocl::kTrue == CL_TRUE, "CL_TRUE");
static_assert(ocl::kDeviceTypeCPU == CL_DEVICE_TYPE_CPU, "CL_DEVICE_TYPE_CPU");
static_assert(ocl::kDeviceTypeGPU == CL_DEVICE_TYPE_GPU, "CL_DEVICE_TYPE_GPU");
static_assert(ocl::kDeviceTypeAll == CL_DEVICE_TYPE_ALL, "CL_DEVICE_TYPE_ALL");
static_assert(ocl::kPlatformName == CL_PLATFORM_NAME, "CL_PLATFORM_NAME");
static_assert(ocl::kDeviceType == CL_DEVICE_TYPE, "CL_DEVICE_TYPE");
static_assert(ocl::kDeviceMaxMemAllocSize == CL_DEVICE_MAX_MEM_ALLOC_SIZE, "CL_DEVICE_MAX_MEM_ALLOC_SIZE");
static_assert(ocl::kDeviceGlobalMemSize == CL_DEVICE_GLOBAL_MEM_SIZE, "CL_DEVICE_GLOBAL_MEM_SIZE");
static_assert(ocl::kDeviceAvailable == CL_DEVICE_AVAILABLE, "CL_DEVICE_AVAILABLE");
static_assert(ocl::kDeviceName == CL_DEVICE_NAME, "CL_DEVICE_NAME");
static_assert(ocl::kDeviceVendor == CL_DEVICE_VENDOR, "CL_DEVICE_VENDOR");
static_assert(ocl::kDeviceHostUnifiedMemory == CL_DEVICE_HOST_UNIFIED_MEMORY, "CL_DEVICE_HOST_UNIFIED_MEMORY");
static_assert(ocl::kProgramBuildLog == CL_PROGRAM_BUILD_LOG, "CL_PROGRAM_BUILD_LOG");
static_assert(ocl::kKernelWorkGroupSize == CL_KERNEL_WORK_GROUP_SIZE, "CL_KERNEL_WORK_GROUP_SIZE");
static_assert(ocl::kMemReadWrite == CL_MEM_READ_WRITE, "CL_MEM_READ_WRITE");
static_assert(sizeof(ocl::cl_int) == sizeof(cl_int) && sizeof(ocl::cl_ulong) == sizeof(cl_ulong), "types");
#endif
#endif

namespace {

using namespace ocl;

// ---- the program -------------------------------------------------------------------------------

#define ASTRO_GPU_SOURCE(...) #__VA_ARGS__
const char* kParams =
#include "gpu/GpuParams.inc"
    ;
const char* kShared =
#include "gpu/GpuKernels.inc"
    ;
#undef ASTRO_GPU_SOURCE

const char* kPrefix =
    "#define DEV __global\n"
    "#define DEVC __global const\n"
    "#define THR\n"
    "#define KARGS __global float* b0, __global float* b1, __global float* b2, __global float* b3, "
    "__global float* b4, __global float* b5, __global int* q0, __global int* q1, KP p, int gx, int gy\n";

// one OpenCL kernel per shared kernel: as_<name>(buffers 0..7, parameters 8, size 9..10). The launch is
// rounded up to whole work groups (a size like 4234 x 2826 leaves the driver only tiny groups that divide it,
// many times slower on NVIDIA); the threads past the size do nothing.
#define ASTRO_GPU_WRAP(n)                                                                                    \
    "__kernel void as_" #n                                                                                   \
    "(__global float* b0, __global float* b1, __global float* b2, __global float* b3, __global float* b4, "  \
    "__global float* b5, __global int* q0, __global int* q1, KP p, int gw, int gh) { "                      \
    "const int x = (int)get_global_id(0), y = (int)get_global_id(1); if (x < gw && y < gh) kr_" #n          \
    "(b0, b1, b2, b3, b4, b5, q0, q1, p, x, y); }\n"
const char* kWrappers = ASTRO_GPU_KERNELS(ASTRO_GPU_WRAP);
#undef ASTRO_GPU_WRAP

const char* const kNames[] = {
#define ASTRO_GPU_NAME(n) "as_" #n,
    ASTRO_GPU_KERNELS(ASTRO_GPU_NAME)
#undef ASTRO_GPU_NAME
};

// C99 inline functions need a definition elsewhere: here every helper is "static inline"
std::string programText() {
    std::string shared = kShared;
    std::string out;
    out.reserve(shared.size() + 4096);
    for (size_t i = 0; i < shared.size();) {
        const bool start = i == 0 || !(std::isalnum(static_cast<unsigned char>(shared[i - 1])) || shared[i - 1] == '_');
        if (start && shared.compare(i, 7, "inline ") == 0) {
            out += "static inline ";
            i += 7;
        } else {
            out += shared[i++];
        }
    }
    return std::string(kPrefix) + kParams + "\ntypedef struct KP KP;\n" + out + "\n" + kWrappers;
}

std::string env(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---- the shared context: library, device, program (made once) --------------------------------------------------

struct Context {
    Api api{};
    void* library = nullptr;
    cl_device_id device = nullptr;
    cl_context context = nullptr;
    cl_program program = nullptr;
    cl_kernel kernels[size_t(K::count)] = {};
    size_t groupMax[size_t(K::count)] = {};  // CL_KERNEL_WORK_GROUP_SIZE of each kernel
    std::mutex launch;  // clSetKernelArg + clEnqueueNDRangeKernel of a shared kernel object
    std::string name, error;
    size_t maxAlloc = 0;
    uint64_t memory = 0;  // CL_DEVICE_GLOBAL_MEM_SIZE
    uint64_t pretend = 0;                   // ASTRO_OPENCL_MEMORY: allocations beyond it fail
    std::atomic<uint64_t> allocated{0};     // by all the devices (with pretend)
    bool ok = false;
};

Context& ctx() {
    static Context c;
    return c;
}

template <class F>
bool load(void* lib, const char* name, F& f) {
#if defined(_WIN32)
    f = reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(lib), name)));
#else
    f = reinterpret_cast<F>(dlsym(lib, name));
#endif
    return f != nullptr;
}

std::string deviceString(Api& a, cl_device_id d, cl_device_info what) {
    size_t n = 0;
    if (a.GetDeviceInfo(d, what, 0, nullptr, &n) != kSuccess || n == 0) return std::string();
    std::string s(n, '\0');
    a.GetDeviceInfo(d, what, n, &s[0], nullptr);
    while (!s.empty() && (s.back() == '\0' || s.back() == ' ')) s.pop_back();
    return s;
}

template <class T>
T deviceValue(Api& a, cl_device_id d, cl_device_info what) {
    T v{};
    a.GetDeviceInfo(d, what, sizeof v, &v, nullptr);
    return v;
}

void setUp(Context& c) {
    if (lower(env("ASTRO_OPENCL")) == "off") {
        c.error = tr("OpenCL はオフです（ASTRO_OPENCL=off。CPU で処理します）");
        return;
    }
#if defined(_WIN32)
    c.library = reinterpret_cast<void*>(LoadLibraryA("OpenCL.dll"));
#else
    c.library = dlopen("libOpenCL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!c.library) c.library = dlopen("libOpenCL.so", RTLD_NOW | RTLD_LOCAL);
#endif
    if (!c.library) {
        c.error = tr("GPU を使う OpenCL が見つかりません（グラフィックのドライバーと一緒に入ります。CPU で処理します）");
        return;
    }
    Api& a = c.api;
    void* l = c.library;
    if (!load(l, "clGetPlatformIDs", a.GetPlatformIDs) || !load(l, "clGetPlatformInfo", a.GetPlatformInfo) ||
        !load(l, "clGetDeviceIDs", a.GetDeviceIDs) || !load(l, "clGetDeviceInfo", a.GetDeviceInfo) ||
        !load(l, "clCreateContext", a.CreateContext) || !load(l, "clCreateCommandQueue", a.CreateCommandQueue) ||
        !load(l, "clCreateProgramWithSource", a.CreateProgramWithSource) ||
        !load(l, "clBuildProgram", a.BuildProgram) || !load(l, "clGetProgramBuildInfo", a.GetProgramBuildInfo) ||
        !load(l, "clCreateKernel", a.CreateKernel) || !load(l, "clSetKernelArg", a.SetKernelArg) ||
        !load(l, "clGetKernelWorkGroupInfo", a.GetKernelWorkGroupInfo) ||
        !load(l, "clEnqueueNDRangeKernel", a.EnqueueNDRangeKernel) || !load(l, "clCreateBuffer", a.CreateBuffer) ||
        !load(l, "clEnqueueWriteBuffer", a.EnqueueWriteBuffer) ||
        !load(l, "clEnqueueReadBuffer", a.EnqueueReadBuffer) ||
        !load(l, "clEnqueueFillBuffer", a.EnqueueFillBuffer) || !load(l, "clFinish", a.Finish) ||
        !load(l, "clReleaseMemObject", a.ReleaseMemObject) ||
        !load(l, "clReleaseCommandQueue", a.ReleaseCommandQueue)) {
        c.error = tr("OpenCL のライブラリが古すぎます（1.2 以降が必要です。CPU で処理します）");
        return;
    }

    // the device: a GPU (with ASTRO_OPENCL_CPU=1 also a CPU), separate memory and more memory first
    const bool allowCPU = env("ASTRO_OPENCL_CPU") == "1";
    const std::string want = lower(env("ASTRO_OPENCL_DEVICE"));
    cl_uint np = 0;
    if (a.GetPlatformIDs(0, nullptr, &np) != kSuccess || np == 0) {
        c.error = tr("OpenCL の GPU が見つかりません（CPU で処理します）");
        return;
    }
    std::vector<cl_platform_id> platforms(np);
    a.GetPlatformIDs(np, platforms.data(), nullptr);
    double bestScore = -1;
    for (cl_platform_id pl : platforms) {
        cl_uint nd = 0;
        if (a.GetDeviceIDs(pl, kDeviceTypeAll, 0, nullptr, &nd) != kSuccess || nd == 0) continue;
        std::vector<cl_device_id> devs(nd);
        a.GetDeviceIDs(pl, kDeviceTypeAll, nd, devs.data(), nullptr);
        for (cl_device_id d : devs) {
            const cl_device_type type = deviceValue<cl_device_type>(a, d, kDeviceType);
            const bool gpu = (type & kDeviceTypeGPU) != 0;
            if (!gpu && !(allowCPU && (type & kDeviceTypeCPU))) continue;
            if (!deviceValue<cl_bool>(a, d, kDeviceAvailable)) continue;
            const std::string name = deviceString(a, d, kDeviceName);
            if (!want.empty() && lower(name).find(want) == std::string::npos) continue;
            const double mem = double(deviceValue<cl_ulong>(a, d, kDeviceGlobalMemSize));
            const bool unified = deviceValue<cl_bool>(a, d, kDeviceHostUnifiedMemory) != 0;
            const double score = (gpu ? 4e15 : 0) + (unified ? 0 : 2e15) + mem;
            if (score > bestScore) {
                bestScore = score;
                c.device = d;
                c.name = name;
                c.maxAlloc = size_t(deviceValue<cl_ulong>(a, d, kDeviceMaxMemAllocSize));
                c.memory = uint64_t(mem);
            }
        }
    }
    if (!c.device) {
        c.error = tr("OpenCL の GPU が見つかりません（CPU で処理します）");
        return;
    }
    const long long pretendMB = std::atoll(env("ASTRO_OPENCL_MEMORY").c_str());
    if (pretendMB > 0) {
        c.pretend = uint64_t(pretendMB) << 20;
        c.memory = std::min(c.memory, c.pretend);
        c.maxAlloc = std::min<size_t>(c.maxAlloc ? c.maxAlloc : SIZE_MAX, size_t(c.pretend / 4));
    }
    cl_int err = 0;
    c.context = a.CreateContext(nullptr, 1, &c.device, nullptr, nullptr, &err);
    if (!c.context || err != kSuccess) {
        c.error = tr("GPU を準備できません (OpenCL ") + std::to_string(err) + ")";
        return;
    }
    const std::string text = programText();
    const char* src = text.c_str();
    const size_t len = text.size();
    c.program = a.CreateProgramWithSource(c.context, 1, &src, &len, &err);
    if (!c.program || err != kSuccess ||
        (err = a.BuildProgram(c.program, 1, &c.device, "-cl-std=CL1.2", nullptr, nullptr)) != kSuccess) {
        size_t n = 0;
        std::string log;
        if (c.program && a.GetProgramBuildInfo(c.program, c.device, kProgramBuildLog, 0, nullptr, &n) == kSuccess &&
            n > 1) {
            log.resize(n);
            a.GetProgramBuildInfo(c.program, c.device, kProgramBuildLog, n, &log[0], nullptr);
            if (log.size() > 600) log = log.substr(0, 600) + " …";
        }
        c.error = tr("GPU のプログラムを作れません (OpenCL ") + std::to_string(err) + ") " + log;
        return;
    }
    for (int k = 0; k < int(K::count); ++k) {
        c.kernels[k] = a.CreateKernel(c.program, kNames[k], &err);
        if (!c.kernels[k] || err != kSuccess) {
            c.error = tr("GPU のプログラムを作れません (OpenCL ") + std::to_string(err) + ") " + kNames[k];
            return;
        }
        size_t most = 0;
        if (a.GetKernelWorkGroupInfo(c.kernels[k], c.device, kKernelWorkGroupSize, sizeof most, &most, nullptr) !=
                kSuccess ||
            most == 0)
            most = 64;
        c.groupMax[k] = most;
    }
    const std::string vendor = deviceString(a, c.device, kDeviceVendor);
    if (!vendor.empty() && lower(c.name).find(lower(vendor).substr(0, 5)) == std::string::npos)
        c.name = vendor + " " + c.name;
    {
        std::ostringstream os;
        os.precision(1);
        os << std::fixed << " (OpenCL, " << double(c.memory) / double(1ull << 30) << " GB)";
        c.name += os.str();
    }
    c.ok = true;
}

Context& shared() {
    static std::once_flag once;
    std::call_once(once, [] { setUp(ctx()); });
    return ctx();
}

// ---- a device for one job ----------------------------------------------------------------------------------------

class CLDevice : public Device {
public:
    explicit CLDevice(Context& c) : c_(c), a_(c.api) {
        cl_int err = 0;
        queue_ = a_.CreateCommandQueue(c_.context, c_.device, 0, &err);
        if (!queue_ || err != kSuccess) throw Failure(tr("GPU に処理を送れません"));
        dummy_ = a_.CreateBuffer(c_.context, kMemReadWrite, 64, nullptr, &err);
        if (!dummy_ || err != kSuccess) throw Failure(tr("GPU のメモリが足りません"));
    }
    ~CLDevice() override {
        if (queue_) a_.Finish(queue_);
        for (Buf& b : bufs_)
            if (b.mem) {
                a_.ReleaseMemObject(b.mem);
                if (c_.pretend) c_.allocated -= b.bytes;
            }
        if (dummy_) a_.ReleaseMemObject(dummy_);
        if (queue_) a_.ReleaseCommandQueue(queue_);
    }

    bool isGPU() const override { return true; }

    int alloc(size_t floats) override {
        const size_t bytes = std::max<size_t>(floats, 4) * sizeof(float);
        if (c_.maxAlloc && bytes > c_.maxAlloc)
            throw OutOfMemory(tr("GPU のメモリが足りません（一度に確保できる ") + std::to_string(c_.maxAlloc >> 20) +
                              tr(" MB を超えます）"));
        if (c_.pretend && c_.allocated.fetch_add(bytes) + bytes > c_.pretend) {
            c_.allocated -= bytes;
            throw OutOfMemory(std::string(tr("GPU のメモリが足りません (OpenCL ")) + "-4)");
        }
        cl_int err = 0;
        cl_mem m = a_.CreateBuffer(c_.context, kMemReadWrite, bytes, nullptr, &err);
        if (!m || err != kSuccess) {
            if (c_.pretend) c_.allocated -= bytes;
            throw OutOfMemory(tr("GPU のメモリが足りません (OpenCL ") + std::to_string(err) + ")");
        }
        const float zero = 0.0f;  // the same as the reference device (and new Metal buffers)
        check(a_.EnqueueFillBuffer(queue_, m, &zero, sizeof zero, 0, bytes, 0, nullptr, nullptr));
        Buf b;
        b.mem = m;
        b.bytes = bytes;
        for (size_t i = 0; i < bufs_.size(); ++i)
            if (!bufs_[i].mem) {
                bufs_[i] = std::move(b);
                return int(i);
            }
        bufs_.push_back(std::move(b));
        return int(bufs_.size()) - 1;
    }

    int upload(const void* data, size_t bytes) override {
        const int id = alloc((bytes + 3) / 4);
        if (bytes) check(a_.EnqueueWriteBuffer(queue_, bufs_[size_t(id)].mem, kTrue, 0, bytes, data, 0, nullptr, nullptr));
        return id;
    }

    void release(int buf) override {
        if (buf < 0 || size_t(buf) >= bufs_.size() || !bufs_[size_t(buf)].mem) return;
        if (c_.pretend) {  // the memory is free when the kernels queued so far are done
            a_.Finish(queue_);
            c_.allocated -= bufs_[size_t(buf)].bytes;
        }
        a_.ReleaseMemObject(bufs_[size_t(buf)].mem);
        bufs_[size_t(buf)] = Buf();
    }

    float* data(int buf) override {
        Buf& b = bufs_.at(size_t(buf));
        if (!b.hostValid) {
            finish();
            b.host.resize(b.bytes / sizeof(float));
            check(a_.EnqueueReadBuffer(queue_, b.mem, kTrue, 0, b.bytes, b.host.data(), 0, nullptr, nullptr));
            b.hostValid = true;
        }
        b.hostHeld = true;  // the CPU may write through the pointer: sent back before the next kernel
        return b.host.data();
    }

    void run(K k, const Bufs& bufs, const KP& p, int gx, int gy) override {
        if (gx <= 0 || gy <= 0) return;
        cl_mem args[8];
        for (int i = 0; i < 8; ++i) {
            const int id = bufs.b[i];
            if (id < 0) {
                args[i] = dummy_;
                continue;
            }
            Buf& b = bufs_.at(size_t(id));
            if (b.hostHeld) {
                check(a_.EnqueueWriteBuffer(queue_, b.mem, kTrue, 0, b.bytes, b.host.data(), 0, nullptr, nullptr));
                b.hostHeld = false;
            }
            b.hostValid = false;  // the kernel may change it
            args[i] = b.mem;
        }
        // work groups of 256 (32 x 8: a row of 32 threads reads neighbouring pixels), fewer when the kernel
        // allows less; the launch is rounded up to whole groups
        const size_t most = c_.groupMax[int(k)];
        size_t local[2];
        if (gy == 1) {
            local[0] = std::min<size_t>(256, most);
            local[1] = 1;
        } else {
            local[0] = std::min<size_t>(32, most);
            local[1] = std::max<size_t>(1, std::min<size_t>(8, most / local[0]));
        }
        const size_t global[2] = {(size_t(gx) + local[0] - 1) / local[0] * local[0],
                                  (size_t(gy) + local[1] - 1) / local[1] * local[1]};
        const cl_int size[2] = {gx, gy};
        cl_kernel kernel = c_.kernels[int(k)];
        std::lock_guard<std::mutex> l(c_.launch);
        for (cl_uint i = 0; i < 8; ++i) check(a_.SetKernelArg(kernel, i, sizeof(cl_mem), &args[i]));
        check(a_.SetKernelArg(kernel, 8, sizeof(KP), &p));
        check(a_.SetKernelArg(kernel, 9, sizeof(cl_int), &size[0]));
        check(a_.SetKernelArg(kernel, 10, sizeof(cl_int), &size[1]));
        check(a_.EnqueueNDRangeKernel(queue_, kernel, 2, nullptr, global, local, 0, nullptr, nullptr));
    }

    void finish() override { check(a_.Finish(queue_)); }

private:
    struct Buf {
        cl_mem mem = nullptr;
        size_t bytes = 0;
        std::vector<float> host;  // copy for data()
        bool hostValid = false;   // host has the device's content
        bool hostHeld = false;    // data() handed out the pointer: the CPU may have written
    };

    void check(cl_int err) {
        if (err == kSuccess) return;
        // -4 / -5 / -6: memory or resources (-5 also when the driver stopped a command that took too long)
        if (err == -4 || err == -5 || err == -6) throw OutOfMemory(tr("GPU のメモリが足りません (OpenCL ") + std::to_string(err) + ")");
        throw Failure(tr("GPU の処理に失敗しました (OpenCL ") + std::to_string(err) + ")");
    }

    Context& c_;
    Api& a_;
    cl_command_queue queue_ = nullptr;
    cl_mem dummy_ = nullptr;
    std::vector<Buf> bufs_;
};

}  // namespace

bool available() { return shared().ok; }

std::string deviceName() { return shared().name; }

std::string error() {
    Context& c = shared();
    return c.ok ? std::string() : c.error;
}

uint64_t memoryBytes() { return shared().ok ? shared().memory : 0; }
uint64_t allocatedBytes() { return 0; }

std::unique_ptr<Device> makeDevice() {
    Context& c = shared();
    if (!c.ok) return nullptr;
    try {
        return std::unique_ptr<Device>(new CLDevice(c));
    } catch (const Failure&) {
        return nullptr;
    }
}

}  // namespace platform
}  // namespace gpu
}  // namespace astro

#endif
