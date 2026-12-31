// 切り抜き・回転: a rotated rectangle of the image becomes the new (axis aligned) image.
//  cx, cy: centre of the rectangle (fractions of width / height of the input)
//  w, h:   size of the rectangle (fractions of width / height of the input, in input pixels)
//  angle:  rotation of the rectangle (degrees, clockwise on screen); the content is turned the
//          other way, so that a tilted horizon becomes level
//  flipH / flipV: mirror the result
#include <algorithm>
#include <cmath>

#include "core/Parallel.hpp"
#include "pipeline/Component.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace {

float cubicSample(const float* p, int w, int h, double x, double y) {
    const int xi = int(std::floor(x)), yi = int(std::floor(y));
    const double fx = x - xi, fy = y - yi;
    auto wts = [](double t, double* k) {
        const double t2 = t * t, t3 = t2 * t;
        k[0] = -0.5 * t3 + t2 - 0.5 * t;
        k[1] = 1.5 * t3 - 2.5 * t2 + 1;
        k[2] = -1.5 * t3 + 2 * t2 + 0.5 * t;
        k[3] = 0.5 * t3 - 0.5 * t2;
    };
    double kx[4], ky[4];
    wts(fx, kx);
    wts(fy, ky);
    double s = 0;
    for (int j = 0; j < 4; ++j) {
        const int yy = std::min(h - 1, std::max(0, yi - 1 + j));
        double row = 0;
        for (int i = 0; i < 4; ++i) row += kx[i] * p[size_t(yy) * w + std::min(w - 1, std::max(0, xi - 1 + i))];
        s += ky[j] * row;
    }
    return static_cast<float>(s);
}

class CropRotate : public Component {
public:
    using Component::Component;
    int contextMargin() const override { return 0; }
    bool changesGeometry() const override { return true; }

    void apply(Image& img, ProcessContext&) override {
        const int W = img.width, H = img.height;
        const double cx = params.getFloat("cx") * W, cy = params.getFloat("cy") * H;
        const int ow = std::max(1, int(std::lround(params.getFloat("w") * W)));
        const int oh = std::max(1, int(std::lround(params.getFloat("h") * H)));
        double angle = std::fmod(params.getFloat("angle"), 360.0);
        if (angle < 0) angle += 360.0;
        const bool fh = params.getBool("flipH"), fv = params.getBool("flipV");
        if (ow > 40000 || oh > 40000) throw ProcessError(tr("切り抜きの大きさが不正です"));
        Image out(ow, oh, img.channels);
        out.cfa = img.cfa;
        out.meta = img.meta;
        out.meta.originX = out.meta.originY = 0;
        out.meta.fullWidth = out.meta.fullHeight = 0;
        const double x0 = cx - ow / 2.0, y0 = cy - oh / 2.0;
        const bool aligned = angle == 0.0 && std::fabs(x0 - std::round(x0)) < 1e-6 && std::fabs(y0 - std::round(y0)) < 1e-6;
        if (img.isCFA()) {
            // (cut along its pixels: the cut moves by less than one)
            if (angle != 0.0 || fh || fv) throw ProcessError(tr("ベイヤー画像は回転・反転できません（「カラー現像」の後に配置してください）"));
            auto start = [](double p, int size, int full) {  // (rounding does not push it over the edge)
                const int k = int(std::lround(p));
                return k == -1 ? 0 : k + size == full + 1 && k > 0 ? k - 1 : k;
            };
            const int bx = start(x0, ow, W), by = start(y0, oh, H);
            Image c = cropImage(img, bx, by, ow, oh);
            if (c.width != ow || c.height != oh) throw ProcessError(tr("切り抜きの範囲が画像の外にあります"));
            c.meta.originX = c.meta.originY = 0;
            c.meta.fullWidth = c.meta.fullHeight = 0;
            cropPhotoMap(c.meta, cx, cy, ow, oh, 1, 0, false, false, true, bx, by);
            c.meta.history.push_back("crop");
            img = std::move(c);
            return;
        }
        const double th = angle * 3.14159265358979323846 / 180.0, cs = std::cos(th), sn = std::sin(th);
        const int ix0 = int(std::lround(x0)), iy0 = int(std::lround(y0));
        for (int c = 0; c < img.channels; ++c) {
            const float* src = img.plane(c);
            float* dst = out.plane(c);
            parallelFor(0, oh, [&](int v) {
                for (int u = 0; u < ow; ++u) {
                    const int uu = fh ? ow - 1 - u : u, vv = fv ? oh - 1 - v : v;
                    float val = 0.0f;
                    if (aligned) {
                        const int sx = ix0 + uu, sy = iy0 + vv;
                        if (sx >= 0 && sy >= 0 && sx < W && sy < H) val = src[size_t(sy) * W + sx];
                    } else {
                        const double lx = uu + 0.5 - ow / 2.0, ly = vv + 0.5 - oh / 2.0;
                        const double sx = cx + lx * cs - ly * sn, sy = cy + lx * sn + ly * cs;  // input pixel position
                        if (sx >= 0 && sy >= 0 && sx <= W && sy <= H) val = cubicSample(src, W, H, sx - 0.5, sy - 0.5);
                    }
                    dst[size_t(v) * ow + u] = val;
                }
            }, 8);
        }
        cropPhotoMap(out.meta, cx, cy, ow, oh, cs, sn, fh, fv, aligned, ix0, iy0);
        out.meta.history.push_back("crop / rotate " + params.get("angle") + " deg");
        img = std::move(out);
    }
};

}  // namespace

void registerGeometryComponents(Registry& r) {
    ComponentInfo i;
    i.id = "geometry.crop";
    i.name = tr("切り抜き・回転");
    i.category = ASTRO_TR_KEY("変形");
    i.description = tr("画像の一部を切り抜き、傾きを補正（回転）します。調整画面では画像の上で範囲をドラッグして指定できます。"
                    "90° 単位の回転・左右／上下の反転もできます。");
    i.kind = ComponentKind::Transform;
    i.bayer = true;
    i.params = {
        paramFloat("cx", tr("中心 X（幅に対する割合）"), 0.5, -1.0, 2.0),
        paramFloat("cy", tr("中心 Y（高さに対する割合）"), 0.5, -1.0, 2.0),
        paramFloat("w", tr("幅（元の幅に対する割合）"), 1.0, 0.001, 3.0),
        paramFloat("h", tr("高さ（元の高さに対する割合）"), 1.0, 0.001, 3.0),
        paramFloat("angle", tr("回転（度）"), 0.0, -180.0, 180.0),
        paramBool("flipH", tr("左右反転"), false),
        paramBool("flipV", tr("上下反転"), false),
        paramEnum("aspect", tr("縦横比"), {{"free", tr("自由")}, {"original", tr("元の画像")}, {"1:1", "1:1"}, {"4:3", "4:3"},
                                     {"3:2", "3:2"}, {"16:9", "16:9"}, {"5:4", "5:4"}, {"3:4", "3:4"},
                                     {"2:3", "2:3"}, {"9:16", "9:16"}}, "free"),
        paramBool("inside", tr("回転したとき画像の内側に収める"), true),
    };
    registerComponent<CropRotate>(r, i);
}

}  // namespace astro
