#include "io/RawIO.hpp"
#include "core/Activity.hpp"

#include <algorithm>
#include <new>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <condition_variable>
#include <memory>
#include <map>
#include <mutex>
#include <vector>

#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "i18n/I18n.hpp"

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef ASTRO_HAVE_LIBRAW
#include <libraw/libraw.h>
#endif

namespace astro {


RawLoadTimes& lastRawLoadTimes() {
    thread_local RawLoadTimes t;
    return t;
}

#ifndef ASTRO_HAVE_LIBRAW

bool rawSupportAvailable() { return false; }
bool readRawHeader(const std::string&, ImageHeader&, std::string& error) {
    error = tr("このビルドはRAW(LibRaw)に対応していません");
    return false;
}
bool readRaw(const std::string&, Image&, std::string& error) {
    error = tr("このビルドはRAW(LibRaw)に対応していません");
    return false;
}
bool readRawThumbnail(const std::string&, int, RawThumbnail&, std::string& error) {
    error = tr("このビルドはRAW(LibRaw)に対応していません");
    return false;
}

#else

namespace {
// How many files are read from a disk at the same time, for each disk (volume) on its own: a slow or
// stalled disk (a network share that stopped answering) does not hold up the reads from another one.
// An SSD often reads faster with several reads in progress, a hard disk slower (it jumps between the
// files). So it is measured: at the start of a series of reads (after 3 s without reading) one file
// at a time, then 2, 3, 4 while the speed grows by more than 10 %; the best number is kept.
// A read that takes longer than 15 s is not counted (it stalls: the next ones go on), and a frame
// that is waiting gives up on 中止 (activity::cancelWaiting).
class DiskGate {
public:
    using clock = std::chrono::steady_clock;
    struct Ticket {
        unsigned long long volume = 0;
        int id = 0;
        int streams = 1;
        bool ok = false;  // false: given up (中止)
    };

    Ticket enter(unsigned long long volume) {
        std::unique_lock<std::mutex> l(m_);
        Volume& v = volumes_[volume];
        const auto now = clock::now();
        if (v.running.empty() && now - v.lastUse > std::chrono::seconds(3)) {
            v.limit = v.best = 1;
            v.bestRate = 0;
            v.settled = false;
            v.windowBytes = 0;
            v.windowFiles = 0;
            v.windowStart = now;
        }
        for (;;) {
            if (activity::cancelled()) return Ticket{};
            if (v.moving(clock::now()) < v.limit) break;
            cv_.wait_for(l, std::chrono::milliseconds(250));
        }
        Ticket t{volume, ++next_, v.limit, true};
        v.running[t.id] = clock::now();
        return t;
    }

