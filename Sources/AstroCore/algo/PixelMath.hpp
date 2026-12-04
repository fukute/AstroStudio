// Pixel math (ピクセル演算): a small expression language evaluated for every pixel.
//
//   numbers      1  0.5  .5  1e-3
//   variables    t ($T)  value of the channel being computed
//                r g b   the channels of the pixel (mono: all the same)      l  luminance
//                s       the other image (snapshot / file), same channel     sr sg sb sl
//                x y     position in the frame (0..1)     w h  frame size (px)     c  channel (0, 1, 2)
//                med mad mean   statistics of the channel (of the whole image)
//                pi e
//   operators    + - * / % ^   < > <= >= == !=   && || !   a ? b : c
//   functions    abs sqrt exp ln log log10 log2 sin cos tan asin acos atan atan2 pow min max clamp
//                floor ceil round sign mix iif mtf step smoothstep
// Names are not case sensitive.
#pragma once

#include <string>
#include <vector>

namespace astro {

enum PixelVar : int {
    PV_T = 0, PV_R, PV_G, PV_B, PV_L, PV_S, PV_SR, PV_SG, PV_SB, PV_SL, PV_X, PV_Y, PV_W, PV_H, PV_C,
    PV_MED, PV_MAD, PV_MEAN, PV_COUNT
};

class PixelExpression {
public:
    // throws std::runtime_error with a message (and position) on syntax errors
    explicit PixelExpression(const std::string& text);

    double eval(const double* vars) const;   // vars[PV_COUNT]
    bool uses(PixelVar v) const { return used_[v]; }
    int stackDepth() const { return depth_; }

private:
    struct Op {
        int code;
        double value;   // constant / variable index / argument count
    };
    std::vector<Op> ops_;
    bool used_[PV_COUNT] = {};
    int depth_ = 0;
    friend struct PixelParser;
};

}  // namespace astro
