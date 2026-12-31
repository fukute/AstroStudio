// A compute device for the kernels of GpuKernels.inc: Metal (GpuMetal.mm) or the reference device
// (GpuReference.cpp: the same kernel code run on the CPU, used by the tests and the self test).
// Buffers live on the device (shared memory on Apple silicon); run() queues a kernel, finish() waits
// for everything queued. Kernels run in order: each one sees the results of the ones before.
#pragma once

#include <cstddef>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>

namespace astro {
namespace gpu {

#define ASTRO_GPU_SOURCE(...) __VA_ARGS__
#include "gpu/GpuParams.inc"
#undef ASTRO_GPU_SOURCE

// every kernel (kr_<name> in GpuKernels.inc, as_<name> in the Metal program)
#define ASTRO_GPU_KERNELS(X)                                                                                     \
    X(fill) X(add) X(copy_plane) X(develop_cfa) X(bilinear) X(superpixel) X(rcd_bvh) X(rcd_vh) X(rcd_lpf)     \
    X(rcd_green) X(rcd_bpq) X(rcd_pq) X(rcd_rb) X(rcd_rbg) X(unshift) X(matrix) X(exposure) X(crop)           \
    X(resample_h) X(resample_v) X(gauss_h) X(gauss_v) X(box_h) X(box_v) X(min_h) X(min_v) X(wb_gain) X(expo) \
    X(display) X(luma) X(tone_out) X(tone_apply) X(lut_plane) X(lut_keep) X(vibrance) X(sharpen_l)          \
    X(sharpen_p) X(clarity) X(dehaze_add) X(dark) X(dehaze_apply) X(seen_to) X(seen_from) X(max_h)    \
    X(max_v) X(mean3) X(min2) X(star_add) X(calm)

enum class K : int {
#define ASTRO_GPU_ENUM(n) n,
    ASTRO_GPU_KERNELS(ASTRO_GPU_ENUM)
#undef ASTRO_GPU_ENUM
    count
};

// buffers of a kernel: b0..b5 (float) then q0 q1 (int); -1 = not used
struct Bufs {
    int b[8] = {-1, -1, -1, -1, -1, -1, -1, -1};
    Bufs(std::initializer_list<int> f, int q0 = -1, int q1 = -1) {
        int i = 0;
        for (int v : f)
            if (i < 6) b[i++] = v;
        b[6] = q0;
        b[7] = q1;
    }
};

// zeroed parameters
inline KP kp(int W = 0, int H = 0) {
    KP p = KP();
    p.W = W;
    p.H = H;
    return p;
}

// the GPU failed (memory, a command): the frame is done again on the CPU
struct Failure : std::runtime_error {
    using std::runtime_error::runtime_error;
};
// the GPU's memory ran out (with fewer frames on it at the same time it may fit)
struct OutOfMemory : Failure {
    using Failure::Failure;
};

class Device {
public:
    virtual ~Device() = default;
    virtual bool isGPU() const = 0;
    virtual int alloc(size_t floats) = 0;               // throws Failure
    virtual int upload(const void* data, size_t bytes) = 0;
    virtual void release(int buf) = 0;
    virtual float* data(int buf) = 0;                   // CPU address (results after finish())
    virtual void run(K k, const Bufs& b, const KP& p, int gx, int gy = 1) = 0;
    virtual void finish() = 0;                          // waits; throws Failure
};

std::unique_ptr<Device> makeReferenceDevice();
std::unique_ptr<Device> makeDevice();  // the GPU (nullptr when there is none)

// a buffer that releases itself
class Buffer {
public:
    Buffer() = default;
    Buffer(Device& d, size_t floats) : d_(&d), id_(d.alloc(floats)), n_(floats) {}
    static Buffer upload(Device& d, const void* data, size_t bytes) {
        Buffer b;
        b.d_ = &d;
        b.id_ = d.upload(data, bytes);
        b.n_ = (bytes + 3) / 4;
        return b;
    }
    Buffer(Buffer&& o) noexcept : d_(o.d_), id_(o.id_), n_(o.n_) { o.id_ = -1; }
    Buffer& operator=(Buffer&& o) noexcept {
        if (this != &o) {
            reset();
            d_ = o.d_;
            id_ = o.id_;
            n_ = o.n_;
            o.id_ = -1;
        }
        return *this;
    }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { reset(); }
    void reset() {
        if (d_ && id_ >= 0) d_->release(id_);
        id_ = -1;
    }
    int id() const { return id_; }
    size_t floats() const { return n_; }
    float* data() const { return d_->data(id_); }
    explicit operator bool() const { return id_ >= 0; }

private:
    Device* d_ = nullptr;
    int id_ = -1;
    size_t n_ = 0;
};

}  // namespace gpu
}  // namespace astro
