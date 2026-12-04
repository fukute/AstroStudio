// AstroStudio document (.astrostudio): an ordinary ZIP archive (stored, no compression) so that
// any ZIP tool can open it:
//   document.json  – the adjustments (processes, masks …) written by the app (UTF-8 JSON)
//   original.fits  – the image the adjustments start from (32 bit float FITS, lossless)
//   preview.jpg    – optional picture of the result (for quick look / other apps)
// The core only stores and reads the parts; the JSON is defined by the app.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/Image.hpp"

namespace astro {

struct ZipItem {
    std::string name;
    std::string sourcePath;           // file to store (used when not empty)
    std::vector<uint8_t> bytes;       // or bytes
};

// Writes a stored (uncompressed) ZIP archive. Items larger than 4 GB are not supported.
bool writeStoredZip(const std::string& path, const std::vector<ZipItem>& items, std::string& error);

struct ZipEntry {
    std::string name;
    uint64_t dataOffset = 0, size = 0;
    uint32_t crc = 0;
    int method = 0;
};
// Lists the entries of a ZIP archive (central directory)
bool listZip(const std::string& path, std::vector<ZipEntry>& out, std::string& error);
// Reads a stored entry into memory / copies it to a file
bool readZipEntry(const std::string& path, const ZipEntry& e, std::vector<uint8_t>& out, std::string& error);
bool extractZipEntry(const std::string& path, const ZipEntry& e, const std::string& dest, std::string& error);

// extra images (the layers of the workspace) are stored as further FITS entries (name: e.g.
// "layers/<id>.fits")
struct DocumentImage {
    std::string name;
    const Image* image = nullptr;
};
bool writeDocument(const std::string& path, const std::string& json, const Image& original,
                   const std::vector<uint8_t>& previewJpeg, std::string& error,
                   const std::vector<DocumentImage>& extra = {});
bool readDocument(const std::string& path, std::string& json, Image& original, std::string& error);
// one of the extra images
bool readDocumentImage(const std::string& path, const std::string& name, Image& out, std::string& error);

uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t n);

}  // namespace astro
