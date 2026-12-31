// The camera makers' SDKs are libraries the user installs; they are loaded when the program runs (Zwo.cpp,
// PlayerOne.cpp, Qhy.cpp, Svbony.cpp, Touptek.cpp), so none is needed to build.
#pragma once

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <mutex>
#include <string>
#include <vector>

#include "camera/Camera.hpp"
#include "i18n/I18n.hpp"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace astro {
namespace cam {

// why: the reason the system gives when the file is there but cannot be loaded
inline void* loadLibrary(const std::string& path, std::string* why = nullptr) {
#ifdef _WIN32
    // (UTF-8 paths: folders with Japanese names)
    std::wstring wide(MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, wide.data(), int(wide.size()));
    // (a full path: the libraries it needs are looked for next to it, not next to the program)
    const bool full = path.size() > 2 && (path[1] == ':' || path.compare(0, 2, "\\\\") == 0) && path.find('/') == std::string::npos;
    HMODULE lib = LoadLibraryExW(wide.c_str(), nullptr, full ? LOAD_WITH_ALTERED_SEARCH_PATH : 0);
    if (!lib && why) {
        const DWORD code = GetLastError();
        *why = code == ERROR_BAD_EXE_FORMAT ? "32-bit" : code == ERROR_MOD_NOT_FOUND ? "not found" : "error " + std::to_string(code);
    }
    return reinterpret_cast<void*>(lib);
#else
    void* lib = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!lib && why) {
        const char* e = dlerror();
        *why = e ? e : "";
    }
    return lib;
#endif
}

inline bool fileExists(const std::string& path) {
    if (path.empty() || path.find_first_of("/\\") == std::string::npos) return false;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fclose(f);
        return true;
    }
    return false;
}

inline void* symbol(void* lib, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

#ifdef _WIN32
// the path of a library in the folder of the program ("" when it cannot be told)
inline std::string besideProgram(const wchar_t* name) {
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return std::string();
    std::wstring path(exe, n);
    path.erase(path.find_last_of(L"\\/") + 1);
    path += name;
    std::string utf8(WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8.data(), int(utf8.size()), nullptr, nullptr);
    utf8.resize(std::strlen(utf8.c_str()));
    return utf8;
}
#endif

// Where the library of an SDK may be: the folders of the settings, next to the program, the usual places.
// name: "qhyccd" -> qhyccd.dll, libqhyccd.dylib, libqhyccd.so
inline std::vector<std::string> librarySearch(const std::string& name) {
    std::vector<std::string> folders, paths;
    {
        std::lock_guard<std::mutex> g(settingsLock());
        folders = settings().sdkFolders;
    }
#ifdef _WIN32
    const std::string file = name + ".dll", slash = "\\";
#elif defined(__APPLE__)
    const std::string file = "lib" + name + ".dylib", slash = "/";
#else
    const std::string file = "lib" + name + ".so", slash = "/";
#endif
    for (std::string f : folders) {
        if (f.empty()) continue;
#ifdef _WIN32
        for (char& c : f)
            if (c == '/') c = '\\';
#endif
        for (const char* sub : {"", "x64", "lib"}) paths.push_back(f + slash + (*sub ? sub + slash : std::string()) + file);
    }
#ifdef _WIN32
    const std::string own = besideProgram(std::wstring(file.begin(), file.end()).c_str());  // (the names are ASCII)
    if (!own.empty()) paths.push_back(own);
    paths.push_back(file);
#else
#ifdef __APPLE__
    if (const char* home = std::getenv("HOME")) paths.push_back(std::string(home) + "/Library/Application Support/AstroStudio/lib/" + file);
    paths.push_back("/opt/homebrew/lib/" + file);
#else
    paths.push_back("/usr/lib/" + file);
#endif
    paths.push_back(file);
    paths.push_back("/usr/local/lib/" + file);
#endif
    return paths;
}

// An SDK library loaded once. error: why a library that is there did not load ("": not installed)
struct SdkLibrary {
    void* lib = nullptr;
    std::string path, error;
    bool load(const std::string& name) {
        if (lib) return true;
        error.clear();
#if defined(__linux__) && !defined(__ANDROID__)
        // (SVBONY's library uses libusb without saying so)
        static void* const usb = dlopen("libusb-1.0.so.0", RTLD_NOW | RTLD_GLOBAL);
        (void)usb;
#endif
        for (const std::string& p : librarySearch(name)) {
            std::string why;
            if ((lib = loadLibrary(p, &why))) {
                path = p;
                return true;
            }
            if (error.empty() && fileExists(p))
                error = why == "32-bit" ? p + tr(" は 32 bit 用です。64 bit（x64）のものを使ってください") : p + tr(" を読み込めません: ") + why;
        }
        return false;
    }
    template <class F>
    bool get(F& fn, const std::string& name) const {
        fn = reinterpret_cast<F>(symbol(lib, name.c_str()));
        return fn != nullptr;
    }
};

}  // namespace cam
}  // namespace astro
