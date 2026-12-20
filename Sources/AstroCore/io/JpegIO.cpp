#include "io/JpegIO.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "i18n/I18n.hpp"

// stb_image: JPEG and PNG only, from memory (the file is read here: paths with any characters on Windows)
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#pragma clang diagnostic ignored "-Wshorten-64-to-32"
#pragma clang diagnostic ignored "-Wcomma"
#pragma clang diagnostic ignored "-Wdouble-promotion"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#elif defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4244 4245 4456 4457 4701 4996)
#endif
#include "../../../ThirdParty/stb/stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace astro {

namespace {

// the file, or its first `limit` bytes (0: all)
bool readBytes(const std::string& path, std::vector<unsigned char>& out, size_t limit, std::string& error) {
    std::unique_ptr<FILE, int (*)(FILE*)> f(openFile(path, "rb"), &std::fclose);
    if (!f) {
        error = tr("ファイルを開けません: ") + path;
        return false;
    }
    out.clear();
    unsigned char buf[1 << 16];
    for (;;) {
        size_t want = sizeof(buf);
        if (limit) {
            if (out.size() >= limit) break;
            want = std::min(want, limit - out.size());
        }
        const size_t n = std::fread(buf, 1, want, f.get());
        if (n == 0) break;
        out.insert(out.end(), buf, buf + n);
    }
    if (out.empty()) {
        error = tr("ファイルが空です: ") + path;
        return false;
    }
    return true;
}

// ---- EXIF (JPEG APP1): orientation, camera, exposure, ISO, date ---------------------------------------------

struct Exif {
    int orientation = 1;
    std::string make, model, date;
    double exposure = 0, iso = 0;
};

class TiffView {
public:
    TiffView(const unsigned char* p, size_t n) : p_(p), n_(n) {}
    bool init() {
        if (n_ < 8) return false;
        if (p_[0] == 'I' && p_[1] == 'I') le_ = true;
        else if (p_[0] == 'M' && p_[1] == 'M') le_ = false;
        else return false;
        return u16(2) == 42;
    }
    uint32_t firstIFD() const { return u32(4); }
    bool ok(size_t off, size_t len) const { return off <= n_ && len <= n_ - off; }
    uint16_t u16(size_t off) const {
        if (!ok(off, 2)) return 0;
        return le_ ? uint16_t(p_[off] | (p_[off + 1] << 8)) : uint16_t((p_[off] << 8) | p_[off + 1]);
    }
    uint32_t u32(size_t off) const {
        if (!ok(off, 4)) return 0;
        return le_ ? uint32_t(p_[off]) | (uint32_t(p_[off + 1]) << 8) | (uint32_t(p_[off + 2]) << 16) | (uint32_t(p_[off + 3]) << 24)
                   : (uint32_t(p_[off]) << 24) | (uint32_t(p_[off + 1]) << 16) | (uint32_t(p_[off + 2]) << 8) | uint32_t(p_[off + 3]);
    }
    // the entries of an IFD: (tag, type, count, value offset field)
    template <class F>
    void each(uint32_t ifd, F f) const {
        if (!ok(ifd, 2)) return;
        const int count = u16(ifd);
        for (int k = 0; k < count && k < 512; ++k) {
            const size_t e = ifd + 2 + size_t(k) * 12;
            if (!ok(e, 12)) return;
            f(u16(e), u16(e + 2), u32(e + 4), e + 8);
        }
    }
    // the place of an entry's value (inline when it fits in 4 bytes)
    size_t valueAt(uint16_t type, uint32_t count, size_t field) const {
        static const int sizes[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8};
        const size_t bytes = size_t(type < 13 ? sizes[type] : 1) * count;
        return bytes <= 4 ? field : size_t(u32(field));
    }
    std::string ascii(uint16_t type, uint32_t count, size_t field) const {
        const size_t at = valueAt(type, count, field);
        if (!ok(at, count)) return std::string();
        std::string s(reinterpret_cast<const char*>(p_ + at), count);
        s.erase(std::find(s.begin(), s.end(), '\0'), s.end());
        while (!s.empty() && s.back() == ' ') s.pop_back();
        return s;
    }
    double number(uint16_t type, uint32_t count, size_t field) const {
        const size_t at = valueAt(type, count, field);
        switch (type) {
            case 3: return u16(at);
            case 4: return u32(at);
            case 5: {  // RATIONAL (cameras)
                const uint32_t d = u32(at + 4);
                return d ? double(u32(at)) / d : 0.0;
            }
            case 10: {  // SRATIONAL
                const int32_t d = int32_t(u32(at + 4));
                return d ? double(int32_t(u32(at))) / d : 0.0;
            }
            case 11: {  // FLOAT
                const uint32_t bits = u32(at);
                float f;
                std::memcpy(&f, &bits, 4);
                return f;
            }
            case 12: {  // DOUBLE (some software)
                const uint64_t lo = u32(le_ ? at : at + 4), hi = u32(le_ ? at + 4 : at);
                const uint64_t bits = (hi << 32) | lo;
                double d;
                std::memcpy(&d, &bits, 8);
                return d;
            }
            default: return 0.0;
        }
    }

private:
    const unsigned char* p_;
    size_t n_;
    bool le_ = true;
};

Exif readExif(const std::vector<unsigned char>& b) {
    Exif ex;
    if (b.size() < 4 || b[0] != 0xFF || b[1] != 0xD8) return ex;  // not a JPEG (PNG: none)
    size_t i = 2;
    while (i + 4 <= b.size() && b[i] == 0xFF) {
        const int marker = b[i + 1];
        if (marker == 0xD9 || marker == 0xDA) break;  // end, start of the picture
        const size_t len = (size_t(b[i + 2]) << 8) | b[i + 3];
        if (len < 2 || i + 2 + len > b.size()) break;
        if (marker == 0xE1 && len >= 8 && std::memcmp(&b[i + 4], "Exif\0\0", 6) == 0) {
            TiffView t(&b[i + 10], len - 8);
            if (!t.init()) break;
            uint32_t exifIFD = 0;
            t.each(t.firstIFD(), [&](uint16_t tag, uint16_t type, uint32_t count, size_t field) {
                switch (tag) {
                    case 0x0112: ex.orientation = int(t.number(type, count, field)); break;
                    case 0x010F: ex.make = t.ascii(type, count, field); break;
                    case 0x0110: ex.model = t.ascii(type, count, field); break;
                    case 0x0132: if (ex.date.empty()) ex.date = t.ascii(type, count, field); break;
                    case 0x8769: exifIFD = uint32_t(t.number(4, 1, field)); break;
                    default: break;
                }
            });
            if (exifIFD) {
                t.each(exifIFD, [&](uint16_t tag, uint16_t type, uint32_t count, size_t field) {
                    switch (tag) {
                        case 0x829A: ex.exposure = t.number(type, count, field); break;
                        case 0x8827: ex.iso = t.number(type, count, field); break;
                        case 0x9003: ex.date = t.ascii(type, count, field); break;
                        default: break;
                    }
                });
            }
            break;
        }
        i += 2 + len;
    }
    if (ex.orientation < 1 || ex.orientation > 8) ex.orientation = 1;
    return ex;
}

void applyExif(const Exif& ex, ImageMeta& m, const std::string& format) {
    m.sourceFormat = format;
    std::string cam = ex.model;
    if (!ex.make.empty() && cam.rfind(ex.make, 0) != 0) cam = ex.make + (cam.empty() ? "" : " " + cam);
    m.camera = cam;
    m.exposure = ex.exposure;
    m.iso = ex.iso;
    // "YYYY:MM:DD HH:MM:SS" -> ISO 8601
    if (ex.date.size() >= 19 && ex.date[4] == ':' && ex.date[7] == ':') {
        std::string d = ex.date.substr(0, 19);
        d[4] = '-';
        d[7] = '-';
        d[10] = 'T';
        m.dateObs = d;
    }
}

// the picture upright: EXIF orientation 1..8
Image orient(Image&& in, int o) {
    if (o == 1) return std::move(in);
    const int W = in.width, H = in.height, C = in.channels;
    const bool swap = o >= 5;
    Image out(swap ? H : W, swap ? W : H, C, CFAPattern::None);
    out.meta = in.meta;
    const int OW = out.width, OH = out.height;
    for (int c = 0; c < C; ++c) {
        parallelFor(0, OH, [&](int y) {
            float* dst = out.row(y, c);
            for (int x = 0; x < OW; ++x) {
                int sx = x, sy = y;
                switch (o) {
                    case 2: sx = W - 1 - x; sy = y; break;
                    case 3: sx = W - 1 - x; sy = H - 1 - y; break;
                    case 4: sx = x; sy = H - 1 - y; break;
                    case 5: sx = y; sy = x; break;
                    case 6: sx = y; sy = H - 1 - x; break;
                    case 7: sx = W - 1 - y; sy = H - 1 - x; break;
                    case 8: sx = W - 1 - y; sy = x; break;
                    default: break;
                }
                dst[x] = in.row(sy, c)[sx];
            }
        }, 16);
    }
    return out;
}

const char* formatOf(const std::vector<unsigned char>& b) {
    return b.size() >= 8 && b[0] == 0x89 && b[1] == 'P' && b[2] == 'N' && b[3] == 'G' ? "PNG" : "JPEG";
}

}  // namespace

