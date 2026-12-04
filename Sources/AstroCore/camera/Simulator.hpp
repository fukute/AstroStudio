// A simulated camera on a simulated mount: the sky around the pole (a polar scope camera, real stars) or a star
// field (a main telescope), with a polar misalignment, the RA axis turned by hand, tracking, clouds, noise, hot
// pixels and vignetting. Physically consistent: a misaligned mount makes the stars drift (drift alignment) and
// turns the sky about the true pole while the camera turns about the mount's axis (polar alignment).
#pragma once

#include <cstdint>

#include "core/Image.hpp"

namespace astro {
namespace cam {

struct SimParams {
    int view = 0;               // 0: the sky around the pole (polar scope camera), 1: a star field (main telescope)
    int width = 1280, height = 960;
    double fov = 11.0;          // degrees across the width
    bool color = false;         // a colour sensor (RGGB mosaic)
    double exposure = 1.0;      // seconds
    double gain = 100;          // 0..500 (x10^(gain/200))
    double offset = 10;         // black level 0..100
    double altError = 30;       // mount axis - true pole, arcminutes (+: the axis is too high)
    double azError = -20;       // arcminutes on the sky (+: the axis is east of the pole)
    double raAngle = 0;         // the RA axis turned by hand (degrees)
    bool tracking = true;
    double trackingStart = 0;   // unix time when tracking started
    double pointHA = 0;         // field: where the telescope points (hour angle, degrees) …
    double pointDec = 0;        // … and declination (mount coordinates)
    double roll = 0;            // the camera turned on its axis (degrees)
    double axisX = 0.04, axisY = -0.03;  // polar camera: the RA axis in the image, from the centre (fraction of the width)
    bool mirror = false;        // a diagonal in the light path
    double clouds = 0;          // 0..1
    double seeing = 1.3;        // star width (sigma, pixels)
    bool dark = false;          // the shutter / the cap closed
    bool flatPanel = false;     // a light panel in front (flats)
    double latitude = 35.0, longitude = 139.0;
    bool refraction = true;     // the atmosphere lifts the stars (as seen from the ground)
};

// one frame (mono or mosaic, 0..1) at `unixTime` (seed: the noise)
void renderSim(const SimParams& p, double unixTime, Image& out, uint32_t seed);

// where the mount's RA axis and the true pole (where it would be seen without the atmosphere) fall in the image
// (polar view; for tests)
bool simAxisPixel(const SimParams& p, double& x, double& y);
bool simPolePixel(const SimParams& p, double unixTime, double& x, double& y);

}  // namespace cam
}  // namespace astro
