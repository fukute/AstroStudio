#include "camera/Simulator.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <mutex>
#include <random>

#include "camera/Camera.hpp"
#include "core/Parallel.hpp"
#include "polar/Astro.hpp"
#include "polar/PoleCatalog.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace cam {
namespace {

using sky::Vec3;
using sky::kDeg;

Vec3 neu(double alt, double az) {
    const double a = alt * kDeg, z = az * kDeg;
    return {std::cos(a) * std::cos(z), std::cos(a) * std::sin(z), std::sin(a)};
}

// the camera at a time: boresight and image axes in the local frame (north, east, up)
struct Geometry {
    Vec3 b, right, up;
    double f = 1, cx = 0, cy = 0;
    int width = 0;
    bool mirror = false;
    bool project(const Vec3& s, double& x, double& y) const {
        const double Z = sky::dot(s, b);
        if (Z <= 1e-6) return false;
        x = cx + f * sky::dot(s, right) / Z;
        y = cy - f * sky::dot(s, up) / Z;
        if (mirror) x = width - x;
        return true;
    }
};

Vec3 trueAxis(const SimParams& p, bool& north) {
    north = p.latitude >= 0;
    const double phi = std::fabs(p.latitude);
    const double alt = phi + p.altError / 60.0;
    const double az = (north ? 0.0 : 180.0) + (p.azError / 60.0) / std::max(0.05, std::cos(alt * kDeg));
    return neu(alt, az);
}

Geometry geometry(const SimParams& p, double t) {
    bool north;
    const Vec3 A = trueAxis(p, north);
    const Vec3 n = north ? A : A * -1.0;  // the mount turns about n with the sky (n ~ the north celestial pole)
    const Vec3 U{0, 0, 1};
    Vec3 b0, up0;
    if (p.view == 0) {
        b0 = A;  // the polar scope camera looks along the RA axis
        up0 = sky::normalize(U - A * sky::dot(U, A));
    } else {
        // mount frame: z = n, x toward the meridian (the zenith side), y = z x x (west)
        const Vec3 x = sky::normalize(U - n * sky::dot(U, n)), y = sky::cross(n, x);
        const double h = p.pointHA * kDeg, d = p.pointDec * kDeg;
        b0 = sky::normalize((x * std::cos(h) + y * std::sin(h)) * std::cos(d) + n * std::sin(d));
        up0 = n - b0 * sky::dot(n, b0);
        up0 = sky::dot(up0, up0) < 1e-12 ? x : sky::normalize(up0);
    }
    const Vec3 r0 = sky::normalize(sky::cross(up0, b0));  // the image's right as seen (facing north: east)
    const double ro = p.roll * kDeg;
    const Vec3 up1 = sky::rotate(up0, b0, ro), r1 = sky::rotate(r0, b0, ro);
    // tracking turns the camera with the sky (+ about n, as the hour angle grows); the RA axis turned by hand
    const double turn = (p.tracking ? sky::kSiderealRate * (t - p.trackingStart) : 0.0) + p.raAngle * kDeg;
    Geometry g;
    g.b = sky::rotate(b0, n, turn);
    g.up = sky::rotate(up1, n, turn);
    g.right = sky::rotate(r1, n, turn);
    g.f = (p.width / 2.0) / std::tan(p.fov * kDeg / 2);
    g.cx = p.width / 2.0 + (p.view == 0 ? p.axisX * p.width : 0.0);
    g.cy = p.height / 2.0 + (p.view == 0 ? p.axisY * p.width : 0.0);
    g.width = p.width;
    g.mirror = p.mirror;
    return g;
}

// apparent places of the catalogue (recomputed when the date moves on by a few minutes)
struct ApparentCatalog {
    std::mutex m;
    double jd = 0;
    std::vector<std::pair<Vec3, float>> stars;  // direction (equator of the date), magnitude
};
ApparentCatalog& apparentCatalog() {
    static ApparentCatalog a;
    return a;
}
std::vector<std::pair<Vec3, float>> catalogAt(double jd) {
    ApparentCatalog& a = apparentCatalog();
    std::lock_guard<std::mutex> g(a.m);
    if (std::fabs(a.jd - jd) > 0.002 || a.stars.empty()) {
        size_t n = 0;
        const polar::CatalogStar* s = polar::poleStars(n);
        a.stars.clear();
        a.stars.reserve(n);
        for (size_t i = 0; i < n; ++i) a.stars.emplace_back(sky::apparent(sky::fromRaDec(s[i].ra, s[i].dec), jd), s[i].mag);
        a.jd = jd;
    }
    return a.stars;
}

// equator of the date -> local frame at local sidereal time `lst` (seen through the atmosphere: lifted)
Vec3 toLocal(const Vec3& eq, double lst, double lat, bool refraction) {
    double ra, dec, alt, az;
    sky::toRaDec(eq, ra, dec);
    sky::toHorizontal(lst - ra, dec, lat, alt, az);
    if (refraction && alt > -1.0) alt += sky::refraction(alt) / 60.0;
    return neu(alt, az);
}

// field view: stars made up on a fixed grid of the sky (the same stars at the same places every time)
void fieldStars(double ra0, double dec0, double radius, std::vector<std::pair<Vec3, float>>& out) {
    const double cell = 0.5;
    const int d0 = int(std::floor((dec0 - radius) / cell)), d1 = int(std::floor((dec0 + radius) / cell));
    for (int di = d0; di <= d1; ++di) {
        const double decA = di * cell;
        if (decA < -90 || decA >= 90) continue;
        const double cosd = std::max(0.02, std::cos((decA + cell / 2) * kDeg));
        const double raCell = cell / cosd;
        const int nra = std::max(1, int(std::floor(360.0 / raCell)));
        const double raw = 360.0 / nra;
        const double span = std::min(180.0, radius / cosd + raw);
        const int r0 = int(std::floor((ra0 - span) / raw)), r1 = int(std::floor((ra0 + span) / raw));
        for (int ri = r0; ri <= r1; ++ri) {
            const int rr = ((ri % nra) + nra) % nra;
            std::mt19937 rng(uint32_t(di * 100003 + rr * 7919 + 12345));
            std::uniform_real_distribution<double> u(0, 1);
            std::poisson_distribution<int> count(60.0 * cell * cell);  // ~60 stars per square degree
            const int k = count(rng);
            for (int i = 0; i < k; ++i) {
                const double ra = (rr + u(rng)) * raw, dec = decA + u(rng) * cell;
                const double m = 13.5 - 6.5 * std::pow(u(rng), 3.0);
                out.emplace_back(sky::fromRaDec(ra, dec), float(m));
            }
        }
    }
}

}  // namespace

