// ASCOM Alpaca: astronomy devices over the network (HTTP with JSON, images in binary "ImageBytes"). Every ASCOM camera of a
// Windows computer with ASCOM Remote, and cameras / boxes that speak Alpaca themselves, from the Mac, Linux, iPhone and Android.
// The servers of the network are found with a broadcast (UDP port 32227) or by the host of the settings.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "camera/Ascom.hpp"
#include "camera/Camera.hpp"
#include "i18n/I18n.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET SocketHandle;
static const SocketHandle kNoSocket = INVALID_SOCKET;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int SocketHandle;
static const SocketHandle kNoSocket = -1;
#endif

namespace astro {
namespace cam {
namespace {

using Clock = std::chrono::steady_clock;

// ---- sockets ------------------------------------------------------------------------------------------------
void startNetwork() {
#ifdef _WIN32
    static const bool started = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)started;
#endif
}

struct Socket {
    SocketHandle s = kNoSocket;
    Socket() = default;
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() { close(); }
    void close() {
        if (s == kNoSocket) return;
#ifdef _WIN32
        closesocket(s);
#else
        ::close(s);
#endif
        s = kNoSocket;
    }
    // ready to read / write before the end? (never waits beyond it)
    bool ready(bool write, Clock::time_point end) const {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - Clock::now()).count();
        const int ms = int(std::max<long long>(0, std::min<long long>(left, 600000)));
#ifdef _WIN32
        WSAPOLLFD p{s, SHORT(write ? POLLWRNORM : POLLRDNORM), 0};
        return WSAPoll(&p, 1, ms) > 0;
#else
        pollfd p{s, short(write ? POLLOUT : POLLIN), 0};
        return ::poll(&p, 1, ms) > 0;
#endif
    }
    void unblock() const {
#ifdef _WIN32
        u_long on = 1;
        ioctlsocket(s, FIONBIO, &on);
#else
        fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
    }
    bool connect(const std::string& host, int port, Clock::time_point end) {
        startNetwork();
        addrinfo hints{}, *res = nullptr;
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0) return false;
        for (addrinfo* a = res; a && s == kNoSocket; a = a->ai_next) {
            s = ::socket(a->ai_family, a->ai_socktype, a->ai_protocol);
            if (s == kNoSocket) continue;
#ifdef SO_NOSIGPIPE
            const int on = 1;
            setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof on);
#endif
            unblock();
            if (::connect(s, a->ai_addr, socklen_t(a->ai_addrlen)) != 0) {
                int problem = 0;
                socklen_t len = sizeof problem;
                if (!ready(true, end) || getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&problem), &len) != 0 || problem != 0) close();
            }
        }
        freeaddrinfo(res);
        return s != kNoSocket;
    }
    bool send(const std::string& t, Clock::time_point end) const {
#ifdef MSG_NOSIGNAL
        const int flags = MSG_NOSIGNAL;
#else
        const int flags = 0;
#endif
        for (size_t off = 0; off < t.size();) {
            if (!ready(true, end)) return false;
            const auto n = ::send(s, t.data() + off, int(t.size() - off), flags);
            if (n <= 0) return false;
            off += size_t(n);
        }
        return true;
    }
    // appends what has come; 0: the end, -1: failed / too late
    int receive(std::string& to, Clock::time_point end) const {
        char b[65536];
        if (!ready(false, end)) return -1;
        const auto n = ::recv(s, b, int(sizeof b), 0);
        if (n > 0) to.append(b, size_t(n));
        return int(n);
    }
};

// ---- HTTP ---------------------------------------------------------------------------------------------------
struct Server {
    std::string host;
    int port = 11111;
    std::string text() const { return host + ":" + std::to_string(port); }
};

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string urlEncode(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            o += char(c);
        } else {
            char b[8];
            std::snprintf(b, sizeof b, "%%%02X", c);
            o += b;
        }
    }
    return o;
}

