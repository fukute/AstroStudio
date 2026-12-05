// INDI: the open protocol of astronomy devices (XML over TCP, port 7624). An INDI server (indiserver, in KStars
// for macOS, Astroberry, StellarMate …) drives the cameras: ZWO, QHY, Player One, ToupTek, Canon / Nikon / Sony
// through gPhoto … This client lists the CCD devices, sets exposure, gain, offset, ISO, binning and cooling, and
// receives the frames (FITS, or the camera's RAW file) as BLOBs.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

#include "camera/Camera.hpp"
#include "io/ImageIO.hpp"
#include "core/FileUtil.hpp"
#include "i18n/I18n.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
typedef SOCKET SocketHandle;
static const SocketHandle kNoSocket = INVALID_SOCKET;
#else
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int SocketHandle;
static const SocketHandle kNoSocket = -1;
#endif

namespace astro {
namespace cam {
namespace {

// ---- a small XML reader (INDI's messages) --------------------------------------------------------------
struct Node {
    std::string name, text;
    std::map<std::string, std::string> attrs;
    std::vector<Node> children;
    std::string attr(const std::string& k, const std::string& d = "") const {
        auto it = attrs.find(k);
        return it == attrs.end() ? d : it->second;
    }
};

std::string unescape(const std::string& s) {
    if (s.find('&') == std::string::npos) return s;
    std::string o;
    o.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') {
            o += s[i];
            continue;
        }
        const size_t e = s.find(';', i);
        if (e == std::string::npos) {
            o += s[i];
            continue;
        }
        const std::string ent = s.substr(i + 1, e - i - 1);
        if (ent == "lt") o += '<';
        else if (ent == "gt") o += '>';
        else if (ent == "amp") o += '&';
        else if (ent == "quot") o += '"';
        else if (ent == "apos") o += '\'';
        else if (!ent.empty() && ent[0] == '#') o += char(std::atoi(ent.c_str() + (ent.size() > 1 && ent[1] == 'x' ? 2 : 1)));
        else o += "&" + ent + ";";
        i = e;
    }
    return o;
}

std::string escape(const std::string& s) {
    std::string o;
    for (char c : s) {
        if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '&') o += "&amp;";
        else if (c == '"') o += "&quot;";
        else o += c;
    }
    return o;
}

// parses the element starting at s[i] ('<'); i ends after it
bool parseNode(const std::string& s, size_t& i, Node& n) {
    if (i >= s.size() || s[i] != '<') return false;
    size_t j = i + 1;
    while (j < s.size() && !std::isspace(static_cast<unsigned char>(s[j])) && s[j] != '>' && s[j] != '/') ++j;
    n.name = s.substr(i + 1, j - i - 1);
    // attributes
    for (;;) {
        while (j < s.size() && std::isspace(static_cast<unsigned char>(s[j]))) ++j;
        if (j >= s.size()) return false;
        if (s[j] == '/') {  // self-closing
            i = s.find('>', j);
            if (i == std::string::npos) return false;
            ++i;
            return true;
        }
        if (s[j] == '>') {
            ++j;
            break;
        }
        const size_t eq = s.find('=', j);
        if (eq == std::string::npos) return false;
        std::string key = s.substr(j, eq - j);
        while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back()))) key.pop_back();
        size_t q = eq + 1;
        while (q < s.size() && std::isspace(static_cast<unsigned char>(s[q]))) ++q;
        if (q >= s.size()) return false;
        const char quote = s[q];
        const size_t e = s.find(quote, q + 1);
        if (e == std::string::npos) return false;
        n.attrs[key] = unescape(s.substr(q + 1, e - q - 1));
        j = e + 1;
    }
    // content: text and children until </name>
    for (;;) {
        const size_t lt = s.find('<', j);
        if (lt == std::string::npos) return false;
        if (lt > j) n.text += s.substr(j, lt - j);
        if (s.compare(lt, 2, "</") == 0) {
            const size_t gt = s.find('>', lt);
            if (gt == std::string::npos) return false;
            i = gt + 1;
            n.text = unescape(n.text);
            return true;
        }
        if (s.compare(lt, 4, "<!--") == 0) {
            const size_t e = s.find("-->", lt);
            if (e == std::string::npos) return false;
            j = e + 3;
            continue;
        }
        Node c;
        size_t k = lt;
        if (!parseNode(s, k, c)) return false;
        n.children.push_back(std::move(c));
        j = k;
    }
}

