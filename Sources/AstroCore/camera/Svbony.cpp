// SVBONY cameras (SV305, SV405CC, SV605 …) through SVBONY's SDK (SVBCameraSDK), loaded when the program runs. The
// declarations follow the public header SVBCameraSDK.h. Single frames: the camera waits for a trigger of the program.
#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "camera/Camera.hpp"
#include "camera/SdkLibrary.hpp"
#include "camera/ThreadedCamera.hpp"
#include "i18n/I18n.hpp"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace astro {
namespace cam {
namespace {

// ---- SVBCameraSDK.h --------------------------------------------------------------------------------------
enum ImageType { SVB_RAW8 = 0, SVB_RAW16 = 4, SVB_Y8 = 5, SVB_Y16 = 9, SVB_IMG_END = -1 };
enum ControlType {
    SVB_GAIN = 0, SVB_EXPOSURE = 1, SVB_FRAME_SPEED = 8, SVB_BLACK_LEVEL = 13, SVB_COOLER_ENABLE = 14, SVB_TARGET_TEMPERATURE = 15,
    SVB_CURRENT_TEMPERATURE = 16, SVB_COOLER_POWER = 17, SVB_BAD_PIXEL_CORRECTION = 18
};
constexpr int kTimeout = 11, kTriggerSoft = 1;

struct SvbInfo {
    char FriendlyName[32], CameraSN[32], PortType[32];
    unsigned int DeviceID;
    int CameraID;
};
struct SvbProperty {
    long MaxHeight, MaxWidth;
    int IsColorCam, BayerPattern;
    int SupportedBins[16];
    int SupportedVideoFormat[8];
    int MaxBitDepth, IsTriggerCam;
};
struct SvbCaps {
    char Name[64], Description[128];
    long MaxValue, MinValue, DefaultValue;
    int IsAutoSupported, IsWritable, ControlType;
    char Unused[32];
};

struct Sdk {
    SdkLibrary file;
    bool loaded = false;
    std::string error;
    int (*Count)() = nullptr;
    int (*Info)(SvbInfo*, int) = nullptr;
    int (*Property)(int, SvbProperty*) = nullptr;
    int (*Open)(int) = nullptr;
    int (*Close)(int) = nullptr;
    int (*ControlCount)(int, int*) = nullptr;
    int (*Caps)(int, int, SvbCaps*) = nullptr;
    int (*GetValue)(int, int, long*, int*) = nullptr;
    int (*SetValue)(int, int, long, int) = nullptr;
    int (*SetType)(int, int) = nullptr;
    int (*SetRoi)(int, int, int, int, int, int) = nullptr;
    int (*GetRoi)(int, int*, int*, int*, int*, int*) = nullptr;
    int (*Start)(int) = nullptr;
    int (*Stop)(int) = nullptr;
    int (*Data)(int, unsigned char*, long, int) = nullptr;
    int (*SetMode)(int, int) = nullptr;
    int (*Trigger)(int) = nullptr;
    int (*PixelSize)(int, float*) = nullptr;
    int (*AutoSave)(int, int) = nullptr;
};

std::mutex& sdkLock() {
    static std::mutex m;
    return m;
}

Sdk& sdk() {
    static Sdk s;
    if (s.loaded) return s;
    if (!s.file.load("SVBCameraSDK")) {
        s.error = s.file.error;
        return s;
    }
    const SdkLibrary& f = s.file;
    s.loaded = f.get(s.Count, "SVBGetNumOfConnectedCameras") && f.get(s.Info, "SVBGetCameraInfo") && f.get(s.Property, "SVBGetCameraProperty") &&
               f.get(s.Open, "SVBOpenCamera") && f.get(s.Close, "SVBCloseCamera") && f.get(s.ControlCount, "SVBGetNumOfControls") &&
               f.get(s.Caps, "SVBGetControlCaps") && f.get(s.GetValue, "SVBGetControlValue") && f.get(s.SetValue, "SVBSetControlValue") &&
               f.get(s.SetType, "SVBSetOutputImageType") && f.get(s.SetRoi, "SVBSetROIFormat") && f.get(s.GetRoi, "SVBGetROIFormat") &&
               f.get(s.Start, "SVBStartVideoCapture") && f.get(s.Stop, "SVBStopVideoCapture") && f.get(s.Data, "SVBGetVideoData") &&
               f.get(s.SetMode, "SVBSetCameraMode") && f.get(s.Trigger, "SVBSendSoftTrigger");
    f.get(s.PixelSize, "SVBGetSensorPixelSize");
    f.get(s.AutoSave, "SVBSetAutoSaveParam");
    s.error = s.loaded ? "" : tr("SVBONY の SDK が古いか壊れています（") + f.path + tr("）");
    return s;
}

CFAPattern bayerOf(const SvbProperty& p) {
    if (!p.IsColorCam) return CFAPattern::None;
    switch (p.BayerPattern) {
        case 0: return CFAPattern::RGGB;
        case 1: return CFAPattern::BGGR;
        case 2: return CFAPattern::GRBG;
        case 3: return CFAPattern::GBRG;
        default: return CFAPattern::None;
    }
}

class SvbonyDevice : public Device {
public:
    explicit SvbonyDevice(int id) : id_(id) {}
    ~SvbonyDevice() override {
        std::lock_guard<std::mutex> g(sdkLock());
        if (!opened_) return;
        if (running_) sdk().Stop(id_);
        sdk().Close(id_);
    }