struct Reply {
    int status = 0;
    std::string type;  // Content-Type
    std::string body;
};

bool http(const Server& at, const std::string& method, const std::string& path, const std::string& form, bool imageBytes, double seconds, Reply& r,
          std::string& error) {
    const auto now = Clock::now();
    const auto end = now + std::chrono::milliseconds(int(seconds * 1000));
    Socket s;
    if (!s.connect(at.host, at.port, std::min(end, now + std::chrono::seconds(4)))) {
        error = tr("Alpaca のサーバーにつながりません: ") + at.text();
        return false;
    }
    const bool v6 = at.host.find(':') != std::string::npos;
    std::string q = method + " " + path + " HTTP/1.1\r\nHost: " + (v6 ? "[" + at.host + "]" : at.host) + ":" + std::to_string(at.port) +
                    "\r\nConnection: close\r\nAccept: " + (imageBytes ? "application/imagebytes, application/json" : "application/json") + "\r\n";
    if (method == "PUT") q += "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " + std::to_string(form.size()) + "\r\n";
    q += "\r\n" + form;
    error = tr("Alpaca のサーバーが応答しません: ") + at.text();
    if (!s.send(q, end)) return false;
    std::string in;
    size_t head = std::string::npos;
    while ((head = in.find("\r\n\r\n")) == std::string::npos)
        if (in.size() > (1u << 20) || s.receive(in, end) <= 0) return false;
    const std::string top = in.substr(0, head + 2);
    in.erase(0, head + 4);
    const size_t space = top.find(' ');
    r.status = space == std::string::npos ? 0 : std::atoi(top.c_str() + space);
    const std::string names = lower(top);
    auto field = [&](const char* name) {
        const size_t at2 = names.find(std::string("\r\n") + name + ":");
        if (at2 == std::string::npos) return std::string();
        const size_t from = names.find(':', at2) + 1;
        std::string v = names.substr(from, names.find("\r\n", from) - from);
        const size_t a = v.find_first_not_of(" \t"), b = v.find_last_not_of(" \t");
        return a == std::string::npos ? std::string() : v.substr(a, b - a + 1);
    };
    r.type = field("content-type");
    constexpr size_t most = size_t(3) << 30;  // (a sensor of 250 megapixels, 32 bit, and more)
    if (field("transfer-encoding").find("chunked") != std::string::npos) {
        r.body.clear();
        for (size_t pos = 0;;) {
            size_t eol;
            while ((eol = in.find("\r\n", pos)) == std::string::npos)
                if (s.receive(in, end) <= 0) return false;
            const size_t n = size_t(std::strtoull(in.c_str() + pos, nullptr, 16));
            if (n == 0) break;
            if (n > most || r.body.size() + n > most) return false;
            pos = eol + 2;
            while (in.size() < pos + n + 2)
                if (s.receive(in, end) <= 0) return false;
            r.body.append(in, pos, n);
            pos += n + 2;
            if (pos > (1u << 22)) {
                in.erase(0, pos);
                pos = 0;
            }
        }
    } else if (const std::string length = field("content-length"); !length.empty()) {
        const size_t n = size_t(std::strtoull(length.c_str(), nullptr, 10));
        if (n > most) return false;
        in.reserve(n);
        while (in.size() < n)
            if (s.receive(in, end) <= 0) return false;
        in.resize(n);
        r.body = std::move(in);
    } else {
        for (;;) {
            const int n = s.receive(in, end);
            if (n < 0 || in.size() > most) return false;
            if (n == 0) break;
        }
        r.body = std::move(in);
    }
    error.clear();
    return true;
}