    void leave(const Ticket& t, double bytes) {
        if (!t.ok) return;
        {
            std::lock_guard<std::mutex> l(m_);
            Volume& v = volumes_[t.volume];
            const auto now = clock::now();
            const auto it = v.running.find(t.id);
            const bool stalled = it != v.running.end() && now - it->second >= kStall;
            if (it != v.running.end()) v.running.erase(it);
            v.lastUse = now;
            if (stalled && !v.settled) {  // the speed of this series is not measurable
                v.limit = v.best;
                v.settled = true;
            }
            if (!v.settled && bytes > 0) {
                v.windowBytes += bytes;
                ++v.windowFiles;
                if (v.windowFiles >= 4 + 4 * v.limit) {  // enough files at this number
                    const double s = std::chrono::duration<double>(now - v.windowStart).count();
                    const double rate = s > 0 ? v.windowBytes / s : 0;
                    if (rate > v.bestRate * 1.1) {
                        v.bestRate = rate;
                        v.best = v.limit;
                        if (v.limit < kMax) ++v.limit;
                        else v.settled = true;
                    } else {
                        v.limit = v.best;
                        v.settled = true;
                    }
                    v.windowBytes = 0;
                    v.windowFiles = 0;
                    v.windowStart = now;
                }
            }
        }
        cv_.notify_all();
    }

private:
    static constexpr int kMax = 4;
    static constexpr std::chrono::seconds kStall{15};
    struct Volume {
        int limit = 1, best = 1;
        double bestRate = 0, windowBytes = 0;
        int windowFiles = 0;
        bool settled = false;
        clock::time_point windowStart = clock::now(), lastUse = clock::time_point();
        std::map<int, clock::time_point> running;  // reads in progress (when they started)
        int moving(clock::time_point now) const {
            int n = 0;
            for (const auto& r : running)
                if (now - r.second < kStall) ++n;
            return n;
        }
    };
    std::mutex m_;
    std::condition_variable cv_;
    std::map<unsigned long long, Volume> volumes_;
    int next_ = 0;
};

// the disk (volume) a file is on
unsigned long long volumeOf(const std::string& path) {
#if defined(_WIN32)
    return std::hash<std::string>()(u8path(path).root_name().string());
#else
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 ? static_cast<unsigned long long>(st.st_dev) : 0ULL;
#endif
}

DiskGate& diskGate() {
    static DiskGate g;
    return g;
}
}  // namespace

namespace {

int openRaw(LibRaw& rp, const std::string& path) {
#if defined(_WIN32) && defined(LIBRAW_WIN32_UNICODEPATHS)
    return rp.open_file(u8path(path).wstring().c_str());
#else
    return rp.open_file(path.c_str());
#endif
}

// the whole file in memory (one sequential read: fast on any disk, and LibRaw decodes from memory
// faster than from a file stream). Empty when it cannot (then LibRaw reads the file itself).
// When several photos are developed at the same time (time-lapse) their decoding runs in parallel;
// how many files the disk reads at the same time is measured (DiskGate).
// Read in large pieces straight into memory (a C++ file stream reads 4 KB at a time).
std::vector<char> readWholeFile(const std::string& path, RawLoadTimes& times, bool& cancelled) {
    using clock = std::chrono::steady_clock;
    const auto w0 = clock::now();
    activity::stage("disk");
    const unsigned long long volume = volumeOf(path);
    struct Turn {  // a turn at the disk, given back also on an error
        double bytes = 0;
        DiskGate::Ticket ticket;
        ~Turn() { diskGate().leave(ticket, bytes); }
    } turn;
    turn.ticket = diskGate().enter(volume);
    std::vector<char> data;
    cancelled = !turn.ticket.ok;
    if (cancelled) return data;
    const int streams = turn.ticket.streams;
    activity::stage("read");
    times.streams = streams;
    const auto r0 = clock::now();
    times.wait = std::chrono::duration<double>(r0 - w0).count();
    const size_t piece = size_t(16) << 20;
#if defined(_WIN32)
    FILE* f = openFile(path, "rb");
    if (!f) return data;
    std::setvbuf(f, nullptr, _IONBF, 0);
    if (_fseeki64(f, 0, SEEK_END) != 0) { std::fclose(f); return data; }
    const long long size = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    if (size <= 0 || size > (1LL << 31)) { std::fclose(f); return data; }  // over 2 GB: LibRaw reads it
    data.resize(size_t(size));
    size_t done = 0;
    while (done < data.size()) {
        const size_t n = std::fread(data.data() + done, 1, std::min(piece, data.size() - done), f);
        if (n == 0) break;
        done += n;
    }
    std::fclose(f);
#else
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return data;
    struct stat st;
    if (::fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > (off_t(1) << 31)) {  // over 2 GB: LibRaw reads it
        ::close(fd);
        return data;
    }
#if defined(F_RDAHEAD)
    ::fcntl(fd, F_RDAHEAD, 1);
#endif
    data.resize(size_t(st.st_size));
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t n = ::read(fd, data.data() + done, std::min(piece, data.size() - done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += size_t(n);
    }
    ::close(fd);
#endif
    if (done != data.size()) data.clear();
    times.read = std::chrono::duration<double>(clock::now() - r0).count();
    times.bytes = double(data.size());
    turn.bytes = times.bytes;
    return data;
}

void fillMeta(LibRaw& rp, const std::string& path, ImageHeader& out) {
    const auto& id = rp.imgdata.idata;
    const auto& other = rp.imgdata.other;
    const auto& color = rp.imgdata.color;
    const auto& sz = rp.imgdata.sizes;
    ImageMeta& m = out.meta;

    m.sourcePath = path;
    m.sourceFormat = (lowerExtension(path) == "dng" || id.dng_version != 0) ? "DNG" : "RAW";
    m.camera = std::string(id.make) + " " + id.model;
    m.exposure = other.shutter;
    m.iso = other.iso_speed;
    float t = rp.imgdata.makernotes.common.SensorTemperature;
    if (!(t > -273.0f && t < 200.0f)) t = rp.imgdata.makernotes.common.CameraTemperature;
    m.temperature = (t > -273.0f && t < 200.0f) ? t : NAN;
    if (other.timestamp > 0) {
        std::time_t ts = other.timestamp;
        std::tm tmv{};
#if defined(_WIN32)
        gmtime_s(&tmv, &ts);
#else
        gmtime_r(&ts, &tmv);
#endif
        char buf[32];
        std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tmv);
        m.dateObs = buf;
    }

    // Black level (normalized to 16 bit). cblack[6..] holds an optional pattern.
    float patternMean = 0.0f;
    unsigned pw = color.cblack[4], ph = color.cblack[5];
    if (pw > 0 && ph > 0 && pw * ph <= 4096 - 6) {
        double s = 0;
        for (unsigned i = 0; i < pw * ph; ++i) s += color.cblack[6 + i];
        patternMean = static_cast<float>(s / (pw * ph));
    }
    for (int c = 0; c < 3; ++c)
        m.blackLevel[c] = (color.black + color.cblack[c] + patternMean) / 65535.0f;
    m.whiteLevel = color.maximum > 0 ? color.maximum / 65535.0f : 1.0f;

    float g = color.cam_mul[1] > 0 ? color.cam_mul[1] : 1.0f;
    for (int c = 0; c < 3; ++c) m.camMul[c] = color.cam_mul[c] > 0 ? color.cam_mul[c] / g : 1.0f;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c) m.rgbCam[r][c] = color.rgb_cam[r][c];
    m.hasColorMatrix = true;