bool simAxisPixel(const SimParams& p, double& x, double& y) {
    if (p.view != 0) return false;
    x = p.width / 2.0 + p.axisX * p.width;
    y = p.height / 2.0 + p.axisY * p.width;
    if (p.mirror) x = p.width - x;
    return true;
}

bool simPolePixel(const SimParams& p, double t, double& x, double& y) {
    const Geometry g = geometry(p, t);
    const bool north = p.latitude >= 0;
    return g.project(neu(std::fabs(p.latitude), north ? 0.0 : 180.0), x, y);
}

void renderSim(const SimParams& p, double t, Image& out, uint32_t seed) {
    const int w = p.width, h = p.height;
    out = Image(w, h, 1, p.color ? CFAPattern::RGGB : CFAPattern::None);
    std::vector<float> e(size_t(w) * h, 0.0f);  // signal in ADU (before noise)
    const double g = std::pow(10.0, (p.gain - 100) / 200.0);
    const double exposure = std::max(1e-4, p.exposure);
    const double cxv = w / 2.0, cyv = h / 2.0, rmax2 = cxv * cxv + cyv * cyv;
    auto vignette = [&](double x, double y) { return 1.0 - 0.28 * ((x - cxv) * (x - cxv) + (y - cyv) * (y - cyv)) / rmax2; };
    auto response = [&](int x, int y) {
        if (!p.color) return 1.0;
        const int c = cfaColorAt(CFAPattern::RGGB, x, y);
        return c == 0 ? 0.85 : c == 2 ? 0.72 : 1.0;
    };
    // clouds come and go
    const double clear = 1.0 - p.clouds * std::max(0.0, std::sin(t * 0.21) * std::sin(t * 0.037 + 1.0));
    if (!p.dark) {
        if (p.flatPanel) {
            const double level = std::min(45000.0, 30000.0 * exposure / 0.1 * g);
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) e[size_t(y) * w + x] = float(level * vignette(x, y) * response(x, y));
        } else {
            const double skyLevel = 40.0 * exposure * g * clear;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) e[size_t(y) * w + x] = float(skyLevel * vignette(x, y) * response(x, y));
            const double jd = sky::julianDate(t);
            const double lst = sky::lst(jd, p.longitude);
            const Geometry geo = geometry(p, t);
            std::vector<std::pair<Vec3, float>> stars;
            if (p.view == 0) {
                stars = catalogAt(jd);
            } else {
                // the field's centre on the sky
                double alt = std::asin(std::fmax(-1.0, std::fmin(1.0, geo.b.z))) / kDeg;
                double az = std::atan2(geo.b.y, geo.b.x) / kDeg, ha, dec;
                sky::toEquatorial(alt, az, p.latitude, ha, dec);
                fieldStars(lst - ha, dec, p.fov * 0.75 + 0.5, stars);
            }
            const double sigma = std::max(0.5, p.seeing);
            const int R = int(std::ceil(4 * sigma));
            for (const auto& s : stars) {
                double x, y;
                if (!geo.project(toLocal(s.first, lst, p.latitude, p.refraction), x, y)) continue;
                if (x < -R || y < -R || x > w + R || y > h + R) continue;
                const double flux = std::pow(10.0, -0.4 * (s.second - 8.0)) * 3000.0 * exposure * g * clear * vignette(x, y);
                const double amp = flux / (2 * M_PI * sigma * sigma);
                for (int yy = std::max(0, int(y) - R); yy <= std::min(h - 1, int(y) + R); ++yy)
                    for (int xx = std::max(0, int(x) - R); xx <= std::min(w - 1, int(x) + R); ++xx) {
                        const double d2 = (xx - x) * (xx - x) + (yy - y) * (yy - y);
                        e[size_t(yy) * w + xx] += float(amp * std::exp(-0.5 * d2 / (sigma * sigma)) * response(xx, yy));
                    }
            }
        }
    }
    // dark current, hot pixels (the same every frame), offset, noise
    std::mt19937 hot(4242);
    std::uniform_int_distribution<int> hx(0, w - 1), hy(0, h - 1);
    const int hotCount = w * h / 2000;
    for (int i = 0; i < hotCount; ++i) {
        const int x = hx(hot), y = hy(hot);
        e[size_t(y) * w + x] += float((40.0 + (hot() % 400)) * exposure * g);
    }
    const double base = 20.0 * p.offset, read = 3.0 * g, darkCurrent = 0.5 * exposure * g;
    parallelFor(0, h, [&](int y) {
        std::mt19937 rng(seed * 7919u + uint32_t(y) * 104729u + 17u);
        std::normal_distribution<float> nd(0.0f, 1.0f);
        for (int x = 0; x < w; ++x) {
            const double signal = e[size_t(y) * w + x] + darkCurrent;
            const double sd = std::sqrt(std::max(0.0, signal) * g * 0.5 + read * read);
            const double v = base + signal + sd * nd(rng);
            out.data[size_t(y) * w + x] = float(std::min(65535.0, std::max(0.0, std::round(v))) / 65535.0);
        }
    }, 16);
    out.meta.exposure = p.exposure;
    out.meta.gain = p.gain;
    out.meta.imageType = p.dark ? "DARK" : p.flatPanel ? "FLAT" : "LIGHT";
}

