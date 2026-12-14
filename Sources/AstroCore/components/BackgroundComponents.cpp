// カブリ補正（背景の傾き・光害・周辺減光の除去）: a smooth polynomial surface is fitted to
// background samples (grid cells without stars / nebulae) and subtracted or divided.
#include <algorithm>
#include <cmath>
#include <sstream>

#include "core/FrameMeasures.hpp"
#include "core/Parallel.hpp"
#include "core/Stats.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

// terms u^i v^j with i + j <= degree
struct Poly {
    int degree = 2;
    std::vector<double> c;  // coefficients in term order
    static int terms(int d) { return (d + 1) * (d + 2) / 2; }
    static void basis(int d, double u, double v, double* out) {
        int k = 0;
        double vp = 1;
        for (int j = 0; j <= d; ++j) {
            double up = vp;
            for (int i = 0; i + j <= d; ++i) {
                out[k++] = up;
                up *= u;
            }
            vp *= v;
        }
    }
    double eval(double u, double v) const {
        double b[15];
        basis(degree, u, v, b);
        double s = 0;
        for (size_t k = 0; k < c.size(); ++k) s += c[k] * b[k];
        return s;
    }
    // coefficients of u^i (i = 0..degree) for a fixed v (fast evaluation along a row)
    void row(double v, double* a) const {
        for (int i = 0; i <= degree; ++i) a[i] = 0;
        int k = 0;
        double vp = 1;
        for (int j = 0; j <= degree; ++j) {
            for (int i = 0; i + j <= degree; ++i) a[i] += c[k++] * vp;
            vp *= v;
        }
    }
};

// least squares (normal equations, Gaussian elimination with partial pivoting)
bool solve(std::vector<double> A, std::vector<double> b, int n, std::vector<double>& x) {
    for (int col = 0; col < n; ++col) {
        int piv = col;
        for (int r = col + 1; r < n; ++r)
            if (std::fabs(A[r * n + col]) > std::fabs(A[piv * n + col])) piv = r;
        if (std::fabs(A[piv * n + col]) < 1e-14) return false;
        if (piv != col) {
            for (int k = 0; k < n; ++k) std::swap(A[col * n + k], A[piv * n + k]);
            std::swap(b[col], b[piv]);
        }
        for (int r = col + 1; r < n; ++r) {
            const double f = A[r * n + col] / A[col * n + col];
            for (int k = col; k < n; ++k) A[r * n + k] -= f * A[col * n + k];
            b[r] -= f * b[col];
        }
    }
    x.assign(n, 0);
    for (int r = n - 1; r >= 0; --r) {
        double s = b[r];
        for (int k = r + 1; k < n; ++k) s -= A[r * n + k] * x[k];
        x[r] = s / A[r * n + r];
    }
    return true;
}

// Background level of a cell: sigma-clipped mean (stars and hot pixels removed). Unlike the
// median it does not depend on the resolution (previews use downscaled images). spread: the robust
// spread of the cell's values (large when two levels meet in it, e.g. the sky and the ground at a ridge)
double clippedMean(std::vector<float>& v, double* spread = nullptr) {
    std::vector<float> tmp = v;
    double center = medianInPlace(tmp);
    for (auto& x : tmp) x = std::fabs(x - static_cast<float>(center));
    double sigma = std::max(1e-9, 1.4826 * medianInPlace(tmp));
    if (spread) *spread = sigma;
    double mean = center;
    for (int it = 0; it < 5; ++it) {
        double s = 0, s2 = 0;
        size_t n = 0;
        for (float x : v)
            if (std::fabs(x - center) <= 2.5 * sigma) { s += x; s2 += double(x) * x; ++n; }
        if (n < 4) break;
        mean = s / n;
        const double var = std::max(0.0, s2 / n - mean * mean);
        // the clipped standard deviation underestimates sigma (2.5 sigma clip: x 0.946)
        sigma = std::max(1e-9, std::sqrt(var) / 0.946);
        center = mean;
    }
    return mean;
}

struct Sample {
    double u, v, value;
    double spread = 0;
    bool used = true;
};

