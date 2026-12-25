// Metal implementation of the GPU module (macOS): a Device whose kernels are the shared per-pixel code
// of GpuKernels.inc (the same code the reference device runs on the CPU in the tests), each wrapped in
// a Metal kernel. Buffers are shared memory (Apple silicon and the integrated GPU of an Intel Mac:
// no copies over a bus; see pickDevice). Kernels are queued
// in one command buffer with a serial encoder (each sees the results of the ones before) until
// finish() commits it and waits.
#if defined(ASTRO_HAVE_METAL)

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <os/proc.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "gpu/GpuPlatform.hpp"
#include "i18n/I18n.hpp"

// Objective-C objects kept in C++ (works with and without ARC)
#if __has_feature(objc_arc)
#define AS_KEEP_NEW(x) ((__bridge_retained void*)(x))  // an object from new... (owned)
#define AS_KEEP(x) ((__bridge_retained void*)(x))      // any other object
#define AS_OBJ(T, p) ((__bridge T)(p))
#else
#define AS_KEEP_NEW(x) ((void*)(x))
#define AS_KEEP(x) ((void*)[(x) retain])
#define AS_OBJ(T, p) ((T)(p))
#endif
#define AS_DROP(p) CFRelease((CFTypeRef)(p))

namespace astro {
namespace gpu {
namespace platform {
namespace {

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
    "#include <metal_stdlib>\n"
    "using namespace metal;\n"
    "#define DEV device\n"
    "#define DEVC device const\n"
    "#define THR thread\n"
    "#define KARGS device float* b0, device float* b1, device float* b2, device float* b3, device float* b4, "
    "device float* b5, device int* q0, device int* q1, constant KP& p, int gx, int gy\n";

// one Metal kernel per shared kernel: as_<name>(buffers 0..7, parameters at 8, size at 9). The launch is in whole
// threadgroups (dispatchThreads, with a last group cut to the size, needs MTLGPUFamilyApple4, the A11, and later:
// the first iPad Pro, A9X, is Apple3); the threads past the size do nothing, as in OpenCL.
#define ASTRO_GPU_WRAP(n)                                                                                    \
    "kernel void as_" #n                                                                                     \
    "(device float* b0 [[buffer(0)]], device float* b1 [[buffer(1)]], device float* b2 [[buffer(2)]], "      \
    "device float* b3 [[buffer(3)]], device float* b4 [[buffer(4)]], device float* b5 [[buffer(5)]], "       \
    "device int* q0 [[buffer(6)]], device int* q1 [[buffer(7)]], constant KP& p [[buffer(8)]], "             \
    "constant int2& gs [[buffer(9)]], uint2 g [[thread_position_in_grid]]) { "                              \
    "if (int(g.x) < gs.x && int(g.y) < gs.y) kr_" #n "(b0, b1, b2, b3, b4, b5, q0, q1, p, int(g.x), int(g.y)); }\n"
const char* kWrappers = ASTRO_GPU_KERNELS(ASTRO_GPU_WRAP);
#undef ASTRO_GPU_WRAP

const char* const kNames[] = {
#define ASTRO_GPU_NAME(n) "as_" #n,
    ASTRO_GPU_KERNELS(ASTRO_GPU_NAME)
#undef ASTRO_GPU_NAME
};

// Buffers kept for the next frames: a new buffer costs the zeroing of its memory (page by page) at
// its first use, which for a 4K frame is a good part of the GPU time. A buffer goes back here only
// when the commands that use it are done; all are let go a few seconds after the GPU is idle.
struct Pool {
    std::mutex m;
    std::multimap<size_t, void*> free;  // length -> buffer (kept)
    size_t bytes = 0;
    int active = 0;  // devices alive
    unsigned generation = 0;
#if TARGET_OS_IPHONE
    // iPhone / iPad: the buffers count in the app's share of the memory (about 2 GB on a 4 GB iPhone)
    static constexpr size_t kMax = size_t(64) << 20;
#else
    static constexpr size_t kMax = size_t(1536) << 20;
#endif

