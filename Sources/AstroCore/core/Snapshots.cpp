#include "core/Snapshots.hpp"

#include <map>
#include <mutex>

namespace astro {
namespace {
std::mutex& lock() {
    static std::mutex m;
    return m;
}
std::map<std::string, std::shared_ptr<const Image>>& table() {
    static std::map<std::string, std::shared_ptr<const Image>> t;
    return t;
}
}  // namespace

void setSnapshot(const std::string& name, std::shared_ptr<const Image> img) {
    std::lock_guard<std::mutex> g(lock());
    if (img) table()[name] = std::move(img); else table().erase(name);
}

void removeSnapshot(const std::string& name) {
    std::lock_guard<std::mutex> g(lock());
    table().erase(name);
}

void clearSnapshots() {
    std::lock_guard<std::mutex> g(lock());
    table().clear();
}

std::shared_ptr<const Image> findSnapshot(const std::string& name) {
    std::lock_guard<std::mutex> g(lock());
    auto it = table().find(name);
    return it == table().end() ? nullptr : it->second;
}

std::vector<std::string> snapshotNames() {
    std::lock_guard<std::mutex> g(lock());
    std::vector<std::string> out;
    for (const auto& kv : table()) out.push_back(kv.first);
    return out;
}

}  // namespace astro
