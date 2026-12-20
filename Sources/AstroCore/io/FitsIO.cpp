#include "io/FitsIO.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#include "core/FileUtil.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

constexpr size_t kBlock = 2880;
constexpr size_t kCard = 80;

struct FileCloser {
    void operator()(FILE* f) const { if (f) std::fclose(f); }
};
using FilePtr = std::unique_ptr<FILE, FileCloser>;

std::string trim(const std::string& s) {
    size_t b = s.find_first_not_of(' ');
    if (b == std::string::npos) return std::string();
    size_t e = s.find_last_not_of(' ');
    return s.substr(b, e - b + 1);
}

struct HeaderCards {
    std::map<std::string, std::string> values;  // key -> value text (strings unquoted)
    size_t headerBytes = 0;

    bool has(const std::string& k) const { return values.count(k) != 0; }
    std::string str(const std::string& k, const std::string& def = std::string()) const {
        auto it = values.find(k);
        return it == values.end() ? def : it->second;
    }
    double num(const std::string& k, double def) const {
        auto it = values.find(k);
        if (it == values.end() || it->second.empty()) return def;
        char* end = nullptr;
        std::string t = it->second;
        std::replace(t.begin(), t.end(), 'D', 'E');  // Fortran exponent
        double v = std::strtod(t.c_str(), &end);
        return end == t.c_str() ? def : v;
    }
};

void parseCard(const char* card, HeaderCards& h) {
    std::string key = trim(std::string(card, 8));
    if (key.empty() || key == "COMMENT" || key == "HISTORY") return;
    if (card[8] != '=') return;
    std::string rest(card + 9, kCard - 9);
    size_t i = rest.find_first_not_of(' ');
    if (i == std::string::npos) { h.values[key] = std::string(); return; }
    if (rest[i] == '\'') {
        std::string v;
        for (size_t j = i + 1; j < rest.size(); ++j) {
            if (rest[j] == '\'') {
                if (j + 1 < rest.size() && rest[j + 1] == '\'') { v += '\''; ++j; continue; }
                break;
            }
            v += rest[j];
        }
        h.values[key] = trim(v);
    } else {
        size_t slash = rest.find('/', i);
        h.values[key] = trim(rest.substr(i, slash == std::string::npos ? std::string::npos : slash - i));
    }
}

bool readHeaderCards(FILE* f, HeaderCards& h, std::string& error) {
    char block[kBlock];
    bool first = true;
    for (;;) {
        if (std::fread(block, 1, kBlock, f) != kBlock) {
            error = tr("FITSヘッダーが不完全です");
            return false;
        }
        h.headerBytes += kBlock;
        if (first) {
            if (std::strncmp(block, "SIMPLE  ", 8) != 0) {
                error = tr("FITSファイルではありません (SIMPLE がありません)");
                return false;
            }
            first = false;
        }
        for (size_t c = 0; c < kBlock / kCard; ++c) {
            const char* card = block + c * kCard;
            if (std::strncmp(card, "END", 3) == 0 && (card[3] == ' ' || card[3] == 0)) return true;
            parseCard(card, h);
        }
        if (h.headerBytes > 2880 * 1000) {
            error = tr("FITSヘッダーに END がありません");
            return false;
        }
    }
}