    void* take(size_t len) {
        std::lock_guard<std::mutex> l(m);
        auto it = free.lower_bound(len);
        if (it == free.end() || it->first > len + len / 4) return nullptr;
        void* b = it->second;
        bytes -= it->first;
        free.erase(it);
        return b;
    }
    void give(void* b, size_t len) {
        {
            std::lock_guard<std::mutex> l(m);
            if (bytes + len <= kMax) {
                free.emplace(len, b);
                bytes += len;
                return;
            }
        }
        AS_DROP(b);
    }
    void enter() {
        std::lock_guard<std::mutex> l(m);
        ++active;
        ++generation;
    }
    void leave() {
        unsigned g = 0;
        {
            std::lock_guard<std::mutex> l(m);
            if (--active > 0) return;
            g = ++generation;
        }
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, int64_t(3) * int64_t(NSEC_PER_SEC)),
                       dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
                           trim(g);
                       });
    }
    // all the kept buffers now (the memory is short)
    void dropAll() {
        std::multimap<size_t, void*> drop;
        {
            std::lock_guard<std::mutex> l(m);
            drop.swap(free);
            bytes = 0;
        }
        for (auto& kv : drop) AS_DROP(kv.second);
    }
    void trim(unsigned g) {
        std::multimap<size_t, void*> drop;
        {
            std::lock_guard<std::mutex> l(m);
            if (active > 0 || generation != g) return;
            drop.swap(free);
            bytes = 0;
        }
        for (auto& kv : drop) AS_DROP(kv.second);
    }
};

struct Context {
    Pool pool;
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> queue = nil;
    id<MTLBuffer> dummy = nil;  // bound to the buffers a kernel does not use
    std::vector<id<MTLComputePipelineState>> pipes;
    std::string name;
    std::string error;
    bool ok = false;
};

// The GPU to use (owned). Buffers are shared memory, which costs nothing on a GPU that shares the
// memory with the CPU (Apple silicon, the integrated GPU of an Intel Mac) but goes over the bus on
// every access on a discrete GPU (Intel Macs with an AMD GPU). So an Intel Mac with both uses the
// integrated one; one with only a discrete GPU (Mac Pro, some iMacs) uses that.
id<MTLDevice> pickDevice() {
    id<MTLDevice> chosen = nil;
#if TARGET_OS_OSX
    NSArray<id<MTLDevice>>* all = MTLCopyAllDevices();
    for (id<MTLDevice> d in all) {
        if ([d hasUnifiedMemory] && ![d isRemovable]) {
            chosen = d;
            break;
        }
    }
#if !__has_feature(objc_arc)
    if (chosen != nil) [chosen retain];
    [all release];
#endif
#endif
    // (iPhone / iPad: their one GPU)
    if (chosen == nil) chosen = MTLCreateSystemDefaultDevice();
    return chosen;
}

std::atomic<bool> gStarted{false};  // the context was made (the GPU was used or asked about)

Context& context() {
    static Context ctx;
    static std::once_flag once;
    std::call_once(once, [] {
        gStarted = true;
        @autoreleasepool {
            ctx.device = pickDevice();
            if (ctx.device == nil) {
                ctx.error = tr("Metal に対応した GPU がありません");
                return;
            }
            NSString* devName = [ctx.device name];
            ctx.name = devName ? std::string([devName UTF8String]) : std::string("GPU");
            ctx.queue = [ctx.device newCommandQueue];
            ctx.dummy = [ctx.device newBufferWithLength:64 options:MTLResourceStorageModeShared];
            const std::string src = std::string(kPrefix) + kParams + "\n" + kShared + "\n" + kWrappers;
            MTLCompileOptions* options = [[MTLCompileOptions alloc] init];
            options.fastMathEnabled = NO;  // the same results as the CPU (and NaN stays NaN)
            NSError* err = nil;
            id<MTLLibrary> lib = [ctx.device newLibraryWithSource:[NSString stringWithUTF8String:src.c_str()]
                                                          options:options
                                                            error:&err];
#if !__has_feature(objc_arc)
            [options release];
#endif
            if (lib == nil) {
                ctx.error = std::string(tr("GPU のプログラムを作れません: ")) +
                            (err ? [[err localizedDescription] UTF8String] : "");
                return;
            }
            for (const char* fn : kNames) {
                id<MTLFunction> f = [lib newFunctionWithName:[NSString stringWithUTF8String:fn]];
                id<MTLComputePipelineState> ps = nil;
                if (f != nil) ps = [ctx.device newComputePipelineStateWithFunction:f error:&err];
#if !__has_feature(objc_arc)
                [f release];
#endif
                if (ps == nil) {
                    ctx.error = std::string(tr("GPU の処理を準備できません: ")) + fn;
                    return;
                }
                ctx.pipes.push_back(ps);
            }
            ctx.ok = ctx.queue != nil && ctx.dummy != nil;
        }
    });
    return ctx;
}

class MetalDevice : public Device {
public:
    explicit MetalDevice(Context& c) : c_(c) { c_.pool.enter(); }