    out.width = sz.width;
    out.height = sz.height;
    if (id.filters != 0 && id.filters != 9 && id.colors >= 3) {
        out.channels = 1;
        auto col = [&](int x, int y) { int c = rp.COLOR(y, x); return c == 3 ? 1 : c; };
        out.cfa = cfaFromColors(col(0, 0), col(1, 0), col(0, 1), col(1, 1));
    } else if (id.filters == 0 && id.colors >= 3) {
        out.channels = 3;
        out.cfa = CFAPattern::None;
    } else if (id.filters == 0 && id.colors == 1) {
        out.channels = 1;  // monochrome sensor
        out.cfa = CFAPattern::None;
    }
}

}  // namespace

bool rawSupportAvailable() { return true; }

bool readRawThumbnail(const std::string& path, int minSize, RawThumbnail& out, std::string& error) {
    auto rp = std::make_unique<LibRaw>();
    int r = openRaw(*rp, path);
    if (r != LIBRAW_SUCCESS) { error = std::string(tr("RAWを開けません: ")) + libraw_strerror(r); return false; }
    // of several previews: the smallest that is still large enough (less to read and to decode)
    int pick = -1;
#if LIBRAW_COMPILE_CHECK_VERSION_NOTLESS(0, 21)
    {
        const auto& tl = rp->imgdata.thumbs_list;
        int best = 0;
        for (int i = 0; i < tl.thumbcount && i < LIBRAW_THUMBNAIL_MAXCOUNT; ++i) {
            const auto& t = tl.thumblist[i];
            const int side = std::max<int>(t.twidth, t.theight);
            if (t.tlength == 0 || side <= 0) continue;
            const bool big = side >= minSize;
            // prefer large enough; among those the smallest; otherwise the largest
            const int score = big ? 1000000 - side : side - 1000000;
            if (pick < 0 || score > best) { pick = i; best = score; }
        }
    }
    r = pick >= 0 ? rp->unpack_thumb_ex(pick) : rp->unpack_thumb();
#else
    (void)minSize;
    r = rp->unpack_thumb();
#endif
    if (r != LIBRAW_SUCCESS) { error = std::string(tr("埋め込みのプレビューがありません: ")) + libraw_strerror(r); return false; }
    int e = 0;
    libraw_processed_image_t* img = rp->dcraw_make_mem_thumb(&e);
    if (!img) { error = std::string(tr("埋め込みのプレビューを読めません: ")) + libraw_strerror(e); return false; }
    out = RawThumbnail();
    out.flip = rp->imgdata.sizes.flip;
    if (img->type == LIBRAW_IMAGE_JPEG) {
        out.jpeg = true;
        out.data.assign(img->data, img->data + img->data_size);
        out.width = img->width;
        out.height = img->height;
    } else if (img->type == LIBRAW_IMAGE_BITMAP && (img->colors == 3 || img->colors == 1) && img->width > 0 && img->height > 0) {
        out.width = img->width;
        out.height = img->height;
        const size_t n = size_t(img->width) * img->height;
        out.data.resize(n * 3);
        const bool b16 = img->bits == 16;
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < 3; ++c) {
                const size_t k = i * img->colors + size_t(img->colors == 3 ? c : 0);
                out.data[i * 3 + size_t(c)] = b16 ? (unsigned char)(reinterpret_cast<const unsigned short*>(img->data)[k] >> 8) : img->data[k];
            }
    } else {
        LibRaw::dcraw_clear_mem(img);
        error = tr("埋め込みのプレビューの形式に対応していません");
        return false;
    }
    LibRaw::dcraw_clear_mem(img);
    return true;
}

