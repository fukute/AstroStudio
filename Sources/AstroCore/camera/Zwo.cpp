// ZWO ASI cameras through ZWO's SDK (libASICamera2), loaded when the program runs: the SDK is not needed to
// build, and the cameras appear when the library is installed (ZWO's "ASI Camera SDK" / the app's Frameworks).
// The declarations follow ZWO's public header ASICamera2.h.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

#include "camera/Camera.hpp"
#include "i18n/I18n.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace astro {
namespace cam {
namespace {

// ---- ASICamera2.h ------------------------------------------------------------------------------------
enum ASI_BOOL { ASI_FALSE = 0, ASI_TRUE };
enum ASI_BAYER_PATTERN { ASI_BAYER_RG = 0, ASI_BAYER_BG, ASI_BAYER_GR, ASI_BAYER_GB };
enum ASI_IMG_TYPE { ASI_IMG_RAW8 = 0, ASI_IMG_RGB24, ASI_IMG_RAW16, ASI_IMG_Y8, ASI_IMG_END = -1 };
enum ASI_CONTROL_TYPE {
    ASI_GAIN = 0, ASI_EXPOSURE, ASI_GAMMA, ASI_WB_R, ASI_WB_B, ASI_OFFSET, ASI_BANDWIDTHOVERLOAD, ASI_OVERCLOCK,
    ASI_TEMPERATURE, ASI_FLIP, ASI_AUTO_MAX_GAIN, ASI_AUTO_MAX_EXP, ASI_AUTO_TARGET_BRIGHTNESS, ASI_HARDWARE_BIN,
    ASI_HIGH_SPEED_MODE, ASI_COOLER_POWER_PERC, ASI_TARGET_TEMP, ASI_COOLER_ON, ASI_MONO_BIN, ASI_FAN_ON,
    ASI_PATTERN_ADJUST, ASI_ANTI_DEW_HEATER
};
enum ASI_EXPOSURE_STATUS { ASI_EXP_IDLE = 0, ASI_EXP_WORKING, ASI_EXP_SUCCESS, ASI_EXP_FAILED };
enum ASI_ERROR_CODE { ASI_SUCCESS = 0 };

struct ASI_CAMERA_INFO {
    char Name[64];
    int CameraID;
    long MaxHeight;
    long MaxWidth;
    ASI_BOOL IsColorCam;
    ASI_BAYER_PATTERN BayerPattern;
    int SupportedBins[16];
    ASI_IMG_TYPE SupportedVideoFormat[8];
    double PixelSize;
    ASI_BOOL MechanicalShutter;
    ASI_BOOL ST4Port;
    ASI_BOOL IsCoolerCam;
    ASI_BOOL IsUSB3Host;
    ASI_BOOL IsUSB3Camera;
    float ElecPerADU;
    int BitDepth;
    ASI_BOOL IsTriggerCam;
    char Unused[16];
};

struct ASI_CONTROL_CAPS {
    char Name[64];
    char Description[128];
    long MaxValue;
    long MinValue;
    long DefaultValue;
    ASI_BOOL IsAutoSupported;
    ASI_BOOL IsWritable;
    ASI_CONTROL_TYPE ControlType;
    char Unused[32];
};

struct Sdk {
    bool loaded = false;
    std::string path, error;
    int (*GetNum)() = nullptr;
    int (*GetProperty)(ASI_CAMERA_INFO*, int) = nullptr;
    int (*Open)(int) = nullptr;
    int (*Init)(int) = nullptr;
    int (*Close)(int) = nullptr;
    int (*NumControls)(int, int*) = nullptr;
    int (*ControlCaps)(int, int, ASI_CONTROL_CAPS*) = nullptr;
    int (*GetControl)(int, ASI_CONTROL_TYPE, long*, ASI_BOOL*) = nullptr;
    int (*SetControl)(int, ASI_CONTROL_TYPE, long, ASI_BOOL) = nullptr;
    int (*SetROI)(int, int, int, int, ASI_IMG_TYPE) = nullptr;
    int (*StartExp)(int, ASI_BOOL) = nullptr;
    int (*StopExp)(int) = nullptr;
    int (*ExpStatus)(int, ASI_EXPOSURE_STATUS*) = nullptr;
    int (*GetData)(int, unsigned char*, long) = nullptr;
};

std::mutex& sdkLock() {
    static std::mutex m;
    return m;
}

// why: the reason the system gives when the file is there but cannot be loaded
void* loadLibrary(const std::string& path, std::string* why = nullptr) {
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

bool fileExists(const std::string& path) {
    if (path.empty() || path.find_first_of("/\\") == std::string::npos) return false;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        std::fclose(f);
        return true;
    }
    return false;
}

void* symbol(void* lib, const char* name) {
#ifdef _WIN32
    return reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

Sdk& sdk() {
    static Sdk s;
    if (s.loaded) return s;
    std::vector<std::string> paths;
    {
        std::lock_guard<std::mutex> g(settingsLock());
        paths = settings().zwoLibraries;
    }
#ifdef _WIN32
    // next to AstroStudio.exe (the build copies it from ThirdParty/ZWO), then the folders of the PATH
    {
        wchar_t exe[MAX_PATH];
        const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (n > 0 && n < MAX_PATH) {
            std::wstring dir(exe, n);
            dir.erase(dir.find_last_of(L"\\/") + 1);
            dir += L"ASICamera2.dll";
            std::string utf8(WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), -1, nullptr, 0, nullptr, nullptr), '\0');
            WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), -1, utf8.data(), int(utf8.size()), nullptr, nullptr);
            utf8.resize(std::strlen(utf8.c_str()));
            paths.push_back(utf8);
        }
    }
    paths.push_back("ASICamera2.dll");
