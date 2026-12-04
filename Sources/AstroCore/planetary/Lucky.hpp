// Lucky imaging: the Moon, the Sun and planets from many short frames (a video, a burst of photos).
//  1. analyze: every frame graded (how sharp its object is), where the planet is
//  2. stack:   the best frames aligned onto a reference (the mean of the best few) and averaged
//     - the whole frame first (a planet: on its disc; the Moon / the Sun: the frame matched as a whole)
//     - then alignment points: boxes on the structure of the reference; seeing bends each frame
//       differently in every place, so each box gets its own shift in every frame, and (local
//       selection) only the frames that are sharpest there
//     - every frame resampled with its field of shifts (optionally onto a finer grid) and averaged
// Wavelets, RGB alignment etc. follow as processes on the result.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "core/Image.hpp"
#include "planetary/VideoSource.hpp"

namespace astro {
namespace lucky {

enum class Target : int {
    Planet = 0,   // a disc (or a planet with rings) on a dark sky: centred on it, cropped around it
    Surface = 1,  // the Moon, the Sun, close-ups of their surface: the frame matched as a whole
};

struct AnalyzeOptions {
    Target target = Target::Planet;
    double blur = 1.2;  // smoothing before grading (px): noise does not count as sharpness
};

struct FrameInfo {
    bool ok = false;
    double quality = 0;          // sharpness, relative (higher = sharper); 0 when not usable
    double cx = 0, cy = 0;       // centre of the object (a planet's disc); the frame's centre otherwise
    double brightness = 0;       // mean of the object
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;  // the object's box
    bool inside = false;         // the whole object is inside the frame (its centre is a good guide)
    bool edge = false;           // a planet that touches the edge of the frame (not stacked if others are inside)
    double spreadX = 0, spreadY = 0;  // the object's spread (weighted standard deviation, px): its shape, which a
                                      // moon beside a planet hardly changes (unlike its box)
    double tear = 0;             // the largest step between two rows, relative to the usual one (a torn frame: large)
    double pattern = 0;          // the strongest band of pixel-scale pattern, relative to the usual (a Bayer pattern
                                 // left in a band of a colour frame: large)
    bool damaged = false;        // a broken frame (rows shifted, colours mixed up: an error of the transfer)
    std::string why;             // not usable: why
};

struct StackOptions {
    double keepPercent = 25;   // the best frames stacked (percent of the usable ones)
    int keepCount = 0;         // or a number of frames (when > 0)
    int apSize = 64;           // alignment points: box size (px); 0 = whole frame only
    int searchRadius = 0;      // how far a box may move (px); 0 = a quarter of the box
    double apMinBrightness = 0.15;  // a box must be this bright (fraction of the range: not on the sky)
    double apMinContrast = 0.25;    // and have this much structure (fraction of the median of the boxes)
    bool localSelection = true;     // each box: the frames sharpest there (from twice as many candidates)
    double scale = 1.0;        // the result on a finer grid (1, 1.5, 2: more detail from many sub-pixel shifts)
    bool normalize = true;     // brightness of the frames made equal (thin clouds, haze)
    int referenceFrames = 0;   // frames averaged into the reference (0 = automatic)
    bool autoCrop = true;      // the Moon / the Sun: only the part all frames cover enough
};

struct AlignmentPoint {
    double x = 0, y = 0;  // centre, in the result (before scale)
    int size = 0;
    int frames = 0;       // frames stacked at this point
};

struct StackResult {
    Image image;                          // the stack (RGB or mono)
    int framesStacked = 0;                // frames that contributed
    int framesCandidates = 0;
    int anchor = -1;                      // the best frame (the reference's coordinates)
    int roiX = 0, roiY = 0, roiW = 0, roiH = 0;  // where the result is in the anchor frame (before scale)
    double scale = 1;
    std::vector<AlignmentPoint> points;
    std::vector<int> used;                // the frames that contributed
    double meanLocalShift = 0;            // px: how much seeing bent the frames (alignment points)
    std::string message;                  // summary
};

using Progress = std::function<bool(double fraction, const std::string& message)>;  // false: stop

// every frame graded (in parallel)
bool analyze(FrameSource& src, const AnalyzeOptions& opts, std::vector<FrameInfo>& out, const Progress& progress,
             std::string& error);

// the best frames aligned and stacked
bool stack(FrameSource& src, const std::vector<FrameInfo>& info, const AnalyzeOptions& aopts, const StackOptions& opts,
           StackResult& out, const Progress& progress, std::string& error);

// the frames a stack takes, best first
std::vector<int> ranking(const std::vector<FrameInfo>& info);
// broken frames (torn by a transfer error …) marked not usable, told from the other frames; how many (analyze does it)
int markDamaged(std::vector<FrameInfo>& info, const AnalyzeOptions& opts);

}  // namespace lucky
}  // namespace astro
