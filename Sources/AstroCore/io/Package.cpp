#include "io/Package.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>

#include "core/FileUtil.hpp"
#include "io/FitsIO.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

using FilePtr = std::unique_ptr<FILE, int (*)(FILE*)>;

const std::array<uint32_t, 256>& crcTable() {
    static const std::array<uint32_t, 256> t = [] {
        std::array<uint32_t, 256> a{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            a[i] = c;
        }
        return a;
    }();
    return t;
}

void le16(std::vector<uint8_t>& b, uint32_t v) { b.push_back(v & 0xFF); b.push_back((v >> 8) & 0xFF); }
void le32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((v >> (8 * i)) & 0xFF); }
uint32_t rd16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t rd32(const uint8_t* p) { return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24); }

uint64_t tellFile(FILE* f) {
#if defined(_WIN32)
    return static_cast<uint64_t>(_ftelli64(f));
#else
    return static_cast<uint64_t>(ftello(f));
#endif
}

void dosTime(uint32_t& time, uint32_t& date) {
    std::time_t now = std::time(nullptr);
    std::tm tmv{};
#if defined(_WIN32)
    localtime_s(&tmv, &now);
#else
    localtime_r(&now, &tmv);
#endif
    time = (uint32_t(tmv.tm_hour) << 11) | (uint32_t(tmv.tm_min) << 5) | (uint32_t(tmv.tm_sec) / 2);
    date = (uint32_t(std::max(0, tmv.tm_year - 80)) << 9) | (uint32_t(tmv.tm_mon + 1) << 5) | uint32_t(tmv.tm_mday);
}

std::string tempPathNear(const std::string& path, const std::string& suffix) {
    std::error_code ec;
    auto dir = std::filesystem::temp_directory_path(ec);
    if (ec) dir = u8path(path).parent_path();
    static int counter = 0;
    const std::string name = "astrostudio_" + std::to_string(std::time(nullptr)) + "_" + std::to_string(++counter) + suffix;
    return pathToUtf8(dir / u8path(name));
}

}  // namespace

uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t n) {
    const auto& t = crcTable();
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = t[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

bool writeStoredZip(const std::string& path, const std::vector<ZipItem>& items, std::string& error) {
    FilePtr f(openFile(path, "wb"), &std::fclose);
    if (!f) { error = tr("書き込めません: ") + path; return false; }
    uint32_t mtime, mdate;
    dosTime(mtime, mdate);
    struct Done { std::string name; uint32_t crc, size, offset; };
    std::vector<Done> done;
    std::vector<uint8_t> buf(1 << 20);
    for (const ZipItem& it : items) {
        const uint64_t offset = tellFile(f.get());
        if (offset > 0xFFFFFFF0ull) { error = tr("ファイルが大きすぎます（4GB超）"); return false; }
        std::vector<uint8_t> h;
        le32(h, 0x04034b50); le16(h, 20); le16(h, 0x0800 /* UTF-8 names */); le16(h, 0);
        le16(h, mtime); le16(h, mdate);
        le32(h, 0); le32(h, 0); le32(h, 0);  // crc, sizes: patched below
        le16(h, static_cast<uint32_t>(it.name.size())); le16(h, 0);
        h.insert(h.end(), it.name.begin(), it.name.end());
        if (std::fwrite(h.data(), 1, h.size(), f.get()) != h.size()) { error = tr("書き込みエラー"); return false; }
        uint32_t crc = 0;
        uint64_t size = 0;
        if (!it.sourcePath.empty()) {
            FilePtr in(openFile(it.sourcePath, "rb"), &std::fclose);
            if (!in) { error = tr("読み込めません: ") + it.sourcePath; return false; }
            size_t n;
            while ((n = std::fread(buf.data(), 1, buf.size(), in.get())) > 0) {
                crc = crc32Update(crc, buf.data(), n);
                size += n;
                if (std::fwrite(buf.data(), 1, n, f.get()) != n) { error = tr("書き込みエラー"); return false; }
            }
        } else {
            crc = crc32Update(0, it.bytes.data(), it.bytes.size());
            size = it.bytes.size();
            if (size && std::fwrite(it.bytes.data(), 1, size, f.get()) != size) { error = tr("書き込みエラー"); return false; }
        }
        if (size > 0xFFFFFFF0ull) { error = tr("ファイルが大きすぎます（4GB超）: ") + it.name; return false; }
        const uint64_t end = tellFile(f.get());
        std::vector<uint8_t> patch;
        le32(patch, crc); le32(patch, static_cast<uint32_t>(size)); le32(patch, static_cast<uint32_t>(size));
        if (!seekFile(f.get(), offset + 14) || std::fwrite(patch.data(), 1, 12, f.get()) != 12 || !seekFile(f.get(), end)) {
            error = tr("書き込みエラー");
            return false;
        }
        done.push_back({it.name, crc, static_cast<uint32_t>(size), static_cast<uint32_t>(offset)});
    }
    const uint64_t cdStart = tellFile(f.get());
    std::vector<uint8_t> cd;
    for (const Done& d : done) {
        le32(cd, 0x02014b50); le16(cd, 20); le16(cd, 20); le16(cd, 0x0800); le16(cd, 0);
        le16(cd, mtime); le16(cd, mdate);
        le32(cd, d.crc); le32(cd, d.size); le32(cd, d.size);
        le16(cd, static_cast<uint32_t>(d.name.size())); le16(cd, 0); le16(cd, 0); le16(cd, 0); le16(cd, 0);
        le32(cd, 0); le32(cd, d.offset);
        cd.insert(cd.end(), d.name.begin(), d.name.end());
    }
    const uint32_t cdSize = static_cast<uint32_t>(cd.size());  // the directory alone (before the end record)
    le32(cd, 0x06054b50); le16(cd, 0); le16(cd, 0);
    le16(cd, static_cast<uint32_t>(done.size())); le16(cd, static_cast<uint32_t>(done.size()));
    le32(cd, cdSize); le32(cd, static_cast<uint32_t>(cdStart)); le16(cd, 0);
    if (std::fwrite(cd.data(), 1, cd.size(), f.get()) != cd.size()) { error = tr("書き込みエラー"); return false; }
    return true;
}

bool listZip(const std::string& path, std::vector<ZipEntry>& out, std::string& error) {
    out.clear();
    FilePtr f(openFile(path, "rb"), &std::fclose);
    if (!f) { error = tr("開けません: ") + path; return false; }
    std::fseek(f.get(), 0, SEEK_END);
    const uint64_t fileSize = tellFile(f.get());
    const uint64_t tail = std::min<uint64_t>(fileSize, 65536 + 22);
    std::vector<uint8_t> t(tail);
    if (!seekFile(f.get(), fileSize - tail) || std::fread(t.data(), 1, tail, f.get()) != tail) {
        error = tr("読み込みエラー");
        return false;
    }
    long eocd = -1;
    for (long i = static_cast<long>(tail) - 22; i >= 0; --i)
        if (rd32(&t[i]) == 0x06054b50) { eocd = i; break; }
    if (eocd < 0) { error = tr("AstroStudio 形式（ZIP）ではありません"); return false; }
    const uint32_t count = rd16(&t[eocd + 10]);
    const uint32_t cdSize = rd32(&t[eocd + 12]), cdOffset = rd32(&t[eocd + 16]);
    if (uint64_t(cdOffset) + cdSize > fileSize) { error = tr("ファイルが壊れています"); return false; }
    std::vector<uint8_t> cd(cdSize);
    if (!seekFile(f.get(), cdOffset) || std::fread(cd.data(), 1, cdSize, f.get()) != cdSize) {
        error = tr("読み込みエラー");
        return false;
    }
    size_t p = 0;
    for (uint32_t k = 0; k < count; ++k) {
        if (p + 46 > cd.size() || rd32(&cd[p]) != 0x02014b50) { error = tr("ファイルが壊れています"); return false; }
        ZipEntry e;
        e.method = static_cast<int>(rd16(&cd[p + 10]));
        e.crc = rd32(&cd[p + 16]);
        e.size = rd32(&cd[p + 24]);
        const uint32_t nameLen = rd16(&cd[p + 28]), extraLen = rd16(&cd[p + 30]), commentLen = rd16(&cd[p + 32]);
        const uint32_t local = rd32(&cd[p + 42]);
        if (p + 46 + nameLen > cd.size()) { error = tr("ファイルが壊れています"); return false; }
        e.name.assign(reinterpret_cast<const char*>(&cd[p + 46]), nameLen);
        p += 46 + nameLen + extraLen + commentLen;
        uint8_t lh[30];
        if (!seekFile(f.get(), local) || std::fread(lh, 1, 30, f.get()) != 30 || rd32(lh) != 0x04034b50) {
            error = tr("ファイルが壊れています");
            return false;
        }
        e.dataOffset = uint64_t(local) + 30 + rd16(lh + 26) + rd16(lh + 28);
        if (e.dataOffset + e.size > fileSize) { error = tr("ファイルが壊れています"); return false; }
        out.push_back(e);
    }
    return true;
}

bool readZipEntry(const std::string& path, const ZipEntry& e, std::vector<uint8_t>& out, std::string& error) {
    if (e.method != 0) { error = tr("圧縮された項目には対応していません: ") + e.name; return false; }
    FilePtr f(openFile(path, "rb"), &std::fclose);
    if (!f) { error = tr("開けません: ") + path; return false; }
    out.resize(static_cast<size_t>(e.size));
    if (!seekFile(f.get(), e.dataOffset) || (e.size && std::fread(out.data(), 1, out.size(), f.get()) != out.size())) {
        error = tr("読み込みエラー");
        return false;
    }
    if (crc32Update(0, out.data(), out.size()) != e.crc) { error = tr("ファイルが壊れています（CRC）: ") + e.name; return false; }
    return true;
}

bool extractZipEntry(const std::string& path, const ZipEntry& e, const std::string& dest, std::string& error) {
    if (e.method != 0) { error = tr("圧縮された項目には対応していません: ") + e.name; return false; }
    FilePtr f(openFile(path, "rb"), &std::fclose);
    FilePtr o(openFile(dest, "wb"), &std::fclose);
    if (!f || !o) { error = tr("ファイルを開けません"); return false; }
    if (!seekFile(f.get(), e.dataOffset)) { error = tr("読み込みエラー"); return false; }
    std::vector<uint8_t> buf(1 << 20);
    uint64_t left = e.size;
    uint32_t crc = 0;
    while (left > 0) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(left, buf.size()));
        if (std::fread(buf.data(), 1, n, f.get()) != n) { error = tr("読み込みエラー"); return false; }
        crc = crc32Update(crc, buf.data(), n);
        if (std::fwrite(buf.data(), 1, n, o.get()) != n) { error = tr("書き込みエラー"); return false; }
        left -= n;
    }
    if (crc != e.crc) { error = tr("ファイルが壊れています（CRC）: ") + e.name; return false; }
    return true;
}

