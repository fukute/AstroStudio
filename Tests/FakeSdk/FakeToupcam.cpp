// A stand-in for ToupTek's SDK library under the name of a brand (ogmacam), for the tests of camera/Touptek.cpp without a
// camera: a cooled mono camera of 640 x 480, 12 bit. Pixels: 100 + x + the gain; the frame is told by a callback.
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#define CALL __stdcall
using Char = wchar_t;
#define T(x) L##x
#define COPY std::wcscpy
#include <cwchar>
#else
#define API extern "C" __attribute__((visibility("default")))
#define CALL
using Char = char;
#define T(x) x
#define COPY std::strcpy
#endif

namespace {
struct Model {
    const Char* name;
    unsigned long long flag;
    unsigned maxspeed, preview, still, maxfanspeed, ioctrol;
    float xpixsz, ypixsz;
    struct {
        unsigned width, height;
    } res[16];
} model = {T("OGMA AP26MM"), 0x10 | 0x400 | 0x20000 | 0x80000 | 0x400000, 1, 1, 0, 1, 0, 3.76f, 3.76f, {{640, 480}}};
struct Device {
    Char displayname[64], id[64];
    const Model* model;
};
struct Info {
    unsigned width, height, flag, seq;
    unsigned long long timestamp;
    unsigned shutterseq, expotime;
    unsigned short expogain, blacklevel;
};
using Callback = void(CALL*)(unsigned, void*);
int options[256];
bool opened;
Callback callback;
void* context;
unsigned exposure = 1000;
unsigned short gain = 100;
std::thread worker;
int bin() { return options[0x17] ? options[0x17] & 15 : 1; }
}  // namespace

API unsigned CALL Ogmacam_EnumV2(Device* d) {
    if (d) {
        std::memset(d, 0, sizeof *d);
        COPY(d->displayname, T("OGMA AP26MM"));
        COPY(d->id, T("tp-1-2-3"));
        d->model = &model;
    }
    return 1;
}
API void* CALL Ogmacam_Open(const Char* id) {
    if (opened || id[0] != T('t')) return nullptr;
    opened = true;
    std::memset(options, 0, sizeof options);
    return &model;
}
API void CALL Ogmacam_Close(void*) { opened = false; }
API int CALL Ogmacam_StartPullModeWithCallback(void*, Callback f, void* c) {
    callback = f, context = c;
    return 0;
}
API int CALL Ogmacam_Stop(void*) {
    if (worker.joinable()) worker.join();
    return 0;
}
API int CALL Ogmacam_Trigger(void*, unsigned short n) {
    if (options[0x0b] != 1) return -1;
    if (n == 0) return 0;
    if (worker.joinable()) worker.join();
    worker = std::thread([] {
        std::this_thread::sleep_for(std::chrono::microseconds(exposure));
        callback(4, context);
    });
    return 0;
}
API int CALL Ogmacam_put_Option(void*, unsigned o, int v) {
    options[o] = v;
    return 1;  // (S_FALSE: fine too)
}
API int CALL Ogmacam_get_Option(void*, unsigned o, int* v) {
    if (o == 0x36) return -1;
    *v = options[o];
    return 0;
}
API int CALL Ogmacam_put_eSize(void*, unsigned) { return 0; }
API int CALL Ogmacam_get_FinalSize(void*, int* w, int* h) {
    *w = 640 / bin(), *h = 480 / bin();
    return 0;
}
API int CALL Ogmacam_get_RawFormat(void*, unsigned* fourcc, unsigned* bits) {
    *fourcc = 0, *bits = 12;
    return 0;
}
API int CALL Ogmacam_put_AutoExpoEnable(void*, int) { return 0; }
API int CALL Ogmacam_put_ExpoTime(void*, unsigned us) {
    exposure = us;
    return 0;
}
API int CALL Ogmacam_get_ExpTimeRange(void*, unsigned* a, unsigned* b, unsigned* d) {
    *a = 100, *b = 3600000000u, *d = 10000;
    return 0;
}
API int CALL Ogmacam_put_ExpoAGain(void*, unsigned short g) {
    gain = g;
    return 0;
}
API int CALL Ogmacam_get_ExpoAGain(void*, unsigned short* g) {
    *g = gain;
    return 0;
}
API int CALL Ogmacam_get_ExpoAGainRange(void*, unsigned short* a, unsigned short* b, unsigned short* d) {
    *a = 100, *b = 10000, *d = 100;
    return 0;
}
API int CALL Ogmacam_get_Temperature(void*, short* t) {
    *t = short(options[8] ? options[0x0f] : 183);
    return 0;
}
API int CALL Ogmacam_PullImageV3(void*, void* data, int still, int, int pitch, Info* f) {
    if (still || pitch != -1 || options[4] != 1 || options[6] != 1 || options[0x23] != 0) return -1;
    std::memset(f, 0, sizeof *f);
    f->width = unsigned(640 / bin()), f->height = unsigned(480 / bin());
    auto* p = static_cast<uint16_t*>(data);
    for (unsigned y = 0; y < f->height; ++y)
        for (unsigned x = 0; x < f->width; ++x) *p++ = uint16_t(100 + x + gain);
    return 0;
}
