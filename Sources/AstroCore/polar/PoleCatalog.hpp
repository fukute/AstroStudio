// Stars around the celestial poles (for polar alignment and the camera simulator)
#pragma once

#include <cstddef>

namespace astro {
namespace polar {

struct CatalogStar {
    int hip;        // Hipparcos number
    double ra;      // J2000, degrees
    double dec;     // J2000, degrees
    float mag;      // V
};

struct NamedStar {
    int hip;
    const char* name;   // proper name ("Polaris")
    const char* desig;  // Bayer designation ("α")
};

// sorted by brightness (brightest first)
const CatalogStar* poleStars(size_t& count);
const NamedStar* poleStarNames(size_t& count);

}  // namespace polar
}  // namespace astro
