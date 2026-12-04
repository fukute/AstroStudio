#include "planetary/VideoSource.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "core/FileUtil.hpp"
#include "io/ImageIO.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace lucky {
namespace {

// a file read at any offset (64-bit), one reader at a time
class File {
public:
    ~File() {
        if (f_) std::fclose(f_);
    }
    bool open(const std::string& path) {
        f_ = openFile(path, "rb");
        if (!f_) return false;
        if (!seek(0, SEEK_END)) return false;
        size_ = tell();
        return seek(0, SEEK_SET);
    }
    bool read(uint64_t offset, void* dst, size_t n) {
        std::lock_guard<std::mutex> g(m_);
        return seek(int64_t(offset), SEEK_SET) && std::fread(dst, 1, n, f_) == n;
    }
    uint64_t size() const { return size_; }

private:
    bool seek(int64_t off, int whence) {
#if defined(_WIN32)
        return _fseeki64(f_, off, whence) == 0;
#else
        return fseeko(f_, off_t(off), whence) == 0;
#endif
    }
    uint64_t tell() {
#if defined(_WIN32)
        return uint64_t(_ftelli64(f_));
#else
        return uint64_t(ftello(f_));
#endif
    }
    FILE* f_ = nullptr;
    uint64_t size_ = 0;
    std::mutex m_;
};

uint32_t le32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
uint64_t le64(const uint8_t* p) { return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32; }
std::string fourcc(const uint8_t* p) { return std::string(reinterpret_cast<const char*>(p), 4); }

// ------------------------------------------------------------------- SER
// header 178 bytes: "LUCAM-RECORDER", LuID, ColorID, LittleEndian, width, height, bits per plane,
// frame count, observer / instrument / telescope (40 each), date, date UTC; frames; time stamps (int64,
// 100 ns since year 1) after the frames
class SerSource : public FrameSource {
public:
    bool open(const std::string& path, std::string& error) {
        if (!file_.open(path)) { error = tr("ファイルを開けません"); return false; }
        uint8_t h[178];
        if (file_.size() < 178 || !file_.read(0, h, 178) || std::memcmp(h, "LUCAM-RECORDER", 14) != 0) {
            error = tr("SER ファイルではありません");
            return false;
        }
        const int colorId = int(le32(h + 18));
        width_ = int(le32(h + 26));
        height_ = int(le32(h + 30));
        bits_ = int(le32(h + 34));
        frames_ = int(le32(h + 38));
        if (width_ <= 0 || height_ <= 0 || bits_ <= 0 || bits_ > 16 || frames_ <= 0) {
            error = tr("SER の画像の大きさが正しくありません");
            return false;
        }
        bytes_ = bits_ > 8 ? 2 : 1;
        switch (colorId) {
        case 0: planes_ = 1; break;
        case 8: planes_ = 1; bayer_ = CFAPattern::RGGB; break;
        case 9: planes_ = 1; bayer_ = CFAPattern::GRBG; break;
        case 10: planes_ = 1; bayer_ = CFAPattern::GBRG; break;
        case 11: planes_ = 1; bayer_ = CFAPattern::BGGR; break;
        case 100: planes_ = 3; color_ = true; break;
        case 101: planes_ = 3; color_ = true; bgr_ = true; break;
        default:
            error = tr("この色の形式の SER には対応していません（ColorID ") + std::to_string(colorId) + tr("）");
            return false;
        }
        frameBytes_ = uint64_t(width_) * height_ * planes_ * bytes_;
        // a file cut short: the frames that are there
        const uint64_t room = file_.size() > 178 ? (file_.size() - 178) / frameBytes_ : 0;
        if (room < uint64_t(frames_)) frames_ = int(room);
        if (frames_ <= 0) { error = tr("SER にフレームがありません"); return false; }
        // time stamps (when present and increasing)
        const uint64_t tsAt = 178 + frameBytes_ * uint64_t(le32(h + 38));
        if (file_.size() >= tsAt + 8ull * uint64_t(frames_)) {
            std::vector<uint8_t> ts(size_t(frames_) * 8);
            if (file_.read(tsAt, ts.data(), ts.size())) {
                std::vector<double> t(static_cast<size_t>(frames_));
                bool ok = true;
                const uint64_t t0 = le64(ts.data());
                for (int i = 0; i < frames_ && ok; ++i) {
                    const uint64_t v = le64(ts.data() + size_t(i) * 8);
                    ok = v >= t0 && v != 0;
                    t[size_t(i)] = double(v - t0) * 1e-7;
                }
                if (ok && frames_ > 1 && t.back() > 0) {
                    times_ = t;
                    fps_ = (frames_ - 1) / t.back();
                }
            }
        }
        // 16 bit: the byte order the data really has (the header's flag is often wrong): the one with the
        // smoother picture
        if (bytes_ == 2) {
            std::vector<uint8_t> raw(static_cast<size_t>(frameBytes_));
            if (file_.read(178, raw.data(), raw.size())) {
                double dl = 0, db = 0;
                const size_t n = raw.size() / 2;
                for (size_t i = 1; i < n; i += 7) {
                    const int a = raw[2 * i] | raw[2 * i + 1] << 8, b = raw[2 * i - 2] | raw[2 * i - 1] << 8;
                    const int c = raw[2 * i] << 8 | raw[2 * i + 1], d = raw[2 * i - 2] << 8 | raw[2 * i - 1];
                    dl += std::abs(a - b);
                    db += std::abs(c - d);
                }
                bigEndian_ = db < dl;
            }
        }
        kind_ = "SER";
        return true;
    }

