// Time-lapse: the project (.astrotl, the same JSON as the macOS app), the keyframes, the brightness
// corrections (Holy Grail, Auto Transition, deflicker by the whole photo and by areas, visual deflicker),
// the video size and timing. A port of TimelapseProject.swift; the frames themselves are rendered by the
// core (as_tl_render).
//
// Brightness (EV = log2 of the linear light), per frame i:
//   L measured brightness of the developed photo, hg Holy Grail (cancels shutter / aperture / ISO changes),
//   E exposure of the recipe, A = L + hg + E, S = smooth(L + hg) + E, df = k (S - A) deflicker,
//   T target (S, or the keyframe levels with Auto Transition, pulled to a constant by 露出の変化を抑える),
//   at = T - S, vdf visual deflicker (the finished frames smoothed again),
//   offset = hg + at + df + vdf, applied in linear light before the recipe.
#pragma once

#include <QHash>
#include <QPointF>
#include <QJsonObject>
#include <QPair>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QVector>
#include <algorithm>
#include <optional>

using TLParams = QHash<QString, QString>;          // parameter -> value
using TLStepParams = QHash<QString, TLParams>;     // step id -> parameters

struct TLStep {
    QString id;  // UUID (uppercase, as Swift writes it)
    QString componentId;
    bool enabled = true;
    bool operator==(const TLStep& o) const { return id == o.id && componentId == o.componentId && enabled == o.enabled; }
};

struct TLKeyframe {
    int frame = 0;
    TLStepParams params;
    bool operator==(const TLKeyframe& o) const { return frame == o.frame && params == o.params; }
};

struct TLDevelop {
    QString debayer = "rcd";     // rcd / bilinear
    QString wb = "camera";       // camera / none
    bool matrix = true;
    QString highlights = "clip"; // clip / none
    bool fast = true;
    bool operator==(const TLDevelop& o) const {
        return debayer == o.debayer && wb == o.wb && matrix == o.matrix && highlights == o.highlights && fast == o.fast;
    }
};

struct TLDeflicker {
    bool enabled = true;
    bool holyGrail = true;
    int window = 15;
    int passes = 2;
    double strength = 100;
    double leveling = 0;
    double trim = 2;
    int division = 1;
    double areaStrength = 100;
    bool autoTransition = false;
    double transitionStrength = 100;
    bool visual = false;
    double visualStrength = 100;
    bool smoothAdjust = true;
    int smoothWindow = 31;
    // measured before an export: every n-th photo (0: automatic, from the width of the smoothing); the photos
    // between get the values on the line between their neighbours (the core)
    int measureEvery = 0;
    static const QVector<int>& divisions();
};

struct TLApplied {
    QHash<QString, double> transition;   // EV by file name
    std::optional<double> transitionDate;  // seconds since 2001 (Swift's dates)
    QHash<QString, double> deflicker, visual;
    QHash<QString, QString> areas;       // n x n EV (TLGrid)
    int areaDivision = 1;
    std::optional<double> deflickerDate;
};

struct TLTrails {
    QString mode = "none";  // none / accumulate / window / decay
    int length = 30;
    double decay = 90;
    bool useMask = false;
    QString mask;           // mask.shape parameters (JSON)
};

struct TLOutput {
    QString format = "h264";
    QString resolution = "uhd";
    QString aspect = "16:9";
    int customWidth = 3840, customHeight = 2160;
    QString fps = "30";
    QString timing = "hold";  // hold / duration / speed
    int hold = 1;
    double duration = 10;
    double speed = 300;
    double interval = 0;
    QString sampling = "blend";  // nearest / blend
    int startFrame = 1;          // 1-based
    int endFrame = 0;            // 0: the last
    double quality = 80;
    double bitrate = 0;
    TLParams crop;               // geometry.crop parameters (fractions of the photo)
};

// the whole-photo measurements of the adjustments of one photo (smoothed over the photos for the video)
struct TLAdaptive {
    QString sig;
    double ev = 0;
    QJsonObject values;  // "<step>#<n>" -> [numbers]
};

struct TLProject {
    int version = 1;
    QString folder;
    TLDevelop develop;
    QVector<TLStep> steps;
    TLStepParams base;
    QVector<TLKeyframe> keyframes;
    QString interpolation = "smooth";
    TLDeflicker deflicker;
    TLTrails trails;
    TLOutput output;
    QHash<QString, double> measured;
    QHash<QString, QString> measuredGrid;
    QHash<QString, double> visual;
    TLApplied applied;
    QHash<QString, TLAdaptive> adaptive;
    // the ground of a landscape: the ridge traced on the photo, (x, y) fractions of the photo by x (fewer than
    // 2: none). Star enhance and gradient removal leave the ground below it alone
    QVector<QPointF> ground;