bool fitPoly(std::vector<Sample>& samples, int degree, double tolerance, Poly& out) {
    const int n = Poly::terms(degree);
    out.degree = degree;
    for (int iter = 0; iter < 8; ++iter) {
        std::vector<double> A(size_t(n) * n, 0.0), b(n, 0.0), basis(n);
        int used = 0;
        for (const Sample& s : samples) {
            if (!s.used) continue;
            Poly::basis(degree, s.u, s.v, basis.data());
            for (int r = 0; r < n; ++r) {
                b[r] += basis[r] * s.value;
                for (int c = 0; c < n; ++c) A[r * n + c] += basis[r] * basis[c];
            }
            ++used;
        }
        if (used < n + 2 || !solve(A, b, n, out.c)) return false;
        // reject samples that are not background (bright objects above, dark dust below)
        std::vector<float> res;
        for (const Sample& s : samples)
            if (s.used) res.push_back(static_cast<float>(std::fabs(s.value - out.eval(s.u, s.v))));
        const double sigma = std::max(1e-9, 1.4826 * medianInPlace(res));
        bool changed = false;
        for (Sample& s : samples) {
            const double r = s.value - out.eval(s.u, s.v);
            const bool keep = r < tolerance * sigma && r > -2.0 * tolerance * sigma;
            if (keep != s.used) { s.used = keep; changed = true; }
        }
        if (!changed) break;
    }
    return true;
}

// the fitted background of a frame (in frame coordinates: the same for the full image, its previews and
// detail crops)
struct GradientFit {
    Poly model[3];
    double level[3] = {0, 0, 0};
    // the range of the surface at the background samples: kept where there are none (the ground of a
    // landscape), so that it is not extrapolated towards 0 (divide: values without bound) or beyond
    double lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
    int groups = 0, used = 0, cells = 0;
    double amplitude = 0;

    // as numbers (time-lapse: the surfaces are averaged over the neighbouring frames)
    void toNumbers(std::vector<double>& out) const {
        const int degree = groups > 0 ? model[0].degree : 0;
        const int terms = Poly::terms(degree);
        out.insert(out.end(), {double(groups), double(degree), double(used), double(cells), amplitude, level[0], level[1], level[2],
                               lo[0], lo[1], lo[2], hi[0], hi[1], hi[2]});
        for (int g = 0; g < groups; ++g)
            for (int k = 0; k < terms; ++k) out.push_back(k < int(model[g].c.size()) ? model[g].c[size_t(k)] : 0.0);
    }
    static bool fromNumbers(const std::vector<double>& in, GradientFit& v) {
        constexpr size_t head = 14;
        if (in.size() < head) return false;
        for (double x : in)
            if (!std::isfinite(x)) return false;
        const int groups = int(std::lround(in[0])), degree = int(std::lround(in[1]));
        if (groups < 1 || groups > 3 || degree < 1 || degree > 4) return false;
        const int terms = Poly::terms(degree);
        if (in.size() != head + size_t(groups * terms)) return false;
        v = GradientFit();
        v.groups = groups;
        v.used = int(std::lround(in[2]));
        v.cells = int(std::lround(in[3]));
        v.amplitude = in[4];
        for (int g = 0; g < 3; ++g) {
            v.level[g] = in[size_t(5 + g)];
            v.lo[g] = in[size_t(8 + g)];
            v.hi[g] = in[size_t(11 + g)];
        }
        for (int g = 0; g < groups; ++g) {
            v.model[g].degree = degree;
            v.model[g].c.assign(in.begin() + long(head + size_t(g * terms)), in.begin() + long(head + size_t((g + 1) * terms)));
        }
        return true;
    }
};