// ---- the simulated camera ----------------------------------------------------------------------------------

namespace {

std::string isoTime(double t) {
    const std::time_t s = std::time_t(t);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &s);
#else
    gmtime_r(&s, &tm);
#endif
    char b[40];
    std::snprintf(b, sizeof b, "%04d-%02d-%02dT%02d:%02d:%06.3f", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
                  tm.tm_sec + (t - std::floor(t)));
    return b;
}

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

class SimCamera : public Camera {
public:
    SimCamera(const CameraInfo& info, const SimParams& p) : info_(info), p_(p) { p_.trackingStart = nowSeconds(); }
    const CameraInfo& info() const override { return info_; }

    std::vector<Control> controls() override {
        std::lock_guard<std::mutex> g(m_);
        std::vector<Control> c;
        c.push_back({"exposure", tr("露出時間"), 0.001, 600, 0.001, p_.exposure, true, {}, tr("秒"), ""});
        c.push_back({"gain", tr("ゲイン"), 0, 500, 1, p_.gain, true, {}, "", ""});
        c.push_back({"offset", tr("オフセット（ブラックレベル）"), 0, 100, 1, p_.offset, true, {}, "", ""});
        c.push_back({"temperature", tr("センサー温度"), -40, 60, 0.1, 18.5, false, {}, "℃", ""});
        c.push_back({"sim_view", tr("（試験）見ている所"), 0, 1, 1, double(p_.view), true, {tr("極付近（極軸望遠鏡カメラ）"), tr("星野（主鏡筒）")}, "", ""});
        c.push_back({"sim_alt", tr("（試験）極軸の高度のずれ"), -180, 180, 0.5, p_.altError, true, {}, "′", tr("＋：極軸が高すぎる")});
        c.push_back({"sim_az", tr("（試験）極軸の方位のずれ"), -180, 180, 0.5, p_.azError, true, {}, "′", tr("＋：極軸が東にずれている")});
        c.push_back({"sim_ra", tr("（試験）赤経軸を回す"), -180, 180, 1, p_.raAngle, true, {}, "°", ""});
        c.push_back({"sim_track", tr("（試験）追尾"), 0, 1, 1, p_.tracking ? 1.0 : 0.0, true, {tr("止める"), tr("する")}, "", ""});
        c.push_back({"sim_ha", tr("（試験）向き：時角"), -90, 90, 1, p_.pointHA, true, {}, "°", tr("星野：0 は子午線、＋は西")});
        c.push_back({"sim_dec", tr("（試験）向き：赤緯"), -85, 85, 1, p_.pointDec, true, {}, "°", ""});
        c.push_back({"sim_fov", tr("（試験）写る範囲（横）"), 0.3, 40, 0.1, p_.fov, true, {}, "°", ""});
        c.push_back({"sim_clouds", tr("（試験）雲"), 0, 1, 0.05, p_.clouds, true, {}, "", ""});
        c.push_back({"sim_mirror", tr("（試験）鏡像（天頂ミラー）"), 0, 1, 1, p_.mirror ? 1.0 : 0.0, true, {tr("なし"), tr("あり")}, "", ""});
        c.push_back({"sim_flat", tr("（試験）フラット用の光源"), 0, 1, 1, p_.flatPanel ? 1.0 : 0.0, true, {tr("なし"), tr("あり")}, "", ""});
        return c;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        std::lock_guard<std::mutex> g(m_);
        if (id == "exposure") p_.exposure = std::max(0.001, v);
        else if (id == "gain") p_.gain = std::min(500.0, std::max(0.0, v));
        else if (id == "offset") p_.offset = std::min(100.0, std::max(0.0, v));
        else if (id == "sim_view") p_.view = v >= 0.5 ? 1 : 0;
        else if (id == "sim_alt") p_.altError = v;
        else if (id == "sim_az") p_.azError = v;
        else if (id == "sim_ra") p_.raAngle = v;
        else if (id == "sim_track") {
            const bool on = v >= 0.5;
            if (on != p_.tracking) {
                // the camera stays where it is: the turn so far is kept in the RA angle
                const double t = nowSeconds();
                if (p_.tracking) p_.raAngle += sky::kSiderealRate * (t - p_.trackingStart) / kDeg;
                p_.trackingStart = t;
                p_.tracking = on;
            }
        } else if (id == "sim_ha") p_.pointHA = v;
        else if (id == "sim_dec") p_.pointDec = v;
        else if (id == "sim_fov") p_.fov = std::min(40.0, std::max(0.3, v));
        else if (id == "sim_clouds") p_.clouds = std::min(1.0, std::max(0.0, v));
        else if (id == "sim_mirror") p_.mirror = v >= 0.5;
        else if (id == "sim_flat") p_.flatPanel = v >= 0.5;
        else if (id == "temperature") {
            error = tr("センサー温度は読むだけです");
            return false;
        } else {
            error = tr("この設定はありません: ") + id;
            return false;
        }
        return true;
    }