    ~MetalDevice() override {
        @autoreleasepool {
            if (cb_) {  // left after a failure: complete it before letting it go
                [AS_OBJ(id<MTLComputeCommandEncoder>, enc_) endEncoding];
                id<MTLCommandBuffer> cb = AS_OBJ(id<MTLCommandBuffer>, cb_);
                [cb commit];
                [cb waitUntilCompleted];
                AS_DROP(enc_);
                AS_DROP(cb_);
            }
            for (const Kept& b : bufs_)
                if (b.p) c_.pool.give(b.p, b.len);
            for (const Kept& b : retired_) c_.pool.give(b.p, b.len);
        }
        c_.pool.leave();
    }

    bool isGPU() const override { return true; }

    int alloc(size_t floats) override {
        const size_t len = (std::max<size_t>(floats * 4, 16) + 4095) / 4096 * 4096;
        // past the GPU's largest buffer (maxBufferLength, much smaller on older iPhones / iPads): on the CPU then
        if (len > size_t([c_.device maxBufferLength])) throw OutOfMemory(tr("GPU のメモリが足りません"));
        void* kept = c_.pool.take(len);
        size_t have = len;
        if (!kept) {
#if TARGET_OS_IPHONE
            // the system stops the app beyond its share: on the CPU instead when the buffer would leave less
            // than this for the rest (the CPU's copies of the image, the screen)
            const size_t reserve = size_t(384) << 20;
            if (size_t left = os_proc_available_memory(); left > 0 && left < len + reserve) {
                c_.pool.dropAll();
                left = os_proc_available_memory();
                if (left < len + reserve) throw OutOfMemory(tr("GPU のメモリが足りません"));
            }
#endif
            @autoreleasepool {
                id<MTLBuffer> b = [c_.device newBufferWithLength:len options:MTLResourceStorageModeShared];
                if (b != nil) kept = AS_KEEP_NEW(b);
            }
            if (!kept) throw OutOfMemory(tr("GPU のメモリが足りません"));
        } else {
            have = NSUInteger([AS_OBJ(id<MTLBuffer>, kept) length]);
        }
        return put(Kept{kept, have});
    }

    int upload(const void* data, size_t bytes) override {
        const int b = alloc((bytes + 3) / 4);
        if (bytes > 0) std::memcpy(this->data(b), data, bytes);
        return b;
    }

    void release(int buf) override {
        if (buf < 0 || size_t(buf) >= bufs_.size() || !bufs_[size_t(buf)].p) return;
        // to the pool when the commands queued so far (which may use it) are done
        retired_.push_back(bufs_[size_t(buf)]);
        bufs_[size_t(buf)] = Kept{nullptr, 0};
        free_.push_back(buf);
    }

    float* data(int buf) override {
        return static_cast<float*>([AS_OBJ(id<MTLBuffer>, bufs_.at(size_t(buf)).p) contents]);
    }