bool isJpegLikeExtension(const std::string& ext) {
    return ext == "jpg" || ext == "jpeg" || ext == "jpe" || ext == "png";
}

bool readJpegLike(const std::string& path, Image& out, std::string& error) {
    std::vector<unsigned char> bytes;
    if (!readBytes(path, bytes, 0, error)) return false;
    const int len = int(std::min<size_t>(bytes.size(), size_t(INT32_MAX)));
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(bytes.data(), len, &w, &h, &comp) || w <= 0 || h <= 0) {
        error = tr("画像を読めません（JPEG・PNG）: ") + path + " (" + (stbi_failure_reason() ? stbi_failure_reason() : "") + ")";
        return false;
    }
    const bool sixteen = stbi_is_16_bit_from_memory(bytes.data(), len) != 0;
    const int C = comp >= 3 ? 3 : 1;  // (no alpha)
    const int want = C == 3 ? 3 : 1;
    Image img(w, h, C, CFAPattern::None);
    if (sixteen) {
        std::unique_ptr<stbi_us, void (*)(void*)> px(stbi_load_16_from_memory(bytes.data(), len, &w, &h, &comp, want),
                                                     &stbi_image_free);
        if (!px) {
            error = tr("画像を読めません（JPEG・PNG）: ") + path;
            return false;
        }
        for (int c = 0; c < C; ++c)
            parallelFor(0, h, [&](int y) {
                float* r = img.row(y, c);
                const stbi_us* s = px.get() + size_t(y) * w * want + c;
                for (int x = 0; x < w; ++x) r[x] = s[size_t(x) * want] / 65535.0f;
            }, 32);
    } else {
        std::unique_ptr<stbi_uc, void (*)(void*)> px(stbi_load_from_memory(bytes.data(), len, &w, &h, &comp, want),
                                                     &stbi_image_free);
        if (!px) {
            error = tr("画像を読めません（JPEG・PNG）: ") + path;
            return false;
        }
        for (int c = 0; c < C; ++c)
            parallelFor(0, h, [&](int y) {
                float* r = img.row(y, c);
                const stbi_uc* s = px.get() + size_t(y) * w * want + c;
                for (int x = 0; x < w; ++x) r[x] = s[size_t(x) * want] / 255.0f;
            }, 32);
    }
    const Exif ex = readExif(bytes);
    const char* format = formatOf(bytes);
    bytes.clear();
    bytes.shrink_to_fit();
    applyExif(ex, img.meta, format);
    img.meta.sourcePath = path;
    // a picture made to be looked at (gamma, tone curve of the camera): shown as it is, not stretched
    img.meta.displayReferred = true;
    out = orient(std::move(img), ex.orientation);
    return true;
}

