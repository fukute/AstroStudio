// A stand-in for SVBONY's SDK library (SVBCameraSDK), for the tests of camera/Svbony.cpp without a camera: a cooled colour
// camera of 648 x 484. Pixels: 1000 + x + gain; the first frame after a start is an old one (all 7), as with the real SDK.
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#else
#define API extern "C" __attribute__((visibility("default")))
#endif

namespace {
struct Info {
    char FriendlyName[32], CameraSN[32], PortType[32];
    unsigned int DeviceID;
    int CameraID;
};
struct Property {
    long MaxHeight, MaxWidth;
    int IsColorCam, BayerPattern, SupportedBins[16], SupportedVideoFormat[8], MaxBitDepth, IsTriggerCam;
};
struct Caps {
    char Name[64], Description[128];
    long MaxValue, MinValue, DefaultValue;
    int IsAutoSupported, IsWritable, ControlType;
    char Unused[32];
};
struct Value {
    int id;
    long low, high, now;
} values[] = {{0, 0, 500, 0}, {1, 100, 2000000000, 10000}, {13, 0, 255, 0}, {14, 0, 1, 0}, {15, -400, 300, 0}, {16, -500, 800, 215}, {17, 0, 100, 0}, {18, 0, 1, 1}};
Value* find(int id) {
    for (Value& v : values)
        if (v.id == id) return &v;
    return nullptr;
}
bool opened, running, triggered, stale;
int width, height, bin = 1, mode, type;
std::chrono::steady_clock::time_point began;
}  // namespace

API int SVBGetNumOfConnectedCameras() { return 1; }
API int SVBGetCameraInfo(Info* p, int i) {
    std::memset(p, 0, sizeof *p);
    std::strcpy(p->FriendlyName, "SVBONY SV405CC");
    std::strcpy(p->CameraSN, "0405CAFE");
    p->CameraID = 3;
    return i == 0 ? 0 : 1;
}
API int SVBGetCameraProperty(int id, Property* p) {
    std::memset(p, 0, sizeof *p);
    p->MaxWidth = 648, p->MaxHeight = 484, p->IsColorCam = 1, p->BayerPattern = 2, p->MaxBitDepth = 14, p->IsTriggerCam = 1;
    p->SupportedBins[0] = 1, p->SupportedBins[1] = 2;
    p->SupportedVideoFormat[0] = 0, p->SupportedVideoFormat[1] = 4, p->SupportedVideoFormat[2] = -1;
    return id == 3 && opened ? 0 : 2;
}
API int SVBOpenCamera(int id) {
    if (id != 3 || opened) return 2;
    opened = true;
    return 0;
}
API int SVBCloseCamera(int) {
    opened = running = false;
    return 0;
}
API int SVBGetNumOfControls(int, int* n) {
    *n = int(sizeof values / sizeof values[0]);
    return 0;
}
API int SVBGetControlCaps(int, int i, Caps* c) {
    std::memset(c, 0, sizeof *c);
    c->ControlType = values[i].id, c->MinValue = values[i].low, c->MaxValue = values[i].high, c->IsWritable = values[i].id != 16 && values[i].id != 17;
    return 0;
}
API int SVBGetControlValue(int, int id, long* v, int* automatic) {
    if (!find(id)) return 3;
    *v = find(id)->now, *automatic = 0;
    return 0;
}
API int SVBSetControlValue(int, int id, long v, int) {
    if (!find(id)) return 3;
    find(id)->now = v;
    return 0;
}
API int SVBSetOutputImageType(int, int t) {
    if (running || (t != 0 && t != 4)) return 9;
    type = t;
    return 0;
}
API int SVBSetROIFormat(int, int x, int y, int w, int h, int b) {
    if (running) return 12;
    if (x || y || w % 8 || h % 2 || w * b > 648 || h * b > 484) return 8;
    width = w, height = h, bin = b;
    return 0;
}
API int SVBGetROIFormat(int, int* x, int* y, int* w, int* h, int* b) {
    *x = *y = 0, *w = width, *h = height, *b = bin;
    return 0;
}
API int SVBSetCameraMode(int, int m) {
    if (running) return 14;
    mode = m;
    return 0;
}
API int SVBStartVideoCapture(int) {
    running = stale = true;
    triggered = false;
    return 0;
}
API int SVBStopVideoCapture(int) {
    running = triggered = false;
    return 0;
}
API int SVBSendSoftTrigger(int) {
    if (!running || mode != 1) return 17;
    triggered = true;
    began = std::chrono::steady_clock::now();
    return 0;
}
API int SVBGetVideoData(int, unsigned char* data, long size, int ms) {
    if (!running || size < long(width) * height * (type == 4 ? 2 : 1)) return 13;
    auto* p = reinterpret_cast<uint16_t*>(data);
    if (stale) {
        stale = false;
        for (int i = 0; i < width * height; ++i) p[i] = 7;
        return 0;
    }
    if (!triggered) return 11;
    const auto done = began + std::chrono::microseconds(find(1)->now), late = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    std::this_thread::sleep_until(done < late ? done : late);
    if (std::chrono::steady_clock::now() < done) return 11;
    triggered = false;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) *p++ = uint16_t(1000 + x + find(0)->now);
    return 0;
}
API int SVBGetSensorPixelSize(int, float* v) {
    *v = 4.63f;
    return 0;
}
API int SVBSetAutoSaveParam(int, int on) { return on ? 16 : 0; }
