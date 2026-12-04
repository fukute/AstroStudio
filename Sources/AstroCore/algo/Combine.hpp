// Pixel-wise combination of a stack of aligned frames (masters now,
// light integration later in step 3).
#pragma once

#include <vector>

#include "algo/FrameStack.hpp"
#include "core/Image.hpp"
#include "core/Progress.hpp"

namespace astro {

enum class CombineMethod : int { Average = 0, Median = 1, SigmaClip = 2, WinsorizedSigma = 3 };
enum class CombineNormalization : int { None = 0, Multiplicative = 1, Additive = 2 };

struct CombineParams {
    CombineMethod method = CombineMethod::SigmaClip;
    CombineNormalization normalization = CombineNormalization::None;
    float sigmaLow = 3.0f;
    float sigmaHigh = 3.0f;
    int maxIterations = 5;
};

struct CombineReport {
    size_t rejectedLow = 0, rejectedHigh = 0;
    size_t samples = 0;
};

// All frames must have identical geometry. The result inherits metadata of
// the first frame with stackCount = frames.size().
Image combineFrames(const std::vector<const Image*>& frames, const CombineParams& params,
                    Progress* progress, CombineReport* report = nullptr);

// Strip-wise combination of a FrameStack (frames in memory and/or spilled to
// disk). stripBudget bounds the read buffers for spilled frames.
// NaN samples are treated as missing data; `coverage` (optional) receives the
// number of frames that contributed to each sample.
Image combineFrameStack(const FrameStack& stack, const CombineParams& params, Progress* progress,
                        CombineReport* report = nullptr, size_t stripBudget = size_t(512) << 20,
                        std::vector<uint16_t>* coverage = nullptr);

// Combine a single pixel stack (exposed for unit tests). values is modified.
// scratch: optional work buffer of at least 2*n floats (avoids allocations).
float combineStack(float* values, int n, const CombineParams& p, int& rejLow, int& rejHigh,
                   float* scratch = nullptr);

}  // namespace astro
