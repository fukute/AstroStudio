#include "camera/Camera.hpp"

#include <chrono>
#include <thread>
#include "i18n/I18n.hpp"

namespace astro {
namespace cam {

Settings& settings() {
    static Settings s;
    return s;
}
std::mutex& settingsLock() {
    static std::mutex m;
    return m;
}

std::vector<Driver*> drivers() { 
    return {detail::zwoDriver(),    detail::playerOneDriver(), detail::qhyDriver(),  detail::svbonyDriver(),   detail::touptekDriver(),
            detail::ascomDriver(), detail::alpacaDriver(),    detail::indiDriver(), detail::simulatorDriver()};
}

namespace {
// not the driver of this camera, told by its id alone (asking a driver can take seconds: the network)
bool othersCamera(Driver* d, const std::string& id) {
    const std::pair<const char*, Driver*> known[] = {{"ascom:", detail::ascomDriver()}, {"alpaca:", detail::alpacaDriver()}, {"qhy:", detail::qhyDriver()},
                                                    {"svbony:", detail::svbonyDriver()}, {"indi:", detail::indiDriver()}, {"sim:", detail::simulatorDriver()},
                                                    {"playerone:", detail::playerOneDriver()}};
    for (const auto& k : known)
        if (id.compare(0, std::string(k.first).size(), k.first) == 0) return k.second != d;
    return false;
}
}  // namespace

std::vector<CameraInfo> listAll(std::vector<std::string>& notes) {
    std::vector<CameraInfo> out;
    for (Driver* d : drivers()) {
        std::string note;
        if (!d->available(note)) {
            if (!note.empty()) notes.push_back(d->name() + ": " + note);
            continue;
        }
        std::string err;
        auto list = d->list(err);
        if (!err.empty()) notes.push_back(d->name() + ": " + err);
        out.insert(out.end(), list.begin(), list.end());
    }
    return out;
}

std::unique_ptr<Camera> open(const std::string& id, std::string& error) {
    for (Driver* d : drivers()) {
        std::string note;
        if (othersCamera(d, id) || !d->available(note)) continue;
        std::string err;
        for (const CameraInfo& c : d->list(err))
            if (c.id == id) return d->open(id, error);
    }
    error = tr("カメラが見つかりません（外れた・電源が切れた？）: ") + id;
    return nullptr;
}

bool setup(const std::string& id, std::string& error) {
    for (Driver* d : drivers()) {
        std::string note, err;
        if (othersCamera(d, id) || !d->available(note)) continue;
        for (const CameraInfo& c : d->list(err))
            if (c.id == id) return d->setup(id, error);
    }
    return false;
}

bool capture(Camera& camera, double seconds, bool dark, Image& out, std::string& error, const std::atomic<bool>* cancel) {
    if (!camera.start(seconds, dark, error)) return false;
    const auto started = std::chrono::steady_clock::now();
    for (;;) {
        if (cancel && cancel->load()) {
            camera.abort();
            error = tr("中止しました");
            return false;
        }
        double p = 0;
        const State s = camera.state(p);
        if (s == State::Ready) break;
        if (s == State::Failed || s == State::Idle) {
            error = camera.lastError.empty() ? tr("撮影できませんでした") : camera.lastError;
            return false;
        }
        const double waited = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        if (waited > seconds + 120) {  // the camera does not answer
            camera.abort();
            error = tr("カメラが応答しません（露出の後 2 分）");
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(seconds < 0.5 ? 5 : 50));
    }
    return camera.download(out, error);
}

Image fromRaw16(const uint16_t* data, int w, int h, CFAPattern bayer) {
    Image img(w, h, 1, bayer);
    const size_t n = size_t(w) * h;
    for (size_t i = 0; i < n; ++i) img.data[i] = float(data[i]) / 65535.0f;
    return img;
}

Image fromRaw8(const uint8_t* data, int w, int h, CFAPattern bayer) {
    Image img(w, h, 1, bayer);
    const size_t n = size_t(w) * h;
    for (size_t i = 0; i < n; ++i) img.data[i] = float(data[i]) / 255.0f;
    return img;
}

std::string base64Encode(const unsigned char* d, size_t n) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((n + 2) / 3 * 4);
    for (size_t i = 0; i < n; i += 3) {
        const unsigned v = unsigned(d[i]) << 16 | (i + 1 < n ? unsigned(d[i + 1]) << 8 : 0u) | (i + 2 < n ? unsigned(d[i + 2]) : 0u);
        out += T[(v >> 18) & 63];
        out += T[(v >> 12) & 63];
        out += i + 1 < n ? T[(v >> 6) & 63] : '=';
        out += i + 2 < n ? T[v & 63] : '=';
    }
    return out;
}

std::vector<unsigned char> base64Decode(const std::string& s) {
    static int table[256];
    static bool ready = false;
    if (!ready) {
        for (int& t : table) t = -1;
        const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i = 0; i < 64; ++i) table[static_cast<unsigned char>(T[i])] = i;
        ready = true;
    }
    std::vector<unsigned char> out;
    out.reserve(s.size() / 4 * 3);
    unsigned v = 0;
    int bits = 0;
    for (char ch : s) {
        const int k = table[static_cast<unsigned char>(ch)];
        if (k < 0) continue;  // '=', whitespace, line breaks
        v = (v << 6) | unsigned(k);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<unsigned char>((v >> bits) & 0xff));
        }
    }
    return out;
}

}  // namespace cam
}  // namespace astro