bool readRawHeader(const std::string& path, ImageHeader& out, std::string& error) {
    auto rp = std::make_unique<LibRaw>();
    int r = openRaw(*rp, path);
    if (r != LIBRAW_SUCCESS) { error = std::string(tr("RAWを開けません: ")) + libraw_strerror(r); return false; }
    if (rp->imgdata.idata.filters == 9) { error = tr("X-Trans センサーは未対応です"); return false; }
    fillMeta(*rp, path, out);
    return true;
}

/// A DNG with JPEG XL data (the ProRAW of recent iPhones; LibRaw does not decode it): looked up in the directories
/// of the file (compression 52546), to say so instead of a general error.
static bool isJpegXlDng(const std::vector<char>& f) {
    const auto* d = reinterpret_cast<const unsigned char*>(f.data());
    const size_t n = f.size();
    if (n < 8 || !((d[0] == 'I' && d[1] == 'I') || (d[0] == 'M' && d[1] == 'M'))) return false;
    const bool le = d[0] == 'I';
    auto u16 = [&](size_t p) -> unsigned { return p + 2 > n ? 0u : le ? d[p] | d[p + 1] << 8 : d[p] << 8 | d[p + 1]; };
    auto u32 = [&](size_t p) -> size_t { return p + 4 > n ? 0 : le ? u16(p) | size_t(u16(p + 2)) << 16 : size_t(u16(p)) << 16 | u16(p + 2); };
    std::vector<size_t> todo{u32(4)};
    for (size_t k = 0; k < todo.size() && k < 64; ++k) {
        const size_t p = todo[k];
        if (p < 8 || p + 2 > n) continue;
        const size_t count = u16(p);
        if (p + 2 + count * 12 + 4 > n) continue;
        for (size_t i = 0; i < count; ++i) {
            const size_t e = p + 2 + i * 12;
            const unsigned tag = u16(e);
            if (tag == 259 && u16(e + 8) == 52546) return true;
            if (tag == 330) {  // SubIFDs
                const size_t m = u32(e + 4);
                for (size_t j = 0; j < m && j < 16; ++j) todo.push_back(u32(m == 1 ? e + 8 : u32(e + 8) + 4 * j));
            }
        }
        todo.push_back(u32(p + 2 + count * 12));
    }
    return false;
}

static std::string jpegXlMessage() {
    return tr("JPEG XL で圧縮された DNG（新しい iPhone の ProRAW）は読めません。撮影する iPhone の 設定 → カメラ → フォーマット で ProRAW の形式を「JPEG ロスレス（互換性優先）」にするか、TIFF に変換してください");
}

