// QHY cameras and the PoleMaster (the electronic polar scope: a 1280 x 960 camera of QHY) through QHYCCD's SDK
// (qhyccd.dll, libqhyccd), loaded when the program runs. The declarations follow the public header qhyccd.h.
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "camera/Camera.hpp"
#include "camera/SdkLibrary.hpp"
#include "camera/ThreadedCamera.hpp"
#include "i18n/I18n.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

#ifdef _WIN32
#define QHY_CALL __stdcall
#else
#define QHY_CALL
#endif

namespace astro {
namespace cam {
namespace {

// ---- qhyccd.h, qhyccdstruct.h, qhyccderr.h --------------------------------------------------------------
constexpr uint32_t kOk = 0, kError = 0xFFFFFFFF, kReadDirectly = 0x2001;
enum ControlId {
    CONTROL_GAIN = 6, CONTROL_OFFSET = 7, CONTROL_EXPOSURE = 8, CONTROL_SPEED = 9, CONTROL_TRANSFERBIT = 10, CONTROL_USBTRAFFIC = 12,
    CONTROL_CURTEMP = 14, CONTROL_CURPWM = 15, CONTROL_MANULPWM = 16, CONTROL_COOLER = 18, CAM_COLOR = 20, CAM_BIN1X1MODE = 21,
    CAM_BIN2X2MODE = 22, CAM_BIN3X3MODE = 23, CAM_BIN4X4MODE = 24, CAM_MECHANICALSHUTTER = 25
};
using Handle = void*;

struct Sdk {
    SdkLibrary file;
    bool loaded = false;
    std::string error;
    uint32_t(QHY_CALL* InitResource)() = nullptr;
    uint32_t(QHY_CALL* Scan)() = nullptr;
    uint32_t(QHY_CALL* GetId)(uint32_t, char*) = nullptr;
    Handle(QHY_CALL* Open)(char*) = nullptr;
    uint32_t(QHY_CALL* Close)(Handle) = nullptr;
    uint32_t(QHY_CALL* SetStreamMode)(Handle, uint8_t) = nullptr;
    uint32_t(QHY_CALL* Init)(Handle) = nullptr;
    uint32_t(QHY_CALL* Available)(Handle, int) = nullptr;
    uint32_t(QHY_CALL* SetParam)(Handle, int, double) = nullptr;
    double(QHY_CALL* GetParam)(Handle, int) = nullptr;
    uint32_t(QHY_CALL* MinMaxStep)(Handle, int, double*, double*, double*) = nullptr;
    uint32_t(QHY_CALL* SetResolution)(Handle, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
    uint32_t(QHY_CALL* MemLength)(Handle) = nullptr;
    uint32_t(QHY_CALL* Expose)(Handle) = nullptr;
    uint32_t(QHY_CALL* GetFrame)(Handle, uint32_t*, uint32_t*, uint32_t*, uint32_t*, uint8_t*) = nullptr;
    uint32_t(QHY_CALL* Cancel)(Handle) = nullptr;
    uint32_t(QHY_CALL* SetBin)(Handle, uint32_t, uint32_t) = nullptr;
    uint32_t(QHY_CALL* SetBits)(Handle, uint32_t) = nullptr;
    uint32_t(QHY_CALL* ChipInfo)(Handle, double*, double*, uint32_t*, uint32_t*, double*, double*, uint32_t*) = nullptr;
    uint32_t(QHY_CALL* EffectiveArea)(Handle, uint32_t*, uint32_t*, uint32_t*, uint32_t*) = nullptr;
    // (not in every version)
    uint32_t(QHY_CALL* SetDebayer)(Handle, bool) = nullptr;
    uint32_t(QHY_CALL* Shutter)(Handle, uint8_t) = nullptr;
    uint32_t(QHY_CALL* MacFirmware)() = nullptr;
};

// scanning, opening and closing: one at a time (each open camera is used by its own thread)
std::mutex& sdkLock() {
    static std::mutex m;
    return m;
}
int& openCount() {
    static int n = 0;
    return n;
}

Sdk& sdk() {
    static Sdk s;
    if (s.loaded) return s;
    if (!s.file.load("qhyccd")) {
        s.error = s.file.error;
        return s;
    }
    const SdkLibrary& f = s.file;
    const bool ok = f.get(s.InitResource, "InitQHYCCDResource") && f.get(s.Scan, "ScanQHYCCD") && f.get(s.GetId, "GetQHYCCDId") &&
                    f.get(s.Open, "OpenQHYCCD") && f.get(s.Close, "CloseQHYCCD") && f.get(s.SetStreamMode, "SetQHYCCDStreamMode") &&
                    f.get(s.Init, "InitQHYCCD") && f.get(s.Available, "IsQHYCCDControlAvailable") && f.get(s.SetParam, "SetQHYCCDParam") &&
                    f.get(s.GetParam, "GetQHYCCDParam") && f.get(s.MinMaxStep, "GetQHYCCDParamMinMaxStep") &&
                    f.get(s.SetResolution, "SetQHYCCDResolution") && f.get(s.MemLength, "GetQHYCCDMemLength") &&
                    f.get(s.Expose, "ExpQHYCCDSingleFrame") && f.get(s.GetFrame, "GetQHYCCDSingleFrame") &&
                    f.get(s.Cancel, "CancelQHYCCDExposingAndReadout") && f.get(s.SetBin, "SetQHYCCDBinMode") &&
                    f.get(s.SetBits, "SetQHYCCDBitsMode") && f.get(s.ChipInfo, "GetQHYCCDChipInfo") &&
                    f.get(s.EffectiveArea, "GetQHYCCDEffectiveArea");
    f.get(s.SetDebayer, "SetQHYCCDDebayerOnOff");
    f.get(s.Shutter, "ControlQHYCCDShutter");
    f.get(s.MacFirmware, "OSXInitQHYCCDFirmwareArray");
    void(QHY_CALL * talk)(bool) = nullptr;
    if (f.get(talk, "EnableQHYCCDMessage")) talk(false);  // (it prints every call)
    if (!ok || s.InitResource() != kOk) {
        s.error = tr("QHY の SDK が古いか壊れています（") + f.path + tr("）");
        return s;
    }
    s.loaded = true;
    s.error.clear();
    return s;
}

bool isPoleMaster(const std::string& id) {
    std::string u = id;
    for (char& c : u) c = char(std::toupper(static_cast<unsigned char>(c)));
    return u.find("POLEMASTER") != std::string::npos || u.find("POLE MASTER") != std::string::npos;
}

class QhyDevice : public Device {
public:
    explicit QhyDevice(std::string id) : id_(std::move(id)) {}
    ~QhyDevice() override {
        std::lock_guard<std::mutex> g(sdkLock());
        if (!h_) return;
        sdk().Close(h_);
        --openCount();
    }