    void run(K k, const Bufs& b, const KP& p, int gx, int gy) override {
        if (gx <= 0 || gy <= 0) return;
        @autoreleasepool {
            if (!cb_) {
                id<MTLCommandBuffer> cb = [c_.queue commandBuffer];
                id<MTLComputeCommandEncoder> enc = cb ? [cb computeCommandEncoderWithDispatchType:MTLDispatchTypeSerial] : nil;
                if (cb && enc) {
                    cb_ = AS_KEEP(cb);
                    enc_ = AS_KEEP(enc);
                }
            }
            if (cb_) {
                id<MTLComputeCommandEncoder> enc = AS_OBJ(id<MTLComputeCommandEncoder>, enc_);
                id<MTLComputePipelineState> ps = c_.pipes[size_t(k)];
                [enc setComputePipelineState:ps];
                for (int i = 0; i < 8; ++i) {
                    const int bi = b.b[i];
                    id<MTLBuffer> mb = bi >= 0 ? AS_OBJ(id<MTLBuffer>, bufs_.at(size_t(bi)).p) : c_.dummy;
                    [enc setBuffer:mb offset:0 atIndex:NSUInteger(i)];
                }
                [enc setBytes:&p length:sizeof(KP) atIndex:8];
                const int size[2] = {gx, gy};
                [enc setBytes:size length:sizeof(size) atIndex:9];
                const NSUInteger maxT = std::max<NSUInteger>(1, [ps maxTotalThreadsPerThreadgroup]);
                const NSUInteger tw = std::max<NSUInteger>(1, [ps threadExecutionWidth]);
                const MTLSize group = gy == 1 ? MTLSizeMake(std::min<NSUInteger>(maxT, 256), 1, 1)
                                              : MTLSizeMake(tw, std::max<NSUInteger>(1, std::min<NSUInteger>(16, maxT / tw)), 1);
                const MTLSize groups = MTLSizeMake((NSUInteger(gx) + group.width - 1) / group.width,
                                                   (NSUInteger(gy) + group.height - 1) / group.height, 1);
                [enc dispatchThreadgroups:groups threadsPerThreadgroup:group];
            }
        }
        if (!cb_) throw Failure(tr("GPU に処理を送れません"));
    }

    void finish() override {
        if (!cb_) {
            recycle();
            return;
        }
        bool ok = true;
        std::string message;
        @autoreleasepool {
            [AS_OBJ(id<MTLComputeCommandEncoder>, enc_) endEncoding];
            id<MTLCommandBuffer> cb = AS_OBJ(id<MTLCommandBuffer>, cb_);
            [cb commit];
            [cb waitUntilCompleted];
            if ([cb status] != MTLCommandBufferStatusCompleted) {
                ok = false;
                NSError* e = [cb error];
                message = std::string(tr("GPU の処理に失敗しました: ")) + (e ? [[e localizedDescription] UTF8String] : "");
            }
            AS_DROP(enc_);
            AS_DROP(cb_);
            enc_ = cb_ = nullptr;
        }
        recycle();
        if (!ok) throw Failure(message);
    }

private:
    struct Kept {
        void* p;
        size_t len;
    };

    // buffers let go before the last finish(): their commands are done
    void recycle() {
        for (const Kept& b : retired_) c_.pool.give(b.p, b.len);
        retired_.clear();
    }

    int put(Kept b) {
        if (!free_.empty()) {
            const int slot = free_.back();
            free_.pop_back();
            bufs_[size_t(slot)] = b;
            return slot;
        }
        bufs_.push_back(b);
        return int(bufs_.size()) - 1;
    }

    Context& c_;
    std::vector<Kept> bufs_;
    std::vector<Kept> retired_;
    std::vector<int> free_;
    void* cb_ = nullptr;
    void* enc_ = nullptr;
};

}  // namespace

bool available() { return context().ok; }

std::string deviceName() { return context().name; }

std::string error() { return context().error; }

std::unique_ptr<Device> makeDevice() {
    Context& c = context();
    if (!c.ok) return nullptr;
    return std::unique_ptr<Device>(new MetalDevice(c));
}

uint64_t allocatedBytes() {
    if (!gStarted.load()) return 0;  // (not made only to say how much it holds)
    Context& c = context();
    if (!c.ok) return 0;
    @autoreleasepool {
        return uint64_t([c.device currentAllocatedSize]);
    }
}

uint64_t memoryBytes() {
    Context& c = context();
    if (!c.ok) return 0;
    @autoreleasepool {
        return uint64_t([c.device recommendedMaxWorkingSetSize]);
    }
}

}  // namespace platform
}  // namespace gpu
}  // namespace astro

#endif  // ASTRO_HAVE_METAL
