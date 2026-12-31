// Player One cameras through Player One's SDK (PlayerOneCamera), loaded when the program runs: the SDK is not
// needed to build, and the cameras appear when the library is installed. The declarations follow the public
// header PlayerOneCamera.h (V3.10).
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <type_traits>
#include <vector>

#include "camera/Camera.hpp"
#include "camera/SdkLibrary.hpp"
#include "i18n/I18n.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace astro {
namespace cam {
namespace {

// ---- PlayerOneCamera.h -------------------------------------------------------------------------------
enum POABool { POA_FALSE = 0, POA_TRUE };
enum POABayerPattern { POA_BAYER_RG = 0, POA_BAYER_BG, POA_BAYER_GR, POA_BAYER_GB, POA_BAYER_MONO = -1 };
enum POAImgFormat { POA_RAW8 = 0, POA_RAW16, POA_RGB24, POA_MONO8, POA_END = -1 };
enum POACameraState { STATE_CLOSED = 0, STATE_OPENED, STATE_EXPOSING };
enum POAValueType { VAL_INT = 0, VAL_FLOAT, VAL_BOOL };
enum POAConfig {
    POA_EXPOSURE = 0, POA_GAIN, POA_HARDWARE_BIN, POA_TEMPERATURE, POA_WB_R, POA_WB_G, POA_WB_B, POA_OFFSET,
    POA_AUTOEXPO_MAX_GAIN, POA_AUTOEXPO_MAX_EXPOSURE, POA_AUTOEXPO_BRIGHTNESS, POA_GUIDE_NORTH, POA_GUIDE_SOUTH,
    POA_GUIDE_EAST, POA_GUIDE_WEST, POA_EGAIN, POA_COOLER_POWER, POA_TARGET_TEMP, POA_COOLER, POA_HEATER,
    POA_HEATER_POWER, POA_FAN_POWER, POA_FLIP_NONE, POA_FLIP_HORI, POA_FLIP_VERT, POA_FLIP_BOTH, POA_FRAME_LIMIT,
    POA_HQI, POA_USB_BANDWIDTH_LIMIT, POA_PIXEL_BIN_SUM, POA_MONO_BIN, POA_EXP
};
constexpr int POA_OK = 0;

struct POACameraProperties {
    char cameraModelName[256];
    char userCustomID[16];
    int cameraID;
    int maxWidth;
    int maxHeight;
    int bitDepth;
    POABool isColorCamera;
    POABool isHasST4Port;
    POABool isHasCooler;
    POABool isUSB3Speed;
    POABayerPattern bayerPattern;
    double pixelSize;
    char SN[64];
    char sensorModelName[32];
    char localPath[256];
    int bins[8];
    POAImgFormat imgFormats[8];
    POABool isSupportHardBin;
    int pID;
    char reserved[248];
};

union POAConfigValue {
    long intValue;
    double floatValue;
    POABool boolValue;
};

struct POAConfigAttributes {
    POABool isSupportAuto;
    POABool isWritable;
    POABool isReadable;
    POAConfig configID;
    POAValueType valueType;
    POAConfigValue maxValue;
    POAConfigValue minValue;
    POAConfigValue defaultValue;
    char szConfName[64];
    char szDescription[128];
    char reserved[64];
};

struct Sdk {
    bool loaded = false, missing = false;  // missing: no library file was found
    std::string path, error;
    int (*GetCount)() = nullptr;
    int (*GetProperties)(int, POACameraProperties*) = nullptr;
    int (*Open)(int) = nullptr;
    int (*Init)(int) = nullptr;
    int (*Close)(int) = nullptr;
    int (*ConfigsCount)(int, int*) = nullptr;
    int (*ConfigAttributes)(int, int, POAConfigAttributes*) = nullptr;
    int (*SetConfig)(int, POAConfig, POAConfigValue, POABool) = nullptr;
    int (*GetConfig)(int, POAConfig, POAConfigValue*, POABool*) = nullptr;
    int (*SetStart)(int, int, int) = nullptr;
    int (*SetSize)(int, int, int) = nullptr;
    int (*GetSize)(int, int*, int*) = nullptr;
    int (*SetBin)(int, int) = nullptr;
    int (*SetFormat)(int, POAImgFormat) = nullptr;
    int (*Start)(int, POABool) = nullptr;
    int (*Stop)(int) = nullptr;
    int (*GetState)(int, POACameraState*) = nullptr;
    int (*ImageReady)(int, POABool*) = nullptr;
    int (*GetData)(int, unsigned char*, long, int) = nullptr;
};

std::mutex& sdkLock() {
    static std::mutex m;
    return m;
}

Sdk& sdk() {
    static Sdk s;
    if (s.loaded) return s;
    std::vector<std::string> paths;
    {
        std::lock_guard<std::mutex> g(settingsLock());
        paths = settings().playerOneLibraries;
    }
    for (std::string& p : librarySearch("PlayerOneCamera")) paths.push_back(std::move(p));  // (the folders of the settings)
#ifdef _WIN32
    if (const std::string own = besideProgram(L"PlayerOneCamera.dll"); !own.empty()) paths.push_back(own);
    paths.push_back("PlayerOneCamera.dll");
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"))
        paths.push_back(std::string(home) + "/Library/Application Support/AstroStudio/lib/libPlayerOneCamera.dylib");
    for (const char* p : {"libPlayerOneCamera.dylib", "/usr/local/lib/libPlayerOneCamera.dylib", "/opt/homebrew/lib/libPlayerOneCamera.dylib"})
        paths.push_back(p);
#else
    for (const char* p : {"libPlayerOneCamera.so", "/usr/local/lib/libPlayerOneCamera.so", "/usr/lib/libPlayerOneCamera.so"}) paths.push_back(p);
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
    s.missing = !lib && failedPath.empty();
    if (!lib) {
        if (failedPath.empty()) {
#ifdef _WIN32
            s.error = tr("Player One の SDK（PlayerOneCamera.dll）が見つかりません。SDK の lib\\x64\\PlayerOneCamera.dll を AstroStudio.exe と同じフォルダに置くか、設定でライブラリの場所を指定してください");
#else
            s.error = tr("Player One の SDK（libPlayerOneCamera）が見つかりません。SDK のライブラリを /usr/local/lib に入れるか、設定でライブラリの場所を指定してください");
#endif
        } else if (why == "32-bit") {
            s.error = tr("Player One の SDK（") + failedPath + tr("）は 32 bit 用です。SDK の lib\\x64 の PlayerOneCamera.dll を使ってください");
        } else {
            s.error = tr("Player One の SDK（") + failedPath + tr("）を読み込めません: ") + why;
        }
        return s;
    }
    auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(symbol(lib, name));
        return fn != nullptr;
    };
    const bool ok = get(s.GetCount, "POAGetCameraCount") && get(s.GetProperties, "POAGetCameraProperties") && get(s.Open, "POAOpenCamera") &&
                    get(s.Init, "POAInitCamera") && get(s.Close, "POACloseCamera") && get(s.ConfigsCount, "POAGetConfigsCount") &&
                    get(s.ConfigAttributes, "POAGetConfigAttributes") && get(s.SetConfig, "POASetConfig") && get(s.GetConfig, "POAGetConfig") &&
                    get(s.SetStart, "POASetImageStartPos") && get(s.SetSize, "POASetImageSize") && get(s.GetSize, "POAGetImageSize") &&
                    get(s.SetBin, "POASetImageBin") && get(s.SetFormat, "POASetImageFormat") && get(s.Start, "POAStartExposure") &&
                    get(s.Stop, "POAStopExposure") && get(s.GetState, "POAGetCameraState") && get(s.ImageReady, "POAImageReady") &&
                    get(s.GetData, "POAGetImageData");
    if (!ok) {
        s.error = tr("Player One の SDK が古いか壊れています（") + s.path + tr("）");
        return s;
    }
    s.loaded = true;
    return s;
}

CFAPattern bayerOf(const POACameraProperties& p) {
    if (p.isColorCamera != POA_TRUE) return CFAPattern::None;
    switch (p.bayerPattern) {
        case POA_BAYER_RG: return CFAPattern::RGGB;
        case POA_BAYER_BG: return CFAPattern::BGGR;
        case POA_BAYER_GR: return CFAPattern::GRBG;
        case POA_BAYER_GB: return CFAPattern::GBRG;
        case POA_BAYER_MONO: break;
    }
    return CFAPattern::None;
}

std::string nameOf(const POACameraProperties& p) {
    // the user's own name of the camera follows the model: "Mars-C [Juno]" (the SDK may have added it already)
    const std::string model(p.cameraModelName, strnlen(p.cameraModelName, sizeof p.cameraModelName));
    const std::string own(p.userCustomID, strnlen(p.userCustomID, sizeof p.userCustomID));
    return own.empty() || model.find(own) != std::string::npos ? model : model + " [" + own + "]";
}

// (the serial number: the same camera after it is plugged in again)
std::string idOf(const POACameraProperties& p) {
    const std::string sn(p.SN, strnlen(p.SN, sizeof p.SN));
    return "playerone:" + (sn.empty() ? std::to_string(p.cameraID) : sn);
}

class PlayerOneCamera : public Camera {
public:
    PlayerOneCamera(const POACameraProperties& props, const CameraInfo& info) : props_(props), info_(info), id_(props.cameraID) {}
    ~PlayerOneCamera() override {
        std::lock_guard<std::mutex> g(sdkLock());
        if (!opened_) return;
        if (exposing_) sdk().Stop(id_);
        sdk().Close(id_);
    }
    bool init(std::string& error) {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        opened_ = s.Open(id_) == POA_OK;
        if (!opened_ || s.Init(id_) != POA_OK) {
            error = tr("カメラを開けません（ほかのソフトが使っている？）: ") + info_.name;
            return false;
        }
        int n = 0;
        s.ConfigsCount(id_, &n);
        for (int i = 0; i < n; ++i) {
            POAConfigAttributes a{};
            if (s.ConfigAttributes(id_, i, &a) == POA_OK) caps_[a.configID] = a;
        }
        for (int b : props_.bins) {
            if (b <= 0) break;
            bins_.push_back(b);
        }
        if (bins_.empty()) bins_.push_back(1);
        // binned frames of colour cameras keep their mosaic, and the mean (not the sum)
        put(POA_MONO_BIN, 0);
        put(POA_PIXEL_BIN_SUM, 0);
        if (!frameFormat(0, true) && !frameFormat(0, false)) {
            error = tr("このビニング・階調にできません");
            return false;
        }
        return true;
    }
    const CameraInfo& info() const override { return info_; }

