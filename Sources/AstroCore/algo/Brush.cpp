#include "algo/Brush.hpp"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace astro {

float smoothstepf(float a, float b, float x) {
    if (b <= a) return x >= b ? 1.0f : 0.0f;
    const float t = std::min(1.0f, std::max(0.0f, (x - a) / (b - a)));
    return t * t * (3 - 2 * t);
}

MaskFrame::MaskFrame(const Image& img) {
    const bool crop = img.meta.fullWidth > 0;
    W = crop ? img.meta.fullWidth : img.width;
    H = crop ? img.meta.fullHeight : img.height;
    ox = crop ? img.meta.originX : 0;
    oy = crop ? img.meta.originY : 0;
    S = std::min(W, H);
}

std::vector<BrushStroke> parseStrokes(const std::string& text) {
    std::vector<BrushStroke> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('|', pos);
        if (end == std::string::npos) end = text.size();
        const std::string item = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t colon = item.find(':');
        if (colon == std::string::npos || colon < 2) continue;
        BrushStroke s;
        s.erase = item[0] == '-';
        {
            std::string head = item.substr(1, colon - 1);
            for (char& ch : head) if (ch == ',') ch = ' ';
            std::istringstream hs(head);
            hs >> s.radius >> s.feather >> s.strength;
            if (!hs) { if (!(s.radius > 0)) continue; }
        }
        std::string body = item.substr(colon + 1);
        for (char& ch : body) if (ch == ';') ch = ' ';
        std::istringstream bs(body);
        double x, y;
        while (bs >> x >> y) s.pts.emplace_back(x, y);
        if (!s.pts.empty() && s.radius > 0) out.push_back(std::move(s));
    }
    return out;
}

// paints (or erases) one stroke into the mask m (pixels of img)
void paintStroke(float* m, const Image& img, const MaskFrame& f, const BrushStroke& s) {
    const double r = std::max(0.5, s.radius * f.S);
    const double inner = r * (1.0 - std::min(1.0, std::max(0.0, s.feather)));
    const float k = static_cast<float>(std::min(1.0, std::max(0.0, s.strength)));
    const int w = img.width, h = img.height;
    auto segment = [&](double ax, double ay, double bx, double by) {
        // frame pixels -> pixel coordinates of this image (pixel centres at +0.5)
        ax = ax * f.W - f.ox; ay = ay * f.H - f.oy;
        bx = bx * f.W - f.ox; by = by * f.H - f.oy;
        const int x0 = std::max(0, int(std::floor(std::min(ax, bx) - r - 1)));
        const int x1 = std::min(w - 1, int(std::ceil(std::max(ax, bx) + r + 1)));
        const int y0 = std::max(0, int(std::floor(std::min(ay, by) - r - 1)));
        const int y1 = std::min(h - 1, int(std::ceil(std::max(ay, by) + r + 1)));
        if (x0 > x1 || y0 > y1) return;
        const double dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                const double px = x + 0.5, py = y + 0.5;
                double t = len2 > 1e-12 ? ((px - ax) * dx + (py - ay) * dy) / len2 : 0.0;
                t = std::min(1.0, std::max(0.0, t));
                const double d = std::hypot(px - (ax + t * dx), py - (ay + t * dy));
                if (d >= r) continue;
                const float v = k * (1.0f - smoothstepf(static_cast<float>(inner), static_cast<float>(r), static_cast<float>(d)));
                float& t0 = m[size_t(y) * w + x];
                t0 = s.erase ? std::min(t0, 1.0f - v) : std::max(t0, v);
            }
    };
    if (s.pts.size() == 1) segment(s.pts[0].first, s.pts[0].second, s.pts[0].first, s.pts[0].second);
    for (size_t i = 1; i < s.pts.size(); ++i)
        segment(s.pts[i - 1].first, s.pts[i - 1].second, s.pts[i].first, s.pts[i].second);
}

std::vector<float> renderStrokes(const Image& img, const std::string& strokes) {
    std::vector<float> m(img.planeSize(), 0.0f);
    const MaskFrame f(img);
    for (const BrushStroke& s : parseStrokes(strokes)) paintStroke(m.data(), img, f, s);
    return m;
}

}  // namespace astro
