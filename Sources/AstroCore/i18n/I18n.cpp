#include "i18n/I18n.hpp"

#include <atomic>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace astro {
namespace i18n {
namespace {

std::atomic<int> current{0};

struct Entry {
    const char* ja;
    const char* en;
};

const Entry kEnglish[] = {
#include "i18n/I18nTable_en.inc"
    {nullptr, nullptr}};

const std::unordered_map<std::string_view, const char*>& english() {
    static const std::unordered_map<std::string_view, const char*> table = [] {
        std::unordered_map<std::string_view, const char*> t;
        for (const Entry* e = kEnglish; e->ja; ++e) t.emplace(e->ja, e->en);
        return t;
    }();
    return table;
}

}  // namespace

void setLanguage(Language l) { current = int(l); }

bool setLanguage(const std::string& c) {
    if (c.size() >= 2 && (c.compare(0, 2, "en") == 0 || c.compare(0, 2, "EN") == 0)) {
        setLanguage(Language::English);
        return true;
    }
    setLanguage(Language::Japanese);
    return c.size() >= 2 && c.compare(0, 2, "ja") == 0;
}

Language language() { return Language(current.load()); }

const char* code() { return language() == Language::English ? "en" : "ja"; }

const char* tr(const char* japanese) {
    if (!japanese || language() == Language::Japanese) return japanese;
    const auto& t = english();
    const auto it = t.find(std::string_view(japanese));
    return it == t.end() ? japanese : it->second;
}

std::string tr(const std::string& japanese) {
    if (language() == Language::Japanese) return japanese;
    const auto& t = english();
    const auto it = t.find(std::string_view(japanese));
    return it == t.end() ? japanese : std::string(it->second);
}

}  // namespace i18n
}  // namespace astro