GradientFit fitGradient(const Image& ref, int degree, int grid, double tol) {
    GradientFit fit;
    fit.groups = ref.isCFA() ? 3 : ref.channels;
    const std::vector<float> groundW = groundWeights(ref);  // the ground (traced): no samples there
    // grid cells over the reference image (square cells, `grid` along the longer side)
    const int nx = ref.width >= ref.height ? grid : std::max(2, int(std::lround(grid * double(ref.width) / ref.height)));
    const int ny = ref.height > ref.width ? grid : std::max(2, int(std::lround(grid * double(ref.height) / ref.width)));
    for (int g = 0; g < fit.groups; ++g) {
        std::vector<Sample> samples;
        for (int cy = 0; cy < ny; ++cy)
            for (int cx = 0; cx < nx; ++cx) {
                const int x0 = cx * ref.width / nx, x1 = (cx + 1) * ref.width / nx;
                const int y0 = cy * ref.height / ny, y1 = (cy + 1) * ref.height / ny;
                std::vector<float> v;
                const int step = std::max(1, int(std::sqrt(double(x1 - x0) * (y1 - y0) / 3000.0)));
                bool onGround = false;
                for (int y = y0; y < y1 && !groundW.empty() && !onGround; y += step)
                    for (int x = x0; x < x1 && !onGround; x += step) onGround = groundW[size_t(y) * ref.width + x] > 0.02f;
                if (onGround) continue;
                for (int y = y0; y < y1; y += ref.isCFA() ? 1 : step)
                    for (int x = x0; x < x1; x += ref.isCFA() ? 1 : step) {
                        if (ref.isCFA() && cfaColorAt(ref.cfa, x, y) != g) continue;
                        const float val = ref.at(x, y, ref.isCFA() ? 0 : g);
                        if (val == val) v.push_back(val);
                    }
                if (v.size() < 8) continue;
                Sample s;
                frameCoord(ref, 0.5 * (x0 + x1) - 0.5, 0.5 * (y0 + y1) - 0.5, s.u, s.v);
                s.value = clippedMean(v, &s.spread);
                samples.push_back(s);
            }
        // cells much brighter than the typical background (nebula, galaxy, moon, lit trees) or much darker
        // (the ground of a landscape) are not samples, nor cells where two levels meet (the sky and the
        // ground at a ridge: their mean is neither and pulled the surface down towards the ground)
        {
            std::vector<float> m;
            for (const auto& s : samples) m.push_back(static_cast<float>(s.value));
            const double med = medianInPlace(m);
            for (auto& x : m) x = static_cast<float>(std::fabs(x - med));
            const double sig = std::max(1e-9, 1.4826 * medianInPlace(m));
            std::vector<float> sp;
            for (const auto& s : samples) sp.push_back(static_cast<float>(s.spread));
            const double spreadMed = medianInPlace(sp);
            for (auto& s : samples)
                if (s.value > med + 3.0 * tol * sig || s.value < med - 6.0 * tol * sig || s.value < 0.25 * med ||
                    s.spread > 4.0 * spreadMed)
                    s.used = false;
        }
        if (!fitPoly(samples, degree, tol, fit.model[g]))
            throw ProcessError(tr("カブリ補正: 背景のサンプルが足りません（格子を細かくするか、許容範囲を広げてください）"));
        std::vector<float> vals;
        double lo = 1e30, hi = -1e30;
        for (const auto& s : samples) {
            fit.cells++;
            if (!s.used) continue;
            fit.used++;
            const double e = fit.model[g].eval(s.u, s.v);
            vals.push_back(static_cast<float>(e));
            lo = std::min(lo, e);
            hi = std::max(hi, e);
        }
        fit.level[g] = medianInPlace(vals);
        fit.lo[g] = lo;
        fit.hi[g] = hi;
        fit.amplitude = std::max(fit.amplitude, hi - lo);
    }
    return fit;
}