// scans a top-level element from pos on (resumable: a frame of tens of MB arrives in many pieces and is
// scanned once). true: complete, it ends at pos
bool scanElement(const std::string& b, size_t& pos, int& depth) {
    size_t i = pos;
    for (;;) {
        const size_t lt = b.find('<', i);
        if (lt == std::string::npos) {
            pos = b.size();
            return false;
        }
        const size_t gt = b.find('>', lt);
        if (gt == std::string::npos || lt + 1 >= b.size()) {
            pos = lt;
            return false;
        }
        i = gt + 1;
        if (b[lt + 1] == '?' || b[lt + 1] == '!') {
            if (depth == 0) {  // a declaration on its own
                pos = i;
                return true;
            }
            continue;
        }
        if (b[lt + 1] == '/') --depth;
        else if (b[gt - 1] != '/') ++depth;
        if (depth <= 0) {
            depth = 0;
            pos = i;
            return true;
        }
    }
}

// ---- properties -------------------------------------------------------------------------------------------
struct Element {
    std::string label, value;
    double min = 0, max = 0, step = 0;
};
struct Property {
    std::string type;  // Number, Switch, Text, Light, BLOB
    std::string state, perm, label, rule;
    std::vector<std::pair<std::string, Element>> elements;
    Element* find(const std::string& n) {
        for (auto& e : elements)
            if (e.first == n) return &e.second;
        return nullptr;
    }
};
struct Device {
    std::map<std::string, Property> props;
    std::vector<unsigned char> blob;
    std::string blobFormat;
    int blobCount = 0;
    std::string lastMessage;
};

double number(const std::string& s) { return std::atof(s.c_str()); }

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

class Client {
public:
    Client(std::string host, int port) : host_(std::move(host)), port_(port) {}
    ~Client() { close(); }

