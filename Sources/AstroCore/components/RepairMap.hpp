// Map of defective sensor pixels (ピクセルマッピング)
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "pipeline/Param.hpp"

namespace astro {

struct PixelMap {
    int width = 0, height = 0;                 // size of the frame the map was made from (0: unknown)
    std::vector<std::pair<int, int>> points;    // x, y (sensor pixels)
    std::vector<int> columns, rows;

    bool read(const std::string& path, std::string& err);
    bool write(const std::string& path, std::string& err) const;
    void tidy();
};

// map from the parameters of "repair.pixelmap" (dark / flat detection, map file, points); cached
std::shared_ptr<const PixelMap> buildPixelMap(const ParamSet& params);

}  // namespace astro