#elif defined(__APPLE__)
    // tools/install_zwo_sdk.sh puts it in Application Support
    if (const char* home = std::getenv("HOME"))
        paths.push_back(std::string(home) + "/Library/Application Support/AstroStudio/lib/libASICamera2.dylib");
    for (const char* p : {"libASICamera2.dylib", "/usr/local/lib/libASICamera2.dylib", "/opt/homebrew/lib/libASICamera2.dylib",
                          "/Library/Frameworks/libASICamera2.dylib"})
        paths.push_back(p);
#else
    for (const char* p : {"libASICamera2.so", "/usr/local/lib/libASICamera2.so", "/usr/lib/libASICamera2.so"}) paths.push_back(p);
#endif
    void* lib = nullptr;
    std::string failedPath, why;  // the first file that is there but would not load, and the reason
    for (const std::string& p : paths) {
        std::string w;
        if ((lib = loadLibrary(p, &w))) {
            s.path = p;
            break;
        }
        if (failedPath.empty() && fileExists(p)) {
            failedPath = p;
            why = w;
        }
    }
    if (!lib) {
        if (failedPath.empty()) {
#ifdef _WIN32
            s.error = tr("ZWO の SDK（ASICamera2.dll）が見つかりません。SDK の lib\\x64\\ASICamera2.dll を AstroStudio.exe と同じフォルダに置くか、設定でライブラリの場所を指定してください");
#elif defined(__APPLE__)
            s.error = tr("ZWO の SDK（libASICamera2）が見つかりません。tools/install_zwo_sdk.sh で入れるか、設定でライブラリの場所を指定してください");
#else
            s.error = tr("ZWO の SDK（libASICamera2.so）が見つかりません。SDK の lib/x64（Raspberry Pi などは armv8）の libASICamera2.so を /usr/local/lib に入れるか、設定でライブラリの場所を指定してください");
#endif
        } else if (why == "32-bit") {
            s.error = tr("ZWO の SDK（") + failedPath + tr("）は 32 bit 用です。SDK の lib\\x64 の ASICamera2.dll を使ってください");
        } else if (why.find("incompatible architecture") != std::string::npos || why.find("wrong architecture") != std::string::npos) {
            s.error = tr("ZWO の SDK（") + failedPath + tr("）は、この Mac の CPU 用ではありません（Intel 用のライブラリを Apple silicon で使うなど）。"
                      "tools/install_zwo_sdk.sh で両対応のものを入れてください");
        } else if (why.find("libusb") != std::string::npos) {
            s.error = tr("ZWO の SDK に必要な libusb が見つかりません。ターミナルで brew install libusb を実行してください");
        } else {
            s.error = tr("ZWO の SDK（") + failedPath + tr("）を読み込めません: ") + why;
        }
        return s;
    }
    auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(symbol(lib, name));
        return fn != nullptr;
    };
    const bool ok = get(s.GetNum, "ASIGetNumOfConnectedCameras") && get(s.GetProperty, "ASIGetCameraProperty") && get(s.Open, "ASIOpenCamera") &&
                    get(s.Init, "ASIInitCamera") && get(s.Close, "ASICloseCamera") && get(s.NumControls, "ASIGetNumOfControls") &&
                    get(s.ControlCaps, "ASIGetControlCaps") && get(s.GetControl, "ASIGetControlValue") &&
                    get(s.SetControl, "ASISetControlValue") && get(s.SetROI, "ASISetROIFormat") && get(s.StartExp, "ASIStartExposure") &&
                    get(s.StopExp, "ASIStopExposure") && get(s.ExpStatus, "ASIGetExpStatus") && get(s.GetData, "ASIGetDataAfterExp");
    if (!ok) {
        s.error = tr("ZWO の SDK が古いか壊れています（") + s.path + tr("）");
        return s;
    }
    s.loaded = true;
    return s;
}

