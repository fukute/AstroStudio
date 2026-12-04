#include "pipeline/Param.hpp"

#include <cmath>
#include <cstdlib>
#include <locale>
#include <sstream>

namespace astro {

static std::string fmtDouble(double v) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << v;
    return os.str();
}

ParamSpec paramBool(const std::string& key, const std::string& label, bool def, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::Bool;
    s.defaultValue = def ? "true" : "false";
    return s;
}
ParamSpec paramInt(const std::string& key, const std::string& label, int def, int mn, int mx, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::Int;
    s.defaultValue = std::to_string(def); s.minValue = mn; s.maxValue = mx;
    return s;
}
ParamSpec paramFloat(const std::string& key, const std::string& label, double def, double mn, double mx, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::Float;
    s.defaultValue = fmtDouble(def); s.minValue = mn; s.maxValue = mx;
    return s;
}
ParamSpec paramEnum(const std::string& key, const std::string& label, const std::vector<ParamOption>& opts,
                    const std::string& def, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::Enum;
    s.options = opts; s.defaultValue = def;
    return s;
}
ParamSpec paramString(const std::string& key, const std::string& label, const std::string& def, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::String; s.defaultValue = def;
    return s;
}
ParamSpec paramFile(const std::string& key, const std::string& label, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::File;
    return s;
}
ParamSpec paramFileList(const std::string& key, const std::string& label, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::FileList;
    return s;
}

ParamSpec paramCurve(const std::string& key, const std::string& label, const std::string& def, const std::string& desc) {
    ParamSpec s; s.key = key; s.label = label; s.description = desc; s.type = ParamType::Curve; s.defaultValue = def;
    return s;
}

void ParamSet::reset(const std::vector<ParamSpec>& specs) {
    specs_ = &specs;
    values_.clear();
    for (const auto& s : specs) values_[s.key] = s.defaultValue;
}

const ParamSpec* ParamSet::spec(const std::string& key) const {
    if (!specs_) return nullptr;
    for (const auto& s : *specs_)
        if (s.key == key) return &s;
    return nullptr;
}

bool ParamSet::set(const std::string& key, const std::string& value) {
    auto it = values_.find(key);
    if (it == values_.end()) return false;
    it->second = value;
    return true;
}

std::string ParamSet::get(const std::string& key) const {
    auto it = values_.find(key);
    return it == values_.end() ? std::string() : it->second;
}

bool ParamSet::getBool(const std::string& key) const {
    std::string v = get(key);
    return v == "true" || v == "1" || v == "yes" || v == "YES" || v == "True";
}

int ParamSet::getInt(const std::string& key) const {
    return static_cast<int>(std::lround(getFloat(key)));
}

double ParamSet::getFloat(const std::string& key) const {
    std::string v = get(key);
    if (v.empty()) {
        const ParamSpec* s = spec(key);
        v = s ? s->defaultValue : "0";
    }
    std::istringstream is(v);
    is.imbue(std::locale::classic());
    double d = 0;
    is >> d;
    if (is.fail()) {
        const ParamSpec* s = spec(key);
        if (s) {
            std::istringstream ds(s->defaultValue);
            ds.imbue(std::locale::classic());
            ds >> d;
        }
    }
    const ParamSpec* s = spec(key);
    if (s && s->maxValue > s->minValue) {
        if (d < s->minValue) d = s->minValue;
        if (d > s->maxValue) d = s->maxValue;
    }
    return d;
}

std::vector<std::string> ParamSet::getList(const std::string& key) const { return splitLines(get(key)); }

std::vector<std::string> splitLines(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : s) {
        if (ch == '\n' || ch == '\r') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += ch;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string joinLines(const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) s += '\n';
        s += v[i];
    }
    return s;
}

}  // namespace astro