class GradientRemoval : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }  // the model comes from the whole image

    void apply(Image& img, ProcessContext& ctx) override {
        const int degree = std::max(1, std::min(4, params.getInt("degree")));
        const int grid = std::max(4, std::min(64, params.getInt("grid")));
        const double tol = params.getFloat("tolerance");
        const bool divide = params.get("mode") == "divide";
        const bool keep = params.getBool("keepLevel");
        const bool outputModel = params.get("output") == "model";
        // the model of the whole frame (a preview / detail crop: the one of the full image)
        std::ostringstream key;
        key << "gradient " << degree << " " << grid << " " << tol;
        const auto fit = frameMeasure<GradientFit>(img, key.str(), [&](const Image& ref) {
            if (img.isCFA() != ref.isCFA() || (!img.isCFA() && img.channels != ref.channels))
                throw ProcessError(tr("カブリ補正: 画像の形式が統計用の画像と違います"));
            return fitGradient(ref, degree, grid, tol);
        });
        const Poly* model = fit->model;
        const double* level = fit->level;
        const int groups = fit->groups;

        // the ground (traced): left as it is
        const std::vector<float> groundW = groundWeights(img);
        // apply (evaluated in frame coordinates: crops and previews get the same model). Divide (vignetting):
        // one factor for all colours (the mean of the colours' falloff), as the light falls off alike in all
        // of them; a factor per colour turned corners and the ground magenta or green where the colours'
        // surfaces part outside the samples
        parallelFor(0, img.height, [&](int y) {
            double a[3][5];
            double u0, v;
            frameCoord(img, 0, y, u0, v);
            double u1, vv;
            frameCoord(img, 1, y, u1, vv);
            const double du = u1 - u0;
            for (int g = 0; g < groups; ++g) model[g].row(v, a[g]);
            for (int x = 0; x < img.width; ++x) {
                const double u = u0 + du * x;
                double ms[3] = {0, 0, 0};
                for (int g = 0; g < groups; ++g) {
                    double m = 0;
                    for (int i = degree; i >= 0; --i) m = m * u + a[g][i];  // Horner
                    if (fit->hi[g] > fit->lo[g]) m = std::min(fit->hi[g], std::max(fit->lo[g], m));
                    ms[g] = m;
                }
                double fall = 0;  // divide: the falloff here (1 = as bright as the typical background)
                int nf = 0;
                for (int g = 0; g < groups; ++g)
                    if (level[g] > 1e-9 && ms[g] > 1e-9) {
                        fall += ms[g] / level[g];
                        ++nf;
                    }
                fall = nf ? fall / nf : 1.0;
                const float gw = groundW.empty() ? 0.0f : groundW[size_t(y) * img.width + x];
                for (int c = 0; c < img.channels; ++c) {
                    const int g = std::min(groups - 1, img.isCFA() ? cfaColorAt(img.cfa, x, y) : c);
                    const double m = ms[g];
                    float& p = img.at(x, y, c);
                    double out;
                    if (outputModel) {
                        out = m;
                    } else if (divide) {
                        out = fall > 1e-9 ? p / fall : p;
                    } else {
                        out = p - m + (keep ? level[g] : 0.0);
                    }
                    p = static_cast<float>(gw > 0 ? out * (1.0 - gw) + p * gw : out);
                }
            }
        }, 8);
        if (img.meta.previewScale >= 1.0 && img.meta.fullWidth == 0) {
            std::ostringstream os;
            os.precision(4);
            os << tr("カブリ補正: ") << degree << tr("次の曲面  背景サンプル ") << fit->used << " / " << fit->cells
               << tr("  補正量（最大−最小） ") << fit->amplitude * 65535.0 << " ADU";
            ctx.info(os.str());
        }
        img.meta.history.push_back(divide ? "gradient removal (divide)" : "gradient removal (subtract)");
    }
};

}  // namespace

void registerBackgroundComponents(Registry& r) {
    ComponentInfo i;
    i.id = "background.gradient";
    i.name = tr("カブリ補正（自動）");
    i.category = ASTRO_TR_KEY("背景");
    i.description = tr("画像を格子に分け、星や星雲のない背景の明るさに滑らかな曲面（多項式）を当てはめて、"
                    "光害や月明かりによる明るさの傾き・色かぶりを取り除きます。リニア画像（ストレッチ前）に使います。"
                    "「背景モデルを出力」で、取り除く量を確認できます。");
    i.kind = ComponentKind::Transform;
    i.bayer = true;
    i.params = {
        paramInt("degree", tr("曲面の次数"), 2, 1, 4, tr("1: 傾きだけ、2: 中央が明るい・暗い、3〜4: 複雑なカブリ")),
        paramInt("grid", tr("サンプル格子（長辺の分割数）"), 16, 4, 64),
        paramFloat("tolerance", tr("背景とみなす範囲 (σ)"), 2.0, 0.5, 10.0, tr("小さいほど星雲など明るい部分を除外します")),
        paramEnum("mode", tr("補正方法"), {{"subtract", tr("減算（光害・カブリ）")}, {"divide", tr("除算（周辺減光）")}}, "subtract"),
        paramBool("keepLevel", tr("背景の明るさを保つ"), true, tr("オフにすると背景が 0 付近になります（減算のとき）")),
        paramEnum("output", tr("出力"), {{"corrected", tr("補正した画像")}, {"model", tr("背景モデル（確認用）")}}, "corrected"),
    };
    registerComponent<GradientRemoval>(r, i);
}

}  // namespace astro
