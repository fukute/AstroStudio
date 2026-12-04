// FrameStack: storage for the frames that are combined pixel by pixel
// (master frames now, light integration in step 3).
//
//  * Frames are kept in memory as long as the memory budget allows.
//    16-bit sensor data is kept as uint16 when that is lossless (half the
//    memory of float32), otherwise float32.
//  * Only the frames that do not fit are written to a temporary file
//    (native byte order, no header) in the spill folder.
//  * combineFrameStack() processes the image in horizontal strips: for each
//    strip only the needed rows of the spilled frames are read, so the
//    working memory is bounded regardless of the number of frames.
//  * An optional offset image (bias / dark-flat) is subtracted while reading,
//    so the stored data can stay in lossless uint16 form.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "core/Image.hpp"

namespace astro {

// value = float(double(x) / 65535): identical to the FITS / RAW readers
const float* u16ToFloatTable();
// IEEE 754 half precision (used for interpolated frames: 11 bit mantissa,
// i.e. ~5e-4 relative precision, far below the noise of a single frame)
uint16_t floatToHalf(float f);
const float* halfToFloatTable();
// true if every sample is exactly representable as x/65535 (x = 0..65535)
bool isLosslessU16(const Image& img);

class FrameStack {
public:
    enum class Kind { Empty, MemF32, MemU16, MemF16, DiskF32, DiskU16, DiskF16 };

    struct Slot {
        Kind kind = Kind::Empty;
        ImagePtr owned;                 // MemF32 (shared ownership)
        const Image* view = nullptr;    // MemF32 (borrowed or owned.get())
        std::vector<uint16_t> u16;      // MemU16 / MemF16, planar like Image::data
        std::string path;               // Disk*
        double median[3] = {0, 0, 0};   // per group, after offset subtraction
        std::string name;
    };

    FrameStack(int width, int height, int channels, CFAPattern cfa, size_t memoryBudget, std::string spillDir);
    ~FrameStack();
    FrameStack(const FrameStack&) = delete;
    FrameStack& operator=(const FrameStack&) = delete;

    void reserve(int count);
    void setOffset(ImagePtr offset) { offset_ = std::move(offset); }
    void setComputeMedians(bool on) { computeMedians_ = on; }
    void setAllowU16(bool on) { allowU16_ = on; }
    // store non-16-bit data (e.g. interpolated frames) as half floats
    void setHalfFloat(bool on) { halfFloat_ = on; }
    static bool isDisk(Kind k) { return k == Kind::DiskF32 || k == Kind::DiskU16 || k == Kind::DiskF16; }
    static size_t bytesPerSample(Kind k) { return (k == Kind::MemF32 || k == Kind::DiskF32) ? 4 : 2; }

    // Thread-safe. `index` must be < reserved count. Throws ProcessError.
    void put(int index, ImagePtr img);
    // Non-owning in-memory frame (caller keeps it alive); not thread-safe.
    void putView(int index, const Image* img);

    int size() const { return static_cast<int>(slots_.size()); }
    const Slot& slot(int i) const { return slots_[i]; }
    const Image* offset() const { return offset_.get(); }
    const ImageMeta& firstMeta() const { return firstMeta_; }

    int width() const { return width_; }
    int height() const { return height_; }
    int channels() const { return channels_; }
    CFAPattern cfa() const { return cfa_; }
    bool isCFA() const { return channels_ == 1 && cfa_ != CFAPattern::None; }
    int groupCount() const { return isCFA() ? 3 : channels_; }
    int groupOf(int x, int y, int c) const { return isCFA() ? cfaColorAt(cfa_, x, y) : c; }

    size_t memoryUsed() const { return memoryUsed_; }
    size_t diskBytes() const { return diskBytes_; }
    int countOf(Kind k) const;
    bool mediansValid() const { return computeMedians_; }

    // Reads rows [y0, y0+rows) of plane c of a spilled frame into dst
    // (uint16 / half or float, depending on the slot kind).
    void readDiskRows(int index, int c, int y0, int rows, void* dst) const;

private:
    void computeSlotMedians(Slot& s, const Image& img);

    int width_, height_, channels_;
    CFAPattern cfa_;
    size_t budget_;
    std::string spillDir_;
    bool computeMedians_ = false;
    bool allowU16_ = true;
    bool halfFloat_ = false;
    ImagePtr offset_;
    ImageMeta firstMeta_;
    bool haveMeta_ = false;
    std::vector<Slot> slots_;
    mutable std::mutex mutex_;
    size_t memoryUsed_ = 0;
    size_t diskBytes_ = 0;
    bool spillDirCreated_ = false;
};

}  // namespace astro