bool readJpegLikeHeader(const std::string& path, ImageHeader& out, std::string& error) {
    // the start of the file holds the header and the EXIF (a JPEG's EXIF is at most 64 KB; its preview after it)
    std::vector<unsigned char> bytes;
    if (!readBytes(path, bytes, size_t(512) << 10, error)) return false;
    int w = 0, h = 0, comp = 0;
    if (!stbi_info_from_memory(bytes.data(), int(bytes.size()), &w, &h, &comp)) {
        // the frame header further in: the whole file
        if (!readBytes(path, bytes, 0, error)) return false;
        if (!stbi_info_from_memory(bytes.data(), int(std::min<size_t>(bytes.size(), size_t(INT32_MAX))), &w, &h, &comp)) {
            error = tr("画像を読めません（JPEG・PNG）: ") + path;
            return false;
        }
    }
    const Exif ex = readExif(bytes);
    const bool swap = ex.orientation >= 5;
    out.width = swap ? h : w;
    out.height = swap ? w : h;
    out.channels = comp >= 3 ? 3 : 1;
    out.cfa = CFAPattern::None;
    out.meta = ImageMeta();
    applyExif(ex, out.meta, formatOf(bytes));
    out.meta.sourcePath = path;
    out.meta.displayReferred = true;
    return true;
}

}  // namespace astro
