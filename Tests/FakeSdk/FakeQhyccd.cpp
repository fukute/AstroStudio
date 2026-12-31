// A stand-in for QHYCCD's SDK library (qhyccd), for the tests of camera/Qhy.cpp without a camera: a PoleMaster (1280 x 960,
// mono) and a cooled colour camera with a covered edge. Pixels: 1000 + x + gain.
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#define CALL __stdcall
#else
#define API extern "C" __attribute__((visibility("default")))
#define CALL
#endif

namespace {
struct Camera {
    bool color, opened, init;
    uint32_t w, h, x0, y0;  // the chip, its covered edge
    double gain, offset, exposure, target, pwm;
    uint32_t bin, rx, ry, rw, rh;
    bool exposing;
    std::chrono::steady_clock::time_point began;
};
Camera cams[2] = {{false, false, false, 1280, 960, 0, 0, 10, 1, 0, 0, 0, 1, 0, 0, 0, 0, false, {}},
                  {true, false, false, 700, 500, 23, 11, 30, 5, 0, 0, 0, 1, 0, 0, 0, 0, false, {}}};
const uint32_t ERR = 0xFFFFFFFF;
Camera* at(void* h) { return static_cast<Camera*>(h); }
}  // namespace

API uint32_t CALL InitQHYCCDResource() { return 0; }
API uint32_t CALL ScanQHYCCD() { return 2; }
API uint32_t CALL GetQHYCCDId(uint32_t i, char* id) {
    if (i > 1) return ERR;
    std::strcpy(id, i == 0 ? "POLEMASTER-e4b0c1d2" : "QHY9999C-0123456789abcdef");
    return 0;
}
API void* CALL OpenQHYCCD(char* id) {
    Camera* c = std::strstr(id, "POLEMASTER") ? &cams[0] : &cams[1];
    if (c->opened) return nullptr;
    c->opened = true;
    return c;
}
API uint32_t CALL CloseQHYCCD(void* h) {
    at(h)->opened = at(h)->init = false;
    return 0;
}
API uint32_t CALL SetQHYCCDStreamMode(void*, uint8_t mode) { return mode == 0 ? 0 : ERR; }
API uint32_t CALL InitQHYCCD(void* h) {
    at(h)->init = true;
    return 0;
}
API uint32_t CALL IsQHYCCDControlAvailable(void* h, int id) {
    const bool c = at(h)->color;
    switch (id) {
        case 6: case 7: case 8: case 10: case 21: return 0;
        case 18: return c ? 0 : ERR;       // cooler
        case 20: return c ? 4 : ERR;       // CAM_COLOR: BAYER_RG
        case 22: return 0;                 // 2 x 2
        default: return ERR;
    }
}
API uint32_t CALL SetQHYCCDParam(void* h, int id, double v) {
    Camera* c = at(h);
    if (id == 6) c->gain = v;
    else if (id == 7) c->offset = v;
    else if (id == 8) c->exposure = v;
    else if (id == 18) c->target = v, c->pwm = 128;
    else if (id == 16) c->pwm = v;
    else return ERR;
    return 0;
}
API double CALL GetQHYCCDParam(void* h, int id) {
    Camera* c = at(h);
    return id == 6 ? c->gain : id == 7 ? c->offset : id == 8 ? c->exposure : id == 14 ? (c->pwm > 0 ? c->target : 20.5) : id == 15 ? c->pwm : double(ERR);
}
API uint32_t CALL GetQHYCCDParamMinMaxStep(void*, int id, double* a, double* b, double* s) {
    *a = id == 8 ? 20 : 0;
    *b = id == 8 ? 3.6e9 : id == 6 ? 100 : 255;
    *s = 1;
    return id >= 6 && id <= 8 ? 0 : ERR;
}
API uint32_t CALL SetQHYCCDBinMode(void* h, uint32_t a, uint32_t b) {
    if (a != b || a < 1 || a > 2) return ERR;
    at(h)->bin = a;
    return 0;
}
API uint32_t CALL SetQHYCCDBitsMode(void*, uint32_t bits) { return bits == 16 || bits == 8 ? 0 : ERR; }
API uint32_t CALL SetQHYCCDDebayerOnOff(void*, bool on) { return on ? ERR : 0; }
API uint32_t CALL SetQHYCCDResolution(void* h, uint32_t x, uint32_t y, uint32_t w, uint32_t hh) {
    Camera* c = at(h);
    if ((x + w) * c->bin > c->w || (y + hh) * c->bin > c->h) return ERR;
    c->rx = x, c->ry = y, c->rw = w, c->rh = hh;
    return 0;
}
API uint32_t CALL GetQHYCCDMemLength(void* h) { return at(h)->w * at(h)->h * 2; }
API uint32_t CALL GetQHYCCDChipInfo(void* h, double* cw, double* ch, uint32_t* w, uint32_t* hh, double* pw, double* ph, uint32_t* bpp) {
    *cw = 4.8, *ch = 3.6, *w = at(h)->w, *hh = at(h)->h, *pw = *ph = 3.75, *bpp = 16;
    return at(h)->init ? 0 : ERR;
}
API uint32_t CALL GetQHYCCDEffectiveArea(void* h, uint32_t* x, uint32_t* y, uint32_t* w, uint32_t* hh) {
    Camera* c = at(h);
    *x = c->x0, *y = c->y0, *w = c->w - c->x0, *hh = c->h - c->y0;
    return 0;
}
API uint32_t CALL ExpQHYCCDSingleFrame(void* h) {
    at(h)->exposing = true;
    at(h)->began = std::chrono::steady_clock::now();
    return 0;
}
API uint32_t CALL GetQHYCCDSingleFrame(void* h, uint32_t* w, uint32_t* hh, uint32_t* bpp, uint32_t* channels, uint8_t* data) {
    Camera* c = at(h);
    if (!c->exposing) return ERR;
    std::this_thread::sleep_until(c->began + std::chrono::microseconds(long(c->exposure)));
    c->exposing = false;
    *w = c->rw, *hh = c->rh, *bpp = 16, *channels = 1;
    auto* p = reinterpret_cast<uint16_t*>(data);
    for (uint32_t y = 0; y < c->rh; ++y)
        for (uint32_t x = 0; x < c->rw; ++x) *p++ = uint16_t(1000 + c->rx + x + c->gain);
    return 0;
}
API uint32_t CALL CancelQHYCCDExposingAndReadout(void* h) {
    at(h)->exposing = false;
    return 0;
}
