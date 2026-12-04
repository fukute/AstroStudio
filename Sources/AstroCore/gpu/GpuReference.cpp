// The reference device: the GPU kernels (GpuKernels.inc) compiled as C++ and run on the CPU, kernel
// after kernel like the GPU does. The tests run the whole GPU pipeline on it and compare it with the
// CPU pipeline; the self test compares the real GPU with it.
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "core/Parallel.hpp"
#include "gpu/GpuDevice.hpp"

namespace astro {
namespace gpu {
namespace kern {
using std::exp;
using std::exp2;
using std::fabs;
using std::floor;
using std::max;
using std::min;
using std::pow;
using std::sin;
using std::sqrt;
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4100)
#endif
#define DEV
#define DEVC const
#define THR
#define KARGS float *b0, float *b1, float *b2, float *b3, float *b4, float *b5, int *q0, int *q1, const KP &p, int gx, int gy
#define ASTRO_GPU_SOURCE(...) __VA_ARGS__
#include "gpu/GpuKernels.inc"
#undef ASTRO_GPU_SOURCE
#undef KARGS
#undef THR
#undef DEVC
#undef DEV
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

using Fn = void (*)(float*, float*, float*, float*, float*, float*, int*, int*, const KP&, int, int);
const Fn kTable[] = {
#define ASTRO_GPU_FN(n) &kr_##n,
    ASTRO_GPU_KERNELS(ASTRO_GPU_FN)
#undef ASTRO_GPU_FN
};
}  // namespace kern

namespace {
class ReferenceDevice : public Device {
public:
    bool isGPU() const override { return false; }

    int alloc(size_t floats) override {
        bufs_.emplace_back(std::max<size_t>(floats, 4), 0.0f);
        return int(bufs_.size()) - 1;
    }
    int upload(const void* data, size_t bytes) override {
        const int id = alloc((bytes + 3) / 4);
        if (bytes) std::memcpy(bufs_[size_t(id)].data(), data, bytes);
        return id;
    }
    void release(int buf) override {
        if (buf >= 0 && size_t(buf) < bufs_.size()) std::vector<float>().swap(bufs_[size_t(buf)]);
    }
    float* data(int buf) override { return bufs_.at(size_t(buf)).data(); }

    void run(K k, const Bufs& b, const KP& p, int gx, int gy) override {
        if (gx <= 0 || gy <= 0) return;
        float* f[6];
        int* q[2];
        for (int i = 0; i < 6; ++i) f[i] = b.b[i] >= 0 ? data(b.b[i]) : nullptr;
        for (int i = 0; i < 2; ++i) q[i] = b.b[6 + i] >= 0 ? reinterpret_cast<int*>(data(b.b[6 + i])) : nullptr;
        const kern::Fn fn = kern::kTable[int(k)];
        if (gy > 1) {
            parallelFor(0, gy, [&](int y) {
                for (int x = 0; x < gx; ++x) fn(f[0], f[1], f[2], f[3], f[4], f[5], q[0], q[1], p, x, y);
            }, std::max(1, 32768 / gx));
        } else {
            const int chunk = 32768, chunks = (gx + chunk - 1) / chunk;
            parallelFor(0, chunks, [&](int c) {
                const int e = std::min(gx, (c + 1) * chunk);
                for (int x = c * chunk; x < e; ++x) fn(f[0], f[1], f[2], f[3], f[4], f[5], q[0], q[1], p, x, 0);
            });
        }
    }
    void finish() override {}

private:
    std::vector<std::vector<float>> bufs_;
};
}  // namespace

std::unique_ptr<Device> makeReferenceDevice() { return std::unique_ptr<Device>(new ReferenceDevice()); }

}  // namespace gpu
}  // namespace astro
