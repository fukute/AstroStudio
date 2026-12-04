#include "polar/Astro.hpp"

#include <cmath>

namespace astro {
namespace sky {

Vec3 operator+(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(const Vec3& a, const Vec3& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(const Vec3& a, double k) { return {a.x * k, a.y * k, a.z * k}; }
double dot(const Vec3& a, const Vec3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(const Vec3& a, const Vec3& b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
Vec3 normalize(const Vec3& a) {
    const double n = std::sqrt(dot(a, a));
    return n > 0 ? a * (1.0 / n) : a;
}
Vec3 rotate(const Vec3& v, const Vec3& u, double t) {
    // Rodrigues
    const double c = std::cos(t), s = std::sin(t);
    return v * c + cross(u, v) * s + u * (dot(u, v) * (1 - c));
}

namespace {
double wrap360(double a) {
    a = std::fmod(a, 360.0);
    return a < 0 ? a + 360.0 : a;
}
// frame rotations (the coordinates of a fixed vector in a frame turned by a)
Vec3 r1(const Vec3& v, double a) {
    const double c = std::cos(a), s = std::sin(a);
    return {v.x, c * v.y + s * v.z, -s * v.y + c * v.z};
}
Vec3 r3(const Vec3& v, double a) {
    const double c = std::cos(a), s = std::sin(a);
    return {c * v.x + s * v.y, -s * v.x + c * v.y, v.z};
}
}  // namespace

double julianDate(double unixSeconds) { return unixSeconds / 86400.0 + 2440587.5; }

double gmst(double jd) {
    const double d = jd - 2451545.0, T = d / 36525.0;
    return wrap360(280.46061837 + 360.98564736629 * d + 0.000387933 * T * T - T * T * T / 38710000.0);
}

double lst(double jd, double lon) { return wrap360(gmst(jd) + lon); }

Vec3 fromRaDec(double ra, double dec) {
    const double a = ra * kDeg, d = dec * kDeg;
    return {std::cos(d) * std::cos(a), std::cos(d) * std::sin(a), std::sin(d)};
}

void toRaDec(const Vec3& v, double& ra, double& dec) {
    const Vec3 u = normalize(v);
    ra = wrap360(std::atan2(u.y, u.x) / kDeg);
    dec = std::asin(std::fmax(-1.0, std::fmin(1.0, u.z))) / kDeg;
}

Vec3 apparent(const Vec3& j2000, double jd) {
    const double T = (jd - 2451545.0) / 36525.0;
    const double as = kDeg / 3600.0;
    // annual aberration (in the J2000 frame: the difference of frames is negligible for it): the direction
    // moves toward Earth's velocity, 20.5" at most
    {
        // the Sun's geometric longitude (low precision) and the obliquity
        const double L0 = 280.46646 + 36000.76983 * T, M = (357.52911 + 35999.05029 * T) * kDeg;
        const double C = (1.914602 - 0.004817 * T) * std::sin(M) + 0.019993 * std::sin(2 * M);
        const double sunLon = (L0 + C) * kDeg;
        const double eps = 23.4392911 * kDeg;
        const double k = 20.49552 * as;
        // Earth's velocity / c in ecliptic coordinates (ecliptic longitude sunLon - 90)
        const Vec3 ve{k * std::sin(sunLon), -k * std::cos(sunLon), 0};
        const Vec3 v{ve.x, ve.y * std::cos(eps), ve.y * std::sin(eps)};  // to equatorial
        Vec3 u = normalize(j2000 + v);
        // precession (Lieske 1977): J2000 -> mean equator and equinox of the date
        const double zeta = (2306.2181 * T + 0.30188 * T * T + 0.017998 * T * T * T) * as;
        const double z = (2306.2181 * T + 1.09468 * T * T + 0.018203 * T * T * T) * as;
        const double theta = (2004.3109 * T - 0.42665 * T * T - 0.041833 * T * T * T) * as;
        u = r3(u, -zeta);
        // R2(theta): about the y axis
        {
            const double c = std::cos(theta), s = std::sin(theta);
            u = {c * u.x - s * u.z, u.y, s * u.x + c * u.z};
        }
        u = r3(u, -z);
        // nutation (main terms): mean -> true equator and equinox of the date
        const double Om = (125.04452 - 1934.136261 * T) * kDeg, Ls = (280.4665 + 36000.7698 * T) * kDeg,
                     Lm = (218.3165 + 481267.8813 * T) * kDeg;
        const double dpsi = (-17.20 * std::sin(Om) - 1.32 * std::sin(2 * Ls) - 0.23 * std::sin(2 * Lm) + 0.21 * std::sin(2 * Om)) * as;
        const double deps = (9.20 * std::cos(Om) + 0.57 * std::cos(2 * Ls) + 0.10 * std::cos(2 * Lm) - 0.09 * std::cos(2 * Om)) * as;
        const double eps0 = (23.43929111 - 0.013004167 * T) * kDeg;
        u = r1(u, eps0);
        u = r3(u, -dpsi);
        u = r1(u, -(eps0 + deps));
        return normalize(u);
    }
}

void apparent(double ra0, double dec0, double jd, double& ra, double& dec) { toRaDec(apparent(fromRaDec(ra0, dec0), jd), ra, dec); }

void toHorizontal(double ha, double dec, double lat, double& alt, double& az) {
    const double H = ha * kDeg, d = dec * kDeg, p = lat * kDeg;
    const double sa = std::sin(p) * std::sin(d) + std::cos(p) * std::cos(d) * std::cos(H);
    alt = std::asin(std::fmax(-1.0, std::fmin(1.0, sa))) / kDeg;
    az = wrap360(std::atan2(-std::cos(d) * std::sin(H), std::sin(d) * std::cos(p) - std::cos(d) * std::sin(p) * std::cos(H)) / kDeg);
}

void toEquatorial(double alt, double az, double lat, double& ha, double& dec) {
    const double a = alt * kDeg, A = az * kDeg, p = lat * kDeg;
    const double sd = std::sin(p) * std::sin(a) + std::cos(p) * std::cos(a) * std::cos(A);
    dec = std::asin(std::fmax(-1.0, std::fmin(1.0, sd))) / kDeg;
    ha = wrap360(std::atan2(-std::cos(a) * std::sin(A), std::sin(a) * std::cos(p) - std::cos(a) * std::sin(p) * std::cos(A)) / kDeg);
}

double refraction(double h, double pressure, double temperature) {
    if (h < -1.0) return 0;
    const double r = 1.02 / std::tan((h + 10.3 / (h + 5.11)) * kDeg);  // arcmin
    return r * (pressure / 1010.0) * (283.0 / (273.0 + temperature));
}

PoleStar poleStar(bool north, double jd, double lon) {
    PoleStar p;
    // Polaris (HIP 11767) / σ Octantis (HIP 104382), J2000
    const Vec3 s = apparent(fromRaDec(north ? 37.95456 : 317.19518, north ? 89.26411 : -88.95650), jd);
    toRaDec(s, p.ra, p.dec);
    p.distance = (90.0 - std::fabs(p.dec)) * 60.0;
    p.hourAngle = wrap360(lst(jd, lon) - p.ra);
    return p;
}

}  // namespace sky
}  // namespace astro