    bool open(CameraInfo& info, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        std::vector<char> id(id_.begin(), id_.end());
        id.resize(id_.size() + 32, 0);
        h_ = s.Open(id.data());
        if (!h_) return false;
        ++openCount();
        if (s.SetStreamMode(h_, 0) != kOk || s.Init(h_) != kOk) {  // single frames
            error = tr("カメラを初期化できません: ") + info.name;
            return false;
        }
        double cw = 0, ch = 0, pw = 0, ph = 0;
        uint32_t w = 0, h = 0, bpp = 0;
        if (s.ChipInfo(h_, &cw, &ch, &w, &h, &pw, &ph, &bpp) != kOk || w == 0 || h == 0) {
            error = tr("カメラの大きさを読めません: ") + info.name;
            return false;
        }
        x_ = y_ = 0;
        w_ = w;
        h2_ = h;
        // without the covered edge of the sensor (from an even pixel: the colours of the mosaic stay)
        uint32_t ex = 0, ey = 0, ew = 0, eh = 0;
        if (s.EffectiveArea(h_, &ex, &ey, &ew, &eh) == kOk && ew > 0 && eh > 0 && ex + ew <= w && ey + eh <= h) {
            x_ = (ex + 1) / 2 * 2;
            y_ = (ey + 1) / 2 * 2;
            w_ = (ex + ew - x_) / 4 * 4;
            h2_ = (ey + eh - y_) / 2 * 2;
        }
        const uint32_t color = s.Available(h_, CAM_COLOR);
        const CFAPattern patterns[] = {CFAPattern::GBRG, CFAPattern::GRBG, CFAPattern::BGGR, CFAPattern::RGGB};  // BAYER_GB = 1 …
        if (color >= 1 && color <= 4) bayer_ = patterns[color - 1];
        if (bayer_ != CFAPattern::None && s.SetDebayer) s.SetDebayer(h_, false);
        if (has(CONTROL_TRANSFERBIT)) s.SetBits(h_, 16);  // (8 bit cameras: the frame tells)
        // (binned colour frames have no mosaic that could be told: whole pixels only)
        for (int b = 1; b <= 4; ++b)
            if (b == 1 || (bayer_ == CFAPattern::None && has(CAM_BIN1X1MODE + b - 1))) bins_.push_back(b);
        cooler_ = has(CONTROL_COOLER);
        for (int c : {CONTROL_GAIN, CONTROL_OFFSET, CONTROL_USBTRAFFIC, CONTROL_EXPOSURE}) {
            Range r;
            if (has(c) && s.MinMaxStep(h_, c, &r.min, &r.max, &r.step) == kOk && r.max > r.min) ranges_[c] = r;
        }
        info.width = int(w_);
        info.height = int(h2_);
        info.color = bayer_ != CFAPattern::None;
        info.bayer = bayer_;
        info.pixelSize = pw;
        info.bits = int(bpp);
        info.cooler = cooler_;
        return true;
    }