    int count() const override { return frames_; }

    bool frame(int index, Image& out, std::string& error) override {
        if (index < 0 || index >= frames_) { error = tr("フレームの番号が範囲外です"); return false; }
        std::vector<uint8_t> raw(static_cast<size_t>(frameBytes_));
        if (!file_.read(178 + frameBytes_ * uint64_t(index), raw.data(), raw.size())) {
            error = tr("フレームを読めません");
            return false;
        }
        out.resize(width_, height_, planes_);
        const float scale = 1.0f / float((1u << bits_) - 1);
        const size_t n = size_t(width_) * height_;
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < planes_; ++c) {
                const size_t k = i * planes_ + c;
                const unsigned v = bytes_ == 1 ? raw[k]
                                   : bigEndian_ ? unsigned(raw[2 * k]) << 8 | raw[2 * k + 1]
                                                : unsigned(raw[2 * k]) | unsigned(raw[2 * k + 1]) << 8;
                const int ch = bgr_ ? 2 - c : c;
                out.plane(ch)[i] = std::min(1.0f, float(v) * scale);
            }
        finish(out);
        return true;
    }

private:
    File file_;
    int frames_ = 0, planes_ = 1, bytes_ = 1;
    uint64_t frameBytes_ = 0;
    bool bgr_ = false, bigEndian_ = false;
};

// ------------------------------------------------------------------- AVI
// RIFF 'AVI ' (and the 'AVIX' parts of an OpenDML file over 1 GB): the frames of the first video
// stream ('00db' / '00dc' chunks in the 'movi' lists), uncompressed formats only
class AviSource : public FrameSource {
public:
    bool open(const std::string& path, std::string& error) {
        if (!file_.open(path)) { error = tr("ファイルを開けません"); return false; }
        uint8_t h[12];
        if (!file_.read(0, h, 12) || fourcc(h) != "RIFF" || fourcc(h + 8) != "AVI ") {
            error = tr("AVI ファイルではありません");
            return false;
        }
        uint64_t pos = 0;
        while (pos + 12 <= file_.size()) {  // the RIFF parts one after the other
            uint8_t r[12];
            if (!file_.read(pos, r, 12) || fourcc(r) != "RIFF") break;
            const uint64_t size = le32(r + 4);
            scan(pos + 12, std::min(file_.size(), pos + 8 + size), error);
            pos += 8 + size + (size & 1);
        }
        if (!error.empty()) return false;
        // over 4 GB: some programs write one RIFF whose sizes ran over 32 bits (the declared end is in the middle
        // of the frames). The OpenDML index (64-bit) when there is one, otherwise the chunks after the last frame
        // read one by one to the end of the file
        if (indexOffset_ > 0) readOpenDmlIndex();
        if (!chunks_.empty()) {
            const auto& last = chunks_.back();
            const uint64_t after = last.first + last.second + (last.second & 1);
            if (after + 8 < file_.size()) scanLoose(after);
        }
        if (width_ <= 0 || height_ <= 0) { error = tr("AVI の映像の形式が分かりません"); return false; }
        if (format_.empty()) {
            error = tr("この AVI は圧縮されています（") + codec_ + tr("）。無圧縮の AVI か SER で保存するか、MP4 / MOV に変換して開いてください");
            return false;
        }
        if (chunks_.empty()) { error = tr("AVI にフレームがありません"); return false; }
        kind_ = "AVI";
        return true;
    }

