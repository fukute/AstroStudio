// Tiny JSON value / parser / writer used for pipeline files (UTF-8).
#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace astro {

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Json() = default;
    static Json boolean(bool b) { Json j; j.type_ = Type::Bool; j.bool_ = b; return j; }
    static Json number(double d) { Json j; j.type_ = Type::Number; j.num_ = d; return j; }
    static Json string(const std::string& s) { Json j; j.type_ = Type::String; j.str_ = s; return j; }
    static Json array() { Json j; j.type_ = Type::Array; return j; }
    static Json object() { Json j; j.type_ = Type::Object; return j; }

    Type type() const { return type_; }
    bool isObject() const { return type_ == Type::Object; }
    bool isArray() const { return type_ == Type::Array; }
    bool isString() const { return type_ == Type::String; }

    bool asBool(bool def = false) const { return type_ == Type::Bool ? bool_ : def; }
    double asNumber(double def = 0) const { return type_ == Type::Number ? num_ : def; }
    const std::string& asString() const { return str_; }
    // Any scalar as text (used for parameter values)
    std::string toText() const;

    // array
    void push(const Json& v) { arr_.push_back(v); }
    const std::vector<Json>& items() const { return arr_; }
    // object (keeps insertion order)
    void set(const std::string& k, const Json& v);
    const Json* get(const std::string& k) const;
    const std::vector<std::pair<std::string, Json>>& members() const { return obj_; }

    std::string dump(int indent = 2) const;
    static bool parse(const std::string& text, Json& out, std::string& error);

private:
    void dumpTo(std::string& s, int indent, int level) const;
    Type type_ = Type::Null;
    bool bool_ = false;
    double num_ = 0;
    std::string str_;
    std::vector<Json> arr_;
    std::vector<std::pair<std::string, Json>> obj_;
};

}  // namespace astro