    bool connect(std::string& error) {
        std::lock_guard<std::mutex> g(connectLock_);
        if (alive_) return true;
#ifdef _WIN32
        static bool wsa = false;
        if (!wsa) {
            WSADATA d;
            WSAStartup(MAKEWORD(2, 2), &d);
            wsa = true;
        }
#endif
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host_.c_str(), std::to_string(port_).c_str(), &hints, &res) != 0 || !res) {
            error = tr("INDI サーバーの名前を解決できません: ") + host_;
            return false;
        }
        SocketHandle s = kNoSocket;
        for (addrinfo* a = res; a; a = a->ai_next) {
            s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s == kNoSocket) continue;
            if (connectWithTimeout(s, a->ai_addr, socklen_t(a->ai_addrlen), 3000)) break;
            closeSocket(s);
            s = kNoSocket;
        }
        freeaddrinfo(res);
        if (s == kNoSocket) {
            error = tr("INDI サーバーにつながりません（") + host_ + ":" + std::to_string(port_) + tr("。indiserver が動いているか確かめてください）");
            return false;
        }
        sock_ = s;
        alive_ = true;
        reader_ = std::thread([this] { readLoop(); });
        send("<getProperties version=\"1.7\"/>\n");
        return true;
    }

    void close() {
        {
            std::lock_guard<std::mutex> g(connectLock_);
            if (sock_ != kNoSocket) {
#ifdef _WIN32
                shutdown(sock_, SD_BOTH);
#else
                shutdown(sock_, SHUT_RDWR);
#endif
                closeSocket(sock_);
                sock_ = kNoSocket;
            }
        }
        if (reader_.joinable()) reader_.join();
        alive_ = false;
    }

    bool alive() const { return alive_; }

    bool send(const std::string& xml) {
        std::lock_guard<std::mutex> g(sendLock_);
        if (sock_ == kNoSocket) return false;
        size_t off = 0;
        while (off < xml.size()) {
            const auto n = ::send(sock_, xml.data() + off, int(xml.size() - off), 0);
            if (n <= 0) return false;
            off += size_t(n);
        }
        return true;
    }

    // waits until pred() (under the lock) or the timeout
    template <class P>
    bool waitFor(double seconds, P pred) {
        std::unique_lock<std::mutex> g(m_);
        return cv_.wait_for(g, std::chrono::milliseconds(int(seconds * 1000)), [&] { return pred() || !alive_; }) && alive_;
    }

    std::mutex m_;
    std::condition_variable cv_;
    std::map<std::string, Device> devices;  // under m_

    void setNumber(const std::string& dev, const std::string& prop, const std::vector<std::pair<std::string, double>>& v) {
        std::string x = "<newNumberVector device=\"" + escape(dev) + "\" name=\"" + escape(prop) + "\">";
        for (const auto& e : v) {
            char b[64];
            std::snprintf(b, sizeof b, "%.10g", e.second);
            x += "<oneNumber name=\"" + escape(e.first) + "\">" + b + "</oneNumber>";
        }
        send(x + "</newNumberVector>\n");
    }
    void setSwitch(const std::string& dev, const std::string& prop, const std::string& on) {
        std::vector<std::string> names;
        std::string rule;
        {
            std::lock_guard<std::mutex> g(m_);
            auto& p = devices[dev].props[prop];
            rule = p.rule;
            for (const auto& e : p.elements) names.push_back(e.first);
        }
        std::string x = "<newSwitchVector device=\"" + escape(dev) + "\" name=\"" + escape(prop) + "\">";
        if (rule == "OneOfMany" || rule.empty()) {
            for (const auto& n : names) x += "<oneSwitch name=\"" + escape(n) + "\">" + (n == on ? "On" : "Off") + "</oneSwitch>";
        } else {
            x += "<oneSwitch name=\"" + escape(on) + "\">On</oneSwitch>";
        }
        send(x + "</newSwitchVector>\n");
    }

private:
    static void closeSocket(SocketHandle s) {
#ifdef _WIN32
        closesocket(s);
#else
        ::close(s);
#endif
    }

    static bool connectWithTimeout(SocketHandle s, const sockaddr* a, socklen_t len, int ms) {
#ifdef _WIN32
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        ::connect(s, a, len);
        fd_set w;
        FD_ZERO(&w);
        FD_SET(s, &w);
        timeval tv{ms / 1000, (ms % 1000) * 1000};
        const bool ok = select(0, nullptr, &w, nullptr, &tv) == 1;
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        return ok;
#else
        const int flags = fcntl(s, F_GETFL, 0);
        fcntl(s, F_SETFL, flags | O_NONBLOCK);
        int r = ::connect(s, a, len);
        if (r != 0) {
            pollfd p{s, POLLOUT, 0};
            if (poll(&p, 1, ms) != 1) return false;
            int err = 0;
            socklen_t el = sizeof err;
            getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el);
            if (err != 0) return false;
        }
        fcntl(s, F_SETFL, flags);
        return true;