    int count() const override { return int(chunks_.size()); }

    bool frame(int index, Image& out, std::string& error) override {
        if (index < 0 || index >= count()) { error = tr("フレームの番号が範囲外です"); return false; }
        const auto& c = chunks_[size_t(index)];
        std::vector<uint8_t> raw(c.second);
        if (!file_.read(c.first, raw.data(), raw.size())) { error = tr("フレームを読めません"); return false; }
        const int w = width_, h = height_;
        auto row = [&](int y) { return bottomUp_ ? h - 1 - y : y; };  // stored row of picture row y
        auto need = [&](size_t stride) {
            if (raw.size() < stride * size_t(h)) { error = tr("フレームのデータが足りません"); return false; }
            return true;
        };
        if (format_ == "gray8" || format_ == "pal8") {
            // rows padded to 4 bytes (BI_RGB) or not (Y800): as the size of the frame says
            const size_t padded = (size_t(w) + 3) & ~size_t(3);
            const size_t s = raw.size() >= padded * size_t(h) ? padded : size_t(w);
            if (!need(s)) return false;
            out.resize(w, h, color_ ? 3 : 1);
            for (int y = 0; y < h; ++y) {
                const uint8_t* p = raw.data() + size_t(row(y)) * s;
                for (int x = 0; x < w; ++x) {
                    const size_t i = size_t(y) * w + x;
                    if (color_) {
                        const uint8_t* q = palette_.data() + size_t(p[x]) * 4;  // B G R x
                        out.plane(0)[i] = q[2] / 255.0f;
                        out.plane(1)[i] = q[1] / 255.0f;
                        out.plane(2)[i] = q[0] / 255.0f;
                    } else {
                        out.plane(0)[i] = (format_ == "pal8" ? palette_[size_t(p[x]) * 4 + 1] : p[x]) / 255.0f;
                    }
                }
            }
        } else if (format_ == "gray16") {
            const size_t stride = size_t(w) * 2;
            if (!need(stride)) return false;
            out.resize(w, h, 1);
            for (int y = 0; y < h; ++y) {
                const uint8_t* p = raw.data() + size_t(row(y)) * stride;
                for (int x = 0; x < w; ++x) out.plane(0)[size_t(y) * w + x] = float(p[2 * x] | p[2 * x + 1] << 8) / 65535.0f;
            }
        } else if (format_ == "bgr24" || format_ == "bgra32") {
            const int bpp = format_ == "bgr24" ? 3 : 4;
            const size_t stride = (size_t(w) * bpp + 3) & ~size_t(3);
            if (!need(stride)) return false;
            out.resize(w, h, 3);
            for (int y = 0; y < h; ++y) {
                const uint8_t* p = raw.data() + size_t(row(y)) * stride;
                for (int x = 0; x < w; ++x) {
                    const size_t i = size_t(y) * w + x;
                    out.plane(0)[i] = p[bpp * x + 2] / 255.0f;
                    out.plane(1)[i] = p[bpp * x + 1] / 255.0f;
                    out.plane(2)[i] = p[bpp * x] / 255.0f;
                }
            }
        } else {  // yuy2 / uyvy (4:2:2, BT.601)
            const size_t stride = size_t(w) * 2;
            if (!need(stride)) return false;
            out.resize(w, h, 3);
            const bool uyvy = format_ == "uyvy";
            for (int y = 0; y < h; ++y) {
                const uint8_t* p = raw.data() + size_t(y) * stride;
                for (int x = 0; x < w; ++x) {
                    const uint8_t* q = p + size_t(x / 2) * 4;
                    const float Y = uyvy ? q[1 + 2 * (x & 1)] : q[2 * (x & 1)];
                    const float U = (uyvy ? q[0] : q[1]) - 128.0f, V = (uyvy ? q[2] : q[3]) - 128.0f;
                    const float yy = (Y - 16.0f) * 1.164f;
                    const size_t i = size_t(y) * w + x;
                    out.plane(0)[i] = std::min(1.0f, std::max(0.0f, (yy + 1.596f * V) / 255.0f));
                    out.plane(1)[i] = std::min(1.0f, std::max(0.0f, (yy - 0.392f * U - 0.813f * V) / 255.0f));
                    out.plane(2)[i] = std::min(1.0f, std::max(0.0f, (yy + 2.017f * U) / 255.0f));
                }
            }
        }
        finish(out);
        return true;
    }

private:
    // the chunks of a list (headers, the frames)
    void scan(uint64_t pos, uint64_t end, std::string& error) {
        while (pos + 8 <= end && error.empty()) {
            uint8_t c[12];
            if (!file_.read(pos, c, 8)) return;
            const std::string id = fourcc(c);
            const uint64_t size = le32(c + 4);
            const uint64_t data = pos + 8;
            if (id == "LIST" && size >= 4 && file_.read(data, c + 8, 4)) {
                const std::string type = fourcc(c + 8);
                if (type == "movi" || type == "hdrl" || type == "strl" || type == "rec ") scan(data + 4, std::min(end, data + size), error);
            } else if (id == "strh" && size >= 56) {
                uint8_t s[56];
                if (file_.read(data, s, 56)) {
                    ++streams_;
                    if (fourcc(s) == "vids" && video_ < 0) {
                        video_ = streams_ - 1;
                        const double scale = le32(s + 20), rate = le32(s + 24);
                        if (scale > 0 && rate > 0) fps_ = rate / scale;
                        inVideo_ = true;
                    } else {
                        inVideo_ = false;
                    }
                }
            } else if (id == "indx" && inVideo_ && size >= 24 && indexOffset_ == 0) {
                indexOffset_ = data;
                indexSize_ = size;
            } else if (id == "strf" && inVideo_ && size >= 40 && width_ == 0) {
                std::vector<uint8_t> b(static_cast<size_t>(std::min<uint64_t>(size, 40 + 1024)));
                if (file_.read(data, b.data(), b.size())) format(b.data(), b.size());
            } else if (video_ >= 0 && size > 0 && (id[2] == 'd') && (id[3] == 'b' || id[3] == 'c') && std::isdigit(id[0]) &&
                       std::isdigit(id[1]) && (id[0] - '0') * 10 + (id[1] - '0') == video_) {
                chunks_.push_back({data, size_t(size)});
            }
            pos = data + size + (size & 1);
        }
    }

