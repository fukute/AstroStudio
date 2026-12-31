// ToupTek cameras and the brands that use its SDK under their own name (Altair, OGMA, RisingCam / Omegon, Orion StarShoot G,
// Bresser, Mallincam, Meade, TS-Optics, Levenhuk …): toupcam, altaircam, ogmacam … are the same library with another prefix.
// Loaded when the program runs. The declarations follow the public header toupcam.h.
#include <algorithm>
#include <atomic>
#include <cctype>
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

#ifdef _WIN32
#define TOUP_CALL __stdcall
#else
#define TOUP_CALL
#endif

namespace astro {
namespace cam {
namespace {

// ---- toupcam.h --------------------------------------------------------------------------------------------
#ifdef _WIN32
using Char = wchar_t;
#else
using Char = char;
#endif
constexpr unsigned long long FLAG_MONO = 0x10, FLAG_GETTEMPERATURE = 0x400, FLAG_TEC_ONOFF = 0x20000, FLAG_TRIGGER_SOFTWARE = 0x80000,
                             FLAG_BLACKLEVEL = 0x400000;
enum Option {
    OPT_RAW = 0x04, OPT_BITDEPTH = 0x06, OPT_FAN = 0x07, OPT_TEC = 0x08, OPT_TRIGGER = 0x0b, OPT_TECTARGET = 0x0f, OPT_BLACKLEVEL = 0x15,
    OPT_BINNING = 0x17, OPT_UPSIDE_DOWN = 0x23, OPT_HEAT_MAX = 0x36, OPT_HEAT = 0x37
};
enum Event { EVENT_IMAGE = 0x04, EVENT_TRIGGERFAIL = 0x07, EVENT_ERROR = 0x80, EVENT_DISCONNECTED = 0x81 };

struct Model {
    const Char* name;
    unsigned long long flag;
    unsigned maxspeed, preview, still, maxfanspeed, ioctrol;
    float xpixsz, ypixsz;
    struct {
        unsigned width, height;
    } res[16];
};
struct Found {
    Char displayname[64];
    Char id[64];
    const Model* model;
};
struct FrameInfo {
    unsigned width, height, flag, seq;
    unsigned long long timestamp;
    unsigned shutterseq, expotime;
    unsigned short expogain, blacklevel;
};
using Handle = void*;
using Callback = void(TOUP_CALL*)(unsigned, void*);

struct Brand {
    const char *library, *prefix, *name;
};
const Brand kBrands[] = {{"toupcam", "Toupcam_", "ToupTek"},         {"altaircam", "Altaircam_", "Altair"},
                         {"ogmacam", "Ogmacam_", "OGMA"},            {"nncam", "Nncam_", "ToupTek (nncam)"},
                         {"omegonprocam", "Omegonprocam_", "Omegon"}, {"starshootg", "Starshootg_", "Orion StarShoot G"},
                         {"bressercam", "Bressercam_", "Bresser"},   {"mallincam", "Mallincam_", "Mallincam"},
                         {"meadecam", "Meadecam_", "Meade"},         {"tscam", "Tscam_", "TS-Optics"},
                         {"svbonycam", "Svbonycam_", "SVBONY (svbonycam)"}};
constexpr int kBrandCount = int(sizeof kBrands / sizeof kBrands[0]);

struct Sdk {
    SdkLibrary file;
    bool loaded = false;
    std::string error;
    unsigned(TOUP_CALL* Enum)(Found*) = nullptr;
    Handle(TOUP_CALL* Open)(const Char*) = nullptr;
    void(TOUP_CALL* Close)(Handle) = nullptr;
    int(TOUP_CALL* Start)(Handle, Callback, void*) = nullptr;
    int(TOUP_CALL* Stop)(Handle) = nullptr;
    int(TOUP_CALL* Pull)(Handle, void*, int, int, int, FrameInfo*) = nullptr;
    int(TOUP_CALL* Trigger)(Handle, unsigned short) = nullptr;
    int(TOUP_CALL* SetOption)(Handle, unsigned, int) = nullptr;
    int(TOUP_CALL* GetOption)(Handle, unsigned, int*) = nullptr;
    int(TOUP_CALL* SetESize)(Handle, unsigned) = nullptr;
    int(TOUP_CALL* FinalSize)(Handle, int*, int*) = nullptr;
    int(TOUP_CALL* RawFormat)(Handle, unsigned*, unsigned*) = nullptr;
    int(TOUP_CALL* AutoExposure)(Handle, int) = nullptr;
    int(TOUP_CALL* SetTime)(Handle, unsigned) = nullptr;
    int(TOUP_CALL* TimeRange)(Handle, unsigned*, unsigned*, unsigned*) = nullptr;
    int(TOUP_CALL* SetGain)(Handle, unsigned short) = nullptr;
    int(TOUP_CALL* GetGain)(Handle, unsigned short*) = nullptr;
    int(TOUP_CALL* GainRange)(Handle, unsigned short*, unsigned short*, unsigned short*) = nullptr;
    int(TOUP_CALL* GetTemperature)(Handle, short*) = nullptr;
};

std::mutex& sdkLock() {
    static std::mutex m;
    return m;
}

Sdk& sdk(int brand) {
    static Sdk all[kBrandCount];
    Sdk& s = all[brand];
    if (s.loaded) return s;
    const std::string library = kBrands[brand].library, prefix = kBrands[brand].prefix;
    if (!s.file.load(library)) {
        s.error = s.file.error;
        return s;
    }
    auto get = [&](auto& fn, const char* name) { return s.file.get(fn, prefix + name); };
    s.loaded = get(s.Enum, "EnumV2") && get(s.Open, "Open") && get(s.Close, "Close") && get(s.Start, "StartPullModeWithCallback") &&
               get(s.Stop, "Stop") && get(s.Pull, "PullImageV3") && get(s.Trigger, "Trigger") && get(s.SetOption, "put_Option") &&
               get(s.GetOption, "get_Option") && get(s.SetESize, "put_eSize") && get(s.FinalSize, "get_FinalSize") &&
               get(s.RawFormat, "get_RawFormat") && get(s.AutoExposure, "put_AutoExpoEnable") && get(s.SetTime, "put_ExpoTime") &&
               get(s.TimeRange, "get_ExpTimeRange") && get(s.SetGain, "put_ExpoAGain") && get(s.GetGain, "get_ExpoAGain") &&
               get(s.GainRange, "get_ExpoAGainRange") && get(s.GetTemperature, "get_Temperature");
    s.error = s.loaded ? "" : s.file.path + tr(" が古いか壊れています");
    return s;
}

std::string utf8(const Char* s, size_t most) {
#ifdef _WIN32
    const int n = int(wcsnlen(s, most));
    std::string out(size_t(WideCharToMultiByte(CP_UTF8, 0, s, n, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, n, out.data(), int(out.size()), nullptr, nullptr);
    return out;
#else
    return std::string(s, strnlen(s, most));
#endif
}

struct Entry {
    int brand = 0;
    std::basic_string<Char> id;
    unsigned long long flag = 0;
};

class TouptekDevice : public Device {
public:
    explicit TouptekDevice(Entry e) : e_(std::move(e)), s_(sdk(e_.brand)) {}
    ~TouptekDevice() override {
        if (!h_) return;
        s_.Stop(h_);
        std::lock_guard<std::mutex> g(sdkLock());
        s_.Close(h_);
    }

    bool open(CameraInfo& info, std::string& error) override {
        {
            std::lock_guard<std::mutex> g(sdkLock());
            h_ = s_.Open(e_.id.c_str());
        }
        if (!h_) return false;
        s_.SetESize(h_, 0);  // the whole sensor
        s_.SetOption(h_, OPT_RAW, 1);
        s_.SetOption(h_, OPT_BITDEPTH, 1);
        s_.SetOption(h_, OPT_UPSIDE_DOWN, 0);  // (Windows: the last row first by default)
        s_.AutoExposure(h_, 0);
        mono_ = (e_.flag & FLAG_MONO) != 0;
        if (s_.SetOption(h_, OPT_TRIGGER, 1) < 0 || s_.Start(h_, &TouptekDevice::event, this) < 0) {
            error = tr("カメラを初期化できません: ") + info.name;
            return false;
        }
        unsigned fourcc = 0;
        if (s_.RawFormat(h_, &fourcc, &bits_) < 0 || bits_ < 8 || bits_ > 16) bits_ = 16;
        if (!mono_) {
            const char f[5] = {char(fourcc & 255), char(fourcc >> 8 & 255), char(fourcc >> 16 & 255), char(fourcc >> 24 & 255), 0};
            const std::string t = f;
            bayer_ = t == "RGGB" ? CFAPattern::RGGB : t == "BGGR" ? CFAPattern::BGGR : t == "GRBG" ? CFAPattern::GRBG : t == "GBRG" ? CFAPattern::GBRG : CFAPattern::None;
        }
        if (s_.FinalSize(h_, &info.width, &info.height) < 0) return false;
        s_.TimeRange(h_, &timeMin_, &timeMax_, &timeDefault_);
        s_.GainRange(h_, &gainMin_, &gainMax_, &gainDefault_);
        s_.GetOption(h_, OPT_HEAT_MAX, &heatMax_);
        if (cooled()) s_.SetOption(h_, OPT_FAN, 1);
        info.bayer = bayer_;
        info.color = bayer_ != CFAPattern::None;
        info.bits = int(bits_);
        info.cooler = cooled();
        return true;
    }

    std::vector<Control> controls() override {
        std::vector<Control> out;
        out.push_back({"exposure", tr("露出時間"), std::max(1e-5, timeMin_ / 1e6), timeMax_ > timeMin_ ? timeMax_ / 1e6 : 3600, 0.001, 1, true, {}, tr("秒"), ""});
        unsigned short gain = 0;
        s_.GetGain(h_, &gain);
        if (gainMax_ > gainMin_)
            out.push_back({"gain", tr("ゲイン"), double(gainMin_), double(gainMax_), 1, double(gain), true, {}, "%", ""});
        if (e_.flag & FLAG_BLACKLEVEL)
            out.push_back({"offset", tr("オフセット（ブラックレベル）"), 0, 31.0 * (1 << (bits_ - 8)), 1, double(option(OPT_BLACKLEVEL)), true, {}, "", ""});
        // (binned colour frames have no mosaic that could be told: whole pixels only)
        if (mono_)
            out.push_back({"bin", tr("ビニング"), 0, 3, 1, double(bin_ - 1), true, {"1×1", "2×2", "3×3", "4×4"}, "", ""});
        if (e_.flag & FLAG_GETTEMPERATURE) {
            short t = 0;
            if (s_.GetTemperature(h_, &t) >= 0) out.push_back({"temperature", tr("センサー温度"), -50, 80, 0.1, t * 0.1, false, {}, "℃", ""});
        }
        if (cooled()) {
            out.push_back({"cooler", tr("冷却"), 0, 1, 1, option(OPT_TEC) ? 1.0 : 0.0, true, {tr("切"), tr("入")}, "", ""});
            out.push_back({"target", tr("冷却の目標温度"), -40, 30, 1, option(OPT_TECTARGET) * 0.1, true, {}, "℃", ""});
        }
        if (heatMax_ > 0) out.push_back({"dew", tr("結露防止ヒーター"), 0, double(heatMax_), 1, double(option(OPT_HEAT)), true, {}, "", ""});
        return out;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        int r = -1;
        const int x = int(v + (v < 0 ? -0.5 : 0.5));
        if (id == "gain" && v >= gainMin_ && v <= gainMax_) r = s_.SetGain(h_, static_cast<unsigned short>(x));
        else if (id == "offset") r = s_.SetOption(h_, OPT_BLACKLEVEL, x);
        else if (id == "bin" && mono_ && x >= 0 && x <= 3) {
            r = s_.SetOption(h_, OPT_BINNING, x == 0 ? 1 : 0x80 | (x + 1));  // the mean
            if (r >= 0) bin_ = x + 1;
        } else if (id == "cooler" && cooled()) r = s_.SetOption(h_, OPT_TEC, x ? 1 : 0);
        else if (id == "target" && cooled()) r = s_.SetOption(h_, OPT_TECTARGET, int(v * 10 + (v < 0 ? -0.5 : 0.5)));
        else if (id == "dew") r = s_.SetOption(h_, OPT_HEAT, x);
        if (r < 0) error = tr("設定できません: ") + id;
        return r >= 0;
    }

    bool expose(double seconds, bool dark, Exposure& x, Image& out, std::string& error) override {
        (void)dark;  // (no shutter: a dark is taken with the cap on)
        int w = 0, h = 0;
        s_.FinalSize(h_, &w, &h);
        std::vector<uint16_t> data(size_t(std::max(1, w)) * size_t(std::max(1, h)));
        FrameInfo f{};
        while (arrived_ > 0) {  // a frame left over from before (a stopped exposure)
            --arrived_;
            s_.Pull(h_, data.data(), 0, 16, -1, &f);
        }
        failed_ = 0;
        const double us = std::min<double>(seconds * 1e6 + 0.5, timeMax_ > 0 ? timeMax_ : 4.29e9);
        if (s_.SetTime(h_, unsigned(us)) < 0 || s_.Trigger(h_, 1) < 0) {
            error = tr("露出を始められません");
            return false;
        }
        while (arrived_ == 0) {
            if (!x.wait(0.005)) {
                s_.Trigger(h_, 0);  // ends the exposure
                return false;
            }
            if (failed_ || x.elapsed() > seconds + 15) {
                s_.Trigger(h_, 0);
                error = failed_ == EVENT_DISCONNECTED ? tr("カメラが外れました") : tr("カメラから画像が来ません（USB の接続を確かめてください）");
                return false;
            }
        }
        --arrived_;
        if (s_.Pull(h_, data.data(), 0, 16, -1, &f) < 0 || size_t(f.width) * f.height > data.size() || f.width == 0) {
            error = tr("画像を受け取れません");
            return false;
        }
        out = fromRaw16(data.data(), int(f.width), int(f.height), bayer_);
        if (bits_ < 16) {  // the values of the sensor as they are (12 bit: 0 .. 4095)
            const float k = 65535.0f / float((1u << bits_) - 1);
            for (float& v : out.data) v *= k;
        }
        return true;
    }

private:
    static void TOUP_CALL event(unsigned e, void* self) {
        auto* d = static_cast<TouptekDevice*>(self);
        if (e == EVENT_IMAGE) ++d->arrived_;
        else if (e == EVENT_TRIGGERFAIL || e == EVENT_ERROR || e == EVENT_DISCONNECTED) d->failed_ = int(e);
    }
    bool cooled() const { return (e_.flag & FLAG_TEC_ONOFF) != 0; }
    int option(unsigned o) {
        int v = 0;
        return s_.GetOption(h_, o, &v) >= 0 ? v : 0;
    }

    Entry e_;
    Sdk& s_;
    Handle h_ = nullptr;
    CFAPattern bayer_ = CFAPattern::None;
    bool mono_ = false;
    unsigned bits_ = 16, timeMin_ = 0, timeMax_ = 0, timeDefault_ = 0;
    unsigned short gainMin_ = 0, gainMax_ = 0, gainDefault_ = 0;
    int heatMax_ = 0, bin_ = 1;
    std::atomic<int> arrived_{0}, failed_{0};  // (set by the SDK's thread)
};

class TouptekDriver : public Driver {
public:
    std::string name() const override { return "ToupTek"; }
    bool available(std::string& note) override {
#if (defined(__APPLE__) && TARGET_OS_IPHONE) || defined(__ANDROID__)
        (void)note;
        return false;
#else
        std::lock_guard<std::mutex> g(sdkLock());
        bool any = false;
        for (int b = 0; b < kBrandCount; ++b) {
            const Sdk& s = sdk(b);
            any |= s.loaded;
            if (!s.loaded && !s.error.empty()) note += (note.empty() ? "" : " / ") + s.error;
        }
        return any;
#endif
    }
    std::vector<CameraInfo> list(std::string&) override {
        std::vector<CameraInfo> out;
        std::lock_guard<std::mutex> g(sdkLock());
        found_.clear();
        for (int b = 0; b < kBrandCount; ++b) {
            Sdk& s = sdk(b);
            if (!s.loaded) continue;
            std::vector<Found> v(128);
            const unsigned n = std::min(128u, s.Enum(v.data()));
            for (unsigned i = 0; i < n; ++i) {
                CameraInfo c;
                c.id = std::string(kBrands[b].library) + ":" + utf8(v[i].id, 64);
                c.name = utf8(v[i].displayname, 64);
                c.driver = kBrands[b].name;
                Entry e;
                e.brand = b;
                e.id.assign(v[i].id);
                if (const Model* m = v[i].model) {
                    e.flag = m->flag;
                    c.width = int(m->res[0].width);
                    c.height = int(m->res[0].height);
                    c.color = (m->flag & FLAG_MONO) == 0;
                    c.pixelSize = m->xpixsz;
                    c.cooler = (m->flag & FLAG_TEC_ONOFF) != 0;
                    if (!(m->flag & FLAG_TRIGGER_SOFTWARE)) c.note = tr("このカメラは 1 枚ずつの露出に対応していない場合があります");
                }
                found_[c.id] = e;
                out.push_back(c);
            }
        }
        return out;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        std::string e;
        for (const CameraInfo& c : list(e))
            if (c.id == id) {
                const Entry entry = found_[id];
                return openThreaded(c, [entry] { return std::unique_ptr<Device>(new TouptekDevice(entry)); }, error);
            }
        error = tr("カメラが見つかりません（外れた・電源が切れた？）: ") + id;
        return nullptr;
    }

private:
    std::map<std::string, Entry> found_;
};

}  // namespace

namespace detail {
Driver* touptekDriver() {
    static TouptekDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
