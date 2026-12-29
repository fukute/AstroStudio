// The camera makers' SDKs are libraries the user installs; they are loaded when the program runs (Zwo.cpp,
// PlayerOne.cpp), so none is needed to build.
#pragma once

#include <cstdio>
#include <cstring>
#include <string>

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
    HMODULE lib = LoadLibraryW(wide.c_str());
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

}  // namespace cam
}  // namespace astro
