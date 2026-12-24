#include "io/TiffIO.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

#include "core/FileUtil.hpp"
#include "core/Parallel.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

void put16(std::vector<uint8_t>& b, uint16_t v) { b.push_back(v & 0xFF); b.push_back(v >> 8); }
void put32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back((v >> (8 * i)) & 0xFF); }

// ---- minimal sRGB ICC profile (v2.1, display class, matrix/TRC), big endian
void be32(std::vector<uint8_t>& b, uint32_t v) { for (int i = 3; i >= 0; --i) b.push_back((v >> (8 * i)) & 0xFF); }
void be16(std::vector<uint8_t>& b, uint16_t v) { b.push_back(v >> 8); b.push_back(v & 0xFF); }
void sig(std::vector<uint8_t>& b, const char* s4) { for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(s4[i])); }
void s15(std::vector<uint8_t>& b, double v) { be32(b, static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 65536.0)))); }
void pad4(std::vector<uint8_t>& b) { while (b.size() % 4) b.push_back(0); }

}  // namespace

std::vector<uint8_t> srgbIccProfile() {
    struct Tag { const char* sig; std::vector<uint8_t> data; };
    auto xyz = [](double x, double y, double z) {
        std::vector<uint8_t> d;
        sig(d, "XYZ ");
        be32(d, 0);
        s15(d, x); s15(d, y); s15(d, z);
        return d;
    };
    std::vector<uint8_t> desc;
    {
        const char text[] = "sRGB IEC61966-2.1";
        sig(desc, "desc");
        be32(desc, 0);
        be32(desc, sizeof(text));  // ASCII count including the terminating zero
        for (char c : text) desc.push_back(static_cast<uint8_t>(c));
        be32(desc, 0);             // unicode language
        be32(desc, 0);             // unicode count
        be16(desc, 0);             // scriptcode code
        desc.push_back(0);         // scriptcode count
        for (int i = 0; i < 67; ++i) desc.push_back(0);
    }
    std::vector<uint8_t> cprt;
    {
        const char text[] = "No copyright, use freely";
        sig(cprt, "text");
        be32(cprt, 0);
        for (char c : text) cprt.push_back(static_cast<uint8_t>(c));
    }
    std::vector<uint8_t> trc;  // sRGB transfer function (device value -> linear)
    {
        const int n = 1024;
        sig(trc, "curv");
        be32(trc, 0);
        be32(trc, n);
        for (int i = 0; i < n; ++i) {
            const double v = double(i) / (n - 1);
            const double l = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
            be16(trc, static_cast<uint16_t>(std::lround(l * 65535.0)));
        }
    }
    // sRGB primaries adapted to the D50 PCS (Bradford)
    const std::vector<Tag> tags = {
        {"desc", desc},
        {"cprt", cprt},
        {"wtpt", xyz(0.9642, 1.0, 0.8249)},
        {"rXYZ", xyz(0.4360747, 0.2225045, 0.0139322)},
        {"gXYZ", xyz(0.3850649, 0.7168786, 0.0971045)},
        {"bXYZ", xyz(0.1430804, 0.0606169, 0.7141733)},
        {"rTRC", trc},
    };
    // r/g/b TRC share one data block
    const int nEntries = static_cast<int>(tags.size()) + 2;
    std::vector<uint8_t> data;
    std::vector<uint32_t> offsets, sizes;
    const uint32_t base = 128 + 4 + 12 * static_cast<uint32_t>(nEntries);
    for (const Tag& t : tags) {
        offsets.push_back(base + static_cast<uint32_t>(data.size()));
        sizes.push_back(static_cast<uint32_t>(t.data.size()));
        data.insert(data.end(), t.data.begin(), t.data.end());
        pad4(data);
    }
    std::vector<uint8_t> p;
    const uint32_t total = base + static_cast<uint32_t>(data.size());
    be32(p, total);
    be32(p, 0);                      // preferred CMM
    be32(p, 0x02100000);             // version 2.1
    sig(p, "mntr");
    sig(p, "RGB ");
    sig(p, "XYZ ");
    for (uint16_t v : {2026, 1, 1, 0, 0, 0}) be16(p, v);  // date
    sig(p, "acsp");
    be32(p, 0);                      // platform
    be32(p, 0);                      // flags
    be32(p, 0);                      // manufacturer
    be32(p, 0);                      // model
    be32(p, 0); be32(p, 0);          // attributes
    be32(p, 0);                      // rendering intent: perceptual
    s15(p, 0.9642); s15(p, 1.0); s15(p, 0.8249);  // PCS illuminant D50
    be32(p, 0);                      // creator
    while (p.size() < 128) p.push_back(0);
    be32(p, static_cast<uint32_t>(nEntries));
    for (size_t i = 0; i < tags.size(); ++i) {
        sig(p, tags[i].sig);
        be32(p, offsets[i]);
        be32(p, sizes[i]);
    }
    const size_t trcIndex = tags.size() - 1;
    for (const char* s4 : {"gTRC", "bTRC"}) {
        sig(p, s4);
        be32(p, offsets[trcIndex]);
        be32(p, sizes[trcIndex]);
    }
    p.insert(p.end(), data.begin(), data.end());
    return p;
}