CFAPattern bayerOf(ASI_BAYER_PATTERN b) {
    switch (b) {
        case ASI_BAYER_RG: return CFAPattern::RGGB;
        case ASI_BAYER_BG: return CFAPattern::BGGR;
        case ASI_BAYER_GR: return CFAPattern::GRBG;
        case ASI_BAYER_GB: return CFAPattern::GBRG;
    }
    return CFAPattern::RGGB;
}

std::string idOf(const ASI_CAMERA_INFO& i) { return "zwo:" + std::to_string(i.CameraID) + ":" + std::string(i.Name); }

class ZwoCamera : public Camera {
public:
    ZwoCamera(const ASI_CAMERA_INFO& asi, const CameraInfo& info) : asi_(asi), info_(info), id_(asi.CameraID) {}
    ~ZwoCamera() override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        if (exposing_) s.StopExp(id_);
        s.Close(id_);
    }
    bool init(std::string& error) {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        if (s.Open(id_) != ASI_SUCCESS || s.Init(id_) != ASI_SUCCESS) {
            error = tr("カメラを開けません（ほかのソフトが使っている？）: ") + info_.name;
            return false;
        }
        int n = 0;
        s.NumControls(id_, &n);
        for (int i = 0; i < n; ++i) {
            ASI_CONTROL_CAPS c{};
            if (s.ControlCaps(id_, i, &c) == ASI_SUCCESS) caps_[c.ControlType] = c;
        }
        // raw 16 bit, full frame
        bits16_ = true;
        if (s.SetROI(id_, int(asi_.MaxWidth) / 8 * 8, int(asi_.MaxHeight) / 2 * 2, 1, ASI_IMG_RAW16) != ASI_SUCCESS) {
            bits16_ = false;
            s.SetROI(id_, int(asi_.MaxWidth) / 8 * 8, int(asi_.MaxHeight) / 2 * 2, 1, ASI_IMG_RAW8);
        }
        s.SetControl(id_, ASI_BANDWIDTHOVERLOAD, caps_.count(ASI_BANDWIDTHOVERLOAD) ? caps_[ASI_BANDWIDTHOVERLOAD].DefaultValue : 40, ASI_FALSE);
        return true;
    }
    const CameraInfo& info() const override { return info_; }

    std::vector<Control> controls() override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        std::vector<Control> out;
        auto value = [&](ASI_CONTROL_TYPE t) {
            long v = 0;
            ASI_BOOL a = ASI_FALSE;
            s.GetControl(id_, t, &v, &a);
            return double(v);
        };
        out.push_back({"exposure", tr("露出時間"), 0.000032, 3600, 0.001, exposure_, true, {}, tr("秒"), ""});
        if (caps_.count(ASI_GAIN))
            out.push_back({"gain", tr("ゲイン"), double(caps_[ASI_GAIN].MinValue), double(caps_[ASI_GAIN].MaxValue), 1, value(ASI_GAIN), true, {}, "", ""});
        if (caps_.count(ASI_OFFSET))
            out.push_back({"offset", tr("オフセット（ブラックレベル）"), double(caps_[ASI_OFFSET].MinValue), double(caps_[ASI_OFFSET].MaxValue), 1,
                           value(ASI_OFFSET), true, {}, "", ""});
        std::vector<std::string> bins;
        for (int b : asi_.SupportedBins)
            if (b > 0) bins.push_back(std::to_string(b) + "×" + std::to_string(b));
        out.push_back({"bin", tr("ビニング"), 0, double(bins.size() - 1), 1, double(binIndex_), true, bins, "", ""});
        out.push_back({"bits", tr("階調"), 0, 1, 1, bits16_ ? 1.0 : 0.0, true, {tr("8 bit（速い）"), "16 bit"}, "", ""});
        if (caps_.count(ASI_TEMPERATURE)) out.push_back({"temperature", tr("センサー温度"), -50, 80, 0.1, value(ASI_TEMPERATURE) / 10.0, false, {}, "℃", ""});
        if (asi_.IsCoolerCam && caps_.count(ASI_TARGET_TEMP)) {
            out.push_back({"cooler", tr("冷却"), 0, 1, 1, value(ASI_COOLER_ON), true, {tr("切"), tr("入")}, "", ""});
            out.push_back({"target", tr("冷却の目標温度"), double(caps_[ASI_TARGET_TEMP].MinValue), double(caps_[ASI_TARGET_TEMP].MaxValue), 1,
                           value(ASI_TARGET_TEMP), true, {}, "℃", ""});
            if (caps_.count(ASI_COOLER_POWER_PERC))
                out.push_back({"cooler_power", tr("冷却の出力"), 0, 100, 1, value(ASI_COOLER_POWER_PERC), false, {}, "%", ""});
        }
        if (caps_.count(ASI_BANDWIDTHOVERLOAD))
            out.push_back({"bandwidth", tr("USB の帯域"), double(caps_[ASI_BANDWIDTHOVERLOAD].MinValue), double(caps_[ASI_BANDWIDTHOVERLOAD].MaxValue), 1,
                           value(ASI_BANDWIDTHOVERLOAD), true, {}, "%", tr("画像が途切れるときは下げます")});
        if (caps_.count(ASI_ANTI_DEW_HEATER)) out.push_back({"dew", tr("結露防止ヒーター"), 0, 1, 1, value(ASI_ANTI_DEW_HEATER), true, {tr("切"), tr("入")}, "", ""});
        return out;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        auto put = [&](ASI_CONTROL_TYPE t, long value) {
            if (s.SetControl(id_, t, value, ASI_FALSE) != ASI_SUCCESS) {
                error = tr("設定できません: ") + id;
                return false;
            }
            return true;
        };
        if (id == "exposure") {
            exposure_ = std::max(0.000032, v);
            return true;
        }
        if (id == "gain") return put(ASI_GAIN, long(v));
        if (id == "offset") return put(ASI_OFFSET, long(v));
        if (id == "cooler") return put(ASI_COOLER_ON, v >= 0.5 ? 1 : 0);
        if (id == "target") return put(ASI_TARGET_TEMP, long(v));
        if (id == "bandwidth") return put(ASI_BANDWIDTHOVERLOAD, long(v));
        if (id == "dew") return put(ASI_ANTI_DEW_HEATER, v >= 0.5 ? 1 : 0);
        if (id == "bin" || id == "bits") {
            std::vector<int> bins;
            for (int b : asi_.SupportedBins)
                if (b > 0) bins.push_back(b);
            if (id == "bin") binIndex_ = std::max(0, std::min(int(bins.size()) - 1, int(v)));
            else bits16_ = v >= 0.5;
            bin_ = bins.empty() ? 1 : bins[size_t(binIndex_)];
            if (s.SetROI(id_, int(asi_.MaxWidth) / bin_ / 8 * 8, int(asi_.MaxHeight) / bin_ / 2 * 2, bin_,
                         bits16_ ? ASI_IMG_RAW16 : ASI_IMG_RAW8) != ASI_SUCCESS) {
                error = tr("このビニング・階調にできません");
                return false;
            }
            return true;
        }
        error = tr("この設定はありません: ") + id;
        return false;
    }

    bool start(double seconds, bool dark, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        exposure_ = std::max(0.000032, seconds);
        s.SetControl(id_, ASI_EXPOSURE, long(exposure_ * 1e6), ASI_FALSE);
        if (s.StartExp(id_, dark ? ASI_TRUE : ASI_FALSE) != ASI_SUCCESS) {
            error = tr("露出を始められません");
            return false;
        }
        exposing_ = true;
        dark_ = dark;
        started_ = std::chrono::steady_clock::now();
        return true;
    }

    State state(double& progress) override {
        std::lock_guard<std::mutex> g(sdkLock());
        if (!exposing_) return State::Idle;
        ASI_EXPOSURE_STATUS st = ASI_EXP_IDLE;
        sdk().ExpStatus(id_, &st);
        progress = std::min(1.0, std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count() / exposure_);
        if (st == ASI_EXP_SUCCESS) return State::Ready;
        if (st == ASI_EXP_FAILED) {
            exposing_ = false;
            lastError = tr("露出に失敗しました（USB の帯域を下げると直ることがあります）");
            return State::Failed;
        }
        return State::Exposing;
    }

    bool download(Image& out, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        const int w = int(asi_.MaxWidth) / bin_ / 8 * 8, h = int(asi_.MaxHeight) / bin_ / 2 * 2;
        const CFAPattern cfa = asi_.IsColorCam && bin_ == 1 ? bayerOf(asi_.BayerPattern) : CFAPattern::None;
        if (bits16_) {
            std::vector<uint16_t> buf(size_t(w) * h);
            if (s.GetData(id_, reinterpret_cast<unsigned char*>(buf.data()), long(buf.size() * 2)) != ASI_SUCCESS) {
                error = tr("画像を受け取れません");
                exposing_ = false;
                return false;
            }
            out = fromRaw16(buf.data(), w, h, cfa);
        } else {
            std::vector<uint8_t> buf(size_t(w) * h);
            if (s.GetData(id_, buf.data(), long(buf.size())) != ASI_SUCCESS) {
                error = tr("画像を受け取れません");
                exposing_ = false;
                return false;
            }
            out = fromRaw8(buf.data(), w, h, cfa);
        }
        exposing_ = false;
        out.meta.camera = info_.name;
        out.meta.exposure = exposure_;
        long v = 0;
        ASI_BOOL a = ASI_FALSE;
        if (s.GetControl(id_, ASI_GAIN, &v, &a) == ASI_SUCCESS) out.meta.gain = double(v);
        if (s.GetControl(id_, ASI_TEMPERATURE, &v, &a) == ASI_SUCCESS) out.meta.temperature = v / 10.0;
        out.meta.imageType = dark_ ? "DARK" : "LIGHT";
        return true;
    }

    void abort() override {
        std::lock_guard<std::mutex> g(sdkLock());
        if (exposing_) sdk().StopExp(id_);
        exposing_ = false;
    }