#endif
    }

    void readLoop() {
        std::string buf;
        std::vector<char> chunk(1 << 16);
        const size_t none = std::string::npos;
        size_t pos = 0, start = none;  // the element being received starts at `start`, scanned up to `pos`
        int depth = 0;
        for (;;) {
            const auto n = ::recv(sock_, chunk.data(), int(chunk.size()), 0);
            if (n <= 0) break;
            buf.append(chunk.data(), size_t(n));
            for (;;) {
                if (start == none) {
                    const size_t lt = buf.find('<', pos);
                    if (lt == none) {
                        pos = buf.size();
                        break;
                    }
                    start = pos = lt;
                    depth = 0;
                }
                if (!scanElement(buf, pos, depth)) break;
                if (buf[start + 1] != '?' && buf[start + 1] != '!') {
                    Node node;
                    size_t k = start;
                    if (parseNode(buf, k, node)) handle(node);
                }
                start = none;
            }
            const size_t keep = start == none ? pos : start;
            if (keep > (1 << 20) || keep == buf.size()) {
                buf.erase(0, keep);
                pos -= keep;
                if (start != none) start -= keep;
            }
        }
        {
            std::lock_guard<std::mutex> g(m_);
            alive_ = false;
        }
        cv_.notify_all();
    }

    void handle(const Node& n) {
        const std::string dev = n.attr("device");
        std::lock_guard<std::mutex> g(m_);
        if (n.name == "message") {
            devices[dev].lastMessage = n.attr("message");
        } else if (n.name == "delProperty") {
            auto it = devices.find(dev);
            if (it != devices.end()) {
                const std::string name = n.attr("name");
                if (name.empty()) devices.erase(it);
                else it->second.props.erase(name);
            }
        } else if (n.name.compare(0, 3, "def") == 0 || n.name.compare(0, 3, "set") == 0) {
            const bool def = n.name[0] == 'd';
            std::string type = n.name.substr(3);
            type = type.substr(0, type.size() - 6);  // "NumberVector" -> "Number"
            Device& d = devices[dev];
            Property& p = d.props[n.attr("name")];
            p.type = type;
            if (n.attrs.count("state")) p.state = n.attr("state");
            if (def) {
                p.perm = n.attr("perm");
                p.label = n.attr("label");
                p.rule = n.attr("rule");
                p.elements.clear();
            }
            for (const Node& c : n.children) {
                const std::string en = c.attr("name");
                Element* e = p.find(en);
                if (!e) {
                    p.elements.push_back({en, Element()});
                    e = &p.elements.back().second;
                }
                if (def) {
                    e->label = c.attr("label", en);
                    e->min = number(c.attr("min"));
                    e->max = number(c.attr("max"));
                    e->step = number(c.attr("step"));
                }
                if (type == "BLOB") {
                    if (!def && !trim(c.text).empty()) {
                        std::vector<unsigned char> bytes = base64Decode(c.text);
                        const std::string fmt = c.attr("format");
                        if (fmt.size() > 2 && fmt.compare(fmt.size() - 2, 2, ".z") == 0) {
                            // zlib-compressed (CCD_COMPRESSION)
                            uLongf len = uLongf(std::max<double>(1.0, number(c.attr("size"))));
                            std::vector<unsigned char> raw(len);
                            if (uncompress(raw.data(), &len, bytes.data(), uLong(bytes.size())) == Z_OK) {
                                raw.resize(len);
                                bytes.swap(raw);
                            }
                            d.blobFormat = fmt.substr(0, fmt.size() - 2);
                        } else {
                            d.blobFormat = fmt;
                        }
                        d.blob = std::move(bytes);
                        ++d.blobCount;
                    }
                } else {
                    e->value = trim(c.text);
                }
            }
        }
        cv_.notify_all();
    }

    std::string host_;
    int port_;
    SocketHandle sock_ = kNoSocket;
    std::thread reader_;
    std::mutex sendLock_, connectLock_;
    std::atomic<bool> alive_{false};
};

std::mutex& clientLock() {
    static std::mutex m;
    return m;
}
std::shared_ptr<Client>& sharedClient() {
    static std::shared_ptr<Client> c;
    return c;
}