    bool open(CameraInfo& info, std::string& error) override {
        std::lock_guard<std::mutex> g(sdkLock());
        Sdk& s = sdk();
        opened_ = s.Open(id_) == 0;
        if (!opened_ || s.Property(id_, &p_) != 0) return false;
        if (s.AutoSave) s.AutoSave(id_, 0);
        int n = 0;
        s.ControlCount(id_, &n);
        for (int i = 0; i < n; ++i) {
            SvbCaps c{};
            if (s.Caps(id_, i, &c) == 0) caps_[c.ControlType] = c;
        }
        for (int b : p_.SupportedBins) {
            if (b <= 0) break;
            bins_.push_back(b);
        }
        if (bins_.empty()) bins_.push_back(1);
        // raw frames, 16 bit when the camera has them
        std::vector<int> formats;
        for (int f : p_.SupportedVideoFormat) {
            if (f == SVB_IMG_END) break;
            formats.push_back(f);
        }
        for (int f : {SVB_RAW16, SVB_Y16, SVB_RAW8, SVB_Y8})
            if (type_ < 0 && std::find(formats.begin(), formats.end(), f) != formats.end()) type_ = f;
        if (type_ < 0) type_ = SVB_RAW8;
        if (caps_.count(SVB_BAD_PIXEL_CORRECTION)) s.SetValue(id_, SVB_BAD_PIXEL_CORRECTION, 0, 0);  // (faint stars look like bad pixels)
        if (!format(0)) {
            error = tr("このビニング・階調にできません");
            return false;
        }
        float px = 0;
        if (s.PixelSize && s.PixelSize(id_, &px) == 0) info.pixelSize = px;
        info.width = int(p_.MaxWidth);
        info.height = int(p_.MaxHeight);
        info.bayer = bayerOf(p_);
        info.color = info.bayer != CFAPattern::None;
        info.bits = p_.MaxBitDepth;
        info.cooler = caps_.count(SVB_COOLER_ENABLE) > 0;
        return true;
    }

    std::vector<Control> controls() override {
        std::vector<Control> out;
        const auto e = caps_.find(SVB_EXPOSURE);
        out.push_back({"exposure", tr("露出時間"), e != caps_.end() ? std::max(1e-5, e->second.MinValue / 1e6) : 0.001,
                       e != caps_.end() ? e->second.MaxValue / 1e6 : 2000, 0.001, 1, true, {}, tr("秒"), ""});
        auto number = [&](int c, const char* id, const std::string& name, const std::string& unit, double scale) {
            const auto it = caps_.find(c);
            if (it == caps_.end()) return;
            out.push_back({id, name, it->second.MinValue * scale, it->second.MaxValue * scale, 1, value(c) * scale, it->second.IsWritable != 0, {}, unit, ""});
        };
        number(SVB_GAIN, "gain", tr("ゲイン"), "", 1);
        number(SVB_BLACK_LEVEL, "offset", tr("オフセット（ブラックレベル）"), "", 1);
        std::vector<std::string> bins;
        for (int b : bins_) bins.push_back(std::to_string(b) + "×" + std::to_string(b));
        if (bins.size() > 1) out.push_back({"bin", tr("ビニング"), 0, double(bins.size() - 1), 1, double(bin_), true, bins, "", ""});
        if (caps_.count(SVB_COOLER_ENABLE)) {
            if (caps_.count(SVB_CURRENT_TEMPERATURE))
                out.push_back({"temperature", tr("センサー温度"), -50, 80, 0.1, value(SVB_CURRENT_TEMPERATURE) * 0.1, false, {}, "℃", ""});
            out.push_back({"cooler", tr("冷却"), 0, 1, 1, double(value(SVB_COOLER_ENABLE)), true, {tr("切"), tr("入")}, "", ""});
            number(SVB_TARGET_TEMPERATURE, "target", tr("冷却の目標温度"), "℃", 0.1);
            if (caps_.count(SVB_COOLER_POWER))
                out.push_back({"cooler_power", tr("冷却の出力"), 0, 100, 1, double(value(SVB_COOLER_POWER)), false, {}, "%", ""});
        }
        return out;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        if (id == "bin") {
            const int before = bin_;
            if (format(std::max(0, std::min(int(bins_.size()) - 1, int(v))))) return true;
            format(before);
            error = tr("このビニング・階調にできません");
            return false;
        }
        static const std::map<std::string, int> known = {
            {"gain", SVB_GAIN}, {"offset", SVB_BLACK_LEVEL}, {"cooler", SVB_COOLER_ENABLE}, {"target", SVB_TARGET_TEMPERATURE}};
        const auto it = known.find(id);
        if (it == known.end() || !caps_.count(it->second)) {
            error = tr("この設定はありません: ") + id;
            return false;
        }
        const double x = it->second == SVB_TARGET_TEMPERATURE ? v * 10 : v;
        const SvbCaps& c = caps_[it->second];
        if (x < c.MinValue || x > c.MaxValue || sdk().SetValue(id_, it->second, long(x + (x < 0 ? -0.5 : 0.5)), 0) != 0) {
            error = tr("設定できません: ") + id;
            return false;
        }
        return true;
    }