bool readRaw(const std::string& path, Image& out, std::string& error) {
    using clock = std::chrono::steady_clock;
    auto seconds = [](clock::time_point a, clock::time_point b) { return std::chrono::duration<double>(b - a).count(); };
    RawLoadTimes& times = lastRawLoadTimes();
    times = RawLoadTimes();
    const auto t0 = clock::now();
    auto rp = std::make_unique<LibRaw>();
    bool cancelled = false;
    const std::vector<char> file = readWholeFile(path, times, cancelled);
    if (cancelled) { error = tr("中止しました"); return false; }
    activity::stage("decode");
    const auto tRead = clock::now();
    int r = file.empty() ? LIBRAW_IO_ERROR : rp->open_buffer(file.data(), file.size());
    if (r != LIBRAW_SUCCESS) {
        rp->recycle();
        r = openRaw(*rp, path);  // formats LibRaw only reads from a file
    }
    if (r == LIBRAW_UNSUFFICIENT_MEMORY) throw std::bad_alloc();  // (the frame is done again when there is memory)
    if (r != LIBRAW_SUCCESS) {
        error = isJpegXlDng(file) ? jpegXlMessage() : std::string(tr("RAWを開けません: ")) + libraw_strerror(r);
        return false;
    }
    const auto t1 = clock::now();
    (void)t0;
    if (rp->imgdata.idata.filters == 9) { error = tr("X-Trans センサーは未対応です（今後対応予定）"); return false; }
    if (rp->imgdata.idata.filters != 0 && rp->imgdata.idata.filters < 1000) {
        error = tr("未対応のCFA配列です"); return false;
    }
    r = rp->unpack();
    if (r == LIBRAW_UNSUFFICIENT_MEMORY) throw std::bad_alloc();
    if (r != LIBRAW_SUCCESS) {
        error = isJpegXlDng(file) ? jpegXlMessage() : std::string(tr("RAWの展開に失敗: ")) + libraw_strerror(r);
        return false;
    }
    const auto t2 = clock::now();

    ImageHeader hdr;
    fillMeta(*rp, path, hdr);
    const auto& sz = rp->imgdata.sizes;
    const auto& rd = rp->imgdata.rawdata;
    const int W = sz.width, H = sz.height;
    const int top = sz.top_margin, left = sz.left_margin;
    // same conversion as the FITS reader and FrameStack (exact 16 bit round trip)
    const double k = 1.0 / 65535.0;

    // rows in parallel (the decoding itself is one thread per file)
    if (rd.raw_image && (rp->imgdata.idata.filters || rp->imgdata.idata.colors == 1)) {
        out.resize(W, H, 1, rp->imgdata.idata.filters ? hdr.cfa : CFAPattern::None);
        const size_t pitch = sz.raw_pitch / sizeof(ushort);
        parallelFor(0, H, [&](int y) {
            const ushort* src = rd.raw_image + static_cast<size_t>(y + top) * pitch + left;
            float* dst = out.row(y);
            for (int x = 0; x < W; ++x) dst[x] = static_cast<float>(src[x] * k);
        }, 64);
    } else if (rd.color4_image) {
        out.resize(W, H, 3, CFAPattern::None);
        const size_t pitch = sz.raw_pitch / (4 * sizeof(ushort));
        parallelFor(0, H, [&](int y) {
            const ushort(*src)[4] = rd.color4_image + static_cast<size_t>(y + top) * pitch + left;
            for (int x = 0; x < W; ++x)
                for (int c = 0; c < 3; ++c) out.at(x, y, c) = static_cast<float>(src[x][c] * k);
        }, 64);
    } else if (rd.color3_image) {
        out.resize(W, H, 3, CFAPattern::None);
        const size_t pitch = sz.raw_pitch / (3 * sizeof(ushort));
        parallelFor(0, H, [&](int y) {
            const ushort(*src)[3] = rd.color3_image + static_cast<size_t>(y + top) * pitch + left;
            for (int x = 0; x < W; ++x)
                for (int c = 0; c < 3; ++c) out.at(x, y, c) = static_cast<float>(src[x][c] * k);
        }, 64);
    } else {
        error = tr("このRAW形式のデータ配置には未対応です");
        return false;
    }
    out.meta = hdr.meta;
    const auto t3 = clock::now();
    times.unpack = seconds(tRead, t2);  // opening (the metadata) + decoding
    (void)t1;
    times.convert = seconds(t2, t3);
    times.valid = true;
    return true;
}

#endif

}  // namespace astro
