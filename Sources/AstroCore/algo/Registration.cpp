#include "algo/Registration.hpp"

#include <cstdint>
#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <unordered_map>
#include <vector>
#include "i18n/I18n.hpp"

namespace astro {

Transform2D Transform2D::inverse() const {
    const double det = a * e - b * d;
    Transform2D t;
    if (std::fabs(det) < 1e-15) return t;
    t.a = e / det;
    t.b = -b / det;
    t.d = -d / det;
    t.e = a / det;
    t.c = -(t.a * c + t.b * f);
    t.f = -(t.d * c + t.e * f);
    return t;
}

double Transform2D::rotationDeg() const { return std::atan2(d, a) * 57.29577951308232; }
double Transform2D::scale() const { return std::sqrt(std::fabs(a * e - b * d)); }

bool fitTransform(const std::vector<std::pair<Star, Star>>& pairs, TransformModel model, Transform2D& t) {
    const size_t n = pairs.size();
    if (n < 2 || (model == TransformModel::Affine && n < 3)) return false;
    double mx = 0, my = 0, mu = 0, mv = 0;
    for (const auto& p : pairs) {
        mx += p.first.x; my += p.first.y;
        mu += p.second.x; mv += p.second.y;
    }
    mx /= n; my /= n; mu /= n; mv /= n;
    if (model == TransformModel::Affine) {
        double sxx = 0, sxy = 0, syy = 0, sxu = 0, syu = 0, sxv = 0, syv = 0;
        for (const auto& p : pairs) {
            const double x = p.first.x - mx, y = p.first.y - my, u = p.second.x - mu, v = p.second.y - mv;
            sxx += x * x; sxy += x * y; syy += y * y;
            sxu += x * u; syu += y * u; sxv += x * v; syv += y * v;
        }
        const double det = sxx * syy - sxy * sxy;
        if (std::fabs(det) < 1e-9) return false;
        t.a = (sxu * syy - syu * sxy) / det;
        t.b = (syu * sxx - sxu * sxy) / det;
        t.d = (sxv * syy - syv * sxy) / det;
        t.e = (syv * sxx - sxv * sxy) / det;
    } else {
        double sdot = 0, scross = 0, sr = 0;
        for (const auto& p : pairs) {
            const double x = p.first.x - mx, y = p.first.y - my, u = p.second.x - mu, v = p.second.y - mv;
            sdot += x * u + y * v;
            scross += x * v - y * u;
            sr += x * x + y * y;
        }
        if (sr <= 0) return false;
        double pp = sdot / sr, qq = scross / sr;
        if (model == TransformModel::Rigid) {
            const double norm = std::hypot(pp, qq);
            if (norm <= 0) return false;
            pp /= norm;
            qq /= norm;
        }
        t.a = pp; t.b = -qq; t.d = qq; t.e = pp;
    }
    t.c = mu - (t.a * mx + t.b * my);
    t.f = mv - (t.d * mx + t.e * my);
    return true;
}

namespace {

struct Tri {
    int v[3];      // vertices ordered by the length of the opposite side (short -> long)
    double r1, r2; // a/c, b/c
    bool ccw;
};

std::vector<Tri> buildTriangles(const std::vector<Star>& s, int count, int neighbours) {
    const int n = std::min<int>(count, static_cast<int>(s.size()));
    std::set<std::array<int, 3>> seen;
    std::vector<Tri> out;
    for (int i = 0; i < n; ++i) {
        std::vector<std::pair<double, int>> d;
        for (int j = 0; j < n; ++j)
            if (j != i) d.emplace_back(std::hypot(s[i].x - s[j].x, s[i].y - s[j].y), j);
        std::sort(d.begin(), d.end());
        const int k = std::min<int>(neighbours, static_cast<int>(d.size()));
        for (int p = 0; p < k; ++p)
            for (int q = p + 1; q < k; ++q) {
                std::array<int, 3> key = {i, d[p].second, d[q].second};
                std::sort(key.begin(), key.end());
                if (!seen.insert(key).second) continue;
                const Star& A = s[key[0]];
                const Star& B = s[key[1]];
                const Star& C = s[key[2]];
                // side opposite each vertex
                std::array<std::pair<double, int>, 3> opp = {{{std::hypot(B.x - C.x, B.y - C.y), key[0]},
                                                              {std::hypot(A.x - C.x, A.y - C.y), key[1]},
                                                              {std::hypot(A.x - B.x, A.y - B.y), key[2]}}};
                std::sort(opp.begin(), opp.end());
                const double a = opp[0].first, b = opp[1].first, c = opp[2].first;
                if (c < 12.0) continue;                           // too small: centroid noise dominates
                if ((a + b) / c < 1.05) continue;                 // nearly collinear
                if ((b - a) / c < 0.03 || (c - b) / c < 0.03) continue;  // ambiguous vertex order
                Tri t;
                for (int m = 0; m < 3; ++m) t.v[m] = opp[m].second;
                t.r1 = a / c;
                t.r2 = b / c;
                const Star& P0 = s[t.v[0]];
                const Star& P1 = s[t.v[1]];
                const Star& P2 = s[t.v[2]];
                t.ccw = ((P1.x - P0.x) * (P2.y - P0.y) - (P1.y - P0.y) * (P2.x - P0.x)) > 0;
                out.push_back(t);
            }
    }
    return out;
}

double residual(const Transform2D& t, const Star& r, const Star& f) {
    double u, v;
    t.apply(r.x, r.y, u, v);
    return std::hypot(u - f.x, v - f.y);
}

// match every reference star to the nearest predicted frame star
std::vector<std::pair<Star, Star>> expandMatches(const std::vector<Star>& ref, const std::vector<Star>& frm,
                                                 const Transform2D& t, double tol) {
    const double cell = std::max(4.0, tol * 2);
    std::unordered_map<long long, std::vector<int>> grid;
    auto key = [&](double x, double y) {
        // unsigned arithmetic: negative cells (stars outside the frame) are fine
        const uint64_t hx = static_cast<uint64_t>(static_cast<int64_t>(std::floor(x / cell)));
        const uint64_t hy = static_cast<uint64_t>(static_cast<int64_t>(std::floor(y / cell)));
        return static_cast<long long>((hx << 32) ^ (hy & 0xffffffffULL));
    };
    for (size_t j = 0; j < frm.size(); ++j) grid[key(frm[j].x, frm[j].y)].push_back(static_cast<int>(j));
    std::vector<int> owner(frm.size(), -1);
    std::vector<double> best(frm.size(), 1e30);
    for (size_t i = 0; i < ref.size(); ++i) {
        double u, v;
        t.apply(ref[i].x, ref[i].y, u, v);
        int bj = -1;
        double bd = tol;
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                auto it = grid.find(key(u + dx * cell, v + dy * cell));
                if (it == grid.end()) continue;
                for (int j : it->second) {
                    const double dd = std::hypot(frm[j].x - u, frm[j].y - v);
                    if (dd < bd) { bd = dd; bj = j; }
                }
            }
        if (bj >= 0 && bd < best[bj]) { best[bj] = bd; owner[bj] = static_cast<int>(i); }
    }
    std::vector<std::pair<Star, Star>> pairs;
    for (size_t j = 0; j < frm.size(); ++j)
        if (owner[j] >= 0) pairs.emplace_back(ref[owner[j]], frm[j]);
    return pairs;
}

}  // namespace