bool writeDocument(const std::string& path, const std::string& json, const Image& original,
                   const std::vector<uint8_t>& previewJpeg, std::string& error, const std::vector<DocumentImage>& extra) {
    const std::string tmp = tempPathNear(path, ".fits");
    if (!writeFits(tmp, original, -32, error)) return false;
    std::vector<std::string> temps;
    std::error_code ec0;
    for (size_t k = 0; k < extra.size(); ++k) {
        const std::string t = tempPathNear(path, "." + std::to_string(k) + ".fits");
        if (!extra[k].image || !writeFits(t, *extra[k].image, -32, error)) {
            for (const auto& f : temps) std::filesystem::remove(u8path(f), ec0);
            std::filesystem::remove(u8path(tmp), ec0);
            if (error.empty()) error = tr("レイヤーの画像を保存できません");
            return false;
        }
        temps.push_back(t);
    }
    std::vector<ZipItem> items(2);
    items[0].name = "document.json";
    items[0].bytes.assign(json.begin(), json.end());
    items[1].name = "original.fits";
    items[1].sourcePath = tmp;
    for (size_t k = 0; k < extra.size(); ++k) {
        ZipItem it;
        it.name = extra[k].name;
        it.sourcePath = temps[k];
        items.push_back(std::move(it));
    }
    if (!previewJpeg.empty()) {
        ZipItem pv;
        pv.name = "preview.jpg";
        pv.bytes = previewJpeg;
        items.push_back(std::move(pv));
    }
    // write next to the destination first, then replace it (an existing file stays intact on errors)
    const std::string part = path + ".part";
    const bool ok = writeStoredZip(part, items, error);
    std::error_code ec;
    std::filesystem::remove(u8path(tmp), ec);
    for (const auto& f : temps) std::filesystem::remove(u8path(f), ec);
    if (!ok) {
        std::filesystem::remove(u8path(part), ec);
        return false;
    }
    std::filesystem::rename(u8path(part), u8path(path), ec);
    if (ec) {
        std::filesystem::remove(u8path(path), ec);
        std::filesystem::rename(u8path(part), u8path(path), ec);
        if (ec) { error = tr("保存できません: ") + path; return false; }
    }
    return true;
}

bool readDocument(const std::string& path, std::string& json, Image& original, std::string& error) {
    std::vector<ZipEntry> entries;
    if (!listZip(path, entries, error)) return false;
    const ZipEntry* doc = nullptr;
    const ZipEntry* img = nullptr;
    for (const auto& e : entries) {
        if (e.name == "document.json") doc = &e;
        if (e.name == "original.fits") img = &e;
    }
    if (!doc || !img) { error = tr("AstroStudio 形式のファイルではありません（document.json / original.fits がありません）"); return false; }
    std::vector<uint8_t> bytes;
    if (!readZipEntry(path, *doc, bytes, error)) return false;
    json.assign(bytes.begin(), bytes.end());
    const std::string tmp = tempPathNear(path, ".fits");
    bool ok = extractZipEntry(path, *img, tmp, error) && readFits(tmp, original, error);
    std::error_code ec;
    std::filesystem::remove(u8path(tmp), ec);
    return ok;
}

bool readDocumentImage(const std::string& path, const std::string& name, Image& out, std::string& error) {
    std::vector<ZipEntry> entries;
    if (!listZip(path, entries, error)) return false;
    for (const auto& e : entries) {
        if (e.name != name) continue;
        const std::string tmp = tempPathNear(path, ".layer.fits");
        const bool ok = extractZipEntry(path, e, tmp, error) && readFits(tmp, out, error);
        std::error_code ec;
        std::filesystem::remove(u8path(tmp), ec);
        return ok;
    }
    error = tr("保存したファイルに画像「") + name + tr("」がありません");
    return false;
}

}  // namespace astro
