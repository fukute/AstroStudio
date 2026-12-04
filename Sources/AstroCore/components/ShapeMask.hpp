// 範囲マスク（円形・矩形・線形グラデーション・ブラシ）の描画: parameters of "mask.shape"
#pragma once

#include <memory>

#include "core/Image.hpp"
#include "pipeline/Param.hpp"

namespace astro {

// one plane 0..1 for the frame of img (crops / previews: frame coordinates)
std::shared_ptr<Image> renderShapeMask(const Image& img, const ParamSet& params);

// mask from the JSON text of "mask.shape" parameters (defaults for missing ones)
std::shared_ptr<Image> renderShapeMaskJson(const Image& img, const std::string& json);

}  // namespace astro