    std::vector<Control> controls() override {
        std::vector<Control> out;
        const auto e = ranges_.find(CONTROL_EXPOSURE);  // microseconds
        out.push_back({"exposure", tr("露出時間"), e != ranges_.end() ? std::max(1e-5, e->second.min / 1e6) : 0.001,
                       e != ranges_.end() ? e->second.max / 1e6 : 3600, 0.001, 1, true, {}, tr("秒"), ""});
        auto number = [&](int c, const char* id, const std::string& name, const std::string& help) {
            const auto it = ranges_.find(c);
            if (it == ranges_.end()) return;
            out.push_back({id, name, it->second.min, it->second.max, it->second.step > 0 ? it->second.step : 1, sdk().GetParam(h_, c), true, {}, "", help});
        };
        number(CONTROL_GAIN, "gain", tr("ゲイン"), "");
        number(CONTROL_OFFSET, "offset", tr("オフセット（ブラックレベル）"), "");
        std::vector<std::string> bins;
        for (int b : bins_) bins.push_back(std::to_string(b) + "×" + std::to_string(b));
        if (bins.size() > 1) out.push_back({"bin", tr("ビニング"), 0, double(bins.size() - 1), 1, double(bin_), true, bins, "", ""});
        if (cooler_) {
            out.push_back({"temperature", tr("センサー温度"), -50, 80, 0.1, sdk().GetParam(h_, CONTROL_CURTEMP), false, {}, "℃", ""});
            out.push_back({"cooler", tr("冷却"), 0, 1, 1, cooling_ ? 1.0 : 0.0, true, {tr("切"), tr("入")}, "", ""});
            out.push_back({"target", tr("冷却の目標温度"), -40, 30, 1, target_, true, {}, "℃", ""});
            out.push_back({"cooler_power", tr("冷却の出力"), 0, 100, 1, sdk().GetParam(h_, CONTROL_CURPWM) / 255 * 100, false, {}, "%", ""});
        }
        number(CONTROL_USBTRAFFIC, "bandwidth", tr("USB の待ち時間"), tr("画像が途切れるときは上げます"));
        return out;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        Sdk& s = sdk();
        if (id == "bin") {
            bin_ = std::max(0, std::min(int(bins_.size()) - 1, int(v)));
            return true;
        }
        if (cooler_ && (id == "cooler" || id == "target")) {
            if (id == "target") target_ = v;
            else cooling_ = v >= 0.5;
            return cool(id == "cooler");
        }
        const int c = id == "gain" ? CONTROL_GAIN : id == "offset" ? CONTROL_OFFSET : id == "bandwidth" ? CONTROL_USBTRAFFIC : -1;
        const auto it = ranges_.find(c);
        if (it == ranges_.end()) {
            error = tr("この設定はありません: ") + id;
            return false;
        }
        if (v < it->second.min || v > it->second.max || s.SetParam(h_, c, v) != kOk) {
            error = tr("設定できません: ") + id;
            return false;
        }
        return true;
    }