    std::vector<Control> controls() override {
        std::lock_guard<std::mutex> g(sdkLock());
        std::vector<Control> out;
        auto low = [&](POAConfig c) { return number(caps_[c], caps_[c].minValue); };
        auto high = [&](POAConfig c) { return number(caps_[c], caps_[c].maxValue); };
        const double longest = caps_.count(POA_EXPOSURE) ? high(POA_EXPOSURE) / 1e6 : 2000;
        out.push_back({"exposure", tr("露出時間"), 0.00001, longest, 0.001, exposure_, true, {}, tr("秒"), ""});
        if (caps_.count(POA_GAIN)) out.push_back({"gain", tr("ゲイン"), low(POA_GAIN), high(POA_GAIN), 1, value(POA_GAIN), true, {}, "", ""});
        if (caps_.count(POA_OFFSET))
            out.push_back({"offset", tr("オフセット（ブラックレベル）"), low(POA_OFFSET), high(POA_OFFSET), 1, value(POA_OFFSET), true, {}, "", ""});
        std::vector<std::string> bins;
        for (int b : bins_) bins.push_back(std::to_string(b) + "×" + std::to_string(b));
        out.push_back({"bin", tr("ビニング"), 0, double(bins.size() - 1), 1, double(binIndex_), true, bins, "", ""});
        out.push_back({"bits", tr("階調"), 0, 1, 1, bits16_ ? 1.0 : 0.0, true, {tr("8 bit（速い）"), "16 bit"}, "", ""});
        if (caps_.count(POA_TEMPERATURE))
            out.push_back({"temperature", tr("センサー温度"), -50, 80, 0.1, value(POA_TEMPERATURE), false, {}, "℃", ""});
        if (props_.isHasCooler == POA_TRUE && caps_.count(POA_COOLER)) {
            out.push_back({"cooler", tr("冷却"), 0, 1, 1, value(POA_COOLER), true, {tr("切"), tr("入")}, "", ""});
            if (caps_.count(POA_TARGET_TEMP))
                out.push_back({"target", tr("冷却の目標温度"), low(POA_TARGET_TEMP), high(POA_TARGET_TEMP), 1, value(POA_TARGET_TEMP), true, {}, "℃", ""});
            if (caps_.count(POA_COOLER_POWER))
                out.push_back({"cooler_power", tr("冷却の出力"), 0, 100, 1, value(POA_COOLER_POWER), false, {}, "%", ""});
        }
        if (caps_.count(POA_USB_BANDWIDTH_LIMIT))
            out.push_back({"bandwidth", tr("USB の帯域"), low(POA_USB_BANDWIDTH_LIMIT), high(POA_USB_BANDWIDTH_LIMIT), 1,
                           value(POA_USB_BANDWIDTH_LIMIT), true, {}, "%", tr("画像が途切れるときは下げます")});
        if (props_.isHasCooler == POA_TRUE && caps_.count(POA_HEATER_POWER))
            out.push_back({"dew", tr("結露防止ヒーター"), low(POA_HEATER_POWER), high(POA_HEATER_POWER), 1, value(POA_HEATER_POWER), true, {}, "%", ""});
        return out;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        if (id == "exposure") {
            exposure_ = std::max(0.00001, v);
            return true;
        }
        if (id == "bin" || id == "bits") {
            const int bin = id == "bin" ? std::max(0, std::min(int(bins_.size()) - 1, int(v))) : binIndex_;
            const bool deep = id == "bits" ? v >= 0.5 : bits16_;
            const int bin0 = binIndex_;
            const bool deep0 = bits16_;
            if (frameFormat(bin, deep)) return true;
            frameFormat(bin0, deep0);
            error = tr("このビニング・階調にできません");
            return false;
        }
        static const std::map<std::string, POAConfig> known = {{"gain", POA_GAIN},     {"offset", POA_OFFSET},
                                                               {"cooler", POA_COOLER}, {"target", POA_TARGET_TEMP},
                                                               {"bandwidth", POA_USB_BANDWIDTH_LIMIT}, {"dew", POA_HEATER_POWER}};
        const auto it = known.find(id);
        if (it == known.end()) {
            error = tr("この設定はありません: ") + id;
            return false;
        }
        if (!put(it->second, v)) {
            error = tr("設定できません: ") + id;
            return false;
        }
        return true;
    }

