// Platform helpers. All paths in the core are UTF-8 strings.
// On Windows, UTF-8 paths are converted to wide strings so that Japanese
// folder names work with the Visual Studio C runtime.
#pragma once

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include "i18n/I18n.hpp"

namespace astro {

inline std::filesystem::path u8path(const std::string& s) {
#if defined(_WIN32)
    return std::filesystem::u8path(s);
#else
    return std::filesystem::path(s);
#endif
}

inline std::string pathToUtf8(const std::filesystem::path& p) {
#if defined(_WIN32)
    auto u = p.u8string();
    return std::string(u.begin(), u.end());
#else
    return p.string();
#endif
}

inline FILE* openFile(const std::string& path, const char* mode) {
#if defined(_WIN32)
    std::wstring wmode(mode, mode + std::char_traits<char>::length(mode));
    return _wfopen(u8path(path).wstring().c_str(), wmode.c_str());
#else
    return std::fopen(path.c_str(), mode);
#endif
}

// 64-bit seek (files larger than 2 GB)
inline bool seekFile(FILE* f, uint64_t offset) {
#if defined(_WIN32)
    return _fseeki64(f, static_cast<__int64>(offset), SEEK_SET) == 0;
#else
    return fseeko(f, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
}

inline std::string fileStem(const std::string& path) { return pathToUtf8(u8path(path).stem()); }
inline std::string fileName(const std::string& path) { return pathToUtf8(u8path(path).filename()); }

inline std::string lowerExtension(const std::string& path) {
    std::string e = pathToUtf8(u8path(path).extension());
    for (auto& ch : e) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (!e.empty() && e[0] == '.') e.erase(0, 1);
    return e;
}

inline std::string joinPath(const std::string& a, const std::string& b) {
    return pathToUtf8(u8path(a) / u8path(b));
}

inline bool makeDirectories(const std::string& dir, std::string& error) {
    std::error_code ec;
    std::filesystem::create_directories(u8path(dir), ec);
    if (ec) {
        error = tr("フォルダを作成できません: ") + dir + " (" + ec.message() + ")";
        return false;
    }
    return true;
}

}  // namespace astro