void fillHeader(const HeaderCards& h, ImageHeader& out) {
    int naxis = static_cast<int>(h.num("NAXIS", 0));
    out.width = static_cast<int>(h.num("NAXIS1", 0));
    out.height = naxis >= 2 ? static_cast<int>(h.num("NAXIS2", 0)) : 1;
    out.channels = naxis >= 3 ? static_cast<int>(h.num("NAXIS3", 1)) : 1;

    ImageMeta& m = out.meta;
    m.sourceFormat = "FITS";
    m.exposure = h.num("EXPTIME", h.num("EXPOSURE", 0.0));
    m.iso = h.num("ISOSPEED", h.num("ISO", 0.0));
    m.gain = h.num("GAIN", NAN);
    m.temperature = h.num("CCD-TEMP", h.num("SENSTEMP", h.num("TEMPERAT", NAN)));
    m.dateObs = h.str("DATE-OBS");
    m.camera = h.str("INSTRUME");
    m.filter = h.str("FILTER");
    m.imageType = h.str("IMAGETYP", h.str("FRAME"));
    m.rowOrder = h.str("ROWORDER");
    m.stackCount = static_cast<int>(h.num("STACKCNT", 1));
    m.displayReferred = h.num("STRETCHD", 0) != 0;
    // camera white balance / color matrix written by AstroStudio (from the RAW metadata)
    if (h.has("CAMWB_R")) {
        m.camMul[0] = static_cast<float>(h.num("CAMWB_R", 1));
        m.camMul[1] = static_cast<float>(h.num("CAMWB_G", 1));
        m.camMul[2] = static_cast<float>(h.num("CAMWB_B", 1));
    }
    // RAW still containing the sensor's black level (an AstroStudio file of a RAW opened as it is)
    if (h.has("BLKLEVR")) {
        m.blackLevel[0] = static_cast<float>(h.num("BLKLEVR", 0));
        m.blackLevel[1] = static_cast<float>(h.num("BLKLEVG", 0));
        m.blackLevel[2] = static_cast<float>(h.num("BLKLEVB", 0));
    }
    m.whiteLevel = static_cast<float>(h.num("WHTLEVEL", 1.0));
    if (h.has("CCM11")) {
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                m.rgbCam[r][c] = static_cast<float>(h.num("CCM" + std::to_string(r + 1) + std::to_string(c + 1), r == c));
        m.hasColorMatrix = true;
    }

    std::string bayer = h.str("BAYERPAT", h.str("COLORTYP"));
    CFAPattern p = cfaFromName(bayer);
    if (p != CFAPattern::None && out.channels == 1) {
        int xo = static_cast<int>(h.num("XBAYROFF", h.num("BAYOFFX", 0)));
        int yo = static_cast<int>(h.num("YBAYROFF", h.num("BAYOFFY", 0)));
        p = cfaShift(p, xo, yo);
        out.cfa = p;
    }
}

inline uint16_t be16(const unsigned char* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
inline uint32_t be32(const unsigned char* p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}
inline uint64_t be64(const unsigned char* p) { return (uint64_t(be32(p)) << 32) | be32(p + 4); }

// ---------------- writer helpers ----------------
std::string padCard(std::string s) {
    if (s.size() > kCard) s.resize(kCard);
    s.append(kCard - s.size(), ' ');
    return s;
}
std::string keyField(const std::string& key) {
    std::string k = key.substr(0, 8);
    k.append(8 - k.size(), ' ');
    return k + "= ";
}
std::string cardValue(const std::string& key, const std::string& value, const std::string& comment) {
    std::string v = value;
    if (v.size() < 20) v = std::string(20 - v.size(), ' ') + v;
    std::string s = keyField(key) + v;
    if (!comment.empty()) s += " / " + comment;
    return padCard(s);
}
std::string cardLogical(const std::string& key, bool b, const std::string& c = "") { return cardValue(key, b ? "T" : "F", c); }
std::string cardInt(const std::string& key, long long v, const std::string& c = "") { return cardValue(key, std::to_string(v), c); }
std::string cardFloat(const std::string& key, double v, const std::string& c = "") {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.10G", v);
    std::string s = buf;
    if (s.find('.') == std::string::npos && s.find('E') == std::string::npos) s += ".";
    return cardValue(key, s, c);
}
std::string cardString(const std::string& key, const std::string& value, const std::string& c = "") {
    std::string q;
    for (char ch : value) {
        if (static_cast<unsigned char>(ch) < 32 || static_cast<unsigned char>(ch) > 126) ch = '_';  // FITS = ASCII only
        q += ch;
        if (ch == '\'') q += '\'';
    }
    if (q.size() > 68) q.resize(68);
    while (q.size() < 8) q += ' ';
    std::string s = keyField(key) + "'" + q + "'";
    if (!c.empty() && s.size() + 3 + c.size() <= kCard) s += " / " + c;
    return padCard(s);
}
std::string cardText(const std::string& key, const std::string& text) {
    std::string k = key.substr(0, 8);
    k.append(8 - k.size(), ' ');
    std::string t;
    for (char ch : text) t += (static_cast<unsigned char>(ch) < 32 || static_cast<unsigned char>(ch) > 126) ? '_' : ch;
    return padCard(k + t.substr(0, 72));
}

}  // namespace