// ---- a device ------------------------------------------------------------------------------------------------
int32_t int32At(const std::string& b, size_t at) {
    int32_t v = 0;  // (little-endian, like all our computers)
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

// "Value":[[…],…] of an answer in JSON (servers without ImageBytes): numbers only, read without a tree of values
bool arrayFromJson(const std::string& t, AscomArray& out) {
    size_t i = t.find("\"Value\"");
    if (i == std::string::npos || (i = t.find('[', i)) == std::string::npos) return false;
    std::vector<int32_t> v;
    int depth = 0, deepest = 0;
    size_t columns = 0, rows = 0;  // arrays closed at depth 1 -> 2, and at depth 3
    const char* p = t.c_str() + i;
    for (;; ++p) {
        if (*p == '[') {
            if (++depth > 3) return false;
            deepest = std::max(deepest, depth);
            if (depth == 2) ++columns;
            if (depth == 3) ++rows;
        } else if (*p == ']') {
            if (--depth == 0) break;
        } else if (*p == '-' || std::isdigit(static_cast<unsigned char>(*p))) {
            char* e = nullptr;
            v.push_back(int32_t(std::strtod(p, &e)));
            p = e - 1;
        } else if (*p == 0) {
            return false;
        }
    }
    if (deepest < 2 || columns == 0 || v.empty()) return false;
    out.type = AscomArray::Int32;
    out.width = int(columns);
    out.planes = deepest == 3 && rows ? int(v.size() / rows) : 1;
    out.height = int(v.size() / columns / size_t(std::max(1, out.planes)));
    if (size_t(out.width) * out.height * out.planes != v.size()) return false;
    out.stepPlane = 1;
    out.stepY = size_t(out.planes);
    out.stepX = size_t(out.planes) * out.height;
    out.bytes.resize(v.size() * 4);
    std::memcpy(out.bytes.data(), v.data(), out.bytes.size());
    return true;
}

bool arrayFromBytes(std::string& b, AscomArray& out, std::string& error) {
    if (b.size() < 44) return false;
    const int problem = int32At(b, 4), start = int32At(b, 16), type = int32At(b, 24), rank = int32At(b, 28);
    if (start < 44 || size_t(start) > b.size()) return false;
    if (problem != 0) {  // the text of the error follows
        error = b.substr(size_t(start));
        return false;
    }
    out.width = int32At(b, 32);
    out.height = int32At(b, 36);
    out.planes = rank == 3 ? int32At(b, 40) : 1;
    if ((rank != 2 && rank != 3) || type < 1 || type > 9) return false;
    out.type = AscomArray::Type(type);
    out.stepPlane = 1;  // [x, y, plane]: the last index runs fastest
    out.stepY = size_t(out.planes);
    out.stepX = size_t(out.planes) * size_t(std::max(0, out.height));
    out.bytes.assign(b.begin() + start, b.end());
    return true;
}

class AlpacaLink : public AscomLink {
public:
    AlpacaLink(Server s, int device) : s_(std::move(s)), path_("/api/v1/camera/" + std::to_string(device) + "/") {
        static std::atomic<unsigned> next{1 + unsigned(Clock::now().time_since_epoch().count() % 50000)};
        client_ = next++;
    }
    bool get(const std::string& property, Json& value, std::string& error) override {
        Reply r;
        if (!http(s_, "GET", path_ + lower(property) + "?" + who(), "", false, 10, r, error)) return false;
        return answer(property, r, &value, error);
    }
    bool put(const std::string& property, const Json& value, std::string& error) override { return call(property, {{property, value}}, error); }
    bool call(const std::string& method, const Arguments& arguments, std::string& error) override {
        std::string form;
        for (const auto& a : arguments) form += a.first + "=" + urlEncode(textOf(a.second)) + "&";
        Reply r;
        // (Connected: some drivers take their time)
        if (!http(s_, "PUT", path_ + lower(method), form + who(), false, method == "Connected" ? 40 : 15, r, error)) return false;
        return answer(method, r, nullptr, error);
    }
    bool image(AscomArray& out, std::string& error) override {
        Reply r;
        if (!http(s_, "GET", path_ + "imagearray?" + who(), "", true, 180, r, error)) return false;
        if (r.status == 200 && r.type.find("application/imagebytes") != std::string::npos) {
            if (arrayFromBytes(r.body, out, error)) return true;
        } else if (r.status == 200) {
            // (an error comes without the array)
            if (arrayFromJson(r.body, out)) return true;
            Json v;
            answer("ImageArray", r, &v, error);
        } else {
            answer("ImageArray", r, nullptr, error);
        }
        if (error.empty()) error = tr("画像を受け取れません");
        return false;
    }
    double pollSeconds() const override { return 0.1; }

private:
    std::string who() { return "ClientID=" + std::to_string(client_) + "&ClientTransactionID=" + std::to_string(++transaction_); }
    static std::string textOf(const Json& v) {
        if (v.type() == Json::Type::Bool) return v.asBool() ? "True" : "False";
        if (v.type() == Json::Type::Number) {
            char b[40];
            std::snprintf(b, sizeof b, "%.10g", v.asNumber());
            return b;
        }
        return v.toText();
    }
    static bool answer(const std::string& what, const Reply& r, Json* value, std::string& error) {
        if (r.status != 200) {
            error = "Alpaca: " + what + ": HTTP " + std::to_string(r.status) + (r.body.empty() ? "" : " " + r.body.substr(0, 200));
            return false;
        }
        Json o;
        std::string e;
        if (!Json::parse(r.body, o, e) || !o.isObject()) {
            error = "Alpaca: " + what + ": " + e;
            return false;
        }
        const Json* n = o.get("ErrorNumber");
        if (n && n->asNumber() != 0) {
            const Json* m = o.get("ErrorMessage");
            error = m && !m->asString().empty() ? m->asString() : "Alpaca: " + what + ": " + n->toText();
            return false;
        }
        if (value) {
            const Json* v = o.get("Value");
            if (!v) {
                error = "Alpaca: " + what;
                return false;
            }
            *value = *v;
        }
        return true;
    }

    Server s_;
    std::string path_;
    unsigned client_ = 1, transaction_ = 0;
};

// ---- the servers of the network -------------------------------------------------------------------------------
std::vector<Server> discover(double seconds) {
    startNetwork();
    std::vector<Server> out;
    Socket s;
    s.s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s.s == kNoSocket) return out;
    const int on = 1;
    setsockopt(s.s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
    std::set<uint32_t> to = {htonl(INADDR_LOOPBACK), htonl(INADDR_BROADCAST)};
#if !defined(_WIN32) && !(defined(__ANDROID__) && __ANDROID_API__ < 24)
    // each network of the computer (Wi-Fi and a cable …)
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0) {
        for (ifaddrs* a = list; a; a = a->ifa_next)
            if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && (a->ifa_flags & IFF_BROADCAST) && a->ifa_netmask) {
                const uint32_t ip = reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr;
                const uint32_t mask = reinterpret_cast<sockaddr_in*>(a->ifa_netmask)->sin_addr.s_addr;
                to.insert(ip | ~mask);
            }
        freeifaddrs(list);
    }