    static TLProject standard();
    QJsonObject groundOptions() const;  // the ridge as render options of the core ({} when none)
    static TLProject fromJson(const QJsonObject& o);
    QJsonObject toJson() const;
    QString lookSignature() const;  // the settings that change the look of the video

    const TLStep* step(const QString& id) const;
    int keyframeIndex(int frame) const;
    QVector<TLKeyframe> sortedKeyframes() const;
    QString baseValue(const TLStep& s, const QString& key, const QString& def) const;
    TLStepParams params(int frame) const;     // every step at a frame (keyframes interpolated)
    QVector<double> recipeExposure(int n) const;
    QString stepsJson(int frame) const;       // [{"id", "uid", "params"}] for the core
};

namespace TLGrid {
constexpr int size = 12;
QString encode(const QVector<double>& v);
std::optional<QVector<double>> decode(const QString& s, int count = size * size);
QVector<double> combine(const QVector<double>& fine, int n);
}

namespace TLCurve {
QVector<QPair<double, double>> parse(const QString& text);
double evaluate(const QVector<QPair<double, double>>& p, double x);
QString format(const QVector<QPair<double, double>>& p);
}

QString tlFormat(double v);  // "0.5", "12" (like formatParam of the macOS app)
double tlInterpolate(const QVector<double>& xs, const QVector<double>& ys, double x, const QString& mode);

// one photo of the sequence
struct TLFrame {
    int index = 0;
    QString path;
    QString name;
    double time = 0;  // seconds since 1970 (0: unknown)
    double shutter = 0, aperture = 0, iso = 0;
    int width = 0, height = 0;
    std::optional<double> exposureEV() const;
    QString exposureText() const;
};

struct TLBrightness {
    QVector<std::optional<double>> measured;
    QVector<double> holyGrail, exposure;
    QVector<std::optional<double>> scene, smooth, target;
    QVector<double> transition, deflicker, visual, offset;
    QVector<std::optional<double>> result;
    QVector<QPair<int, double>> keyLevels;
    int areaDivision = 1;
    QVector<QVector<double>> areas;
    QStringList notes;

    const QVector<double>* areaGrid(int i) const;

    struct Input {
        QVector<TLFrame> frames;
        QVector<std::optional<double>> measured;
        QVector<std::optional<QVector<double>>> grids;
        QVector<std::optional<double>> visual;
        QVector<double> exposure;
        QVector<int> keyframes;
        QString interpolation;
        TLDeflicker settings;
    };
    static TLBrightness compute(const Input& in);
    static TLBrightness applying(const TLApplied& a, const TLBrightness& pending, const QVector<TLFrame>& frames);
    static double difference(const QVector<double>& x, const QVector<double>& y);
    static bool deflickerDiffers(const TLBrightness& p, const TLBrightness& e);
    static QVector<double> smoothValues(const QVector<double>& v, int window, int passes);
    static std::optional<QVector<double>> filled(const QVector<std::optional<double>>& v);
};

namespace TLVideo {
struct Choice {
    QString id, label;
    int value = 0;
};
QVector<Choice> resolutions();
QVector<Choice> aspects();
QVector<Choice> frameRates();       // value unused
struct Format {
    QString id, label, ext;
    bool video;
};
QVector<Format> formats();
Format format(const QString& id);
std::optional<double> ratio(const QString& aspect);
int even(double v);
QSize size(const TLOutput& o, QSize photo, QSizeF cropSize);
struct Rate {
    double fps;
    int scale;
    qint64 duration;
};
Rate rate(const TLOutput& o);
long bitrate(const TLOutput& o, int w, int h, double fps, double efficiency);
}

// which photos make each video frame
struct TLTiming {
    QVector<int> photos;
    int videoFrames = 0;
    double fps = 30;
    QString sampling;
    TLTiming(const TLOutput& o, const QVector<TLFrame>& frames);
    static double interval(const TLOutput& o, const QVector<TLFrame>& frames, const QVector<int>& photos);
    double seconds() const { return double(videoFrames) / std::max(1.0, fps); }
    struct Source {
        int a = 0, b = 0;
        double t = 0;
    };
    Source source(int v) const;
};
