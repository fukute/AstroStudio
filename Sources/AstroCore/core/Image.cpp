#include "core/Image.hpp"

#include <algorithm>
#include <cctype>

namespace astro {

CFAPattern cfaFromColors(int c00, int c10, int c01, int c11) {
    for (int p = 1; p <= 4; ++p) {
        auto pat = static_cast<CFAPattern>(p);
        if (cfaColorAt(pat, 0, 0) == c00 && cfaColorAt(pat, 1, 0) == c10 &&
            cfaColorAt(pat, 0, 1) == c01 && cfaColorAt(pat, 1, 1) == c11)
            return pat;
    }
    return CFAPattern::None;
}

CFAPattern cfaShift(CFAPattern p, int dx, int dy) {
    if (p == CFAPattern::None) return p;
    auto c = [&](int x, int y) { return cfaColorAt(p, x + dx, y + dy); };
    // use (dx & 1) semantics also for negative offsets
    return cfaFromColors(c(0, 0), c(1, 0), c(0, 1), c(1, 1));
}

CFAPattern cfaFlipVertical(CFAPattern p, int height) {
    if (p == CFAPattern::None) return p;
    // new row y corresponds to old row (height-1-y)
    auto c = [&](int x, int y) { return cfaColorAt(p, x, height - 1 - y); };
    return cfaFromColors(c(0, 0), c(1, 0), c(0, 1), c(1, 1));
}

const char* cfaName(CFAPattern p) {
    switch (p) {
        case CFAPattern::RGGB: return "RGGB";
        case CFAPattern::BGGR: return "BGGR";
        case CFAPattern::GRBG: return "GRBG";
        case CFAPattern::GBRG: return "GBRG";
        default: return "NONE";
    }
}

CFAPattern cfaFromName(const std::string& name) {
    std::string s;
    for (char ch : name)
        if (!std::isspace(static_cast<unsigned char>(ch))) s += static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (s == "RGGB") return CFAPattern::RGGB;
    if (s == "BGGR") return CFAPattern::BGGR;
    if (s == "GRBG") return CFAPattern::GRBG;
    if (s == "GBRG") return CFAPattern::GBRG;
    return CFAPattern::None;
}

Image cropImage(const Image& img, int x, int y, int w, int h) {
    x = std::max(0, std::min(x, img.width));
    y = std::max(0, std::min(y, img.height));
    w = std::max(0, std::min(w, img.width - x));
    h = std::max(0, std::min(h, img.height - y));
    Image out(w, h, img.channels, img.cfa == CFAPattern::None ? CFAPattern::None : cfaShift(img.cfa, x, y));
    for (int c = 0; c < img.channels; ++c)
        for (int yy = 0; yy < h; ++yy) {
            const float* s = img.row(y + yy, c) + x;
            std::copy(s, s + w, out.row(yy, c));
        }
    out.meta = img.meta;
    return out;
}

bool subtractBlackLevel(Image& img) {
    float* bl = img.meta.blackLevel;
    if (bl[0] == 0.0f && bl[1] == 0.0f && bl[2] == 0.0f) return false;
    const int groups = img.groupCount();
    for (int c = 0; c < img.channels; ++c)
        for (int y = 0; y < img.height; ++y) {
            float* r = img.row(y, c);
            if (img.isCFA()) {
                const float b0 = bl[cfaColorAt(img.cfa, 0, y)], b1 = bl[cfaColorAt(img.cfa, 1, y)];
                for (int x = 0; x + 1 < img.width; x += 2) { r[x] -= b0; r[x + 1] -= b1; }
                if (img.width & 1) r[img.width - 1] -= b0;
            } else {
                const float b = bl[std::min(c, groups - 1)];
                for (int x = 0; x < img.width; ++x) r[x] -= b;
            }
        }
    const float mean = (bl[0] + bl[1] + bl[2]) / 3.0f;
    img.meta.whiteLevel = std::max(1e-6f, img.meta.whiteLevel - mean);
    for (int k = 0; k < 3; ++k) bl[k] = 0.0f;
    img.meta.history.push_back("black level subtracted");
    return true;
}

}  // namespace astro