    bool isFrameId(const uint8_t* c) const {
        return video_ >= 0 && c[2] == 'd' && (c[3] == 'b' || c[3] == 'c') && std::isdigit(c[0]) && std::isdigit(c[1]) &&
               (c[0] - '0') * 10 + (c[1] - '0') == video_;
    }

    // the OpenDML super index ('indx' in the video's 'strl'): the standard indexes ('ix00'), 64-bit offsets
    void readOpenDmlIndex() {
        uint8_t h[24];
        if (!file_.read(indexOffset_, h, 24)) return;
        const int longs = h[0] | h[1] << 8;
        const int type = h[3];  // 0: index of indexes
        const uint32_t entries = le32(h + 4);
        if (type != 0 || longs != 4 || entries == 0 || 24 + uint64_t(entries) * 16 > indexSize_) return;
        std::vector<uint8_t> e(size_t(entries) * 16);
        if (!file_.read(indexOffset_ + 24, e.data(), e.size())) return;
        std::vector<std::pair<uint64_t, size_t>> found;
        for (uint32_t i = 0; i < entries; ++i) {
            const uint64_t off = le64(&e[i * 16]);  // the 'ix##' chunk
            uint8_t c[32];
            if (off + 32 > file_.size() || !file_.read(off, c, 32)) return;
            const uint32_t csize = le32(c + 4);
            const int lpe = c[8] | c[9] << 8;
            const uint32_t n = le32(c + 12);
            const uint64_t base = le64(c + 20);
            if (lpe != 2 || c[11] != 1 || 24 + uint64_t(n) * 8 > csize) return;  // a field index or something else
            std::vector<uint8_t> v(size_t(n) * 8);
            if (!file_.read(off + 32, v.data(), v.size())) return;
            for (uint32_t k = 0; k < n; ++k) {
                const uint64_t at = base + le32(&v[k * 8]);
                const size_t sz = le32(&v[k * 8 + 4]) & 0x7fffffffu;
                if (sz == 0) continue;  // a dropped frame
                if (at + sz > file_.size()) return;
                found.push_back({at, sz});
            }
        }
        if (found.empty()) return;
        // the offsets point at the data (after the chunk's 8 bytes); some writers point at the chunk itself
        uint8_t c[8];
        if (found[0].first >= 8 && file_.read(found[0].first - 8, c, 8) && isFrameId(c) && le32(c + 4) == found[0].second) {
            // as the standard says
        } else if (file_.read(found[0].first, c, 8) && isFrameId(c) && le32(c + 4) == found[0].second) {
            for (auto& f : found) f.first += 8;
        } else {
            return;
        }
        if (found.size() >= chunks_.size()) chunks_.swap(found);
    }

