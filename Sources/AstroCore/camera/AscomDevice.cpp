#include <algorithm>
#include <cmath>
#include <cstring>

#include "camera/Ascom.hpp"
#include "core/Parallel.hpp"
#include "i18n/I18n.hpp"

namespace astro {
namespace cam {
namespace {

template <class T>
void copyArray(const AscomArray& a, double scale, Image& out) {
    const T* d = reinterpret_cast<const T*>(a.bytes.data());
    const float k = float(1.0 / scale);
    parallelFor(0, a.height * a.planes, [&](int row) {
        const int p = row / a.height, y = row % a.height;
        const T* s = d + size_t(y) * a.stepY + size_t(p) * a.stepPlane;
        float* o = out.row(y, p);
        for (int x = 0; x < a.width; ++x) o[x] = float(s[size_t(x) * a.stepX]) * k;
    }, 16);
}

template <class T>
double highest(const AscomArray& a) {
    const T* d = reinterpret_cast<const T*>(a.bytes.data());
    double m = 0;
    for (size_t i = 0, n = a.bytes.size() / sizeof(T); i < n; ++i) m = std::max(m, double(d[i]));
    return m;
}

size_t elementSize(AscomArray::Type t) {
    switch (t) {
        case AscomArray::Byte: return 1;
        case AscomArray::Int16:
        case AscomArray::UInt16: return 2;
        case AscomArray::Int32:
        case AscomArray::UInt32:
        case AscomArray::Single: return 4;
        default: return 8;
    }
}

template <class F>
void withType(AscomArray::Type t, F f) {
    switch (t) {
        case AscomArray::Byte: f(uint8_t()); break;
        case AscomArray::Int16: f(int16_t()); break;
        case AscomArray::UInt16: f(uint16_t()); break;
        case AscomArray::Int32: f(int32_t()); break;
        case AscomArray::UInt32: f(uint32_t()); break;
        case AscomArray::Single: f(float()); break;
        case AscomArray::Double: f(double()); break;
        case AscomArray::Int64: f(int64_t()); break;
        case AscomArray::UInt64: f(uint64_t()); break;
    }
}

double numberOf(const Json& j, double def) {
    if (j.type() == Json::Type::Number) return j.asNumber(def);
    if (j.type() == Json::Type::Bool) return j.asBool() ? 1 : 0;
    return def;
}

class AscomDevice : public Device {
public:
    explicit AscomDevice(std::unique_ptr<AscomLink> l) : l_(std::move(l)) {}
    ~AscomDevice() override {
        std::string e;
        if (connected_) l_->put("Connected", Json::boolean(false), e);
    }

    bool open(CameraInfo& info, std::string& error) override {
        if (!l_->put("Connected", Json::boolean(true), error)) return false;
        connected_ = true;
        width_ = int(number("CameraXSize", 0));
        height_ = int(number("CameraYSize", 0));
        if (width_ <= 0 || height_ <= 0) {
            error = tr("カメラの大きさを読めません: ") + info.name;
            return false;
        }
        const int sensor = int(number("SensorType", 0));  // 0 mono, 1 colour (three planes), 2 RGGB, others: not Bayer patterns of RGB
        if (sensor == 2) {
            const int x = int(number("BayerOffsetX", 0)) & 1, y = int(number("BayerOffsetY", 0)) & 1;
            bayer_ = y ? (x ? CFAPattern::BGGR : CFAPattern::GBRG) : (x ? CFAPattern::GRBG : CFAPattern::RGGB);
        }
        maxAdu_ = number("MaxADU", 65535);
        if (!(maxAdu_ > 0)) maxAdu_ = 65535;
        exposureMin_ = std::max(0.0, number("ExposureMin", 0.001));
        exposureMax_ = number("ExposureMax", 3600);
        if (!(exposureMax_ > exposureMin_)) exposureMax_ = 3600;
        maxBin_ = std::max(1, std::min(8, int(number("MaxBinX", 1))));
        canCool_ = truth("CanSetCCDTemperature");
        canPower_ = truth("CanGetCoolerPower");
        hasTemperature_ = has("CCDTemperature");
        // the gain: names (Gains) or a range (GainMin … GainMax)
        choice("Gain", gain_);
        choice("Offset", offset_);
        names("ReadoutModes", modes_);
        if (!format(1, error)) return false;
        info.width = width_;
        info.height = height_;
        info.color = sensor >= 1;
        info.bayer = bayer_;
        info.pixelSize = number("PixelSizeX", 0);
        info.bits = int(std::lround(std::log2(maxAdu_ + 1)));
        info.cooler = canCool_;
        Json v;
        std::string e;
        if (l_->get("Name", v, e) && v.isString() && !v.asString().empty()) info.name = v.asString();
        return true;
    }