    bool expose(double seconds, bool dark, Exposure& x, Image& out, std::string& error) override {
        Sdk& s = sdk();
        struct Busy {
            bool& b;
            explicit Busy(bool& v) : b(v) { b = true; }
            ~Busy() { b = false; }
        } busy(exposing_);
        const uint32_t bin = uint32_t(bins_[size_t(bin_)]);
        if (s.Shutter && has(CAM_MECHANICALSHUTTER)) s.Shutter(h_, dark ? 1 : 2);  // closed / free
        if (s.SetParam(h_, CONTROL_EXPOSURE, seconds * 1e6) != kOk || s.SetBin(h_, bin, bin) != kOk ||
            s.SetResolution(h_, x_ / bin, y_ / bin, w_ / bin, h2_ / bin) != kOk) {
            error = tr("露出を始められません");
            return false;
        }
        const uint32_t began = s.Expose(h_);
        if (began == kError) {
            error = tr("露出を始められません");
            return false;
        }
        // GetQHYCCDSingleFrame waits for the end of the exposure: until then the exposure can be stopped here
        if (began != kReadDirectly && !x.wait(std::max(0.0, seconds - x.elapsed()))) {
            s.Cancel(h_);
            return false;
        }
        const size_t most = size_t(w_ / bin) * (h2_ / bin) * 2;
        std::vector<uint8_t> data(std::max<size_t>(most, s.MemLength(h_)));
        uint32_t w = 0, h = 0, bpp = 0, channels = 0;
        if (s.GetFrame(h_, &w, &h, &bpp, &channels, data.data()) != kOk || w == 0 || h == 0 || channels > 1 ||
            size_t(w) * h * (bpp > 8 ? 2 : 1) > data.size()) {
            s.Cancel(h_);
            error = tr("画像を受け取れません");
            return false;
        }
        if (bpp > 8) out = fromRaw16(reinterpret_cast<const uint16_t*>(data.data()), int(w), int(h), bayer_);
        else out = fromRaw8(data.data(), int(w), int(h), bayer_);
        return true;
    }

    void idle() override {
        // older SDKs regulate only while they are told the temperature again and again
        const auto now = std::chrono::steady_clock::now();
        if (!cooling_ || now - cooled_ < std::chrono::seconds(1) || exposing_) return;
        cool(false);
    }

private:
    struct Range {
        double min = 0, max = 0, step = 1;
    };
    bool has(int c) { return sdk().Available(h_, c) == kOk; }
    bool cool(bool switched) {
        cooled_ = std::chrono::steady_clock::now();
        if (cooling_) return sdk().SetParam(h_, CONTROL_COOLER, target_) == kOk;
        return !switched || sdk().SetParam(h_, CONTROL_MANULPWM, 0) == kOk;
    }

    std::string id_;
    Handle h_ = nullptr;
    uint32_t x_ = 0, y_ = 0, w_ = 0, h2_ = 0;
    CFAPattern bayer_ = CFAPattern::None;
    std::vector<int> bins_;
    std::map<int, Range> ranges_;
    int bin_ = 0;
    bool cooler_ = false, cooling_ = false, exposing_ = false;
    double target_ = -10;
    std::chrono::steady_clock::time_point cooled_;
};

class QhyDriver : public Driver {
public:
    std::string name() const override { return "QHY"; }
    bool available(std::string& note) override {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
        (void)note;  // (phones: INDI / Alpaca instead)
        return false;
#else
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        if (!s.loaded) note = s.error;  // (not installed: no news)
        return s.loaded;
#endif
    }
    std::vector<CameraInfo> list(std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        if (!s.loaded) {
            error = s.error;
            return {};
        }
        if (openCount() > 0) return found_;  // (a scan disturbs a camera in use)
        uint32_t n = s.Scan();
        if (n == kError) n = 0;
        // on the Mac the program of the camera is loaded into it first (PoleMaster, QHY5 …); it comes back as another device
        if (n == 0 && s.MacFirmware) {
            s.MacFirmware();
            for (int i = 0; i < 6 && n == 0; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                n = s.Scan();
                if (n == kError) n = 0;
            }
        }
        found_.clear();
        for (uint32_t i = 0; i < n; ++i) {
            char id[256] = {0};
            if (s.GetId(i, id) != kOk || !id[0]) continue;
            CameraInfo c;
            c.id = std::string("qhy:") + id;
            // "QHY5III178M-a1b2c3…": the model, then the serial number
            const std::string text = id;
            const size_t dash = text.rfind('-');
            c.name = dash != std::string::npos && dash > 0 ? text.substr(0, dash) : text;
            c.driver = name();
            if (isPoleMaster(text)) {
                c.name = "PoleMaster";
                c.width = 1280;
                c.height = 960;
                c.pixelSize = 3.75;
                c.note = tr("電子極軸望遠鏡（極軸合わせで使います）");
            }
            found_.push_back(c);
        }
        return found_;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        CameraInfo info;
        {
            std::lock_guard<std::mutex> g(sdkLock());
            for (const CameraInfo& c : found_)
                if (c.id == id) info = c;
        }
        if (info.id.empty()) {
            error = tr("カメラが見つかりません（外れた・電源が切れた？）: ") + id;
            return nullptr;
        }
        return openThreaded(info, [id] { return std::unique_ptr<Device>(new QhyDevice(id.substr(4))); }, error);
    }

private:
    std::vector<CameraInfo> found_;
};

}  // namespace

namespace detail {
Driver* qhyDriver() {
    static QhyDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
