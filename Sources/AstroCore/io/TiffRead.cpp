// Baseline TIFF reader (no external dependency except zlib for Deflate, when available).
//  - byte order II / MM, classic TIFF (first IFD)
//  - 8 / 16 / 32 bit unsigned integer, 16 / 32 / 64 bit float
//  - gray (BlackIsZero / WhiteIsZero), RGB, RGBA (alpha ignored); chunky or planar
//  - strips or tiles; compression none, LZW, Deflate (zlib), PackBits
//  - predictor 2 (horizontal) and 3 (floating point)
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <vector>

#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "io/TiffIO.hpp"

#if defined(ASTRO_HAVE_ZLIB)
#include <zlib.h>
#include "i18n/I18n.hpp"
#endif

namespace astro {
namespace {

using FilePtr = std::unique_ptr<FILE, int (*)(FILE*)>;

struct Reader {
    FILE* f = nullptr;
    bool le = true;
    uint64_t size = 0;
    bool read(uint64_t off, void* dst, size_t n) const {
        if (off + n > size) return false;
        return seekFile(f, off) && std::fread(dst, 1, n, f) == n;
    }
    uint16_t get16(const uint8_t* p) const { return le ? uint16_t(p[0] | (p[1] << 8)) : uint16_t((p[0] << 8) | p[1]); }
    uint32_t get32(const uint8_t* p) const {
        return le ? uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24)
                  : (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
    }
};

struct Entry {
    uint16_t tag = 0, type = 0;
    uint32_t count = 0;
    uint8_t raw[4] = {0, 0, 0, 0};  // value or offset
};

size_t typeSize(uint16_t t) {
    switch (t) {
        case 1: case 2: case 6: case 7: return 1;  // BYTE ASCII SBYTE UNDEFINED
        case 3: case 8: return 2;                  // SHORT SSHORT
        case 4: case 9: case 11: return 4;         // LONG SLONG FLOAT
        case 5: case 10: case 12: return 8;        // RATIONAL SRATIONAL DOUBLE
        default: return 0;
    }
}

struct Tiff {
    uint32_t width = 0, height = 0;
    int spp = 1;
    int bits = 8;
    int sampleFormat = 1;  // 1 uint, 2 int, 3 float
    int compression = 1;
    int photometric = 1;
    int planar = 1;
    int predictor = 1;
    uint32_t rowsPerStrip = 0;
    uint32_t tileW = 0, tileH = 0;
    std::vector<uint64_t> offsets, counts;
    std::string description, software;
};

bool readValues(const Reader& r, const Entry& e, std::vector<uint64_t>& out) {
    const size_t ts = typeSize(e.type);
    if (ts == 0 || e.count == 0) return false;
    const size_t total = ts * e.count;
    std::vector<uint8_t> data(total);
    if (total <= 4) std::memcpy(data.data(), e.raw, total);
    else if (!r.read(r.get32(e.raw), data.data(), total)) return false;
    out.resize(e.count);
    for (uint32_t i = 0; i < e.count; ++i) {
        const uint8_t* p = data.data() + i * ts;
        out[i] = ts == 1 ? p[0] : ts == 2 ? r.get16(p) : r.get32(p);  // RATIONAL: numerator only
    }
    return true;
}

std::string readText(const Reader& r, const Entry& e) {
    if (e.type != 2 || e.count == 0 || e.count > 65536) return {};
    std::string s(e.count, '\0');
    if (e.count <= 4) std::memcpy(&s[0], e.raw, e.count);
    else if (!r.read(r.get32(e.raw), &s[0], e.count)) return {};
    while (!s.empty() && s.back() == '\0') s.pop_back();
    return s;
}

bool parse(const Reader& r, Tiff& t, std::string& error) {
    uint8_t hdr[8];
    if (!r.read(0, hdr, 8)) { error = tr("TIFFを読めません"); return false; }
    Reader& rw = const_cast<Reader&>(r);
    if (hdr[0] == 'I' && hdr[1] == 'I') rw.le = true;
    else if (hdr[0] == 'M' && hdr[1] == 'M') rw.le = false;
    else { error = tr("TIFFではありません"); return false; }
    const uint16_t magic = r.get16(hdr + 2);
    if (magic == 43) { error = tr("BigTIFF は未対応です"); return false; }
    if (magic != 42) { error = tr("TIFFではありません"); return false; }
    const uint32_t ifd = r.get32(hdr + 4);
    uint8_t cnt[2];
    if (!r.read(ifd, cnt, 2)) { error = tr("TIFFの構造が壊れています"); return false; }
    const uint16_t n = r.get16(cnt);
    std::vector<uint8_t> ents(size_t(n) * 12);
    if (!r.read(ifd + 2, ents.data(), ents.size())) { error = tr("TIFFの構造が壊れています"); return false; }
    std::vector<uint64_t> v;
    std::vector<uint64_t> bps;
    for (uint16_t i = 0; i < n; ++i) {
        const uint8_t* p = ents.data() + size_t(i) * 12;
        Entry e;
        e.tag = r.get16(p);
        e.type = r.get16(p + 2);
        e.count = r.get32(p + 4);
        std::memcpy(e.raw, p + 8, 4);
        // inline SHORT values are left aligned
        auto one = [&]() -> uint64_t { return readValues(r, e, v) ? v[0] : 0; };
        switch (e.tag) {
            case 256: t.width = uint32_t(one()); break;
            case 257: t.height = uint32_t(one()); break;
            case 258: if (readValues(r, e, bps)) t.bits = int(bps[0]); break;
            case 259: t.compression = int(one()); break;
            case 262: t.photometric = int(one()); break;
            case 270: t.description = readText(r, e); break;
            case 273: case 324: readValues(r, e, t.offsets); break;
            case 277: t.spp = int(one()); break;
            case 278: t.rowsPerStrip = uint32_t(one()); break;
            case 279: case 325: readValues(r, e, t.counts); break;
            case 284: t.planar = int(one()); break;
            case 305: t.software = readText(r, e); break;
            case 317: t.predictor = int(one()); break;
            case 322: t.tileW = uint32_t(one()); break;
            case 323: t.tileH = uint32_t(one()); break;
            case 339: t.sampleFormat = int(one()); break;
            default: break;
        }
    }
    if (t.width == 0 || t.height == 0) { error = tr("TIFFの画像サイズがありません"); return false; }
    for (uint64_t b : bps)
        if (int(b) != t.bits) { error = tr("チャンネルごとにビット数が違うTIFFは未対応です"); return false; }
    if (t.rowsPerStrip == 0 || t.rowsPerStrip > t.height) t.rowsPerStrip = t.height;
    if (t.photometric == 3) { error = tr("パレットカラーのTIFFは未対応です"); return false; }
    if (t.photometric != 0 && t.photometric != 1 && t.photometric != 2) {
        error = tr("未対応のTIFFの色形式です（Photometric ") + std::to_string(t.photometric) + tr("）");
        return false;
    }
    if (t.photometric == 2 && t.spp < 3) { error = tr("RGBのTIFFのチャンネル数が足りません"); return false; }
    const bool okBits = (t.sampleFormat == 3 && (t.bits == 16 || t.bits == 32 || t.bits == 64)) ||
                        (t.sampleFormat != 3 && (t.bits == 8 || t.bits == 16 || t.bits == 32));
    if (!okBits) { error = tr("未対応のTIFFのビット数です（") + std::to_string(t.bits) + tr(" bit）"); return false; }
    if (t.compression != 1 && t.compression != 5 && t.compression != 8 && t.compression != 32946 &&
        t.compression != 32773) {
        error = tr("未対応のTIFF圧縮形式です（") + std::to_string(t.compression) + tr("）。無圧縮・LZW・ZIP・PackBits に対応しています");
        return false;
    }
#if !defined(ASTRO_HAVE_ZLIB)
    if (t.compression == 8 || t.compression == 32946) {
        error = tr("ZIP（Deflate）圧縮のTIFFにはzlibが必要です");
        return false;
    }
#endif
    if (t.offsets.empty() || t.offsets.size() != t.counts.size()) { error = tr("TIFFのデータ位置が壊れています"); return false; }
    return true;
}

// ---- decompression -------------------------------------------------------

bool lzwDecode(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t expected) {
    out.clear();
    out.reserve(expected);
    // string table: prefix code, last byte, first byte, length
    std::vector<uint16_t> prefix(4096, 0xFFFF), length(4096, 1);
    std::vector<uint8_t> suffix(4096), firstByte(4096);
    for (int i = 0; i < 256; ++i) { suffix[i] = uint8_t(i); firstByte[i] = uint8_t(i); }
    auto emit = [&](uint32_t code) {
        const uint16_t len = length[code];
        const size_t start = out.size();
        out.resize(start + len);
        uint32_t c = code;
        for (int k = len - 1; k >= 0; --k) {
            out[start + size_t(k)] = suffix[c];
            c = prefix[c];
        }
    };
    int width = 9;
    uint32_t next = 258;
    int prev = -1;
    uint64_t bitbuf = 0;
    int bitcnt = 0;
    size_t pos = 0;
    while (out.size() < expected + 4096) {
        while (bitcnt < width) {
            if (pos >= n) return true;  // end of data without EOI
            bitbuf = (bitbuf << 8) | src[pos++];
            bitcnt += 8;
        }
        const uint32_t code = uint32_t((bitbuf >> (bitcnt - width)) & ((1u << width) - 1));
        bitcnt -= width;
        if (code == 257) return true;  // end of information
        if (code == 256) {             // clear table
            width = 9;
            next = 258;
            prev = -1;
            continue;
        }
        if (prev < 0) {  // first code after a clear: a single byte
            if (code > 255) return false;
            emit(code);
            prev = int(code);
            continue;
        }
        uint8_t fb;
        if (code < next) {
            fb = firstByte[code];
        } else if (code == next) {
            fb = firstByte[prev];  // the string of prev + its own first byte
        } else {
            return false;
        }
        if (next < 4096) {
            prefix[next] = uint16_t(prev);
            suffix[next] = fb;
            firstByte[next] = firstByte[prev];
            length[next] = uint16_t(length[prev] + 1);
            ++next;
        }
        emit(code);
        prev = int(code);
        if (next + 1 >= (1u << width) && width < 12) ++width;  // "early change" of TIFF LZW
    }
    return true;
}

bool packBitsDecode(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t expected) {
    out.clear();
    out.reserve(expected);
    size_t i = 0;
    while (i < n && out.size() < expected) {
        const int8_t h = int8_t(src[i++]);
        if (h >= 0) {
            const size_t c = size_t(h) + 1;
            if (i + c > n) return false;
            out.insert(out.end(), src + i, src + i + c);
            i += c;
        } else if (h != -128) {
            if (i >= n) return false;
            out.insert(out.end(), size_t(1 - h), src[i++]);
        }
    }
    return true;
}

bool inflateDecode(const uint8_t* src, size_t n, std::vector<uint8_t>& out, size_t expected) {
#if defined(ASTRO_HAVE_ZLIB)
    out.assign(expected, 0);
    z_stream zs;
    std::memset(&zs, 0, sizeof(zs));
    if (inflateInit(&zs) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(src);
    zs.avail_in = static_cast<uInt>(n);
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(expected);
    const int rc = inflate(&zs, Z_FINISH);
    const size_t got = expected - zs.avail_out;
    inflateEnd(&zs);
    out.resize(got);
    return rc == Z_STREAM_END || rc == Z_OK || rc == Z_BUF_ERROR;
#else
    (void)src; (void)n; (void)out; (void)expected;
    return false;
#endif
}

// ---- predictors (on decoded bytes of one row of a chunk) ----------------

void undoHorizontal(uint8_t* row, size_t pixels, int spp, int bits, bool le) {
    const size_t n = pixels * spp;
    if (bits == 8) {
        for (size_t i = spp; i < n; ++i) row[i] = uint8_t(row[i] + row[i - spp]);
    } else if (bits == 16) {
        auto get = [&](size_t i) -> uint16_t {
            return le ? uint16_t(row[2 * i] | (row[2 * i + 1] << 8)) : uint16_t((row[2 * i] << 8) | row[2 * i + 1]);
        };
        auto put = [&](size_t i, uint16_t v) {
            if (le) { row[2 * i] = uint8_t(v); row[2 * i + 1] = uint8_t(v >> 8); }
            else { row[2 * i] = uint8_t(v >> 8); row[2 * i + 1] = uint8_t(v); }
        };
        for (size_t i = spp; i < n; ++i) put(i, uint16_t(get(i) + get(i - spp)));
    } else if (bits == 32) {
        auto get = [&](size_t i) -> uint32_t {
            const uint8_t* p = row + 4 * i;
            return le ? uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24)
                      : (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
        };
        auto put = [&](size_t i, uint32_t v) {
            uint8_t* p = row + 4 * i;
            for (int k = 0; k < 4; ++k) p[le ? k : 3 - k] = uint8_t(v >> (8 * k));
        };
        for (size_t i = spp; i < n; ++i) put(i, get(i) + get(i - spp));
    }
}

// floating point predictor: byte differencing over the row, then the bytes of each value
// are stored as planes (most significant first)
void undoFloatPredictor(uint8_t* row, size_t pixels, int spp, int bytes) {
    const size_t n = pixels * spp;
    const size_t total = n * bytes;
    for (size_t i = spp; i < total; ++i) row[i] = uint8_t(row[i] + row[i - spp]);
    std::vector<uint8_t> tmp(row, row + total);
    for (size_t i = 0; i < n; ++i)
        for (int b = 0; b < bytes; ++b) row[i * bytes + b] = tmp[size_t(b) * n + i];  // big endian order
}

float halfToFloat(uint16_t h) {
    const uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023;
    float v;
    if (e == 0) v = std::ldexp(float(m), -24);
    else if (e == 31) v = m ? NAN : INFINITY;
    else v = std::ldexp(float(m + 1024), int(e) - 25);
    return s ? -v : v;
}

}  // namespace

static bool fillHeader(const Tiff& t, ImageHeader& out) {
    out.width = int(t.width);
    out.height = int(t.height);
    out.channels = t.photometric == 2 ? 3 : 1;
    out.cfa = CFAPattern::None;
    out.meta = ImageMeta();
    out.meta.sourceFormat = "TIFF";
    out.meta.camera = t.software;
    return true;
}

bool readTiffHeader(const std::string& path, ImageHeader& out, std::string& error) {
    FilePtr f(openFile(path, "rb"), &std::fclose);
    if (!f) { error = tr("開けません: ") + path; return false; }
    Reader r;
    r.f = f.get();
    std::error_code ec;
    r.size = uint64_t(std::filesystem::file_size(u8path(path), ec));
    if (ec) { error = tr("開けません: ") + path; return false; }
    Tiff t;
    if (!parse(r, t, error)) return false;
    return fillHeader(t, out);
}

bool readTiff(const std::string& path, Image& out, std::string& error) {
    FilePtr f(openFile(path, "rb"), &std::fclose);
    if (!f) { error = tr("開けません: ") + path; return false; }
    Reader r;
    r.f = f.get();
    {
        std::error_code ec;
        r.size = uint64_t(std::filesystem::file_size(u8path(path), ec));
        if (ec) { error = tr("開けません: ") + path; return false; }
    }
    Tiff t;
    if (!parse(r, t, error)) return false;
    const bool tiled = t.tileW > 0 && t.tileH > 0;
    const uint32_t cw = tiled ? t.tileW : t.width;           // chunk width
    const uint32_t ch = tiled ? t.tileH : t.rowsPerStrip;    // chunk height
    const int bytes = t.bits / 8;
    const int sppChunk = t.planar == 2 ? 1 : t.spp;
    const size_t rowBytes = size_t(cw) * sppChunk * bytes;
    const size_t chunkBytes = rowBytes * ch;
    const uint32_t across = tiled ? (t.width + cw - 1) / cw : 1;
    const uint32_t down = (t.height + ch - 1) / ch;
    const uint32_t perPlane = across * down;
    const int planes = t.planar == 2 ? t.spp : 1;
    if (t.offsets.size() < size_t(perPlane) * planes) { error = tr("TIFFのデータが足りません"); return false; }

    const int outC = t.photometric == 2 ? 3 : 1;
    out.resize(int(t.width), int(t.height), outC, CFAPattern::None);
    out.meta = ImageMeta();
    out.meta.sourceFormat = "TIFF";
    out.meta.camera = t.software;
    out.meta.sourcePath = path;

    // integer full scale -> 1.0
    const double scale = t.sampleFormat == 3 ? 1.0 : t.bits == 8 ? 1.0 / 255.0 : t.bits == 16 ? 1.0 / 65535.0
                                                                  : 1.0 / 4294967295.0;
    std::vector<uint8_t> comp, dec;
    for (int plane = 0; plane < planes; ++plane)
        for (uint32_t k = 0; k < perPlane; ++k) {
            const size_t idx = size_t(plane) * perPlane + k;
            const uint64_t cnt = t.counts[idx];
            comp.resize(size_t(cnt));
            if (cnt > 0 && !r.read(t.offsets[idx], comp.data(), size_t(cnt))) {
                error = tr("TIFFのデータを読めません");
                return false;
            }
            bool ok = true;
            switch (t.compression) {
                case 1: dec = comp; break;
                case 5: ok = lzwDecode(comp.data(), comp.size(), dec, chunkBytes); break;
                case 8: case 32946: ok = inflateDecode(comp.data(), comp.size(), dec, chunkBytes); break;
                case 32773: ok = packBitsDecode(comp.data(), comp.size(), dec, chunkBytes); break;
            }
            if (!ok) { error = tr("TIFFの圧縮データを展開できません"); return false; }
            if (dec.size() < chunkBytes) dec.resize(chunkBytes, 0);  // short last strip
            const uint32_t cx0 = tiled ? (k % across) * cw : 0;
            const uint32_t cy0 = (tiled ? k / across : k) * ch;
            for (uint32_t yy = 0; yy < ch; ++yy) {
                const uint32_t y = cy0 + yy;
                if (y >= t.height) break;
                uint8_t* row = dec.data() + size_t(yy) * rowBytes;
                if (t.predictor == 2) undoHorizontal(row, cw, sppChunk, t.bits, r.le);
                else if (t.predictor == 3 && t.sampleFormat == 3) undoFloatPredictor(row, cw, sppChunk, bytes);
                const bool beBytes = t.predictor == 3 && t.sampleFormat == 3;  // predictor 3 leaves big endian values
                for (uint32_t xx = 0; xx < cw; ++xx) {
                    const uint32_t x = cx0 + xx;
                    if (x >= t.width) break;
                    for (int s = 0; s < sppChunk; ++s) {
                        const int sample = t.planar == 2 ? plane : s;
                        if (sample >= outC) continue;  // alpha / extra samples
                        const uint8_t* p = row + (size_t(xx) * sppChunk + s) * bytes;
                        const bool le = beBytes ? false : r.le;
                        double v;
                        if (bytes == 1) {
                            v = p[0];
                        } else if (bytes == 2) {
                            const uint16_t u = le ? uint16_t(p[0] | (p[1] << 8)) : uint16_t((p[0] << 8) | p[1]);
                            v = t.sampleFormat == 3 ? halfToFloat(u) : (t.sampleFormat == 2 ? double(int16_t(u)) : u);
                        } else if (bytes == 4) {
                            const uint32_t u = le ? uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) |
                                                        (uint32_t(p[3]) << 24)
                                                  : (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
                                                        (uint32_t(p[2]) << 8) | uint32_t(p[3]);
                            if (t.sampleFormat == 3) {
                                float fv;
                                std::memcpy(&fv, &u, 4);
                                v = fv;
                            } else {
                                v = t.sampleFormat == 2 ? double(int32_t(u)) : double(u);
                            }
                        } else {
                            uint64_t u = 0;
                            for (int b = 0; b < 8; ++b) u |= uint64_t(p[le ? b : 7 - b]) << (8 * b);
                            double dv;
                            std::memcpy(&dv, &u, 8);
                            v = dv;
                        }
                        v *= scale;
                        if (t.photometric == 0) v = 1.0 - v;  // WhiteIsZero
                        out.at(int(x), int(y), sample) = float(v);
                    }
                }
            }
        }

    // floating point TIFFs written as 0..65535 (some stacking programs)
    if (t.sampleFormat == 3) {
        float mx = 0;
        for (size_t i = 0; i < out.data.size(); i += 97) mx = std::max(mx, out.data[i]);
        if (mx > 2.0f) {
            const float k = mx > 256.0f ? 1.0f / 65535.0f : 1.0f / 255.0f;
            for (auto& v : out.data) v *= k;
        }
    }
    out.meta.displayReferred = tiffLooksStretched(out, t.sampleFormat == 3 ? 32 : t.bits);
    return true;
}

// Linear (scene) or already tone mapped (display) data? 8 bit files are photos / finished images;
// floating point files are normally linear stacks; 16 bit files: a bright background means a
// stretched image.
bool tiffLooksStretched(const Image& img, int bitsHint) {
    if (bitsHint == 8) return true;
    std::vector<float> s;
    const size_t step = std::max<size_t>(1, img.data.size() / 200000);
    for (size_t i = 0; i < img.data.size(); i += step)
        if (img.data[i] == img.data[i]) s.push_back(img.data[i]);
    if (s.empty()) return false;
    const double med = medianInPlace(s);
    return med > 0.08;
}

}  // namespace astro
