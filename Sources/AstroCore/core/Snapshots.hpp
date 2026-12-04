// Named images kept for later processes (スナップショット): イメージブレンド and ピクセル演算 can
// use them as the "other" image. The app registers the snapshots of its history here; a running
// processing sequence keeps its own snapshots in ProcessContext::snapshots (looked up first).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/Image.hpp"

namespace astro {

void setSnapshot(const std::string& name, std::shared_ptr<const Image> img);
void removeSnapshot(const std::string& name);
void clearSnapshots();
std::shared_ptr<const Image> findSnapshot(const std::string& name);
std::vector<std::string> snapshotNames();

}  // namespace astro
