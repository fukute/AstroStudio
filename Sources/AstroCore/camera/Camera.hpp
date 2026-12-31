// Cameras: astronomy cameras through their makers' SDKs (ZWO ASI, Player One, QHY with the PoleMaster, SVBONY, ToupTek and its
// brands), ASCOM drivers (Windows) and ASCOM Alpaca devices (the network), any camera an INDI server drives (ZWO, QHY,
// Player One, ToupTek, DSLR / mirrorless through gPhoto …), and a simulator (a star field, or the sky around the pole
// with an adjustable polar misalignment: polar alignment can be tried without a camera).
// A camera gives raw frames (mosaic for colour sensors) as Image, normalized to 0..1.
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/Image.hpp"

namespace astro {
namespace cam {

struct CameraInfo {
    std::string id;        // "<driver>:<camera>" (unique while the program runs)
    std::string name;      // shown
    std::string driver;    // "シミュレーター", "ZWO ASI", "Player One", "QHY", "ASCOM", "INDI" …
    int width = 0, height = 0;  // 0: known once the camera is open (ASCOM, QHY …)
    bool color = false;
    CFAPattern bayer = CFAPattern::None;
    double pixelSize = 0;  // micrometres
    int bits = 0;          // ADC
    bool cooler = false;
    std::string note;
};

// a setting of the camera: gain, offset, ISO, binning, cooler …
struct Control {
    std::string id;        // "exposure", "gain", "offset", "iso", "bin", "temperature" (read), "target", "cooler",
                           // "bandwidth", "bits", "wb_r", "wb_b", "sim_…" (simulator)
    std::string name;      // shown (Japanese)
    double min = 0, max = 0, step = 1, value = 0;
    bool writable = true;
    std::vector<std::string> choices;  // a list (ISO "100", "200" …): value is the index
    std::string unit;
    std::string help;
};

enum class State : int { Idle = 0, Exposing = 1, Downloading = 2, Ready = 3, Failed = 4 };

class Camera {
public:
    virtual ~Camera() = default;
    virtual const CameraInfo& info() const = 0;
    virtual std::vector<Control> controls() = 0;  // with the current values
    virtual bool set(const std::string& id, double value, std::string& error) = 0;
    // one exposure (seconds; dark: the shutter closed when the camera has one)
    virtual bool start(double seconds, bool dark, std::string& error) = 0;
    virtual State state(double& progress) = 0;  // progress 0..1 of the exposure
    virtual bool download(Image& out, std::string& error) = 0;  // after Ready
    virtual void abort() = 0;
    std::string lastError;
};

class Driver {
public:
    virtual ~Driver() = default;
    virtual std::string name() const = 0;
    virtual bool available(std::string& note) = 0;  // the SDK / server can be reached
    virtual std::vector<CameraInfo> list(std::string& error) = 0;
    virtual std::unique_ptr<Camera> open(const std::string& id, std::string& error) = 0;
    // the driver's own window of settings (ASCOM: which camera, its options); waits until it is closed
    virtual bool setup(const std::string& id, std::string& error) {
        (void)id;
        (void)error;
        return false;
    }
};

// settings shared by the drivers (the app sets them)
struct Settings {
    std::string indiHost = "localhost";
    int indiPort = 7624;
    bool indiEnabled = false;
    bool alpacaEnabled = false;  // ASCOM Alpaca: the devices of the network
    std::string alpacaHost;      // "": found by themselves (a broadcast)
    int alpacaPort = 11111;
    std::vector<std::string> sdkFolders;  // folders with SDK libraries (any maker's)
    std::vector<std::string> playerOneLibraries;  // the same for Player One's
    std::vector<std::string> zwoLibraries;  // where the ZWO SDK library may be (besides the usual places)
    double latitude = 35.0, longitude = 139.0;  // the simulator's site
};
Settings& settings();
std::mutex& settingsLock();

// all drivers; the cameras of all of them
std::vector<Driver*> drivers();
std::vector<CameraInfo> listAll(std::vector<std::string>& notes);
std::unique_ptr<Camera> open(const std::string& id, std::string& error);
bool setup(const std::string& id, std::string& error);

// one exposure, waiting for it (cancel: stops early); false: error / cancelled
bool capture(Camera& camera, double seconds, bool dark, Image& out, std::string& error, const std::atomic<bool>* cancel = nullptr);

// a frame as the camera gives it: 16 bit (left-aligned) or 8 bit pixels -> Image (0..1), mosaic when colour
Image fromRaw16(const uint16_t* data, int width, int height, CFAPattern bayer);
Image fromRaw8(const uint8_t* data, int width, int height, CFAPattern bayer);

// INDI / base64 helpers (exposed for tests)
std::string base64Encode(const unsigned char* data, size_t n);
std::vector<unsigned char> base64Decode(const std::string& text);

namespace detail {
Driver* simulatorDriver();
Driver* zwoDriver();
Driver* playerOneDriver();
Driver* qhyDriver();
Driver* svbonyDriver();
Driver* touptekDriver();
Driver* ascomDriver();   // (nothing but on Windows)
Driver* alpacaDriver();
Driver* indiDriver();
}  // namespace detail

}  // namespace cam
}  // namespace astro
