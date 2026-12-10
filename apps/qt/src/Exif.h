// Shooting data of a photo for the time-lapse (the counterpart of ImageIO on macOS): EXIF of JPEG files and
// of TIFF-based RAW files (DNG, CR2, NEF, ARW, ORF, RW2, PEF …), the header of the core for the rest.
#pragma once

#include <QString>

struct ShootingInfo {
    int width = 0, height = 0;
    double shutter = 0;   // seconds (0: unknown)
    double aperture = 0;  // f-number (0: unknown)
    double iso = 0;
    double time = 0;      // seconds since 1970, local time of the camera (0: unknown)
};

// reads what the file has; for the formats of the core the size and the missing data come from its header
ShootingInfo readShootingInfo(const QString& path, bool coreFormat);

// "2026:12:07 21:30:15" (EXIF), "2026-12-07T21:30:15.25" (FITS) -> seconds since 1970 (local), 0: not a date
double parseShootingTime(const QString& text, const QString& subsec = QString());