bool readFitsHeader(const std::string& path, ImageHeader& out, std::string& error) {
    FilePtr f(openFile(path, "rb"));
    if (!f) { error = tr("ファイルを開けません: ") + path; return false; }
    HeaderCards h;
    if (!readHeaderCards(f.get(), h, error)) return false;
    fillHeader(h, out);
    out.meta.sourcePath = path;
    if (out.width <= 0 || out.height <= 0) { error = tr("FITSに画像データがありません"); return false; }
    return true;
}

bool readFits(const std::string& path, Image& out, std::string& error) {
    FilePtr f(openFile(path, "rb"));
    if (!f) { error = tr("ファイルを開けません: ") + path; return false; }
    HeaderCards h;
    if (!readHeaderCards(f.get(), h, error)) return false;

    ImageHeader hdr;
    fillHeader(h, hdr);
    const int bitpix = static_cast<int>(h.num("BITPIX", 0));
    if (hdr.width <= 0 || hdr.height <= 0) { error = tr("FITSに画像データがありません"); return false; }
    if (hdr.channels != 1 && hdr.channels != 3) {
        error = tr("未対応のチャンネル数です (NAXIS3=") + std::to_string(hdr.channels) + ")";
        return false;
    }
    const int bytesPer = std::abs(bitpix) / 8;
    if (!(bitpix == 8 || bitpix == 16 || bitpix == 32 || bitpix == 64 || bitpix == -32 || bitpix == -64)) {
        error = tr("未対応の BITPIX です: ") + std::to_string(bitpix);
        return false;
    }
    const double bzero = h.num("BZERO", 0.0);
    const double bscale = h.num("BSCALE", 1.0);

    const size_t count = static_cast<size_t>(hdr.width) * hdr.height * hdr.channels;
    std::vector<unsigned char> raw(count * bytesPer);
    if (std::fread(raw.data(), 1, raw.size(), f.get()) != raw.size()) {
        error = tr("FITSの画像データが不完全です");
        return false;
    }

    out.resize(hdr.width, hdr.height, hdr.channels, hdr.cfa);
    out.meta = hdr.meta;
    out.meta.sourcePath = path;
    float* dst = out.data.data();

    double maxPhys = -1e300;
    for (size_t i = 0; i < count; ++i) {
        const unsigned char* p = raw.data() + i * bytesPer;
        double v = 0;
        switch (bitpix) {
            case 8: v = p[0]; break;
            case 16: v = static_cast<int16_t>(be16(p)); break;
            case 32: v = static_cast<int32_t>(be32(p)); break;
            case 64: v = static_cast<double>(static_cast<int64_t>(be64(p))); break;
            case -32: { uint32_t u = be32(p); float fv; std::memcpy(&fv, &u, 4); v = fv; break; }
            case -64: { uint64_t u = be64(p); double dv; std::memcpy(&dv, &u, 8); v = dv; break; }
        }
        if (!std::isfinite(v)) {  // no data (float files: e.g. the border of an aligned image) stays no data
            dst[i] = bitpix < 0 ? NAN : 0.0f;
            continue;
        }
        v = v * bscale + bzero;
        if (v > maxPhys) maxPhys = v;
        dst[i] = static_cast<float>(v);
    }

    // Normalize to [0..1] of a 16 bit ADC
    double scale = 1.0;
    if (bitpix == 8) scale = 1.0 / 255.0;
    else if (bitpix == 16) scale = 1.0 / 65535.0;
    else if (bitpix == 32 || bitpix == 64) scale = maxPhys <= 65535.0 * 1.01 ? 1.0 / 65535.0 : 1.0 / 4294967295.0;
    else if (maxPhys > 2.0) {  // float data stored as ADU
        scale = 1.0 / 65535.0;
        out.meta.history.push_back("float data scaled by 1/65535 (ADU)");
    }
    if (scale != 1.0)
        for (auto& v : out.data) v = static_cast<float>(v * scale);
    if (!h.has("WHTLEVEL")) out.meta.whiteLevel = 1.0f;
    return true;
}