    // chunk by chunk from `pos` to the end of the file, trusting no list sizes (only frames and the chunks
    // between them); stops at anything that does not look like a chunk
    void scanLoose(uint64_t pos) {
        const uint64_t end = file_.size();
        const size_t frameSize = chunks_.empty() ? 0 : chunks_.back().second;
        size_t added = 0;
        while (pos + 8 <= end) {
            uint8_t c[12];
            if (!file_.read(pos, c, 8)) break;
            bool printable = true;
            for (int i = 0; i < 4; ++i) printable = printable && c[i] >= 32 && c[i] < 127;
            if (!printable) {
                // padding between the parts (zeros up to a sector): the next part or frame within 1 MB
                const uint64_t next = resync(pos, std::min(end, pos + (1u << 20)), frameSize);
                if (next == 0) break;
                pos = next;
                continue;
            }
            const std::string id = fourcc(c);
            const uint64_t size = le32(c + 4);
            if (id == "RIFF" || id == "LIST") {
                pos += 12;  // into the list ('AVIX', 'movi', …)
                continue;
            }
            if (isFrameId(c)) {
                if (pos + 8 + size > end) break;
                // the frames of a raw video are all the same size
                if (size > 0 && frameSize > 0 && size != frameSize) break;
                if (size > 0) {
                    chunks_.push_back({pos + 8, size_t(size)});
                    ++added;
                }
            }
            pos += 8 + size + (size & 1);
        }
        (void)added;
    }

    // the next 'RIFF…AVIX', 'LIST…movi' or frame chunk (of the frames' size) in [from, to); 0: none
    uint64_t resync(uint64_t from, uint64_t to, size_t frameSize) {
        std::vector<uint8_t> b(64 * 1024 + 12);
        for (uint64_t at = from; at < to; at += 64 * 1024) {
            const size_t n = size_t(std::min<uint64_t>(b.size(), file_.size() - at));
            if (n < 12 || !file_.read(at, b.data(), n)) return 0;
            for (size_t i = 0; i + 12 <= n && i < 64 * 1024; i += 2) {
                const uint8_t* q = &b[i];
                if ((std::memcmp(q, "RIFF", 4) == 0 && std::memcmp(q + 8, "AVIX", 4) == 0) ||
                    (std::memcmp(q, "LIST", 4) == 0 && std::memcmp(q + 8, "movi", 4) == 0) ||
                    (isFrameId(q) && frameSize > 0 && le32(q + 4) == frameSize))
                    return at + i;
            }
        }
        return 0;
    }