    std::vector<Control> controls() override {
        std::vector<Control> out;
        out.push_back({"exposure", tr("露出時間"), std::max(1e-5, exposureMin_), exposureMax_, 0.001, 1, true, {}, tr("秒"), ""});
        auto add = [&](const Choice& c, const char* id, const char* property, const std::string& name) {
            if (!c.there) return;
            out.push_back({id, name, c.min, c.max, 1, number(property, c.min), true, c.names, "", ""});
        };
        add(gain_, "gain", "Gain", tr("ゲイン"));
        add(offset_, "offset", "Offset", tr("オフセット（ブラックレベル）"));
        if (maxBin_ > 1) {
            std::vector<std::string> bins;
            for (int b = 1; b <= maxBin_; ++b) bins.push_back(std::to_string(b) + "×" + std::to_string(b));
            out.push_back({"bin", tr("ビニング"), 0, double(maxBin_ - 1), 1, double(bin_ - 1), true, bins, "", ""});
        }
        if (modes_.size() > 1)
            out.push_back({"readout", tr("読み出しモード"), 0, double(modes_.size() - 1), 1, number("ReadoutMode", 0), true, modes_, "", ""});
        if (hasTemperature_) out.push_back({"temperature", tr("センサー温度"), -50, 80, 0.1, number("CCDTemperature", 0), false, {}, "℃", ""});
        if (canCool_) {
            out.push_back({"cooler", tr("冷却"), 0, 1, 1, number("CoolerOn", 0), true, {tr("切"), tr("入")}, "", ""});
            out.push_back({"target", tr("冷却の目標温度"), -50, 30, 1, number("SetCCDTemperature", 0), true, {}, "℃", ""});
        }
        if (canPower_) out.push_back({"cooler_power", tr("冷却の出力"), 0, 100, 1, number("CoolerPower", 0), false, {}, "%", ""});
        return out;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        const double whole = std::round(v);
        if (id == "gain" && gain_.there) return l_->put("Gain", Json::number(whole), error);
        if (id == "offset" && offset_.there) return l_->put("Offset", Json::number(whole), error);
        if (id == "readout" && modes_.size() > 1) return l_->put("ReadoutMode", Json::number(whole), error);
        if (id == "cooler" && canCool_) return l_->put("CoolerOn", Json::boolean(v >= 0.5), error);
        if (id == "target" && canCool_) return l_->put("SetCCDTemperature", Json::number(v), error);
        if (id == "bin") {
            const int before = bin_;
            if (format(std::max(1, std::min(maxBin_, int(whole) + 1)), error)) return true;
            std::string e;
            format(before, e);
            return false;
        }
        error = tr("この設定はありません: ") + id;
        return false;
    }