    bool start(double seconds, bool dark, std::string&) override {
        std::lock_guard<std::mutex> g(m_);
        p_.exposure = std::max(0.001, seconds);
        dark_ = dark;
        started_ = nowSeconds();
        exposing_ = true;
        return true;
    }

    State state(double& progress) override {
        std::lock_guard<std::mutex> g(m_);
        if (!exposing_) return started_ > 0 ? State::Ready : State::Idle;
        const double el = nowSeconds() - started_;
        progress = std::min(1.0, el / p_.exposure);
        if (el >= p_.exposure) {
            exposing_ = false;
            return State::Ready;
        }
        return State::Exposing;
    }

    bool download(Image& out, std::string& error) override {
        SimParams p;
        double mid;
        {
            std::lock_guard<std::mutex> g(m_);
            if (started_ <= 0) {
                error = tr("撮影していません");
                return false;
            }
            {
                std::lock_guard<std::mutex> sg(settingsLock());
                p_.latitude = settings().latitude;
                p_.longitude = settings().longitude;
            }
            p = p_;
            p.dark = dark_;
            mid = started_ + p_.exposure / 2;
            started_ = 0;
        }
        renderSim(p, mid, out, ++frames_);
        out.meta.camera = info_.name;
        out.meta.dateObs = isoTime(mid - p.exposure / 2);
        out.meta.temperature = 18.5;
        return true;
    }