    // BITMAPINFOHEADER: size, width, height (negative: top down), planes, bits, compression, …, palette
    void format(const uint8_t* b, size_t n) {
        width_ = int(int32_t(le32(b + 4)));
        const int32_t hh = int32_t(le32(b + 8));
        height_ = std::abs(hh);
        const int bits = b[14] | b[15] << 8;
        const std::string comp = fourcc(b + 16);
        const uint32_t compression = le32(b + 16);
        codec_ = compression == 0 ? "RGB" : comp;
        if (compression == 0 || compression == 3) {  // BI_RGB / BI_BITFIELDS: bottom up when the height is positive
            bottomUp_ = hh > 0;
            if (bits == 8) {
                // the palette: grey (a mono camera) or colours
                const uint32_t used = le32(b + 32);
                const size_t entries = used ? used : 256;
                palette_.assign(256 * 4, 0);
                for (size_t i = 0; i < 256; ++i) palette_[i * 4] = palette_[i * 4 + 1] = palette_[i * 4 + 2] = uint8_t(i);
                bool grey = true;
                for (size_t i = 0; i < entries && 40 + i * 4 + 4 <= n; ++i) {
                    std::memcpy(&palette_[i * 4], b + 40 + i * 4, 4);
                    grey = grey && b[40 + i * 4] == b[40 + i * 4 + 1] && b[40 + i * 4 + 1] == b[40 + i * 4 + 2];
                }
                bool identity = grey;
                for (size_t i = 0; i < entries && identity && 40 + i * 4 + 4 <= n; ++i) identity = b[40 + i * 4] == i;
                format_ = identity ? "gray8" : "pal8";
                color_ = !grey;
                bits_ = 8;
            } else if (bits == 24) {
                format_ = "bgr24";
            } else if (bits == 32) {
                format_ = "bgra32";
            } else if (bits == 16) {
                format_ = "gray16";
                bits_ = 16;
            }
            if (bits >= 24) color_ = true;
        } else if (comp == "Y800" || comp == "Y8  " || comp == "GREY" || comp == "Y8\0\0") {
            format_ = "gray8";
        } else if (comp == "Y16 " || comp == "Y16\0") {
            format_ = "gray16";
            bits_ = 16;
        } else if (comp == "YUY2" || comp == "YUYV") {
            format_ = "yuy2";
            color_ = true;
        } else if (comp == "UYVY") {
            format_ = "uyvy";
            color_ = true;
        }
        for (char& ch : codec_)
            if (ch == '\0') ch = ' ';
    }

    File file_;
    std::vector<std::pair<uint64_t, size_t>> chunks_;
    uint64_t indexOffset_ = 0, indexSize_ = 0;
    std::vector<uint8_t> palette_;
    std::string format_, codec_;
    int streams_ = 0, video_ = -1;
    bool inVideo_ = false, bottomUp_ = false;
};

// ------------------------------------------------------------------- photos
class ImageListSource : public FrameSource {
public:
    bool open(const std::vector<std::string>& paths, std::string& error) {
        paths_ = paths;
        if (paths_.empty()) { error = tr("画像がありません"); return false; }
        Image first;
        if (!frame(0, first, error)) return false;
        width_ = first.width;
        height_ = first.height;
        color_ = first.channels >= 3;
        bayer_ = first.cfa;
        kind_ = tr("画像");
        return true;
    }
    int count() const override { return int(paths_.size()); }
    bool frame(int index, Image& out, std::string& error) override {
        if (index < 0 || index >= count()) { error = tr("フレームの番号が範囲外です"); return false; }
        ImagePtr p = loadImage(paths_[size_t(index)], error);
        if (!p) return false;
        if (width_ > 0 && (p->width != width_ || p->height != height_)) {
            error = fileName(paths_[size_t(index)]) + tr(" の大きさがほかの画像と違います");
            return false;
        }
        out = std::move(*p);
        finish(out);
        return true;
    }

private:
    std::vector<std::string> paths_;
};

class CallbackSource : public FrameSource {
public:
    CallbackSource(int n, int w, int h, bool color, double fps, std::function<bool(int, Image&, std::string&)> f,
                   const std::string& kind)
        : n_(n), f_(std::move(f)) {
        width_ = w;
        height_ = h;
        color_ = color;
        fps_ = fps;
        kind_ = kind;
    }
    int count() const override { return n_; }
    bool frame(int index, Image& out, std::string& error) override {
        if (index < 0 || index >= n_) { error = tr("フレームの番号が範囲外です"); return false; }
        if (!f_(index, out, error)) {
            if (error.empty()) error = tr("フレームを読めません");
            return false;
        }
        if (out.width != width_ || out.height != height_) { error = tr("フレームの大きさが違います"); return false; }
        finish(out);
        return true;
    }

private:
    int n_;
    std::function<bool(int, Image&, std::string&)> f_;
};

