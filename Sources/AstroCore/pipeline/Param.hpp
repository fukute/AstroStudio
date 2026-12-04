// Parameter description + values for processing components.
// Values are kept as strings so that the C API, the UI (Swift / Windows)
// and the JSON pipeline file all use one representation.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace astro {

enum class ParamType : int {
    Bool = 0,
    Int = 1,
    Float = 2,
    Enum = 3,
    String = 4,
    Directory = 5,
    File = 6,
    FileList = 7,  // value = paths separated by '\n'
    Curve = 8,     // tone curve control points "x,y;x,y;..." (custom editor)
};

struct ParamOption {
    std::string value;
    std::string label;
};

struct ParamSpec {
    std::string key;
    std::string label;
    std::string description;
    ParamType type = ParamType::String;
    std::string defaultValue;
    double minValue = 0.0;
    double maxValue = 0.0;  // min == max : unbounded
    std::vector<ParamOption> options;
};

// Convenience builders
ParamSpec paramBool(const std::string& key, const std::string& label, bool def, const std::string& desc = "");
ParamSpec paramInt(const std::string& key, const std::string& label, int def, int mn, int mx, const std::string& desc = "");
ParamSpec paramFloat(const std::string& key, const std::string& label, double def, double mn, double mx, const std::string& desc = "");
ParamSpec paramEnum(const std::string& key, const std::string& label, const std::vector<ParamOption>& opts,
                    const std::string& def, const std::string& desc = "");
ParamSpec paramString(const std::string& key, const std::string& label, const std::string& def, const std::string& desc = "");
ParamSpec paramFile(const std::string& key, const std::string& label, const std::string& desc = "");
ParamSpec paramFileList(const std::string& key, const std::string& label, const std::string& desc = "");
ParamSpec paramCurve(const std::string& key, const std::string& label, const std::string& def = "0,0;1,1",
                     const std::string& desc = "");

class ParamSet {
public:
    void reset(const std::vector<ParamSpec>& specs);
    bool has(const std::string& key) const { return values_.count(key) != 0; }
    bool set(const std::string& key, const std::string& value);  // false if key unknown
    std::string get(const std::string& key) const;

    bool getBool(const std::string& key) const;
    int getInt(const std::string& key) const;
    double getFloat(const std::string& key) const;
    std::vector<std::string> getList(const std::string& key) const;

    const std::map<std::string, std::string>& all() const { return values_; }
    const std::vector<ParamSpec>* specs() const { return specs_; }
    const ParamSpec* spec(const std::string& key) const;

private:
    const std::vector<ParamSpec>* specs_ = nullptr;
    std::map<std::string, std::string> values_;
};

std::vector<std::string> splitLines(const std::string& s);
std::string joinLines(const std::vector<std::string>& v);

}  // namespace astro
