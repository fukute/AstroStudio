// A stand-in for Player One's SDK library (PlayerOneCamera), for the tests of camera/PlayerOne.cpp without a camera:
// one cooled colour camera of 640 x 480 whose pixels are 1000 + x + gain, with the calls and the layout of the public
// header PlayerOneCamera.h (V3.10).
#include <chrono>
#include <cstring>

#ifdef _WIN32
#define API extern "C" __declspec(dllexport)
#else
#define API extern "C" __attribute__((visibility("default")))
#endif

namespace {
struct Properties {
    char cameraModelName[256];
    char userCustomID[16];
    int cameraID, maxWidth, maxHeight, bitDepth;
    int isColorCamera, isHasST4Port, isHasCooler, isUSB3Speed, bayerPattern;
    double pixelSize;
    char SN[64], sensorModelName[32], localPath[256];
    int bins[8], imgFormats[8];
    int isSupportHardBin, pID;
    char reserved[248];
};
union Value {
    long i;
    double f;
    int b;
};
struct Attributes {
    int isSupportAuto, isWritable, isReadable, configID, valueType;
    Value max, min, def;
    char szConfName[64], szDescription[128], reserved[64];
};
enum { INT, FLOAT, BOOL };
struct Config {
    int id, type;
    double low, high, now;
};
Config configs[] = {{0, INT, 10, 2e9, 10000}, {1, INT, 0, 500, 0},  {3, FLOAT, -50, 80, 21.5}, {7, INT, 0, 255, 10},
                    {16, INT, 0, 100, 0},     {17, INT, -40, 30, 0}, {18, BOOL, 0, 1, 0},       {20, INT, 0, 100, 0},
                    {28, INT, 35, 100, 90},   {30, BOOL, 0, 1, 1}};
bool opened, ready_, exposing;
int width = 640, height = 480, bin = 1, format = 0;
std::chrono::steady_clock::time_point started;

Value pack(const Config& c, double v) {
    Value x{};
    if (c.type == INT) x.i = long(v);
    else if (c.type == FLOAT) x.f = v;
    else x.b = v != 0;
    return x;
}
Config* find(int id) {
    for (Config& c : configs)
        if (c.id == id) return &c;
    return nullptr;
}
double now(int id) { return find(id)->now; }
bool frameReady() {
    return exposing && std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - started).count() >= now(0);
}
}  // namespace

API int POAGetCameraCount() { return 1; }
API int POAGetCameraProperties(int index, Properties* p) {
    if (index != 0) return 1;
    std::memset(p, 0, sizeof *p);
    std::strcpy(p->cameraModelName, "Fake-C Pro");
    std::strcpy(p->userCustomID, "Juno");
    std::strcpy(p->SN, "SN0001");
    p->cameraID = 7;
    p->maxWidth = 640;
    p->maxHeight = 480;
    p->bitDepth = 12;
    p->isColorCamera = p->isHasCooler = 1;
    p->bayerPattern = 0;
    p->pixelSize = 2.9;
    p->bins[0] = 1;
    p->bins[1] = 2;
    p->imgFormats[1] = 1;
    p->imgFormats[2] = -1;
    return 0;
}
API int POAOpenCamera(int id) { return id == 7 ? (opened = true, 0) : 2; }
API int POAInitCamera(int) { return opened ? (ready_ = true, 0) : 5; }
API int POACloseCamera(int) { return opened = ready_ = exposing = false, 0; }
API int POAGetConfigsCount(int, int* n) { return *n = int(sizeof configs / sizeof *configs), 0; }
API int POAGetConfigAttributes(int, int i, Attributes* a) {
    const Config& c = configs[i];
    std::memset(a, 0, sizeof *a);
    a->configID = c.id;
    a->valueType = c.type;
    a->max = pack(c, c.high);
    a->min = pack(c, c.low);
    a->isWritable = c.id != 3 && c.id != 16;
    a->isReadable = 1;
    return 0;
}
API int POASetConfig(int, int id, Value v, int) {
    Config* c = find(id);
    if (!ready_ || !c) return 3;
    const double x = c->type == INT ? double(v.i) : c->type == FLOAT ? v.f : v.b;
    if (x < c->low || x > c->high) return 7;
    c->now = x;
    return 0;
}
API int POAGetConfig(int, int id, Value* v, int* automatic) {
    Config* c = find(id);
    if (!ready_ || !c) return 3;
    *v = pack(*c, c->now);
    *automatic = 0;
    return 0;
}
API int POASetImageStartPos(int, int, int) { return 0; }
API int POASetImageSize(int, int w, int h) {
    if (exposing) return 11;
    if (w % 4 || h % 2 || w * bin > 640 || h * bin > 480) return 4;
    width = w;
    height = h;
    return 0;
}
API int POAGetImageSize(int, int* w, int* h) { return *w = width, *h = height, 0; }
API int POASetImageBin(int, int b) { return b == 1 || b == 2 ? (bin = b, 0) : 4; }
API int POASetImageFormat(int, int f) { return f == 0 || f == 1 ? (format = f, 0) : 4; }
API int POAStartExposure(int, int) { return exposing ? 11 : (exposing = true, started = std::chrono::steady_clock::now(), 0); }
API int POAStopExposure(int) { return exposing = false, 0; }
API int POAGetCameraState(int, int* s) { return *s = exposing && !frameReady() ? 2 : 1, 0; }
API int POAImageReady(int, int* r) { return *r = frameReady(), 0; }
API int POAGetImageData(int, unsigned char* buffer, long size, int) {
    if (!frameReady()) return 9;
    if (size < long(width) * height * (format ? 2 : 1)) return 10;
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) {
            const int v = 1000 + x + int(now(1));
            if (format) reinterpret_cast<unsigned short*>(buffer)[y * width + x] = (unsigned short)v;
            else buffer[y * width + x] = (unsigned char)(v >> 8);
        }
    exposing = false;
    return 0;
}