void put32(std::vector<uint8_t>& b, uint32_t v) {
    for (int k = 0; k < 4; ++k) b.push_back(uint8_t(v >> (8 * k)));
}
void put16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(uint8_t(v));
    b.push_back(uint8_t(v >> 8));
}
void putId(std::vector<uint8_t>& b, const char* id) { b.insert(b.end(), id, id + 4); }
void set32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
    for (int k = 0; k < 4; ++k) b[at + k] = uint8_t(v >> (8 * k));
}
}  // namespace

std::string FrameSource::description() const {
    std::string s = kind_ + "  " + std::to_string(width_) + "×" + std::to_string(height_) + "  ";
    s += color_ ? tr("カラー") : bayer_ != CFAPattern::None ? tr("カラー（ベイヤー）") : tr("モノクロ");
    s += "  " + std::to_string(bits_) + " bit  " + std::to_string(count()) + tr(" フレーム");
    if (fps_ > 0) {
        char b[32];
        std::snprintf(b, sizeof b, "  %.1f fps", fps_);
        s += b;
    }
    return s;
}

void FrameSource::finish(Image& img) const {
    if (img.channels == 1 && bayer_ != CFAPattern::None) img.cfa = bayer_;
}

std::unique_ptr<FrameSource> openVideo(const std::string& path, std::string& error) {
    std::string ext = path.size() >= 4 ? path.substr(path.size() - 4) : "";
    for (char& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (ext == ".ser") {
        auto s = std::make_unique<SerSource>();
        if (!s->open(path, error)) return nullptr;
        return s;
    }
    if (ext == ".avi") {
        auto s = std::make_unique<AviSource>();
        if (!s->open(path, error)) return nullptr;
        return s;
    }
    error = tr("SER・AVI 以外の動画です");
    return nullptr;
}

std::unique_ptr<FrameSource> imageSource(const std::vector<std::string>& paths, std::string& error) {
    auto s = std::make_unique<ImageListSource>();
    if (!s->open(paths, error)) return nullptr;
    return s;
}

std::unique_ptr<FrameSource> callbackSource(int count, int width, int height, bool color, double fps,
                                            std::function<bool(int, Image&, std::string&)> frame,
                                            const std::string& kind) {
    return std::make_unique<CallbackSource>(count, width, height, color, fps, std::move(frame), kind);
}

bool writeSer(const std::string& path, const std::vector<Image>& frames, int bits, std::string& error,
              const std::vector<double>& times) {
    if (frames.empty()) { error = tr("フレームがありません"); return false; }
    const Image& f0 = frames[0];
    const int planes = f0.channels >= 3 ? 3 : 1;
    int colorId = planes == 3 ? 100 : 0;
    switch (f0.cfa) {
    case CFAPattern::RGGB: colorId = 8; break;
    case CFAPattern::GRBG: colorId = 9; break;
    case CFAPattern::GBRG: colorId = 10; break;
    case CFAPattern::BGGR: colorId = 11; break;
    default: break;
    }
    std::vector<uint8_t> h;
    static const char kFileId[] = "LUCAM-RECORDER";  // 14 bytes, no terminator
    h.insert(h.end(), kFileId, kFileId + 14);
    put32(h, 0);
    put32(h, uint32_t(colorId));
    put32(h, 0);  // as most software writes it (the data is little endian)
    put32(h, uint32_t(f0.width));
    put32(h, uint32_t(f0.height));
    put32(h, uint32_t(bits));
    put32(h, uint32_t(frames.size()));
    h.resize(178, 0);
    FILE* f = openFile(path, "wb");
    if (!f) { error = tr("書き込めません"); return false; }
    bool ok = std::fwrite(h.data(), 1, h.size(), f) == h.size();
    const int bytes = bits > 8 ? 2 : 1;
    const float maxV = float((1u << bits) - 1);
    std::vector<uint8_t> buf;
    for (const Image& im : frames) {
        buf.clear();
        const size_t n = size_t(im.width) * im.height;
        for (size_t i = 0; i < n; ++i)
            for (int c = 0; c < planes; ++c) {
                const unsigned v = unsigned(std::lround(std::min(1.0f, std::max(0.0f, im.plane(c)[i])) * maxV));
                buf.push_back(uint8_t(v));
                if (bytes == 2) buf.push_back(uint8_t(v >> 8));
            }
        ok = ok && std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
    }
    if (!times.empty()) {
        std::vector<uint8_t> t;
        for (double s : times) {
            const uint64_t v = 630000000000000000ull + uint64_t(std::llround(s * 1e7));
            put32(t, uint32_t(v));
            put32(t, uint32_t(v >> 32));
        }
        ok = ok && std::fwrite(t.data(), 1, t.size(), f) == t.size();
    }
    ok = std::fclose(f) == 0 && ok;
    if (!ok) error = tr("書き込めません");
    return ok;
}

bool writeAvi(const std::string& path, const std::vector<Image>& frames, double fps, std::string& error) {
    if (frames.empty()) { error = tr("フレームがありません"); return false; }
    const int w = frames[0].width, h = frames[0].height;
    const bool rgb = frames[0].channels >= 3;
    const size_t stride = rgb ? ((size_t(w) * 3 + 3) & ~size_t(3)) : size_t(w);
    const size_t frameSize = stride * h;
    std::vector<uint8_t> b;
    putId(b, "RIFF");
    put32(b, 0);
    putId(b, "AVI ");
    putId(b, "LIST");
    const size_t hdrl = b.size();
    put32(b, 0);
    putId(b, "hdrl");
    putId(b, "avih");
    put32(b, 56);
    put32(b, uint32_t(1e6 / std::max(1.0, fps)));
    put32(b, 0);
    put32(b, 0);
    put32(b, 0x10);
    put32(b, uint32_t(frames.size()));
    put32(b, 0);
    put32(b, 1);
    put32(b, uint32_t(frameSize));
    put32(b, uint32_t(w));
    put32(b, uint32_t(h));
    for (int k = 0; k < 4; ++k) put32(b, 0);
    putId(b, "LIST");
    const size_t strl = b.size();
    put32(b, 0);
    putId(b, "strl");
    putId(b, "strh");
    put32(b, 56);
    putId(b, "vids");
    putId(b, rgb ? "DIB " : "Y800");
    put32(b, 0);
    put32(b, 0);
    put32(b, 0);
    put32(b, 1000);
    put32(b, uint32_t(std::lround(fps * 1000)));
    put32(b, 0);
    put32(b, uint32_t(frames.size()));
    put32(b, uint32_t(frameSize));
    put32(b, 0xffffffffu);
    put32(b, 0);
    put32(b, 0);
    put32(b, 0);
    putId(b, "strf");
    put32(b, 40);
    put32(b, 40);
    put32(b, uint32_t(w));
    put32(b, rgb ? uint32_t(h) : uint32_t(-h));  // RGB bottom up, Y800 top down
    put16(b, 1);
    put16(b, rgb ? 24 : 8);
    if (rgb) put32(b, 0);
    else putId(b, "Y800");
    put32(b, uint32_t(frameSize));
    for (int k = 0; k < 4; ++k) put32(b, 0);
    set32(b, strl, uint32_t(b.size() - strl - 4));
    set32(b, hdrl, uint32_t(b.size() - hdrl - 4));
    putId(b, "LIST");
    const size_t movi = b.size();
    put32(b, 0);
    putId(b, "movi");
    for (const Image& im : frames) {
        putId(b, "00db");
        put32(b, uint32_t(frameSize));
        const size_t at = b.size();
        b.resize(at + frameSize, 0);
        for (int y = 0; y < h; ++y) {
            uint8_t* p = b.data() + at + size_t(rgb ? h - 1 - y : y) * stride;
            for (int x = 0; x < w; ++x) {
                auto q = [&](int c) { return uint8_t(std::lround(std::min(1.0f, std::max(0.0f, im.at(x, y, c))) * 255)); };
                if (rgb) {
                    p[3 * x] = q(2);
                    p[3 * x + 1] = q(1);
                    p[3 * x + 2] = q(0);
                } else {
                    p[x] = q(0);
                }
            }
        }
    }
    set32(b, movi, uint32_t(b.size() - movi - 4));
    set32(b, 4, uint32_t(b.size() - 8));
    FILE* f = openFile(path, "wb");
    if (!f) { error = tr("書き込めません"); return false; }
    const bool ok = std::fwrite(b.data(), 1, b.size(), f) == b.size();
    if (std::fclose(f) != 0 || !ok) { error = tr("書き込めません"); return false; }
    return true;
}

}  // namespace lucky
}  // namespace astro