    void abort() override {
        std::lock_guard<std::mutex> g(m_);
        exposing_ = false;
        started_ = 0;
    }

private:
    CameraInfo info_;
    SimParams p_;
    std::mutex m_;
    bool dark_ = false, exposing_ = false;
    double started_ = 0;
    uint32_t frames_ = 0;
};

class SimDriver : public Driver {
public:
    std::string name() const override { return tr("シミュレーター"); }
    bool available(std::string&) override { return true; }
    std::vector<CameraInfo> list(std::string&) override {
        std::vector<CameraInfo> v(2);
        v[0].id = "sim:polar";
        v[0].name = tr("シミュレーター（極軸望遠鏡カメラ）");
        v[0].width = 1280;
        v[0].height = 960;
        v[0].pixelSize = 3.75;
        v[0].bits = 12;
        v[0].note = tr("本物の星（極付近）・極軸のずれ・赤経軸の回転を試せます");
        v[1].id = "sim:color";
        v[1].name = tr("シミュレーター（カラー・主鏡筒）");
        v[1].width = 1920;
        v[1].height = 1080;
        v[1].color = true;
        v[1].bayer = CFAPattern::RGGB;
        v[1].pixelSize = 2.9;
        v[1].bits = 12;
        v[1].cooler = false;
        v[1].note = tr("星野・雲・ホットピクセル・周辺減光（ライブスタック・ダーク・フラット・ドリフト法を試せます）");
        for (auto& c : v) c.driver = name();
        return v;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        std::string err;
        for (const CameraInfo& c : list(err)) {
            if (c.id != id) continue;
            SimParams p;
            p.width = c.width;
            p.height = c.height;
            p.color = c.color;
            if (id == "sim:color") {
                p.view = 1;
                p.fov = 1.6;
                p.pointDec = 5;
                p.pointHA = -10;
                p.exposure = 2;
                p.altError = 8;
                p.azError = -6;
            }
            return std::unique_ptr<Camera>(new SimCamera(c, p));
        }
        error = tr("シミュレーターにこのカメラはありません");
        return nullptr;
    }
};

}  // namespace

namespace detail {
Driver* simulatorDriver() {
    static SimDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