#endif
    const char ask[] = "alpacadiscovery1";
    const auto send = [&] {
        for (uint32_t ip : to) {
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(32227);
            a.sin_addr.s_addr = ip;
            ::sendto(s.s, ask, int(sizeof ask - 1), 0, reinterpret_cast<const sockaddr*>(&a), sizeof a);
        }
    };
    send();
    const auto begin = Clock::now();
    const auto end = begin + std::chrono::milliseconds(int(seconds * 1000));
    bool again = false;
    std::set<std::string> known;
    while (Clock::now() < end) {
        if (!again && Clock::now() - begin > (end - begin) / 3) {  // (a lost packet)
            again = true;
            send();
        }
        if (!s.ready(false, std::min(end, Clock::now() + std::chrono::milliseconds(100)))) continue;
        char b[1024];
        sockaddr_in from{};
        socklen_t len = sizeof from;
        const auto n = ::recvfrom(s.s, b, int(sizeof b - 1), 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n <= 0) continue;
        Json o;
        std::string e;
        if (!Json::parse(std::string(b, size_t(n)), o, e)) continue;
        const Json* port = o.get("AlpacaPort");
        if (!port) continue;
        char ip[64] = {0};
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        Server v;
        v.host = ip;
        v.port = std::atoi(port->toText().c_str());
        if (v.port > 0 && v.port < 65536 && known.insert(v.text()).second) out.push_back(v);
    }
    // this computer answers on each of its addresses: the devices are told apart by their own id (list)
    return out;
}

