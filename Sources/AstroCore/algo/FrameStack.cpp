#include "algo/FrameStack.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>

#include "core/FileUtil.hpp"
#include "core/Progress.hpp"
#include "core/Stats.hpp"
#include "i18n/I18n.hpp"

namespace astro {

const float* u16ToFloatTable() {
    static const std::vector<float> table = [] {
        std::vector<float> t(65536);
        for (int i = 0; i < 65536; ++i) t[i] = static_cast<float>(i * (1.0 / 65535.0));
        return t;
    }();
    return table.data();
}

uint16_t floatToHalf(float f) {
    uint32_t x;
    std::memcpy(&x, &f, 4);
    const uint32_t sign = (x >> 16) & 0x8000u;
    uint32_t mant = x & 0x7fffffu;
    const int exp = static_cast<int>((x >> 23) & 0xff);
    if (exp == 255) return static_cast<uint16_t>(sign | 0x7c00u | (mant ? 0x200u : 0u));  // inf / NaN
    const int e = exp - 127 + 15;
    if (e >= 31) return static_cast<uint16_t>(sign | 0x7c00u);                            // overflow
    if (e <= 0) {                                                                         // subnormal
        if (e < -10) return static_cast<uint16_t>(sign);
        mant |= 0x800000u;
        const int shift = 14 - e;
        uint32_t h = mant >> shift;
        const uint32_t rem = mant & ((1u << shift) - 1), half = 1u << (shift - 1);
        if (rem > half || (rem == half && (h & 1))) ++h;
        return static_cast<uint16_t>(sign | h);
    }
    uint32_t h = sign | (static_cast<uint32_t>(e) << 10) | (mant >> 13);
    const uint32_t rem = mant & 0x1fffu;
    if (rem > 0x1000u || (rem == 0x1000u && (h & 1))) ++h;  // round to nearest even (carry is correct)
    return static_cast<uint16_t>(h);
}

const float* halfToFloatTable() {
    static const std::vector<float> table = [] {
        std::vector<float> t(65536);
        for (uint32_t h = 0; h < 65536; ++h) {
            const uint32_t sign = (h & 0x8000u) << 16;
            const uint32_t e = (h >> 10) & 0x1f, m = h & 0x3ff;
            uint32_t bits;
            if (e == 0) {
                if (m == 0) bits = sign;
                else {  // subnormal half -> normal float
                    int ee = -1;
                    uint32_t mm = m;
                    do { ++ee; mm <<= 1; } while ((mm & 0x400) == 0);
                    bits = sign | (static_cast<uint32_t>(127 - 15 - ee) << 23) | ((mm & 0x3ff) << 13);
                }
            } else if (e == 31) {
                bits = sign | 0x7f800000u | (m << 13);
            } else {
                bits = sign | ((e - 15 + 127) << 23) | (m << 13);
            }
            float f;
            std::memcpy(&f, &bits, 4);
            t[h] = f;
        }
        return t;
    }();
    return table.data();
}

bool isLosslessU16(const Image& img) {
    const float* lut = u16ToFloatTable();
    for (float v : img.data) {
        if (!(v >= 0.0f && v <= 1.0f)) return false;
        long x = std::lround(v * 65535.0);
        if (lut[x] != v) return false;
    }
    return true;
}

FrameStack::FrameStack(int width, int height, int channels, CFAPattern cfa, size_t memoryBudget, std::string spillDir)
    : width_(width), height_(height), channels_(channels), cfa_(cfa), budget_(memoryBudget),
      spillDir_(std::move(spillDir)) {}

FrameStack::~FrameStack() {
    if (spillDirCreated_) {
        std::error_code ec;
        std::filesystem::remove_all(u8path(spillDir_), ec);
    }
}

void FrameStack::reserve(int count) { slots_.resize(static_cast<size_t>(count)); }

int FrameStack::countOf(Kind k) const {
    int n = 0;
    for (const auto& s : slots_) n += s.kind == k ? 1 : 0;
    return n;
}

void FrameStack::computeSlotMedians(Slot& s, const Image& img) {
    if (!computeMedians_) return;
    ImageStats st;
    if (offset_) {
        Image tmp(img.width, img.height, img.channels, img.cfa);
        for (size_t k = 0; k < tmp.data.size(); ++k) tmp.data[k] = img.data[k] - offset_->data[k];
        st = computeStats(tmp, 500000);
    } else {
        st = computeStats(img, 500000);
    }
    for (int g = 0; g < 3; ++g) s.median[g] = g < st.groups ? st.g[g].median : 0.0;
}

void FrameStack::putView(int index, const Image* img) {
    if (img->width != width_ || img->height != height_ || img->channels != channels_)
        throw ProcessError(tr("フレームのサイズが一致しません: ") + img->meta.sourcePath);
    Slot& s = slots_.at(static_cast<size_t>(index));
    s.kind = Kind::MemF32;
    s.view = img;
    s.name = img->meta.sourcePath;
    computeSlotMedians(s, *img);
    if (!haveMeta_) { firstMeta_ = img->meta; haveMeta_ = true; }
}

void FrameStack::put(int index, ImagePtr img) {
    if (img->width != width_ || img->height != height_ || img->channels != channels_)
        throw ProcessError(tr("フレームのサイズが一致しません: ") + fileName(img->meta.sourcePath) + " (" +
                           std::to_string(img->width) + "x" + std::to_string(img->height) + ")");
    if (offset_ && !offset_->sameGeometry(*img)) throw ProcessError(tr("オフセット画像のサイズが一致しません"));

    Slot& s = slots_.at(static_cast<size_t>(index));
    s.name = img->meta.sourcePath;
    computeSlotMedians(s, *img);

    const bool u16 = allowU16_ && isLosslessU16(*img);
    const bool f16 = !u16 && halfFloat_;
    const bool packed16 = u16 || f16;
    const size_t samples = img->data.size();
    const size_t bytes = samples * (packed16 ? 2 : 4);

    bool inMemory = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!haveMeta_ || index == 0) { firstMeta_ = img->meta; haveMeta_ = true; }
        if (memoryUsed_ + bytes <= budget_) {
            memoryUsed_ += bytes;
            inMemory = true;
        } else {
            diskBytes_ += bytes;
            if (!spillDirCreated_) {
                std::string err;
                if (!makeDirectories(spillDir_, err)) throw ProcessError(err);
                spillDirCreated_ = true;
            }
        }
    }

    std::vector<uint16_t> packed;
    if (u16) {
        packed.resize(samples);
        for (size_t k = 0; k < samples; ++k) packed[k] = static_cast<uint16_t>(std::lround(img->data[k] * 65535.0));
    } else if (f16) {
        packed.resize(samples);
        for (size_t k = 0; k < samples; ++k) packed[k] = floatToHalf(img->data[k]);
    }

    if (inMemory) {
        if (packed16) {
            s.kind = u16 ? Kind::MemU16 : Kind::MemF16;
            s.u16 = std::move(packed);
        } else {
            s.kind = Kind::MemF32;
            s.owned = img;
            s.view = img.get();
        }
        return;
    }

    char name[32];
    std::snprintf(name, sizeof(name), "frame_%05d.bin", index);
    s.path = joinPath(spillDir_, name);
    std::unique_ptr<FILE, int (*)(FILE*)> f(openFile(s.path, "wb"), &std::fclose);
    if (!f) throw ProcessError(tr("一時ファイルを作成できません: ") + s.path);
    const void* src = packed16 ? static_cast<const void*>(packed.data()) : static_cast<const void*>(img->data.data());
    if (std::fwrite(src, packed16 ? 2 : 4, samples, f.get()) != samples)
        throw ProcessError(tr("一時ファイルの書き込みに失敗しました（ディスクの空き容量を確認してください）: ") + s.path);
    s.kind = u16 ? Kind::DiskU16 : (f16 ? Kind::DiskF16 : Kind::DiskF32);
}

void FrameStack::readDiskRows(int index, int c, int y0, int rows, void* dst) const {
    const Slot& s = slots_.at(static_cast<size_t>(index));
    const size_t bpp = bytesPerSample(s.kind);
    const uint64_t offset = (static_cast<uint64_t>(c) * height_ + y0) * width_ * bpp;
    const size_t count = static_cast<size_t>(rows) * width_;
    std::unique_ptr<FILE, int (*)(FILE*)> f(openFile(s.path, "rb"), &std::fclose);
    if (!f) throw ProcessError(tr("一時ファイルを開けません: ") + s.path);
    if (!seekFile(f.get(), offset) || std::fread(dst, bpp, count, f.get()) != count)
        throw ProcessError(tr("一時ファイルの読み込みに失敗しました: ") + s.path);
}

}  // namespace astro