bool writeFits(const std::string& path, const Image& img, int bitpix, std::string& error) {
    if (bitpix != -32 && bitpix != -64 && bitpix != 8 && bitpix != 16 && bitpix != 32) {
        error = tr("未対応の出力 BITPIX");
        return false;
    }
    if (img.empty()) { error = tr("画像が空です"); return false; }
    FilePtr f(openFile(path, "wb"));
    if (!f) { error = tr("書き込めません: ") + path; return false; }

    std::vector<std::string> cards;
    cards.push_back(cardLogical("SIMPLE", true, "conforms to FITS standard"));
    cards.push_back(cardInt("BITPIX", bitpix));
    cards.push_back(cardInt("NAXIS", img.channels > 1 ? 3 : 2));
    cards.push_back(cardInt("NAXIS1", img.width));
    cards.push_back(cardInt("NAXIS2", img.height));
    if (img.channels > 1) cards.push_back(cardInt("NAXIS3", img.channels));
    if (bitpix == 16 || bitpix == 32) {
        // unsigned integers: full scale (1.0) = 65535 / 4294967295
        cards.push_back(cardFloat("BZERO", bitpix == 16 ? 32768.0 : 2147483648.0));
        cards.push_back(cardFloat("BSCALE", 1.0));
    }
    const ImageMeta& m = img.meta;
    if (img.isCFA()) {
        cards.push_back(cardString("BAYERPAT", cfaName(img.cfa), "Bayer pattern of first pixel row"));
        cards.push_back(cardInt("XBAYROFF", 0));
        cards.push_back(cardInt("YBAYROFF", 0));
    }
    if (!m.rowOrder.empty()) cards.push_back(cardString("ROWORDER", m.rowOrder));
    if (m.exposure > 0) cards.push_back(cardFloat("EXPTIME", m.exposure, "[s] exposure time"));
    if (m.iso > 0) cards.push_back(cardFloat("ISOSPEED", m.iso));
    if (std::isfinite(m.gain)) cards.push_back(cardFloat("GAIN", m.gain));
    if (std::isfinite(m.temperature)) cards.push_back(cardFloat("CCD-TEMP", m.temperature, "[C] sensor temperature"));
    if (!m.dateObs.empty()) cards.push_back(cardString("DATE-OBS", m.dateObs));
    if (!m.camera.empty()) cards.push_back(cardString("INSTRUME", m.camera));
    if (!m.filter.empty()) cards.push_back(cardString("FILTER", m.filter));
    if (!m.imageType.empty()) cards.push_back(cardString("IMAGETYP", m.imageType));
    if (m.stackCount > 1) cards.push_back(cardInt("STACKCNT", m.stackCount, "number of stacked frames"));
    for (const auto& kv : m.fitsCards) {
        if (kv.first.empty() || kv.first.size() > 8) continue;
        char* end = nullptr;
        const double v = std::strtod(kv.second.c_str(), &end);
        if (!kv.second.empty() && end && *end == 0) cards.push_back(cardFloat(kv.first, v));
        else cards.push_back(cardString(kv.first, kv.second));
    }
    if (m.displayReferred) cards.push_back(cardInt("STRETCHD", 1, "values are stretched (non-linear) for display"));
    if (m.camMul[0] != 1.0f || m.camMul[1] != 1.0f || m.camMul[2] != 1.0f) {
        cards.push_back(cardFloat("CAMWB_R", m.camMul[0], "camera white balance (as shot)"));
        cards.push_back(cardFloat("CAMWB_G", m.camMul[1]));
        cards.push_back(cardFloat("CAMWB_B", m.camMul[2]));
    }
    if (m.blackLevel[0] != 0.0f || m.blackLevel[1] != 0.0f || m.blackLevel[2] != 0.0f) {
        cards.push_back(cardFloat("BLKLEVR", m.blackLevel[0], "RAW black level still in the data (1 = full scale)"));
        cards.push_back(cardFloat("BLKLEVG", m.blackLevel[1]));
        cards.push_back(cardFloat("BLKLEVB", m.blackLevel[2]));
    }
    if (m.whiteLevel != 1.0f) cards.push_back(cardFloat("WHTLEVEL", m.whiteLevel, "saturation level (1 = full scale)"));
    if (m.hasColorMatrix)
        for (int r = 0; r < 3; ++r)
            for (int c = 0; c < 3; ++c)
                cards.push_back(cardFloat("CCM" + std::to_string(r + 1) + std::to_string(c + 1), m.rgbCam[r][c],
                                          r == 0 && c == 0 ? "camera RGB -> sRGB (linear)" : ""));
    cards.push_back(cardString("CREATOR", "AstroStudio"));
    for (const auto& hline : m.history) cards.push_back(cardText("HISTORY", hline));
    cards.push_back(padCard("END"));

    std::string header;
    for (auto& c : cards) header += c;
    header.append((kBlock - header.size() % kBlock) % kBlock, ' ');
    if (std::fwrite(header.data(), 1, header.size(), f.get()) != header.size()) { error = tr("書き込みエラー"); return false; }

    // the data a block at a time (not the whole picture again in memory: 36 MP RGB in 32 bit is 415 MB)
    const size_t count = img.data.size();
    const size_t bytesPer = static_cast<size_t>(std::abs(bitpix) / 8);
    const size_t blockValues = (size_t(8) << 20) / bytesPer;
    std::vector<unsigned char> buf(std::min(count, blockValues) * bytesPer);
    for (size_t i0 = 0; i0 < count; i0 += blockValues) {
        const size_t n = std::min(blockValues, count - i0);
        for (size_t i = i0; i < i0 + n; ++i) {
            unsigned char* p = buf.data() + (i - i0) * bytesPer;
            const double raw = static_cast<double>(img.data[i]);
            if (bitpix == -32) {
                float v = img.data[i];
                uint32_t u;
                std::memcpy(&u, &v, 4);
                p[0] = (u >> 24) & 0xFF; p[1] = (u >> 16) & 0xFF; p[2] = (u >> 8) & 0xFF; p[3] = u & 0xFF;
            } else if (bitpix == -64) {
                uint64_t u;
                std::memcpy(&u, &raw, 8);
                for (int b = 0; b < 8; ++b) p[b] = (u >> (56 - 8 * b)) & 0xFF;
            } else {
                const double v = std::isfinite(raw) ? std::min(1.0, std::max(0.0, raw)) : 0.0;
                if (bitpix == 8) {
                    p[0] = static_cast<unsigned char>(std::lround(v * 255.0));
                } else if (bitpix == 16) {
                    int s = static_cast<int>(std::lround(v * 65535.0)) - 32768;
                    uint16_t u = static_cast<uint16_t>(static_cast<int16_t>(s));
                    p[0] = (u >> 8) & 0xFF; p[1] = u & 0xFF;
                } else {
                    const long long q = std::llround(v * 4294967295.0) - 2147483648LL;
                    const uint32_t u = static_cast<uint32_t>(static_cast<int32_t>(q));
                    p[0] = (u >> 24) & 0xFF; p[1] = (u >> 16) & 0xFF; p[2] = (u >> 8) & 0xFF; p[3] = u & 0xFF;
                }
            }
        }
        if (std::fwrite(buf.data(), 1, n * bytesPer, f.get()) != n * bytesPer) { error = tr("書き込みエラー"); return false; }
    }
    const size_t pad = (kBlock - (count * bytesPer) % kBlock) % kBlock;
    const std::vector<unsigned char> zeros(pad, 0);
    if (pad && std::fwrite(zeros.data(), 1, pad, f.get()) != pad) { error = tr("書き込みエラー"); return false; }
    return true;
}

}  // namespace astro
