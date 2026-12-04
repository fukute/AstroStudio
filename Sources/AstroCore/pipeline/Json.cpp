#include "pipeline/Json.hpp"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <locale>
#include <sstream>
#include "i18n/I18n.hpp"

namespace astro {

void Json::set(const std::string& k, const Json& v) {
    for (auto& m : obj_)
        if (m.first == k) { m.second = v; return; }
    obj_.emplace_back(k, v);
}

const Json* Json::get(const std::string& k) const {
    for (const auto& m : obj_)
        if (m.first == k) return &m.second;
    return nullptr;
}

static std::string numText(double d) {
    if (std::isfinite(d) && std::floor(d) == d && std::fabs(d) < 1e15) {
        char b[32];
        std::snprintf(b, sizeof(b), "%lld", static_cast<long long>(d));
        return b;
    }
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os.precision(12);
    os << d;
    return os.str();
}

std::string Json::toText() const {
    switch (type_) {
        case Type::Bool: return bool_ ? "true" : "false";
        case Type::Number: return numText(num_);
        case Type::String: return str_;
        default: return std::string();
    }
}

static void escapeTo(std::string& s, const std::string& v) {
    s += '"';
    for (unsigned char c : v) {
        switch (c) {
            case '"': s += "\\\""; break;
            case '\\': s += "\\\\"; break;
            case '\n': s += "\\n"; break;
            case '\r': s += "\\r"; break;
            case '\t': s += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof(b), "\\u%04x", c);
                    s += b;
                } else {
                    s += static_cast<char>(c);  // UTF-8 passes through
                }
        }
    }
    s += '"';
}

void Json::dumpTo(std::string& s, int indent, int level) const {
    auto nl = [&](int lv) {
        if (indent <= 0) return;
        s += '\n';
        s.append(static_cast<size_t>(lv * indent), ' ');
    };
    switch (type_) {
        case Type::Null: s += "null"; break;
        case Type::Bool: s += bool_ ? "true" : "false"; break;
        case Type::Number: s += numText(num_); break;
        case Type::String: escapeTo(s, str_); break;
        case Type::Array:
            s += '[';
            for (size_t i = 0; i < arr_.size(); ++i) {
                if (i) s += ',';
                nl(level + 1);
                arr_[i].dumpTo(s, indent, level + 1);
            }
            if (!arr_.empty()) nl(level);
            s += ']';
            break;
        case Type::Object:
            s += '{';
            for (size_t i = 0; i < obj_.size(); ++i) {
                if (i) s += ',';
                nl(level + 1);
                escapeTo(s, obj_[i].first);
                s += indent > 0 ? ": " : ":";
                obj_[i].second.dumpTo(s, indent, level + 1);
            }
            if (!obj_.empty()) nl(level);
            s += '}';
            break;
    }
}

std::string Json::dump(int indent) const {
    std::string s;
    dumpTo(s, indent, 0);
    return s;
}

namespace {

struct Parser {
    const std::string& t;
    size_t i = 0;
    std::string err;

    explicit Parser(const std::string& text) : t(text) {}

    void ws() { while (i < t.size() && (t[i] == ' ' || t[i] == '\n' || t[i] == '\r' || t[i] == '\t')) ++i; }
    bool fail(const std::string& m) { if (err.empty()) err = m + tr(" (位置 ") + std::to_string(i) + ")"; return false; }

    static void utf8(std::string& s, unsigned cp) {
        if (cp < 0x80) s += static_cast<char>(cp);
        else if (cp < 0x800) { s += static_cast<char>(0xC0 | (cp >> 6)); s += static_cast<char>(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12)); s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18)); s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); s += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool hex4(unsigned& v) {
        if (i + 4 > t.size()) return fail(tr("不正な \\u エスケープ"));
        v = 0;
        for (int k = 0; k < 4; ++k) {
            char c = t[i++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return fail(tr("不正な \\u エスケープ"));
        }
        return true;
    }

    bool str(std::string& out) {
        if (t[i] != '"') return fail(tr("文字列が必要です"));
        ++i;
        while (i < t.size()) {
            char c = t[i++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i >= t.size()) break;
                char e = t[i++];
                switch (e) {
                    case '"': out += '"'; break;
                    case '\\': out += '\\'; break;
                    case '/': out += '/'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        unsigned cp = 0;
                        if (!hex4(cp)) return false;
                        if (cp >= 0xD800 && cp < 0xDC00 && i + 6 <= t.size() && t[i] == '\\' && t[i + 1] == 'u') {
                            i += 2;
                            unsigned lo = 0;
                            if (!hex4(lo)) return false;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        }
                        utf8(out, cp);
                        break;
                    }
                    default: return fail(tr("不正なエスケープ"));
                }
            } else {
                out += c;
            }
        }
        return fail(tr("文字列が閉じていません"));
    }

    bool value(Json& out, int depth) {
        if (depth > 64) return fail(tr("ネストが深すぎます"));
        ws();
        if (i >= t.size()) return fail(tr("値がありません"));
        char c = t[i];
        if (c == '{') {
            ++i;
            out = Json::object();
            ws();
            if (i < t.size() && t[i] == '}') { ++i; return true; }
            for (;;) {
                ws();
                std::string k;
                if (i >= t.size() || !str(k)) return fail(tr("キーが必要です"));
                ws();
                if (i >= t.size() || t[i] != ':') return fail(tr("':' が必要です"));
                ++i;
                Json v;
                if (!value(v, depth + 1)) return false;
                out.set(k, v);
                ws();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                if (i < t.size() && t[i] == '}') { ++i; return true; }
                return fail(tr("'}' が必要です"));
            }
        }
        if (c == '[') {
            ++i;
            out = Json::array();
            ws();
            if (i < t.size() && t[i] == ']') { ++i; return true; }
            for (;;) {
                Json v;
                if (!value(v, depth + 1)) return false;
                out.push(v);
                ws();
                if (i < t.size() && t[i] == ',') { ++i; continue; }
                if (i < t.size() && t[i] == ']') { ++i; return true; }
                return fail(tr("']' が必要です"));
            }
        }
        if (c == '"') {
            std::string s;
            if (!str(s)) return false;
            out = Json::string(s);
            return true;
        }
        if (t.compare(i, 4, "true") == 0) { i += 4; out = Json::boolean(true); return true; }
        if (t.compare(i, 5, "false") == 0) { i += 5; out = Json::boolean(false); return true; }
        if (t.compare(i, 4, "null") == 0) { i += 4; out = Json(); return true; }
        size_t start = i;
        while (i < t.size() && (std::isdigit(static_cast<unsigned char>(t[i])) || t[i] == '-' || t[i] == '+' ||
                                t[i] == '.' || t[i] == 'e' || t[i] == 'E'))
            ++i;
        if (start == i) return fail(tr("不正な値"));
        std::istringstream is(t.substr(start, i - start));
        is.imbue(std::locale::classic());
        double d;
        is >> d;
        if (is.fail()) return fail(tr("不正な数値"));
        out = Json::number(d);
        return true;
    }
};

}  // namespace

bool Json::parse(const std::string& text, Json& out, std::string& error) {
    Parser p(text);
    if (!p.value(out, 0)) { error = p.err; return false; }
    p.ws();
    if (p.i != text.size()) { error = tr("JSONの後ろに余分なデータがあります"); return false; }
    return true;
}

}  // namespace astro
