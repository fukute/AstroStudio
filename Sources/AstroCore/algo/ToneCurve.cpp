#include "algo/ToneCurve.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <locale>
#include <sstream>

#include "core/Parallel.hpp"

namespace astro {

ToneCurve::ToneCurve() {
    pts_ = {{0.0, 0.0}, {1.0, 1.0}};
    build();
}

ToneCurve ToneCurve::parse(const std::string& text) {
    ToneCurve c;
    std::vector<std::pair<double, double>> p;
    std::string item;
    std::istringstream all(text);
    while (std::getline(all, item, ';')) {
        std::istringstream is(item);
        is.imbue(std::locale::classic());
        double x, y;
        char comma;
        if (is >> x >> comma >> y && comma == ',')
            p.emplace_back(std::min(1.0, std::max(0.0, x)), std::min(1.0, std::max(0.0, y)));
    }
    std::sort(p.begin(), p.end());
    // remove points with (almost) identical x
    std::vector<std::pair<double, double>> q;
    for (const auto& a : p)
        if (q.empty() || a.first - q.back().first > 1e-4) q.push_back(a);
        else q.back() = a;
    if (q.size() >= 2) {
        c.pts_ = q;
        c.build();
    }
    return c;
}

std::string ToneCurve::toString() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os.precision(5);
    for (size_t i = 0; i < pts_.size(); ++i) {
        if (i) os << ';';
        os << pts_[i].first << ',' << pts_[i].second;
    }
    return os.str();
}

bool ToneCurve::isIdentity() const {
    for (const auto& p : pts_)
        if (std::fabs(p.first - p.second) > 1e-6) return false;
    return pts_.front().first <= 1e-6 && pts_.back().first >= 1 - 1e-6;
}

void ToneCurve::build() {
    const size_t n = pts_.size();
    std::vector<double> d(n - 1);
    for (size_t i = 0; i + 1 < n; ++i)
        d[i] = (pts_[i + 1].second - pts_[i].second) / (pts_[i + 1].first - pts_[i].first);
    m_.assign(n, 0.0);
    m_[0] = d[0];
    m_[n - 1] = d[n - 2];
    for (size_t i = 1; i + 1 < n; ++i) m_[i] = (d[i - 1] * d[i] <= 0) ? 0.0 : (d[i - 1] + d[i]) / 2;
    // Fritsch-Carlson monotonicity constraint
    for (size_t i = 0; i + 1 < n; ++i) {
        if (d[i] == 0) { m_[i] = m_[i + 1] = 0; continue; }
        const double a = m_[i] / d[i], b = m_[i + 1] / d[i];
        const double s = a * a + b * b;
        if (s > 9) {
            const double t = 3 / std::sqrt(s);
            m_[i] = t * a * d[i];
            m_[i + 1] = t * b * d[i];
        }
    }
    table_.resize(4097);
    for (size_t k = 0; k < table_.size(); ++k) table_[k] = static_cast<float>(eval(k / 4096.0));
}

double ToneCurve::eval(double x) const {
    if (x <= pts_.front().first) return pts_.front().second;
    if (x >= pts_.back().first) return pts_.back().second;
    size_t i = 0;
    while (i + 2 < pts_.size() && x > pts_[i + 1].first) ++i;
    const double h = pts_[i + 1].first - pts_[i].first;
    const double t = (x - pts_[i].first) / h;
    const double t2 = t * t, t3 = t2 * t;
    const double y = (2 * t3 - 3 * t2 + 1) * pts_[i].second + (t3 - 2 * t2 + t) * h * m_[i] +
                     (-2 * t3 + 3 * t2) * pts_[i + 1].second + (t3 - t2) * h * m_[i + 1];
    return std::min(1.0, std::max(0.0, y));
}

float ToneCurve::lut(float x) const {
    if (!(x > 0.0f)) return table_.front();
    if (x >= 1.0f) return table_.back();
    const float f = x * 4096.0f;
    const int i = static_cast<int>(f);
    const float t = f - i;
    return table_[i] + (table_[i + 1] - table_[i]) * t;
}

Image downscaleForPreview(const Image& img, int maxDim) {
    const int m = std::max(img.width, img.height);
    int f = std::max(1, (m + maxDim - 1) / std::max(16, maxDim));
    if (f == 1) return img;
    Image out;
    if (img.isCFA()) {
        // average 2x2 cells in blocks of f x f cells: the result is a smaller mosaic with the same pattern
        const int cw = img.width / 2 / f, ch = img.height / 2 / f;
        out.resize(cw * 2, ch * 2, 1, img.cfa);
        parallelFor(0, ch, [&](int cy) {
            for (int cx = 0; cx < cw; ++cx)
                for (int dy = 0; dy < 2; ++dy)
                    for (int dx = 0; dx < 2; ++dx) {
                        double s = 0;
                        for (int by = 0; by < f; ++by)
                            for (int bx = 0; bx < f; ++bx) s += img.at((cx * f + bx) * 2 + dx, (cy * f + by) * 2 + dy);
                        out.at(cx * 2 + dx, cy * 2 + dy) = static_cast<float>(s / (f * f));
                    }
        }, 8);
    } else {
        const int w = img.width / f, h = img.height / f;
        out.resize(w, h, img.channels, CFAPattern::None);
        for (int c = 0; c < img.channels; ++c)
            parallelFor(0, h, [&](int y) {
                for (int x = 0; x < w; ++x) {
                    double s = 0;
                    for (int by = 0; by < f; ++by) {
                        const float* r = img.row(y * f + by, c);
                        for (int bx = 0; bx < f; ++bx) s += r[x * f + bx];
                    }
                    out.at(x, y, c) = static_cast<float>(s / (f * f));
                }
            }, 8);
    }
    out.meta = img.meta;
    out.meta.previewScale = img.meta.previewScale / f;
    return out;
}

}  // namespace astro
