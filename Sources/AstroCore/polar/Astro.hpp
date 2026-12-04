// Positional astronomy for polar alignment: time, sidereal time, the apparent place of a star (precession,
// nutation, annual aberration), horizontal coordinates and refraction. Accurate to a few arcseconds near the
// poles (enough for polar alignment); all angles in degrees unless named otherwise.
#pragma once

namespace astro {
namespace sky {

struct Vec3 {
    double x = 0, y = 0, z = 0;
};
Vec3 operator+(const Vec3& a, const Vec3& b);
Vec3 operator-(const Vec3& a, const Vec3& b);
Vec3 operator*(const Vec3& a, double k);
double dot(const Vec3& a, const Vec3& b);
Vec3 cross(const Vec3& a, const Vec3& b);
Vec3 normalize(const Vec3& a);
// right-handed rotation of v about the unit axis u by `radians`
Vec3 rotate(const Vec3& v, const Vec3& u, double radians);

constexpr double kDeg = 0.017453292519943295;  // radians per degree
constexpr double kSiderealRate = 7.2921158553e-5;  // Earth's rotation, radians per second (sidereal)

double julianDate(double unixSeconds);            // UTC (UT1 ~ UTC is close enough)
double gmst(double jd);                           // Greenwich mean sidereal time (degrees, 0..360)
double lst(double jd, double longitudeEast);      // local sidereal time (degrees, 0..360)

Vec3 fromRaDec(double ra, double dec);
void toRaDec(const Vec3& v, double& ra, double& dec);  // ra 0..360

// J2000 mean place -> apparent place of the date (equator and equinox of the date): precession (IAU 1976),
// nutation (main terms) and annual aberration
Vec3 apparent(const Vec3& j2000, double jd);
void apparent(double raJ2000, double decJ2000, double jd, double& ra, double& dec);

// hour angle / declination <-> altitude / azimuth (azimuth from north through east)
void toHorizontal(double ha, double dec, double latitude, double& alt, double& az);
void toEquatorial(double alt, double az, double latitude, double& ha, double& dec);

// refraction for a true (geometric) altitude: apparent - true, in arcminutes (Saemundsson; pressure hPa, deg C)
double refraction(double altitude, double pressure = 1010, double temperature = 10);

// the pole star's place: hour angle of Polaris (north) / σ Octantis (south) and its distance from the pole
// (polar scope reticles: the "clock" position)
struct PoleStar {
    double hourAngle = 0;    // degrees, 0..360 (0 = on the meridian above the pole)
    double distance = 0;     // from the pole, arcminutes
    double ra = 0, dec = 0;  // apparent
};
PoleStar poleStar(bool north, double jd, double longitudeEast);

}  // namespace sky
}  // namespace astro