std::shared_ptr<Client> client(std::string& error) {
    std::string host;
    int port;
    {
        std::lock_guard<std::mutex> g(settingsLock());
        host = settings().indiHost;
        port = settings().indiPort;
    }
    std::lock_guard<std::mutex> g(clientLock());
    auto& c = sharedClient();
    static std::string key;
    const std::string k = host + ":" + std::to_string(port);
    if (c && (key != k || !c->alive())) c.reset();
    if (!c) {
        auto n = std::make_shared<Client>(host, port);
        if (!n->connect(error)) return nullptr;
        // the definitions arrive in a moment
        n->waitFor(1.5, [&] { return !n->devices.empty(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        c = n;
        key = k;
    }
    return c;
}

bool isCamera(const Device& d) {
    auto it = d.props.find("DRIVER_INFO");
    if (it != d.props.end()) {
        for (const auto& e : it->second.elements)
            if (e.first == "DRIVER_INTERFACE") return (std::atoi(e.second.value.c_str()) & 2) != 0;
    }
    return d.props.count("CCD_EXPOSURE") > 0;
}

class IndiCamera : public Camera {
public:
    IndiCamera(std::shared_ptr<Client> c, std::string dev, CameraInfo info) : c_(std::move(c)), dev_(std::move(dev)), info_(std::move(info)) {}

    bool init(std::string& error) {
        c_->setSwitch(dev_, "CONNECTION", "CONNECT");
        const bool ok = c_->waitFor(20, [&] {
            auto& d = c_->devices[dev_];
            auto it = d.props.find("CONNECTION");
            if (it == d.props.end()) return false;
            Element* e = it->second.find("CONNECT");
            return e && e->value == "On" && it->second.state != "Busy" && d.props.count("CCD_EXPOSURE");
        });
        if (!ok) {
            error = tr("INDI のカメラにつながりません: ") + dev_;
            return false;
        }
        // the driver defines the rest of its properties (gain, ISO, cooler …) after connecting: until they stop
        // arriving (0.4 s quiet, at most 3 s)
        {
            using clock = std::chrono::steady_clock;
            const auto deadline = clock::now() + std::chrono::seconds(3);
            auto quiet = clock::now();
            size_t last = 0;
            while (clock::now() < deadline) {
                size_t n = 0;
                {
                    std::lock_guard<std::mutex> g(c_->m_);
                    n = c_->devices[dev_].props.size();
                }
                if (n != last) {
                    last = n;
                    quiet = clock::now();
                } else if (clock::now() - quiet > std::chrono::milliseconds(400)) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
        }
        c_->send("<enableBLOB device=\"" + escape(dev_) + "\">Also</enableBLOB>\n");
        {
        std::lock_guard<std::mutex> g(c_->m_);
        auto& p = c_->devices[dev_].props;
        // frames as FITS sent to us, not compressed
        if (p.count("UPLOAD_MODE")) post([this] { c_->setSwitch(dev_, "UPLOAD_MODE", "UPLOAD_CLIENT"); });
        if (p.count("CCD_TRANSFER_FORMAT") && p["CCD_TRANSFER_FORMAT"].find("FORMAT_FITS")) post([this] { c_->setSwitch(dev_, "CCD_TRANSFER_FORMAT", "FORMAT_FITS"); });
        if (p.count("CCD_COMPRESSION") && p["CCD_COMPRESSION"].find("CCD_RAW")) post([this] { c_->setSwitch(dev_, "CCD_COMPRESSION", "CCD_RAW"); });
        if (p.count("CCD_INFO")) {
            Property& ci = p["CCD_INFO"];
            if (Element* e = ci.find("CCD_MAX_X")) info_.width = int(number(e->value));
            if (Element* e = ci.find("CCD_MAX_Y")) info_.height = int(number(e->value));
            if (Element* e = ci.find("CCD_PIXEL_SIZE")) info_.pixelSize = number(e->value);
            if (Element* e = ci.find("CCD_BITSPERPIXEL")) info_.bits = int(number(e->value));
        }
        info_.color = p.count("CCD_CFA") > 0;
        info_.cooler = p.count("CCD_COOLER") > 0 || (p.count("CCD_TEMPERATURE") && p["CCD_TEMPERATURE"].perm.find('w') != std::string::npos);
        }
        flush();  // (after the lock: the messages take it)
        return true;
    }

    const CameraInfo& info() const override { return info_; }

    std::vector<Control> controls() override {
        std::vector<Control> out;
        std::lock_guard<std::mutex> g(c_->m_);
        auto& p = c_->devices[dev_].props;
        auto num = [&](const char* prop, const char* elem) -> Element* {
            auto it = p.find(prop);
            return it == p.end() ? nullptr : it->second.find(elem);
        };
        Element* e = num("CCD_EXPOSURE", "CCD_EXPOSURE_VALUE");
        out.push_back({"exposure", tr("露出時間"), e && e->min > 0 ? e->min : 0.001, e && e->max > 0 ? e->max : 3600, 0.001, exposure_, true, {}, tr("秒"), ""});
        if ((e = num("CCD_GAIN", "GAIN")) || (e = num("CCD_CONTROLS", "Gain")))
            out.push_back({"gain", tr("ゲイン"), e->min, e->max, e->step > 0 ? e->step : 1, number(e->value), true, {}, "", ""});
        if ((e = num("CCD_OFFSET", "OFFSET")) || (e = num("CCD_CONTROLS", "Offset")))
            out.push_back({"offset", tr("オフセット（ブラックレベル）"), e->min, e->max, e->step > 0 ? e->step : 1, number(e->value), true, {}, "", ""});
        if (p.count("CCD_ISO")) {
            Control c{"iso", tr("ISO 感度"), 0, 0, 1, 0, true, {}, "", ""};
            int i = 0;
            for (const auto& el : p["CCD_ISO"].elements) {
                c.choices.push_back(el.second.label);
                if (el.second.value == "On") c.value = i;
                ++i;
            }
            c.max = std::max(0, i - 1);
            out.push_back(c);
        }
        if ((e = num("CCD_BINNING", "HOR_BIN")))
            out.push_back({"bin", tr("ビニング"), std::max(1.0, e->min), std::max(1.0, e->max), 1, number(e->value), true, {}, "", ""});
        if ((e = num("CCD_TEMPERATURE", "CCD_TEMPERATURE_VALUE"))) {
            out.push_back({"temperature", tr("センサー温度"), e->min, e->max, 0.1, number(e->value), false, {}, "℃", ""});
            if (p["CCD_TEMPERATURE"].perm.find('w') != std::string::npos)
                out.push_back({"target", tr("冷却の目標温度"), e->min, e->max, 1, target_, true, {}, "℃", tr("設定すると冷却を始めます")});
        }
        if (p.count("CCD_COOLER")) {
            Element* on = p["CCD_COOLER"].find("COOLER_ON");
            out.push_back({"cooler", tr("冷却"), 0, 1, 1, on && on->value == "On" ? 1.0 : 0.0, true, {tr("切"), tr("入")}, "", ""});
        }
        return out;
    }

    bool set(const std::string& id, double v, std::string& error) override {
        std::string prop, elem;
        {
            std::lock_guard<std::mutex> g(c_->m_);
            auto& p = c_->devices[dev_].props;
            if (id == "exposure") {
                exposure_ = std::max(0.0001, v);
                return true;
            }
            if (id == "gain") {
                if (p.count("CCD_GAIN")) prop = "CCD_GAIN", elem = "GAIN";
                else if (p.count("CCD_CONTROLS")) prop = "CCD_CONTROLS", elem = "Gain";
            } else if (id == "offset") {
                if (p.count("CCD_OFFSET")) prop = "CCD_OFFSET", elem = "OFFSET";
                else if (p.count("CCD_CONTROLS")) prop = "CCD_CONTROLS", elem = "Offset";
            } else if (id == "bin") {
                prop = "CCD_BINNING";
            } else if (id == "target") {
                prop = "CCD_TEMPERATURE", elem = "CCD_TEMPERATURE_VALUE";
                target_ = v;
            } else if (id == "iso" && p.count("CCD_ISO")) {
                const auto& els = p["CCD_ISO"].elements;
                const size_t k = size_t(std::max(0.0, v));
                if (k >= els.size()) {
                    error = tr("この ISO はありません");
                    return false;
                }
                const std::string name = els[k].first;
                post([this, name] { c_->setSwitch(dev_, "CCD_ISO", name); });
            } else if (id == "cooler" && p.count("CCD_COOLER")) {
                post([this, v] { c_->setSwitch(dev_, "CCD_COOLER", v >= 0.5 ? "COOLER_ON" : "COOLER_OFF"); });
            }
        }
        if (!pending_.empty()) {
            flush();
            return true;
        }
        if (prop.empty()) {
            error = tr("このカメラにこの設定はありません: ") + id;
            return false;
        }
        if (prop == "CCD_BINNING") c_->setNumber(dev_, prop, {{"HOR_BIN", v}, {"VER_BIN", v}});
        else if (prop == "CCD_CONTROLS") {
            // the other values of the vector are sent as they are
            std::vector<std::pair<std::string, double>> all;
            {
                std::lock_guard<std::mutex> g(c_->m_);
                for (const auto& el : c_->devices[dev_].props[prop].elements)
                    all.push_back({el.first, el.first == elem ? v : number(el.second.value)});
            }
            c_->setNumber(dev_, prop, all);
        } else {
            c_->setNumber(dev_, prop, {{elem, v}});
        }
        return true;
    }

    bool start(double seconds, bool dark, std::string& error) override {
        {
            std::lock_guard<std::mutex> g(c_->m_);
            Device& d = c_->devices[dev_];
            blobsBefore_ = d.blobCount;
            if (d.props.count("CCD_FRAME_TYPE"))
                post([this, dark] { c_->setSwitch(dev_, "CCD_FRAME_TYPE", dark ? "FRAME_DARK" : "FRAME_LIGHT"); });
        }
        flush();
        exposure_ = std::max(0.0001, seconds);
        dark_ = dark;
        started_ = std::chrono::steady_clock::now();
        exposing_ = true;
        c_->setNumber(dev_, "CCD_EXPOSURE", {{"CCD_EXPOSURE_VALUE", exposure_}});
        if (!c_->alive()) {
            error = tr("INDI サーバーとの接続が切れました");
            exposing_ = false;
            return false;
        }
        return true;
    }

    State state(double& progress) override {
        if (!exposing_) return State::Idle;
        std::lock_guard<std::mutex> g(c_->m_);
        Device& d = c_->devices[dev_];
        if (!c_->alive()) {
            lastError = tr("INDI サーバーとの接続が切れました");
            return State::Failed;
        }
        if (d.blobCount > blobsBefore_) return State::Ready;
        auto it = d.props.find("CCD_EXPOSURE");
        const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - started_).count();
        if (it != d.props.end() && it->second.state == "Alert" && el > 0.5) {
            lastError = tr("カメラが露出に失敗しました") + (d.lastMessage.empty() ? std::string() : tr("（") + d.lastMessage + tr("）"));
            exposing_ = false;
            return State::Failed;
        }
        progress = std::min(1.0, el / exposure_);
        return el >= exposure_ ? State::Downloading : State::Exposing;
    }

    bool download(Image& out, std::string& error) override {
        std::vector<unsigned char> bytes;
        std::string fmt;
        {
            std::lock_guard<std::mutex> g(c_->m_);
            Device& d = c_->devices[dev_];
            bytes.swap(d.blob);
            fmt = d.blobFormat;
        }
        exposing_ = false;
        if (bytes.empty()) {
            error = tr("画像が届いていません");
            return false;
        }
        // through a file: FITS, or the camera's own RAW (LibRaw)
        std::string ext = fmt.empty() ? ".fits" : fmt;
        if (ext[0] != '.') ext = "." + ext;
        const auto path = std::filesystem::temp_directory_path() /
                          ("astrostudio_indi_" + std::to_string(reinterpret_cast<uintptr_t>(this)) + "_" + std::to_string(++count_) + ext);
        {
            FILE* f = openFile(pathToUtf8(path), "wb");
            if (!f || std::fwrite(bytes.data(), 1, bytes.size(), f) != bytes.size()) {
                if (f) std::fclose(f);
                error = tr("一時ファイルに書けません");
                return false;
            }
            std::fclose(f);
        }
        ImagePtr img = loadImage(pathToUtf8(path), error);
        std::error_code ec;
        std::filesystem::remove(path, ec);
        if (!img) return false;
        out = *img;
        out.meta.camera = info_.name;
        if (out.meta.exposure <= 0) out.meta.exposure = exposure_;
        if (out.meta.imageType.empty()) out.meta.imageType = dark_ ? "DARK" : "LIGHT";
        return true;
    }

    void abort() override {
        if (!exposing_) return;
        {
            std::lock_guard<std::mutex> g(c_->m_);
            if (c_->devices[dev_].props.count("CCD_ABORT_EXPOSURE")) post([this] { c_->setSwitch(dev_, "CCD_ABORT_EXPOSURE", "ABORT"); });
        }
        flush();
        exposing_ = false;
    }

private:
    // messages decided under the client's lock are sent after it (setSwitch takes the lock itself)
    void post(std::function<void()> f) { pending_.push_back(std::move(f)); }
    void flush() {
        auto p = std::move(pending_);
        pending_.clear();
        for (auto& f : p) f();
    }

    std::shared_ptr<Client> c_;
    std::string dev_;
    CameraInfo info_;
    std::vector<std::function<void()>> pending_;
    double exposure_ = 1, target_ = 0;
    bool exposing_ = false, dark_ = false;
    int blobsBefore_ = 0, count_ = 0;
    std::chrono::steady_clock::time_point started_;
};

class IndiDriver : public Driver {
public:
    std::string name() const override { return "INDI"; }
    bool available(std::string& note) override {
        std::lock_guard<std::mutex> g(settingsLock());
        if (!settings().indiEnabled) note = "";
        return settings().indiEnabled;
    }
    std::vector<CameraInfo> list(std::string& error) override {
        std::vector<CameraInfo> out;
        auto c = client(error);
        if (!c) return out;
        std::lock_guard<std::mutex> g(c->m_);
        for (auto& kv : c->devices) {
            if (!isCamera(kv.second)) continue;
            CameraInfo i;
            i.id = "indi:" + kv.first;
            i.name = kv.first;
            i.driver = name();
            auto& p = kv.second.props;
            if (p.count("CCD_INFO")) {
                if (Element* e = p["CCD_INFO"].find("CCD_MAX_X")) i.width = int(number(e->value));
                if (Element* e = p["CCD_INFO"].find("CCD_MAX_Y")) i.height = int(number(e->value));
                if (Element* e = p["CCD_INFO"].find("CCD_PIXEL_SIZE")) i.pixelSize = number(e->value);
            }
            i.color = p.count("CCD_CFA") > 0;
            i.note = tr("INDI サーバー経由");
            out.push_back(i);
        }
        return out;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        auto c = client(error);
        if (!c) return nullptr;
        const std::string dev = id.substr(5);
        CameraInfo info;
        info.id = id;
        info.name = dev;
        info.driver = name();
        auto cam = std::unique_ptr<IndiCamera>(new IndiCamera(c, dev, info));
        if (!cam->init(error)) return nullptr;
        return cam;
    }
};

}  // namespace

namespace detail {
Driver* indiDriver() {
    static IndiDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