MatchResult matchStars(const StarField& refField, const StarField& frmField, TransformModel model, double tol, int count) {
    MatchResult res;
    const auto& ref = refField.stars;
    const auto& frm = frmField.stars;
    if (ref.size() < 3 || frm.size() < 3) {
        res.message = tr("星が少なすぎます（基準 ") + std::to_string(ref.size()) + tr(" / このフレーム ") +
                      std::to_string(frm.size()) + tr("）");
        return res;
    }

    const int K = std::max(10, std::min(120, count));
    std::vector<Tri> tris = buildTriangles(ref, K, 7);
    std::vector<Tri> tf = buildTriangles(frm, K, 7);
    std::sort(tris.begin(), tris.end(), [](const Tri& a, const Tri& b) { return a.r1 < b.r1; });

    const int nr = std::min<int>(K, static_cast<int>(ref.size())), nf = std::min<int>(K, static_cast<int>(frm.size()));
    std::vector<int> votes(static_cast<size_t>(nr) * nf, 0);
    const double eps = 0.008;
    for (const Tri& f : tf) {
        auto lo = std::lower_bound(tris.begin(), tris.end(), f.r1 - eps, [](const Tri& t, double v) { return t.r1 < v; });
        for (auto it = lo; it != tris.end() && it->r1 <= f.r1 + eps; ++it) {
            if (std::fabs(it->r2 - f.r2) > eps || it->ccw != f.ccw) continue;
            for (int m = 0; m < 3; ++m) ++votes[static_cast<size_t>(it->v[m]) * nf + f.v[m]];
        }
    }
    // mutual best vote pairs
    struct Cand { int r, f, v; };
    std::vector<Cand> cands;
    for (int j = 0; j < nf; ++j) {
        int bi = -1, bv = 0;
        for (int i = 0; i < nr; ++i)
            if (votes[static_cast<size_t>(i) * nf + j] > bv) { bv = votes[static_cast<size_t>(i) * nf + j]; bi = i; }
        if (bi < 0 || bv < 2) continue;
        int bj = -1, bv2 = 0;
        for (int jj = 0; jj < nf; ++jj)
            if (votes[static_cast<size_t>(bi) * nf + jj] > bv2) { bv2 = votes[static_cast<size_t>(bi) * nf + jj]; bj = jj; }
        if (bj == j) cands.push_back({bi, j, bv});
    }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.v > b.v; });
    if (cands.size() > 40) cands.resize(40);
    const size_t minPts = model == TransformModel::Affine ? 3 : 2;
    if (cands.size() < minPts + 1) {
        res.message = tr("星のパターンが一致しません（候補 ") + std::to_string(cands.size()) + tr("）");
        return res;
    }

    // RANSAC over candidate pairs (exhaustive over the strongest ones)
    Transform2D bestT;
    int bestIn = 0;
    double bestErr = 1e30;
    const int m = static_cast<int>(std::min<size_t>(cands.size(), model == TransformModel::Affine ? 16 : 30));
    auto evaluate = [&](const std::vector<std::pair<Star, Star>>& sample) {
        Transform2D t;
        if (!fitTransform(sample, model, t)) return;
        int in = 0;
        double err = 0;
        for (const Cand& c : cands) {
            const double r = residual(t, ref[c.r], frm[c.f]);
            if (r < tol) { ++in; err += r * r; }
        }
        if (in > bestIn || (in == bestIn && err < bestErr)) { bestIn = in; bestErr = err; bestT = t; }
    };
    for (int i = 0; i < m; ++i)
        for (int j = i + 1; j < m; ++j) {
            if (minPts == 2) {
                evaluate({{ref[cands[i].r], frm[cands[i].f]}, {ref[cands[j].r], frm[cands[j].f]}});
            } else {
                for (int k = j + 1; k < m; ++k)
                    evaluate({{ref[cands[i].r], frm[cands[i].f]}, {ref[cands[j].r], frm[cands[j].f]},
                              {ref[cands[k].r], frm[cands[k].f]}});
            }
        }
    if (bestIn < static_cast<int>(minPts) + 1) {
        res.message = tr("一致する星の組が見つかりません");
        return res;
    }

    // refine with all stars
    Transform2D t = bestT;
    std::vector<std::pair<Star, Star>> pairs;
    for (int it = 0; it < 4; ++it) {
        pairs = expandMatches(ref, frm, t, tol);
        if (pairs.size() < minPts + 1) break;
        Transform2D nt;
        if (!fitTransform(pairs, model, nt)) break;
        t = nt;
    }
    pairs = expandMatches(ref, frm, t, tol);
    double se = 0;
    for (const auto& p : pairs) se += std::pow(residual(t, p.first, p.second), 2);
    res.inliers = static_cast<int>(pairs.size());
    res.rms = pairs.empty() ? 0 : std::sqrt(se / pairs.size());
    res.transform = t;
    const size_t need = (ref.size() < 8 || frm.size() < 8) ? 3 : 6;
    res.ok = pairs.size() >= need;
    if (!res.ok) res.message = tr("一致した星が少なすぎます（") + std::to_string(pairs.size()) + tr(" 個）");
    return res;
}

}  // namespace astro
