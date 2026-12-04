// Polar alignment: plate solving the sky around the celestial pole (Hipparcos stars of |dec| >= 70°), the mount's
// RA axis found from two solutions with the axis turned between them, the error of the axis in altitude and
// azimuth (with or without atmospheric refraction), and the drift method's relation between the declination
// drift of a star and the error of the axis.
#pragma once

#include <string>
#include <vector>

#include "algo/StarDetect.hpp"
#include "polar/Astro.hpp"

namespace astro {
namespace polar {

// a plate solution: pixel <-> apparent place (equator and equinox of the date), gnomonic about a tangent point;
// standard coordinates (ξ toward east, η toward north, radians) = m · (x, y, 1)
struct Wcs {
    bool valid = false;
    double ra0 = 0, dec0 = 90;  // the tangent point (degrees)
    double m[6] = {0, 0, 0, 0, 0, 0};
    int width = 0, height = 0;

    bool toSky(double x, double y, sky::Vec3& v) const;
    bool toSky(double x, double y, double& ra, double& dec) const;
    bool toPixel(const sky::Vec3& v, double& x, double& y) const;
    bool toPixel(double ra, double dec, double& x, double& y) const;
    double scale() const;     // arcseconds per pixel
    double rotation() const;  // degrees: the position angle of the image's up direction (north through east)
    bool mirrored() const;    // the sky seen mirrored (a diagonal in the light path)
};

struct SolveOptions {
    double unixTime = 0;
    double latitude = 35, longitude = 139;
    double fov = 0;             // degrees across the width (0: unknown, several are tried)
    double searchRadius = 0;    // degrees from the pole where the field's centre may be (0: automatic)
    const Wcs* hint = nullptr;  // the last solution: tried first (live), a blind search only if it fails
    int maxStars = 250;
};

struct SolvedStar {
    double x = 0, y = 0;     // in the image (detected)
    double ra = 0, dec = 0;  // apparent
    float mag = 0;
    int hip = 0;
    std::string name;        // Polaris, Yildun … when it has one
};

struct SolveResult {
    bool ok = false;
    std::string message;
    Wcs wcs;
    int detected = 0, matched = 0;
    int expected = 0;        // catalogue stars that fall in the picture
    double chance = 0;       // log10 of the probability that as many matches happen by chance (random stars)
    double rms = 0;          // pixels
    double fov = 0;          // degrees across the width
    double centerRa = 0, centerDec = 0;
    double seconds = 0;      // time taken
    bool fromHint = false;
    std::vector<SolvedStar> stars;  // the matched catalogue stars, brightest first
};

SolveResult solve(const StarField& stars, int width, int height, const SolveOptions& o);
SolveResult solve(const Image& img, const SolveOptions& o, StarField* detected = nullptr);

// the pixel that points at the same place of the sky in both solutions (the RA axis, when the mount was turned
// about it between them); angle: how far it was turned (degrees)
bool axisPixel(const Wcs& a, const Wcs& b, double& x, double& y, double& angle);

// where the axis should point (apparent place): the celestial pole of the date, or (refraction) the place whose
// light is seen at the pole's direction — so that the mount's axis itself points at the true pole
void poleTarget(double unixTime, double latitude, double longitude, bool refraction, double& ra, double& dec);

struct PolarError {
    bool ok = false;
    double alt = 0, az = 0, total = 0;  // arcminutes: + the axis is too high / east of the target
    double axisRa = 0, axisDec = 0;     // where the axis points (apparent)
    double targetRa = 0, targetDec = 0;
    bool targetVisible = false;
    double targetX = 0, targetY = 0;    // the target in the image (the axis pixel must come onto it)
    bool poleVisible = false;
    double poleX = 0, poleY = 0;        // the celestial pole in the image
    double upX = 0, upY = -1;           // image directions of higher altitude …
    double eastX = 1, eastY = 0;        // … and of the azimuth toward east, at the axis pixel
    double refraction = 0;              // arcminutes at the pole's altitude
};

PolarError polarError(const Wcs& w, double axisX, double axisY, double unixTime, double latitude, double longitude,
                      bool refraction);

// drift method: the declination drift (arcseconds per minute, + toward north) of a star at hour angle `ha`
// (degrees, + west) and declination `dec` = kAlt · altitude error + kAz · azimuth error (arcminutes; + the axis
// too high / east of the visible pole)
void driftCoefficients(double ha, double dec, double latitude, double& kAlt, double& kAz);
// … plus this drift (″/min) that refraction adds as the star rises or sets (large low in the east or west)
double driftRefraction(double ha, double dec, double latitude);

}  // namespace polar
}  // namespace astro