    bool expose(double seconds, bool dark, Exposure& x, Image& out, std::string& error) override {
        (void)dark;  // (no shutter: a dark is taken with the cap on)
        Sdk& s = sdk();
        const bool deep = type_ == SVB_RAW16 || type_ == SVB_Y16;
        std::vector<uint8_t> data(size_t(width_) * height_ * (deep ? 2 : 1));
        if (!running_) {
            if (s.SetMode(id_, kTriggerSoft) != 0 || s.Start(id_) != 0) {
                error = tr("露出を始められません");
                return false;
            }
            running_ = true;
        }
        // a frame left over from before (a stopped exposure)
        for (int i = 0; i < 4 && s.Data(id_, data.data(), long(data.size()), 0) == 0; ++i) {}
        if (s.SetValue(id_, SVB_EXPOSURE, long(seconds * 1e6 + 0.5), 0) != 0 || s.Trigger(id_) != 0) {
            stop();
            error = tr("露出を始められません");
            return false;
        }
        if (!x.wait(std::max(0.0, seconds - x.elapsed()))) {
            stop();
            return false;
        }
        for (;;) {
            const int r = s.Data(id_, data.data(), long(data.size()), 200);
            if (r == 0) break;
            if (x.cancelled() || r != kTimeout || x.elapsed() > seconds + 15) {
                stop();
                error = r == kTimeout ? tr("カメラから画像が来ません（USB の接続を確かめてください）") : tr("画像を受け取れません");
                return false;
            }
        }
        const CFAPattern cfa = bayerOf(p_);
        out = deep ? fromRaw16(reinterpret_cast<const uint16_t*>(data.data()), width_, height_, cfa) : fromRaw8(data.data(), width_, height_, cfa);
        return true;
    }

private:
    long value(int c) {
        long v = 0;
        int automatic = 0;
        return sdk().GetValue(id_, c, &v, &automatic) == 0 ? v : 0;
    }
    void stop() {
        if (running_) sdk().Stop(id_);
        running_ = false;
    }
    bool format(int binIndex) {
        stop();
        Sdk& s = sdk();
        const int bin = bins_[size_t(binIndex)];
        const int w = int(p_.MaxWidth) / bin / 8 * 8, h = int(p_.MaxHeight) / bin / 2 * 2;
        int x = 0, y = 0, b = 0;
        if (s.SetRoi(id_, 0, 0, w, h, bin) != 0 || s.SetType(id_, type_) != 0 || s.GetRoi(id_, &x, &y, &width_, &height_, &b) != 0) return false;
        bin_ = binIndex;
        return width_ > 0 && height_ > 0;
    }

    int id_;
    SvbProperty p_{};
    std::map<int, SvbCaps> caps_;
    std::vector<int> bins_;
    int type_ = -1, bin_ = 0, width_ = 0, height_ = 0;
    bool opened_ = false, running_ = false;
};

class SvbonyDriver : public Driver {
public:
    std::string name() const override { return "SVBONY"; }
    bool available(std::string& note) override {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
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
        ids_.clear();
        const int n = s.Count();
        for (int i = 0; i < n; ++i) {
            SvbInfo p{};
            if (s.Info(&p, i) != 0) continue;
            CameraInfo c;
            const std::string sn(p.CameraSN, strnlen(p.CameraSN, sizeof p.CameraSN));
            c.id = "svbony:" + (sn.empty() ? std::to_string(p.CameraID) : sn);
            c.name.assign(p.FriendlyName, strnlen(p.FriendlyName, sizeof p.FriendlyName));
            c.driver = name();
            ids_[c.id] = p.CameraID;
            out.push_back(c);
        }
        return out;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        std::string e;
        for (const CameraInfo& c : list(e))
            if (c.id == id) {
                const int number = ids_[id];
                return openThreaded(c, [number] { return std::unique_ptr<Device>(new SvbonyDevice(number)); }, error);
            }
        error = tr("カメラが見つかりません（外れた・電源が切れた？）: ") + id;
        return nullptr;
    }

private:
    std::map<std::string, int> ids_;
};

}  // namespace

namespace detail {
Driver* svbonyDriver() {
    static SvbonyDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