private:
    ASI_CAMERA_INFO asi_;
    CameraInfo info_;
    int id_;
    std::map<int, ASI_CONTROL_CAPS> caps_;
    double exposure_ = 1.0;
    bool exposing_ = false, dark_ = false, bits16_ = true;
    int bin_ = 1, binIndex_ = 0;
    std::chrono::steady_clock::time_point started_;
};

class ZwoDriver : public Driver {
public:
    std::string name() const override { return "ZWO ASI"; }
    bool available(std::string& note) override {
#if defined(__APPLE__) && TARGET_OS_IPHONE
        // iPhone / iPad: there is no SDK (no USB cameras for apps); the app tells about INDI instead
        (void)note;
        return false;
#else
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        if (!s.loaded) note = s.error;
        return s.loaded;
#endif
    }
    std::vector<CameraInfo> list(std::string& error) override {
        std::vector<CameraInfo> out;
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        if (!s.loaded) {
            error = s.error;
            return out;
        }
        const int n = s.GetNum();
        for (int i = 0; i < n; ++i) {
            ASI_CAMERA_INFO a{};
            if (s.GetProperty(&a, i) != ASI_SUCCESS) continue;
            CameraInfo c;
            c.id = idOf(a);
            c.name = a.Name;
            c.driver = name();
            c.width = int(a.MaxWidth);
            c.height = int(a.MaxHeight);
            c.color = a.IsColorCam == ASI_TRUE;
            c.bayer = c.color ? bayerOf(a.BayerPattern) : CFAPattern::None;
            c.pixelSize = a.PixelSize;
            c.bits = a.BitDepth;
            c.cooler = a.IsCoolerCam == ASI_TRUE;
            out.push_back(c);
            infos_[c.id] = a;
        }
        return out;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        ASI_CAMERA_INFO a{};
        CameraInfo info;
        {
            std::string err;
            bool found = false;
            for (const CameraInfo& c : list(err))
                if (c.id == id) {
                    info = c;
                    found = true;
                }
            if (!found) {
                error = tr("ZWO のカメラが見つかりません");
                return nullptr;
            }
            std::lock_guard<std::mutex> g(sdkLock());
            a = infos_[id];
        }
        auto cam = std::unique_ptr<ZwoCamera>(new ZwoCamera(a, info));
        if (!cam->init(error)) return nullptr;
        return cam;
    }

private:
    std::map<std::string, ASI_CAMERA_INFO> infos_;
};

}  // namespace

namespace detail {
Driver* zwoDriver() {
    static ZwoDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