bool writeTiff(const std::string& path, const Image& img, int bits, const StretchParams* stretch, std::string& error,
               const CameraLook* look) {
    if (img.empty()) { error = tr("画像が空です"); return false; }
    if (bits != 8 && bits != 16 && bits != 32) { error = tr("未対応のビット深度"); return false; }
    const bool isFloat = bits == 32;  // 32 bit: IEEE float, values as they are (full scale = 1)
    const int spp = img.channels >= 3 ? 3 : 1;
    const uint32_t W = static_cast<uint32_t>(img.width), H = static_cast<uint32_t>(img.height);
    const uint64_t dataBytes = uint64_t(W) * H * spp * (bits / 8);
    if (dataBytes > 0xFFFFFFF0ull) { error = tr("画像が大きすぎます（4GB超）"); return false; }

    // ---- pixel data (interleaved), made and written a block of rows at a time (not the whole picture again in
    // memory: 36 MP in 16 bit RGB is 200 MB)
    const double maxv = bits == 16 ? 65535.0 : 255.0;
    const size_t rowBytes = size_t(W) * spp * (bits / 8);
    auto fillRows = [&](std::vector<uint8_t>& data, int y0, int rows) {
        parallelFor(y0, y0 + rows, [&](int y) {
            for (uint32_t x = 0; x < W; ++x) {
                float cam[3] = {0, 0, 0};
                if (look) {
                    if (img.channels >= 3) {
                        for (int c = 0; c < 3; ++c) cam[c] = look->sample(c, img.at(static_cast<int>(x), y, c));
                        look->mix(cam);
                    } else {
                        const int g = img.isCFA() ? cfaColorAt(img.cfa, static_cast<int>(x), y) : 0;
                        cam[0] = look->sample(g, img.at(static_cast<int>(x), y));
                    }
                }
                for (int c = 0; c < spp; ++c) {
                    double v = img.at(static_cast<int>(x), y, img.channels >= 3 ? c : 0);
                    if (look) v = CameraLook::tone(cam[c]);
                    else if (stretch) v = stretch->apply(c, v);
                    const size_t k = size_t(y - y0) * rowBytes + (size_t(x) * spp + c) * (bits / 8);
                    if (isFloat) {
                        const float fv = std::isfinite(v) ? static_cast<float>(v) : 0.0f;
                        uint32_t u;
                        std::memcpy(&u, &fv, 4);
                        for (int b = 0; b < 4; ++b) data[k + b] = (u >> (8 * b)) & 0xFF;
                        continue;
                    }
                    v = std::isfinite(v) ? std::min(1.0, std::max(0.0, v)) : 0.0;
                    const uint32_t q = static_cast<uint32_t>(std::lround(v * maxv));
                    if (bits == 16) { data[k] = q & 0xFF; data[k + 1] = (q >> 8) & 0xFF; }
                    else data[k] = static_cast<uint8_t>(q);
                }
            }
        }, 4);
    };

    // ---- header + IFD
    struct Entry { uint16_t tag, type; uint32_t count, value; };
    // RGB: embedded sRGB profile, so that other apps show the same colors as AstroStudio
    const std::vector<uint8_t> icc = spp > 1 ? srgbIccProfile() : std::vector<uint8_t>();
    const uint32_t ifdOffset = 8;
    const uint16_t nEntries = static_cast<uint16_t>((icc.empty() ? 12 : 13) + (isFloat ? 1 : 0));
    const uint32_t ifdSize = 2 + nEntries * 12 + 4;
    uint32_t extra = ifdOffset + ifdSize;  // out-of-line values follow the IFD
    const uint32_t bpsOffset = extra; extra += spp > 1 ? 6 : 0;
    const uint32_t sfOffset = extra; extra += (isFloat && spp > 1) ? 6 : 0;
    if (extra & 1) ++extra;
    const uint32_t xresOffset = extra; extra += 8;
    const uint32_t yresOffset = extra; extra += 8;
    const char software[] = "AstroStudio";
    const uint32_t swOffset = extra; extra += sizeof(software);
    if (extra & 1) ++extra;
    const uint32_t iccOffset = extra; extra += static_cast<uint32_t>(icc.size());
    if (extra & 1) ++extra;
    const uint32_t dataOffset = extra;

    const uint32_t bpsValue = spp > 1 ? bpsOffset : static_cast<uint32_t>(bits);
    std::vector<Entry> entries = {
        {256, 4, 1, W},                                   // ImageWidth
        {257, 4, 1, H},                                   // ImageLength
        {258, 3, static_cast<uint32_t>(spp), bpsValue},   // BitsPerSample
        {259, 3, 1, 1},                                   // Compression: none
        {262, 3, 1, spp > 1 ? 2u : 1u},                   // Photometric: RGB / BlackIsZero
        {273, 4, 1, dataOffset},                          // StripOffsets
        {277, 3, 1, static_cast<uint32_t>(spp)},          // SamplesPerPixel
        {278, 4, 1, H},                                   // RowsPerStrip
        {279, 4, 1, static_cast<uint32_t>(dataBytes)},    // StripByteCounts
        {282, 5, 1, xresOffset},                          // XResolution
        {283, 5, 1, yresOffset},                          // YResolution
        {305, 2, sizeof(software), swOffset},             // Software
    };
    if (isFloat) entries.push_back({339, 3, static_cast<uint32_t>(spp), spp > 1 ? sfOffset : 3u});  // SampleFormat: float
    if (!icc.empty()) entries.push_back({34675, 7, static_cast<uint32_t>(icc.size()), iccOffset});  // ICC profile
    std::vector<uint8_t> hdr = {'I', 'I', 42, 0};
    put32(hdr, ifdOffset);
    put16(hdr, nEntries);
    for (const Entry& e : entries) {
        put16(hdr, e.tag);
        put16(hdr, e.type);
        put32(hdr, e.count);
        if (e.type == 3 && e.count == 1) { put16(hdr, static_cast<uint16_t>(e.value)); put16(hdr, 0); }
        else put32(hdr, e.value);
    }
    put32(hdr, 0);  // no next IFD
    if (spp > 1) for (int i = 0; i < 3; ++i) put16(hdr, static_cast<uint16_t>(bits));
    if (isFloat && spp > 1) for (int i = 0; i < 3; ++i) put16(hdr, 3);
    while (hdr.size() < xresOffset) hdr.push_back(0);
    put32(hdr, 72); put32(hdr, 1);
    put32(hdr, 72); put32(hdr, 1);
    for (char ch : software) hdr.push_back(static_cast<uint8_t>(ch));
    while (hdr.size() < iccOffset) hdr.push_back(0);
    hdr.insert(hdr.end(), icc.begin(), icc.end());
    while (hdr.size() < dataOffset) hdr.push_back(0);
    // ResolutionUnit (296) is optional (default: inch)

    std::unique_ptr<FILE, int (*)(FILE*)> f(openFile(path, "wb"), &std::fclose);
    if (!f) { error = tr("書き込めません: ") + path; return false; }
    if (std::fwrite(hdr.data(), 1, hdr.size(), f.get()) != hdr.size()) {
        error = tr("書き込みエラー: ") + path;
        return false;
    }
    const int block = std::max(1, static_cast<int>((size_t(8) << 20) / std::max<size_t>(1, rowBytes)));
    std::vector<uint8_t> data;
    for (int y0 = 0; y0 < static_cast<int>(H); y0 += block) {
        const int rows = std::min(block, static_cast<int>(H) - y0);
        data.resize(size_t(rows) * rowBytes);
        fillRows(data, y0, rows);
        if (std::fwrite(data.data(), 1, data.size(), f.get()) != data.size()) {
            error = tr("書き込みエラー: ") + path;
            return false;
        }
    }
    return true;
}

}  // namespace astro