class AlpacaDriver : public Driver {
public:
    std::string name() const override { return "ASCOM Alpaca"; }
    bool available(std::string&) override {
        std::lock_guard<std::mutex> g(settingsLock());
        return settings().alpacaEnabled;
    }
    std::vector<CameraInfo> list(std::string& error) override {
        std::vector<Server> servers;
        Server own;
        {
            std::lock_guard<std::mutex> g(settingsLock());
            own.host = settings().alpacaHost;
            own.port = settings().alpacaPort;
        }
        if (!own.host.empty()) servers.push_back(own);
        else servers = discover(1.5);
        std::vector<CameraInfo> out;
        if (servers.empty()) {
            error = tr("ネットワークに Alpaca のサーバーが見つかりません（見つからないときは設定にホストとポートを入れます）");
            return out;
        }
        std::set<std::string> devices;
        std::map<std::string, std::pair<Server, int>> found;
        for (const Server& s : servers) {
            Reply r;
            std::string e;
            Json o;
            const bool ok = http(s, "GET", "/management/v1/configureddevices?ClientID=1&ClientTransactionID=1", "", false, 6, r, e) && r.status == 200 &&
                            Json::parse(r.body, o, e);
            const Json* list = ok ? o.get("Value") : nullptr;
            if (!list || !list->isArray()) {
                if (e.empty()) e = tr("Alpaca のサーバーが応答しません: ") + s.text();
                error += (error.empty() ? "" : " / ") + e;
                continue;
            }
            for (const Json& d : list->items()) {
                const Json *type = d.get("DeviceType"), *number = d.get("DeviceNumber"), *title = d.get("DeviceName"), *unique = d.get("UniqueID");
                if (!type || !number || lower(type->asString()) != "camera") continue;
                const std::string key = unique && !unique->asString().empty() ? unique->asString() : s.text() + "/" + number->toText();
                if (!devices.insert(key).second) continue;
                CameraInfo c;
                c.id = "alpaca:" + s.text() + "/" + std::to_string(int(number->asNumber()));
                c.name = title && !title->asString().empty() ? title->asString() : "Camera " + number->toText();
                c.driver = name();
                c.note = s.text();
                found[c.id] = {s, int(number->asNumber())};
                out.push_back(c);
            }
        }
        std::lock_guard<std::mutex> g(m_);
        found_ = std::move(found);
        cameras_ = out;
        return out;
    }
    std::unique_ptr<Camera> open(const std::string& id, std::string& error) override {
        std::pair<Server, int> at;
        CameraInfo info;
        {
            std::lock_guard<std::mutex> g(m_);
            for (const CameraInfo& c : cameras_)
                if (c.id == id) info = c;
            if (!info.id.empty()) at = found_[id];
        }
        if (info.id.empty()) {
            error = tr("カメラが見つかりません（外れた・電源が切れた？）: ") + id;
            return nullptr;
        }
        return openThreaded(info, [at] { return ascomDevice(std::unique_ptr<AscomLink>(new AlpacaLink(at.first, at.second))); }, error);
    }

private:
    std::mutex m_;
    std::vector<CameraInfo> cameras_;
    std::map<std::string, std::pair<Server, int>> found_;
};

}  // namespace

namespace detail {
Driver* alpacaDriver() {
    static AlpacaDriver d;
    return &d;
}
}  // namespace detail

}  // namespace cam
}  // namespace astro