    // (these cameras have no shutter: a dark is taken with the cap on)
    bool start(double seconds, bool dark, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        exposure_ = std::max(0.00001, seconds);
        if (!put(POA_EXPOSURE, exposure_ * 1e6) || sdk().Start(id_, POA_TRUE) != POA_OK) {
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
        const double passed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
        progress = std::min(1.0, passed / exposure_);
        // the state is asked first: a frame that arrives between the two questions is seen as ready
        POACameraState st = STATE_EXPOSING;
        const bool answered = sdk().GetState(id_, &st) == POA_OK;
        POABool ready = POA_FALSE;
        if (sdk().ImageReady(id_, &ready) == POA_OK && ready == POA_TRUE) return State::Ready;
        if (!answered || (st != STATE_EXPOSING && passed > exposure_ + 2)) {
            sdk().Stop(id_);
            exposing_ = false;
            lastError = tr("露出に失敗しました（USB の帯域を下げると直ることがあります）");
            return State::Failed;
        }
        return State::Exposing;
    }

    bool download(Image& out, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        const size_t n = size_t(width_) * size_t(height_);
        const CFAPattern cfa = bayerOf(props_);
        std::vector<uint16_t> deep(bits16_ ? n : 0);
        std::vector<uint8_t> shallow(bits16_ ? 0 : n);
        unsigned char* data = bits16_ ? reinterpret_cast<unsigned char*>(deep.data()) : shallow.data();
        const bool ok = s.GetData(id_, data, long(bits16_ ? n * 2 : n), 5000) == POA_OK;
        exposing_ = false;
        if (!ok) {
            s.Stop(id_);
            error = tr("画像を受け取れません");
            return false;
        }
        out = bits16_ ? fromRaw16(deep.data(), width_, height_, cfa) : fromRaw8(shallow.data(), width_, height_, cfa);
        out.meta.camera = info_.name;
        out.meta.exposure = exposure_;
        if (caps_.count(POA_GAIN)) out.meta.gain = value(POA_GAIN);
        if (caps_.count(POA_TEMPERATURE)) out.meta.temperature = value(POA_TEMPERATURE);
        out.meta.imageType = dark_ ? "DARK" : "LIGHT";
        return true;
    }

    void abort() override {
        std::lock_guard<std::mutex> g(sdkLock());
        if (exposing_) sdk().Stop(id_);
        exposing_ = false;
    }

private:
    static double number(const POAConfigAttributes& a, const POAConfigValue& v) {
        return a.valueType == VAL_FLOAT ? v.floatValue : a.valueType == VAL_BOOL ? (v.boolValue == POA_TRUE ? 1 : 0) : double(v.intValue);
    }
    double value(POAConfig c) {
        POAConfigValue v{};
        POABool automatic = POA_FALSE;
        if (sdk().GetConfig(id_, c, &v, &automatic) != POA_OK) return 0;
        return number(caps_[c], v);
    }
    bool put(POAConfig c, double x) {
        const auto it = caps_.find(c);
        if (it == caps_.end()) return false;
        POAConfigValue v{};
        if (it->second.valueType == VAL_FLOAT) v.floatValue = x;
        else if (it->second.valueType == VAL_BOOL) v.boolValue = x >= 0.5 ? POA_TRUE : POA_FALSE;
        else v.intValue = long(x + (x < 0 ? -0.5 : 0.5));
        return sdk().SetConfig(id_, c, v, POA_FALSE) == POA_OK;
    }
    // the whole sensor, raw, with this binning and depth (the SDK wants widths of 4 and even heights)
    bool frameFormat(int binIndex, bool deep) {
        Sdk& s = sdk();
        const int bin = bins_[size_t(binIndex)];
        if (s.SetBin(id_, bin) != POA_OK) return false;
        s.SetStart(id_, 0, 0);
        if (s.SetSize(id_, props_.maxWidth / bin / 4 * 4, props_.maxHeight / bin / 2 * 2) != POA_OK) return false;
        if (s.SetFormat(id_, deep ? POA_RAW16 : POA_RAW8) != POA_OK) return false;
        // (what the camera really gives: the SDK may round the size)
        if (s.GetSize(id_, &width_, &height_) != POA_OK || width_ <= 0 || height_ <= 0) return false;
        binIndex_ = binIndex;
        bits16_ = deep;
        return true;
    }

    POACameraProperties props_;
    CameraInfo info_;
    int id_;
    std::map<int, POAConfigAttributes> caps_;
    std::vector<int> bins_;
    double exposure_ = 1.0;
    bool opened_ = false, exposing_ = false, dark_ = false, bits16_ = true;
    int binIndex_ = 0, width_ = 0, height_ = 0;
    std::chrono::steady_clock::time_point started_;
};

class PlayerOneDriver : public Driver {
public:
    std::string name() const override { return "Player One"; }
    bool available(std::string& note) override {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
        (void)note;  // (phones: INDI instead, like ZWO)
        return false;
#else
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
#ifdef __APPLE__
        if (!s.loaded && !s.missing) note = s.error;  // (the Mac app has no setting for this SDK: not installed is no news)
#else
        if (!s.loaded) note = s.error;
#endif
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
        const int n = s.GetCount();
        for (int i = 0; i < n; ++i) {
            POACameraProperties p{};
            if (s.GetProperties(i, &p) != POA_OK) continue;
            CameraInfo c;
            c.id = idOf(p);
            c.name = nameOf(p);
            c.driver = name();
            c.width = p.maxWidth;
            c.height = p.maxHeight;
            c.color = p.isColorCamera == POA_TRUE;
            c.bayer = bayerOf(p);
            c.pixelSize = p.pixelSize;
            c.bits = p.bitDepth;
            c.cooler = p.isHasCooler == POA_TRUE;
            out.push_back(c);
            found_[c.id] = p;
        }
        return out;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        std::string e;
        for (const CameraInfo& c : list(e)) {
            if (c.id != id) continue;
            POACameraProperties p{};
            {
                std::lock_guard<std::mutex> g(sdkLock());
                p = found_[id];
            }
            auto cam = std::unique_ptr<PlayerOneCamera>(new PlayerOneCamera(p, c));
            if (!cam->init(error)) return nullptr;
            return cam;
        }
        error = tr("Player One のカメラが見つかりません");
        return nullptr;
    }

private:
    std::map<std::string, POACameraProperties> found_;
};

}  // namespace

namespace detail {
Driver* playerOneDriver() {
    static PlayerOneDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
