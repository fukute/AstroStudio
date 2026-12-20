#include "io/ImageIO.hpp"
#include "io/JpegIO.hpp"

#include <algorithm>

#include "core/FileUtil.hpp"
#include "io/RawIO.hpp"
#include "io/TiffIO.hpp"

namespace astro {

bool isFitsExtension(const std::string& ext) {
    return ext == "fits" || ext == "fit" || ext == "fts";
}

bool isTiffExtension(const std::string& ext) { return ext == "tif" || ext == "tiff"; }

const std::vector<std::string>& supportedExtensions() {
    static const std::vector<std::string> exts = {
        "fits", "fit", "fts", "tif", "tiff",
        // DNG + common camera RAW formats handled by LibRaw
        "dng", "cr2", "cr3", "crw", "nef", "nrw", "arw", "srf", "sr2", "orf", "rw2", "raw",
        "pef", "ptx", "raf", "srw", "3fr", "fff", "iiq", "erf", "mef", "mos", "mrw", "x3f", "kdc", "dcr",
        // pictures as they are (no development)
        "jpg", "jpeg", "jpe", "png",
    };
    return exts;
}

ImagePtr loadImage(const std::string& path, std::string& error) {
    auto img = std::make_shared<Image>();
    const std::string ext = lowerExtension(path);
    bool ok = isFitsExtension(ext) ? readFits(path, *img, error)
            : isTiffExtension(ext) ? readTiff(path, *img, error)
            : isJpegLikeExtension(ext) ? readJpegLike(path, *img, error)
                                   : readRaw(path, *img, error);
    if (!ok) return nullptr;
    return img;
}

bool loadImageHeader(const std::string& path, ImageHeader& out, std::string& error) {
    const std::string ext = lowerExtension(path);
    if (isFitsExtension(ext)) return readFitsHeader(path, out, error);
    if (isTiffExtension(ext)) return readTiffHeader(path, out, error);
    if (isJpegLikeExtension(ext)) return readJpegLikeHeader(path, out, error);
    return readRawHeader(path, out, error);
}

}  // namespace astro