    bool expose(double seconds, bool dark, Exposure& x, Image& out, std::string& error) override {
        if (!l_->call("StartExposure", {{"Duration", Json::number(seconds)}, {"Light", Json::boolean(!dark)}}, error)) return false;
        const auto stopped = [&] {
            std::string e;
            if (!l_->call("AbortExposure", {}, e)) l_->call("StopExposure", {}, e);
            return false;
        };
        if (!x.wait(std::max(0.0, seconds - x.elapsed()))) return stopped();
        int failures = 0;
        for (;;) {
            Json ready;
            std::string e;
            if (l_->get("ImageReady", ready, e)) {
                failures = 0;
                if (ready.asBool()) break;
                if (number("CameraState", 0) == 5) {  // cameraError
                    error = tr("カメラのドライバーが失敗を知らせました");
                    return false;
                }
            } else if (++failures >= 5) {  // (a moment without the network)
                error = e;
                return false;
            }
            if (x.elapsed() > seconds + 110) {
                stopped();
                error = tr("カメラが応答しません（露出の後 2 分）");
                return false;
            }
            if (!x.wait(l_->pollSeconds())) return stopped();
        }
        AscomArray a;
        if (!l_->image(a, error)) return false;
        // (binned colour frames: the colours are mixed, as other programs take them)
        if (!ascomImage(a, maxAdu_, bin_ == 1 ? bayer_ : CFAPattern::None, out)) {
            error = tr("カメラの画像の形式がわかりません");
            return false;
        }
        return true;
    }

    void idle() override { l_->idle(); }

private:
    struct Choice {
        bool there = false;
        double min = 0, max = 0;
        std::vector<std::string> names;
    };
    double number(const char* property, double def) {
        Json v;
        std::string e;
        return l_->get(property, v, e) ? numberOf(v, def) : def;
    }
    bool has(const char* property) {
        Json v;
        std::string e;
        return l_->get(property, v, e);
    }
    bool truth(const char* property) { return number(property, 0) != 0; }
    void names(const std::string& property, std::vector<std::string>& out) {
        Json v;
        std::string e;
        if (!l_->get(property, v, e) || !v.isArray()) return;
        for (const Json& i : v.items()) out.push_back(i.toText());
    }
    void choice(const std::string& property, Choice& c) {
        if (!has(property.c_str())) return;  // (the camera has none)
        names(property + "s", c.names);
        if (!c.names.empty()) {
            c.max = double(c.names.size() - 1);
        } else {
            c.min = number((property + "Min").c_str(), 0);
            c.max = number((property + "Max").c_str(), 0);
        }
        c.there = c.max > c.min;
    }
    bool format(int bin, std::string& error) {
        const Json b = Json::number(bin), zero = Json::number(0);
        std::string e;
        if (!l_->put("BinX", b, error) || !l_->put("BinY", b, error)) return false;
        l_->put("StartX", zero, e);
        l_->put("StartY", zero, e);
        if (!l_->put("NumX", Json::number(width_ / bin), error) || !l_->put("NumY", Json::number(height_ / bin), error)) return false;
        bin_ = bin;
        return true;
    }

    std::unique_ptr<AscomLink> l_;
    bool connected_ = false, canCool_ = false, canPower_ = false, hasTemperature_ = false;
    int width_ = 0, height_ = 0, bin_ = 1, maxBin_ = 1;
    double maxAdu_ = 65535, exposureMin_ = 0.001, exposureMax_ = 3600;
    CFAPattern bayer_ = CFAPattern::None;
    Choice gain_, offset_;
    std::vector<std::string> modes_;
};

}  // namespace

bool ascomImage(const AscomArray& a, double maxAdu, CFAPattern bayer, Image& out) {
    if (a.width <= 0 || a.height <= 0 || (a.planes != 1 && a.planes != 3)) return false;
    const size_t last = size_t(a.width - 1) * a.stepX + size_t(a.height - 1) * a.stepY + size_t(a.planes - 1) * a.stepPlane;
    if ((last + 1) * elementSize(a.type) > a.bytes.size()) return false;
    out = Image(a.width, a.height, a.planes, a.planes == 1 ? bayer : CFAPattern::None);
    withType(a.type, [&](auto t) {
        using T = decltype(t);
        // (drivers that tell the ADC's maximum but give 16 bit values)
        const double scale = maxAdu < 65535 && highest<T>(a) > maxAdu ? 65535.0 : maxAdu;
        copyArray<T>(a, scale, out);
    });
    return true;
}

std::unique_ptr<Device> ascomDevice(std::unique_ptr<AscomLink> link) { return std::unique_ptr<Device>(new AscomDevice(std::move(link))); }

}  // namespace cam
}  // namespace astro
