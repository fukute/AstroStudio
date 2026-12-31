#include "TimelapseCore.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <cmath>
#include <set>

#include "CoreBridge.h"
#include "I18n.h"

namespace {

constexpr int kCurveType = 8;  // tone curve parameters (the core's type 8)

QString newId() { return QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper(); }

QJsonObject paramsJson(const TLParams& p) {
    QJsonObject o;
    for (auto it = p.constBegin(); it != p.constEnd(); ++it) o.insert(it.key(), it.value());
    return o;
}

TLParams paramsFrom(const QJsonValue& v) {
    TLParams p;
    const QJsonObject o = v.toObject();
    for (auto it = o.constBegin(); it != o.constEnd(); ++it)
        p.insert(it.key(), it.value().isString() ? it.value().toString() : it.value().toVariant().toString());
    return p;
}

QJsonObject stepParamsJson(const TLStepParams& sp) {
    QJsonObject o;
    for (auto it = sp.constBegin(); it != sp.constEnd(); ++it) o.insert(it.key(), paramsJson(it.value()));
    return o;
}

TLStepParams stepParamsFrom(const QJsonValue& v) {
    TLStepParams sp;
    const QJsonObject o = v.toObject();
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) sp.insert(it.key(), paramsFrom(it.value()));
    return sp;
}

template <typename T>
QJsonObject mapJson(const QHash<QString, T>& m) {
    QJsonObject o;
    for (auto it = m.constBegin(); it != m.constEnd(); ++it) o.insert(it.key(), it.value());
    return o;
}

QHash<QString, double> doubles(const QJsonValue& v) {
    QHash<QString, double> m;
    const QJsonObject o = v.toObject();
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) m.insert(it.key(), it.value().toDouble());
    return m;
}

QHash<QString, QString> strings(const QJsonValue& v) {
    QHash<QString, QString> m;
    const QJsonObject o = v.toObject();
    for (auto it = o.constBegin(); it != o.constEnd(); ++it) m.insert(it.key(), it.value().toString());
    return m;
}

double num(const QJsonObject& o, const char* k, double d) { return o.contains(k) ? o.value(k).toDouble(d) : d; }
int inum(const QJsonObject& o, const char* k, int d) { return o.contains(k) ? o.value(k).toInt(d) : d; }
bool flag(const QJsonObject& o, const char* k, bool d) { return o.contains(k) ? o.value(k).toBool(d) : d; }
QString text(const QJsonObject& o, const char* k, const QString& d) { return o.contains(k) ? o.value(k).toString(d) : d; }

QVariantList specsOf(const QString& componentId) {
    return Catalog::instance().component(componentId).value("params").toList();
}

}  // namespace

QString tlFormat(double d) {
    QString t = QString::number(d, 'f', 5);
    while (t.contains(QLatin1Char('.')) && t.endsWith(QLatin1Char('0'))) t.chop(1);
    if (t.endsWith(QLatin1Char('.'))) t.chop(1);
    return t == QLatin1String("-0") ? QStringLiteral("0") : t;
}

// ---------------------------------------------------------------- the project

const QVector<int>& TLDeflicker::divisions() {
    static const QVector<int> d = {1, 2, 3, 4, 6, 12};
    return d;
}

TLProject TLProject::standard() {
    TLProject p;
    const char* ids[] = {"adjust.white_balance", "adjust.exposure", "tone.display", "adjust.tone", "tone.curves",
                         "adjust.clarity", "adjust.dehaze", "adjust.vibrance", "filter.sharpen"};
    for (const char* id : ids) {
        if (Catalog::instance().component(QString::fromLatin1(id)).isEmpty()) continue;
        TLStep s{newId(), QString::fromLatin1(id), true};
        p.steps << s;
        const QString c = s.componentId;
        if (c == QLatin1String("adjust.clarity") || c == QLatin1String("adjust.dehaze")) p.base[s.id] = {{"amount", "0"}};
        else if (c == QLatin1String("filter.sharpen")) p.base[s.id] = {{"amount", "0.4"}, {"radius", "1.2"}};
    }
    return p;
}

TLProject TLProject::fromJson(const QJsonObject& o) {
    TLProject p;
    p.version = inum(o, "version", 1);
    p.folder = text(o, "folder", QString());
    const QJsonObject d = o.value("develop").toObject();
    p.develop.debayer = text(d, "debayer", p.develop.debayer);
    p.develop.wb = text(d, "wb", p.develop.wb);
    p.develop.matrix = flag(d, "matrix", p.develop.matrix);
    p.develop.highlights = text(d, "highlights", p.develop.highlights);
    p.develop.fast = flag(d, "fast", p.develop.fast);
    if (o.contains("steps")) {
        for (const QJsonValue& v : o.value("steps").toArray()) {
            const QJsonObject s = v.toObject();
            p.steps << TLStep{text(s, "id", newId()), text(s, "componentId", QString()), flag(s, "enabled", true)};
        }
    }
    p.base = stepParamsFrom(o.value("base"));
    for (const QJsonValue& v : o.value("keyframes").toArray()) {
        const QJsonObject k = v.toObject();
        p.keyframes << TLKeyframe{inum(k, "frame", 0), stepParamsFrom(k.value("params"))};
    }
    p.interpolation = text(o, "interpolation", p.interpolation);
    const QJsonObject f = o.value("deflicker").toObject();
    TLDeflicker& df = p.deflicker;
    df.enabled = flag(f, "enabled", df.enabled);
    df.holyGrail = flag(f, "holyGrail", df.holyGrail);
    df.window = inum(f, "window", df.window);
    df.passes = inum(f, "passes", df.passes);
    df.strength = num(f, "strength", df.strength);
    df.leveling = num(f, "leveling", df.leveling);
    df.trim = num(f, "trim", df.trim);
    df.division = inum(f, "division", df.division);
    df.areaStrength = num(f, "areaStrength", df.areaStrength);
    df.autoTransition = flag(f, "autoTransition", df.autoTransition);
    df.transitionStrength = num(f, "transitionStrength", df.transitionStrength);
    df.visual = flag(f, "visual", df.visual);
    df.visualStrength = num(f, "visualStrength", df.visualStrength);
    df.smoothAdjust = flag(f, "smoothAdjust", df.smoothAdjust);
    df.smoothWindow = inum(f, "smoothWindow", df.smoothWindow);
    df.measureEvery = inum(f, "measureEvery", df.measureEvery);
    const QJsonObject t = o.value("trails").toObject();
    p.trails.mode = text(t, "mode", p.trails.mode);
    p.trails.length = inum(t, "length", p.trails.length);
    p.trails.decay = num(t, "decay", p.trails.decay);
    p.trails.useMask = flag(t, "useMask", p.trails.useMask);
    p.trails.mask = text(t, "mask", p.trails.mask);
    const QJsonObject u = o.value("output").toObject();
    TLOutput& out = p.output;
    out.format = text(u, "format", out.format);
    out.resolution = text(u, "resolution", out.resolution);
    out.aspect = text(u, "aspect", out.aspect);
    out.customWidth = inum(u, "customWidth", out.customWidth);
    out.customHeight = inum(u, "customHeight", out.customHeight);
    out.fps = text(u, "fps", out.fps);
    out.timing = text(u, "timing", out.timing);
    out.hold = inum(u, "hold", out.hold);
    out.duration = num(u, "duration", out.duration);
    out.speed = num(u, "speed", out.speed);
    out.interval = num(u, "interval", out.interval);
    out.sampling = text(u, "sampling", out.sampling);
    out.startFrame = inum(u, "startFrame", out.startFrame);
    out.endFrame = inum(u, "endFrame", out.endFrame);
    out.quality = num(u, "quality", out.quality);
    out.bitrate = num(u, "bitrate", out.bitrate);
    out.crop = paramsFrom(u.value("crop"));
    for (const QJsonValue& v : o.value("ground").toArray()) {
        const QJsonArray a = v.toArray();
        if (a.size() >= 2) p.ground.append(QPointF(a.at(0).toDouble(), a.at(1).toDouble()));
    }
    p.measured = doubles(o.value("measured"));
    p.measuredGrid = strings(o.value("measuredGrid"));
    p.visual = doubles(o.value("visual"));
    const QJsonObject a = o.value("applied").toObject();
    p.applied.transition = doubles(a.value("transition"));
    if (a.contains("transitionDate")) p.applied.transitionDate = a.value("transitionDate").toDouble();
    p.applied.deflicker = doubles(a.value("deflicker"));
    p.applied.visual = doubles(a.value("visual"));
    p.applied.areas = strings(a.value("areas"));
    p.applied.areaDivision = inum(a, "areaDivision", 1);
    if (a.contains("deflickerDate")) p.applied.deflickerDate = a.value("deflickerDate").toDouble();
    const QJsonObject ad = o.value("adaptive").toObject();
    for (auto it = ad.constBegin(); it != ad.constEnd(); ++it) {
        const QJsonObject e = it.value().toObject();
        p.adaptive.insert(it.key(), TLAdaptive{e.value("sig").toString(), e.value("ev").toDouble(), e.value("values").toObject()});
    }
    return p;
}

QJsonObject TLProject::groundOptions() const {
    if (ground.size() < 2) return {};
    QJsonArray g;
    for (const QPointF& q : ground) g.append(QJsonArray{q.x(), q.y()});
    return QJsonObject{{"ground", g}, {"groundFeather", 0.004}};
}

QJsonObject TLProject::toJson() const {
    QJsonArray st;
    for (const TLStep& s : steps) st.append(QJsonObject{{"id", s.id}, {"componentId", s.componentId}, {"enabled", s.enabled}});
    QJsonArray keys;
    for (const TLKeyframe& k : keyframes) keys.append(QJsonObject{{"frame", k.frame}, {"params", stepParamsJson(k.params)}});
    const TLDeflicker& d = deflicker;
    QJsonObject applied{{"transition", mapJson(this->applied.transition)},
                        {"deflicker", mapJson(this->applied.deflicker)},
                        {"visual", mapJson(this->applied.visual)},
                        {"areas", mapJson(this->applied.areas)},
                        {"areaDivision", this->applied.areaDivision}};
    if (this->applied.transitionDate) applied.insert("transitionDate", *this->applied.transitionDate);
    if (this->applied.deflickerDate) applied.insert("deflickerDate", *this->applied.deflickerDate);
    QJsonObject ad;
    for (auto it = adaptive.constBegin(); it != adaptive.constEnd(); ++it)
        ad.insert(it.key(), QJsonObject{{"sig", it->sig}, {"ev", it->ev}, {"values", it->values}});
    const TLOutput& o = output;
    return QJsonObject{
        {"version", version},
        {"folder", folder},
        {"develop", QJsonObject{{"debayer", develop.debayer}, {"wb", develop.wb}, {"matrix", develop.matrix},
                                {"highlights", develop.highlights}, {"fast", develop.fast}}},
        {"steps", st},
        {"base", stepParamsJson(base)},
        {"keyframes", keys},
        {"interpolation", interpolation},
        {"deflicker", QJsonObject{{"enabled", d.enabled}, {"holyGrail", d.holyGrail}, {"window", d.window},
                                  {"passes", d.passes}, {"strength", d.strength}, {"leveling", d.leveling},
                                  {"trim", d.trim}, {"division", d.division}, {"areaStrength", d.areaStrength},
                                  {"autoTransition", d.autoTransition}, {"transitionStrength", d.transitionStrength},
                                  {"visual", d.visual}, {"visualStrength", d.visualStrength},
                                  {"smoothAdjust", d.smoothAdjust}, {"smoothWindow", d.smoothWindow},
                                  {"measureEvery", d.measureEvery}}},
        {"trails", QJsonObject{{"mode", trails.mode}, {"length", trails.length}, {"decay", trails.decay},
                               {"useMask", trails.useMask}, {"mask", trails.mask}}},
        {"output", QJsonObject{{"format", o.format}, {"resolution", o.resolution}, {"aspect", o.aspect},
                               {"customWidth", o.customWidth}, {"customHeight", o.customHeight}, {"fps", o.fps},
                               {"timing", o.timing}, {"hold", o.hold}, {"duration", o.duration}, {"speed", o.speed},
                               {"interval", o.interval}, {"sampling", o.sampling}, {"startFrame", o.startFrame},
                               {"endFrame", o.endFrame}, {"quality", o.quality}, {"bitrate", o.bitrate},
                               {"crop", paramsJson(o.crop)}}},
        {"measured", mapJson(measured)},
        {"measuredGrid", mapJson(measuredGrid)},
        {"visual", mapJson(visual)},
        {"applied", applied},
        {"adaptive", ad},
        {"ground", groundOptions().value("ground").toArray()},
    };
}

QString TLProject::lookSignature() const {
    TLProject p = *this;
    p.measured.clear();
    p.measuredGrid.clear();
    p.visual.clear();
    p.adaptive.clear();
    p.applied = TLApplied();
    p.folder.clear();
    p.output.format.clear();
    p.output.quality = 0;
    p.output.bitrate = 0;
    return QString::fromUtf8(QJsonDocument(p.toJson()).toJson(QJsonDocument::Compact));
}

const TLStep* TLProject::step(const QString& id) const {
    for (const TLStep& s : steps)
        if (s.id == id) return &s;
    return nullptr;
}

int TLProject::keyframeIndex(int frame) const {
    for (int k = 0; k < keyframes.size(); ++k)
        if (keyframes[k].frame == frame) return k;
    return -1;
}

QVector<TLKeyframe> TLProject::sortedKeyframes() const {
    QVector<TLKeyframe> k = keyframes;
    std::sort(k.begin(), k.end(), [](const TLKeyframe& a, const TLKeyframe& b) { return a.frame < b.frame; });
    return k;
}

QString TLProject::baseValue(const TLStep& s, const QString& key, const QString& def) const {
    auto it = base.constFind(s.id);
    if (it != base.constEnd() && it->contains(key)) return it->value(key);
    return def;
}

TLStepParams TLProject::params(int frame) const {
    TLStepParams out;
    const QVector<TLKeyframe> keys = sortedKeyframes();
    QVector<double> xs;
    for (const TLKeyframe& k : keys) xs << double(k.frame);
    for (const TLStep& s : steps) {
        const QVariantList specs = specsOf(s.componentId);
        if (specs.isEmpty()) continue;
        TLParams p;
        for (const QVariant& sv : specs) {
            const QVariantMap spec = sv.toMap();
            const QString key = spec.value("key").toString();
            const int type = spec.value("type").toInt();
            const QString b = baseValue(s, key, spec.value("defaultValue").toString());
            if (keys.isEmpty()) {
                p.insert(key, b);
                continue;
            }
            QStringList values;
            for (const TLKeyframe& k : keys) {
                auto it = k.params.constFind(s.id);
                values << (it != k.params.constEnd() && it->contains(key) ? it->value(key) : b);
            }
            const bool numeric = type == AS_PARAM_FLOAT || type == AS_PARAM_INT;
            QVector<double> nums;
            for (const QString& v : values) {
                bool ok = false;
                const double d = v.toDouble(&ok);
                if (ok) nums << d;
            }
            const bool differ = std::set<QString>(values.begin(), values.end()).size() > 1;
            if (type == kCurveType && interpolation != QLatin1String("hold") && differ) {
                // tone curves: sampled, every sample follows the keyframes
                QVector<QVector<QPair<double, double>>> curves;
                for (const QString& v : values) curves << TLCurve::parse(v);
                QVector<QPair<double, double>> pts;
                for (int k = 0; k <= 24; ++k) {
                    const double cx = double(k) / 24;
                    QVector<double> ys;
                    for (const auto& c : curves) ys << TLCurve::evaluate(c, cx);
                    pts << qMakePair(cx, std::clamp(tlInterpolate(xs, ys, frame, interpolation), 0.0, 1.0));
                }
                p.insert(key, TLCurve::format(pts));
            } else if (numeric && nums.size() == values.size()) {
                const double x = tlInterpolate(xs, nums, frame, interpolation);
                p.insert(key, type == AS_PARAM_INT ? QString::number(qRound64(x)) : QString::number(x, 'g', 6));
            } else {
                // choices / text: the keyframe before (or the first)
                int before = 0;
                for (int k = 0; k < keys.size(); ++k)
                    if (keys[k].frame <= frame) before = k;
                p.insert(key, values[before]);
            }
        }
        out.insert(s.id, p);
    }
    return out;
}

QVector<double> TLProject::recipeExposure(int n) const {
    QVector<double> out(std::max(0, n), 0.0);
    const QVector<TLKeyframe> keys = sortedKeyframes();
    QVector<double> xs;
    for (const TLKeyframe& k : keys) xs << double(k.frame);
    for (const TLStep& s : steps) {
        if (!s.enabled || s.componentId != QLatin1String("adjust.exposure")) continue;
        const double b = base.value(s.id).value("exposure", "0").toDouble();
        if (keys.isEmpty()) {
            for (int i = 0; i < n; ++i) out[i] += b;
            continue;
        }
        QVector<double> ys;
        for (const TLKeyframe& k : keys) {
            bool ok = false;
            const double v = k.params.value(s.id).value("exposure").toDouble(&ok);
            ys << (ok ? v : b);
        }
        for (int i = 0; i < n; ++i) out[i] += tlInterpolate(xs, ys, i, interpolation);
    }
    return out;
}

QString TLProject::stepsJson(int frame, int count) const {
    const TLStepParams p = params(frame);
    QJsonArray list;
    for (int k = 0; k < steps.size() && (count < 0 || k < count); ++k) {
        const TLStep& s = steps[k];
        if (!s.enabled) continue;
        // uid: the same step in every photo (its whole-photo measurements are smoothed over the photos)
        list.append(QJsonObject{{"id", s.componentId}, {"uid", s.id}, {"params", paramsJson(p.value(s.id))}});
    }
    return QString::fromUtf8(QJsonDocument(list).toJson(QJsonDocument::Compact));
}

// ---------------------------------------------------------------- grids, curves, interpolation

namespace TLGrid {
QString encode(const QVector<double>& v) {
    QByteArray b(v.size() * 2, '\0');
    for (int i = 0; i < v.size(); ++i) {
        const int q = std::clamp(int(std::lround(v[i] * 1000)), -32768, 32767);
        const uint16_t u = uint16_t(int16_t(q));
        b[2 * i] = char(u & 0xFF);  // little-endian, as on the Mac
        b[2 * i + 1] = char(u >> 8);
    }
    return QString::fromLatin1(b.toBase64());
}

std::optional<QVector<double>> decode(const QString& s, int count) {
    const QByteArray b = QByteArray::fromBase64(s.toLatin1());
    if (b.size() != count * 2) return std::nullopt;
    QVector<double> v(count);
    for (int i = 0; i < count; ++i) {
        const uint16_t u = uint16_t(uint8_t(b[2 * i]) | uint8_t(b[2 * i + 1]) << 8);
        v[i] = double(int16_t(u)) / 1000;
    }
    return v;
}

QVector<double> combine(const QVector<double>& fine, int n) {
    if (n <= 0 || size % n != 0 || fine.size() != size * size) return {};
    const int k = size / n;
    QVector<double> out(n * n, 0.0);
    for (int cy = 0; cy < n; ++cy)
        for (int cx = 0; cx < n; ++cx) {
            double sum = 0;
            for (int y = cy * k; y < (cy + 1) * k; ++y)
                for (int x = cx * k; x < (cx + 1) * k; ++x) sum += std::exp2(fine[y * size + x]);
            out[cy * n + cx] = std::log2(std::max(1e-9, sum / double(k * k)));
        }
    return out;
}
}  // namespace TLGrid

namespace TLCurve {
QVector<QPair<double, double>> parse(const QString& text) {
    QVector<QPair<double, double>> pts;
    for (const QString& item : text.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QStringList xy = item.split(QLatin1Char(','));
        bool a = false, b = false;
        if (xy.size() != 2) continue;
        const double x = xy[0].toDouble(&a), y = xy[1].toDouble(&b);
        if (a && b) pts << qMakePair(std::clamp(x, 0.0, 1.0), std::clamp(y, 0.0, 1.0));
    }
    std::sort(pts.begin(), pts.end(), [](const auto& p, const auto& q) { return p.first < q.first; });
    if (pts.size() < 2) pts = {qMakePair(0.0, 0.0), qMakePair(1.0, 1.0)};
    return pts;
}

double evaluate(const QVector<QPair<double, double>>& p, double x) {
    QVector<double> xs, ys;
    for (const auto& q : p) {
        xs << q.first;
        ys << q.second;
    }
    return std::clamp(tlInterpolate(xs, ys, x, QStringLiteral("smooth")), 0.0, 1.0);
}

QString format(const QVector<QPair<double, double>>& p) {
    QStringList parts;
    for (const auto& q : p) parts << tlFormat(q.first) + QLatin1Char(',') + tlFormat(q.second);
    return parts.join(QLatin1Char(';'));
}
}  // namespace TLCurve

double tlInterpolate(const QVector<double>& xs, const QVector<double>& ys, double x, const QString& mode) {
    const int n = std::min(xs.size(), ys.size());
    if (n <= 0) return 0;
    if (n == 1 || x <= xs[0]) return ys[0];
    if (x >= xs[n - 1]) return ys[n - 1];
    int k = 0;
    while (k < n - 2 && x > xs[k + 1]) ++k;
    const double h = std::max(1e-9, xs[k + 1] - xs[k]);
    const double t = (x - xs[k]) / h;
    if (mode == QLatin1String("hold")) return ys[k];
    if (mode == QLatin1String("linear")) return ys[k] + t * (ys[k + 1] - ys[k]);
    // monotone cubic (Fritsch–Carlson): smooth, no overshoot between the keyframes
    QVector<double> d(n - 1), m(n, 0.0);
    for (int i = 0; i < n - 1; ++i) d[i] = (ys[i + 1] - ys[i]) / std::max(1e-9, xs[i + 1] - xs[i]);
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (int i = 1; i < n - 1; ++i) m[i] = d[i - 1] * d[i] <= 0 ? 0 : (d[i - 1] + d[i]) / 2;
    for (int i = 0; i < n - 1; ++i) {
        if (d[i] == 0) {
            m[i] = 0;
            m[i + 1] = 0;
        } else {
            const double a = m[i] / d[i], b = m[i + 1] / d[i];
            const double s = a * a + b * b;
            if (s > 9) {
                const double tau = 3 / std::sqrt(s);
                m[i] = tau * a * d[i];
                m[i + 1] = tau * b * d[i];
            }
        }
    }
    const double t2 = t * t, t3 = t2 * t;
    return (2 * t3 - 3 * t2 + 1) * ys[k] + (t3 - 2 * t2 + t) * h * m[k] + (-2 * t3 + 3 * t2) * ys[k + 1] +
           (t3 - t2) * h * m[k + 1];
}

// ---------------------------------------------------------------- frames

std::optional<double> TLFrame::exposureEV() const {
    if (shutter <= 0) return std::nullopt;
    const double n = aperture > 0.05 ? aperture : 1;
    const double s = iso > 0 ? iso : 100;
    return std::log2(shutter * s / 100 / (n * n));
}

QString TLFrame::exposureText() const {
    QStringList parts;
    if (aperture > 0.05) parts << QStringLiteral("f/%1").arg(aperture, 0, 'f', 1);
    if (shutter > 0)
        parts << (shutter >= 1 ? QString::number(shutter, 'g', 6) + QStringLiteral(" s")
                               : QStringLiteral("1/%1").arg(qRound(1 / shutter)));
    if (iso > 0) parts << QStringLiteral("ISO%1").arg(qRound(iso));
    return parts.join(QLatin1Char(' '));
}

// ---------------------------------------------------------------- brightness

const QVector<double>* TLBrightness::areaGrid(int i) const {
    if (areaDivision <= 1 || i < 0 || i >= areas.size() || areas[i].size() != areaDivision * areaDivision) return nullptr;
    for (double v : areas[i])
        if (v != 0) return &areas[i];
    return nullptr;
}

QVector<double> TLBrightness::smoothValues(const QVector<double>& v, int window, int passes) {
    if (v.size() <= 2 || window <= 1) return v;
    QVector<double> cur = v;
    const int r = std::max(1, window / 2);
    const int n = cur.size();
    for (int pass = 0; pass < std::max(1, passes); ++pass) {
        // moving average; near the ends the window shrinks symmetrically (no lag at the ends)
        QVector<double> prefix(n + 1, 0.0);
        for (int i = 0; i < n; ++i) prefix[i + 1] = prefix[i] + cur[i];
        QVector<double> next = cur;
        for (int i = 0; i < n; ++i) {
            const int k = std::min({r, i, n - 1 - i});
            next[i] = (prefix[i + k + 1] - prefix[i - k]) / double(2 * k + 1);
        }
        cur = next;
    }
    return cur;
}

std::optional<QVector<double>> TLBrightness::filled(const QVector<std::optional<double>>& v) {
    QVector<int> known;
    for (int i = 0; i < v.size(); ++i)
        if (v[i]) known << i;
    if (known.isEmpty()) return std::nullopt;
    QVector<double> out(v.size(), 0.0);
    int k = 0;
    for (int i = 0; i < v.size(); ++i) {
        if (v[i]) {
            out[i] = *v[i];
            continue;
        }
        while (k + 1 < known.size() && known[k + 1] < i) ++k;
        const int p = known[k] < i ? known[k] : -1;
        int q = -1;
        for (int j : known)
            if (j > i) {
                q = j;
                break;
            }
        if (p >= 0 && q >= 0) out[i] = *v[p] + (*v[q] - *v[p]) * double(i - p) / double(q - p);
        else if (p >= 0) out[i] = *v[p];
        else if (q >= 0) out[i] = *v[q];
    }
    return out;
}

TLBrightness TLBrightness::compute(const Input& in) {
    const int n = in.frames.size();
    const TLDeflicker& s = in.settings;
    TLBrightness b;
    b.measured.resize(n);
    b.exposure.resize(n);
    for (int i = 0; i < n; ++i) {
        if (i < in.measured.size()) b.measured[i] = in.measured[i];
        b.exposure[i] = i < in.exposure.size() ? in.exposure[i] : 0;
    }
    QVector<double> hg(n, 0.0);
    if (s.holyGrail) {
        std::optional<double> ref;
        for (const TLFrame& f : in.frames)
            if ((ref = f.exposureEV())) break;
        if (ref)
            for (int i = 0; i < n; ++i)
                if (auto e = in.frames[i].exposureEV()) hg[i] = -(*e - *ref);
    }
    b.holyGrail = hg;
    b.transition = QVector<double>(n, 0.0);
    b.deflicker = b.transition;
    b.visual = b.transition;
    b.scene.resize(n);
    for (int i = 0; i < n; ++i)
        if (b.measured[i]) b.scene[i] = *b.measured[i] + hg[i] + b.exposure[i];
    b.smooth = QVector<std::optional<double>>(n);
    b.target = b.smooth;
    b.result = b.smooth;
    b.offset = hg;

    int known = 0;
    QVector<std::optional<double>> lcIn(n);
    for (int i = 0; i < n; ++i)
        if (b.measured[i]) {
            ++known;
            lcIn[i] = *b.measured[i] + hg[i];
        }
    const std::optional<QVector<double>> lcOpt = filled(lcIn);
    if (known < 2 || !lcOpt) {
        if (known < 2) b.notes << L("明るさを測定すると、デフリッカーと Auto Transition が使えます");
        return b;
    }
    const QVector<double>& lc = *lcOpt;
    // S: the smooth curve
    const QVector<double> base = s.enabled ? smoothValues(lc, s.window, s.passes) : lc;
    QVector<double> sm(n);
    for (int i = 0; i < n; ++i) sm[i] = base[i] + b.exposure[i];
    const double k = s.enabled ? std::clamp(s.strength / 100, 0.0, 1.0) : 0;
    // T: Auto Transition between the keyframes
    QVector<double> target = sm;
    QVector<int> keys;
    for (int f : in.keyframes)
        if (f >= 0 && f < n) keys << f;
    std::sort(keys.begin(), keys.end());
    if (s.autoTransition) {
        if (keys.isEmpty()) {
            b.notes << L("Auto Transition にはキーフレームが必要です");
        } else {
            QVector<double> xs, ys;
            for (int f : keys) {
                xs << f;
                ys << sm[f];
                b.keyLevels << qMakePair(f, sm[f]);
            }
            const double a = std::clamp(s.transitionStrength / 100, 0.0, 1.0);
            const QString mode = in.interpolation == QLatin1String("hold") ? QStringLiteral("linear") : in.interpolation;
            for (int i = 0; i < n; ++i) target[i] = sm[i] + a * (tlInterpolate(xs, ys, i, mode) - sm[i]);
        }
    }
    // 露出の変化を抑える: towards a constant brightness
    const double u = std::clamp(s.leveling / 100, 0.0, 1.0);
    if (u > 0) {
        QVector<double> sorted = target;
        std::sort(sorted.begin(), sorted.end());
        const double median = sorted[n / 2];
        for (int i = 0; i < n; ++i) target[i] += u * (median - target[i]);
    }
    for (int i = 0; i < n; ++i) {
        const double a = lc[i] + b.exposure[i];
        b.smooth[i] = sm[i];
        b.target[i] = target[i];
        b.transition[i] = target[i] - sm[i];
        b.deflicker[i] = k * (sm[i] - a);
    }
    // visual deflicker: the finished frames (measured on the video preview) smoothed again
    if (s.visual) {
        QVector<std::optional<double>> vis(n);
        int count = 0;
        for (int i = 0; i < n; ++i)
            if (i < in.visual.size() && in.visual[i]) {
                vis[i] = *in.visual[i] + hg[i] + b.exposure[i] + b.transition[i] + b.deflicker[i];
                ++count;
            }
        const auto vf = filled(vis);
        if (count >= 2 && vf) {
            const QVector<double> vs = smoothValues(*vf, s.window, s.passes);
            const double kv = std::clamp(s.visualStrength / 100, 0.0, 1.0);
            for (int i = 0; i < n; ++i)
                if (vis[i]) b.visual[i] = kv * (vs[i] - (*vf)[i]);
        } else {
            b.notes << L("見た目のデフリッカーは、動画プレビューを作ると測定されます");
        }
    }
    for (int i = 0; i < n; ++i) {
        b.offset[i] = hg[i] + b.transition[i] + b.deflicker[i] + b.visual[i];
        if (b.measured[i]) b.result[i] = *b.measured[i] + b.offset[i] + b.exposure[i];
    }
    // deflicker by areas: the flicker of each area that the whole-photo correction leaves
    const int d = s.division;
    if (s.enabled && d > 1 && TLGrid::size % d == 0) {
        const int cells = d * d;
        QVector<QVector<std::optional<double>>> series(cells, QVector<std::optional<double>>(n));
        int count = 0;
        for (int i = 0; i < n; ++i) {
            if (i >= in.grids.size() || !in.grids[i]) continue;
            const QVector<double> c = TLGrid::combine(*in.grids[i], d);
            if (c.size() != cells) continue;
            ++count;
            for (int j = 0; j < cells; ++j) series[j][i] = c[j] + hg[i];
        }
        if (count >= 2) {
            const double ka = std::clamp(s.areaStrength / 100, 0.0, 1.0);
            QVector<QVector<double>> areas(n, QVector<double>(cells, 0.0));
            for (int j = 0; j < cells; ++j) {
                const auto f = filled(series[j]);
                if (!f) continue;
                const QVector<double> sj = smoothValues(*f, s.window, s.passes);
                for (int i = 0; i < n; ++i)
                    if (series[j][i]) {
                        // flicker of the area minus the flicker of the whole photo (already corrected)
                        const double local = (sj[i] - (*f)[i]) - (base[i] - lc[i]);
                        areas[i][j] = std::clamp(ka * local, -2.0, 2.0);
                    }
            }
            b.areaDivision = d;
            b.areas = areas;
        } else {
            b.notes << L("画面の分割には明るさの測定し直しが必要です（分割ごとの明るさがありません）");
        }
    }
    return b;
}

TLBrightness TLBrightness::applying(const TLApplied& a, const TLBrightness& pending, const QVector<TLFrame>& frames) {
    TLBrightness b = pending;
    const int n = frames.size();
    b.transition = QVector<double>(n);
    b.deflicker = QVector<double>(n);
    b.visual = QVector<double>(n);
    for (int i = 0; i < n; ++i) {
        b.transition[i] = a.transition.value(frames[i].name, 0);
        b.deflicker[i] = a.deflicker.value(frames[i].name, 0);
        b.visual[i] = a.visual.value(frames[i].name, 0);
    }
    b.areaDivision = a.areaDivision;
    const int cells = a.areaDivision * a.areaDivision;
    b.areas.clear();
    if (a.areaDivision > 1)
        for (const TLFrame& f : frames) {
            std::optional<QVector<double>> g;
            if (a.areas.contains(f.name)) g = TLGrid::decode(a.areas.value(f.name), cells);
            b.areas << (g ? *g : QVector<double>(cells, 0.0));
        }
    b.offset = QVector<double>(n, 0.0);
    b.result = QVector<std::optional<double>>(n);
    for (int i = 0; i < n; ++i) {
        b.offset[i] = (i < b.holyGrail.size() ? b.holyGrail[i] : 0) + b.transition[i] + b.deflicker[i] + b.visual[i];
        if (i < b.measured.size() && b.measured[i])
            b.result[i] = *b.measured[i] + b.offset[i] + (i < b.exposure.size() ? b.exposure[i] : 0);
    }
    return b;
}

double TLBrightness::difference(const QVector<double>& x, const QVector<double>& y) {
    double d = 0;
    for (int i = 0; i < std::max(x.size(), y.size()); ++i)
        d = std::max(d, std::abs((i < x.size() ? x[i] : 0) - (i < y.size() ? y[i] : 0)));
    return d;
}

bool TLBrightness::deflickerDiffers(const TLBrightness& p, const TLBrightness& e) {
    if (difference(p.deflicker, e.deflicker) > 0.01 || difference(p.visual, e.visual) > 0.01) return true;
    const int pa = p.areas.isEmpty() ? 1 : p.areaDivision, ea = e.areas.isEmpty() ? 1 : e.areaDivision;
    auto any = [](const QVector<QVector<double>>& a) {
        for (const auto& r : a)
            for (double v : r)
                if (std::abs(v) > 0.01) return true;
        return false;
    };
    if (pa != ea) return any(p.areas) || any(e.areas);
    for (int i = 0; i < std::min(p.areas.size(), e.areas.size()); ++i)
        if (difference(p.areas[i], e.areas[i]) > 0.01) return true;
    return false;
}

// ---------------------------------------------------------------- video size and timing

namespace TLVideo {
QVector<Choice> resolutions() {
    return {{"hd", L("HD 720p（1280）"), 1280},          {"fhd", L("フルHD 1080p（1920）"), 1920},
            {"2k", L("2K DCI（2048）"), 2048},           {"uhd", L("4K UHD（3840）"), 3840},
            {"dci4k", L("4K DCI（4096）"), 4096},        {"5k", L("5K（5120）"), 5120},
            {"6k", L("6K（6144）"), 6144},               {"8kuhd", L("8K UHD（7680）"), 7680},
            {"8kdci", L("8K DCI（8192）"), 8192},        {"original", L("元の画素数（切り抜いた範囲）"), 0},
            {"custom", L("サイズを指定"), 0}};
}

QVector<Choice> aspects() {
    return {{"16:9", L("16:9（テレビ・YouTube）"), 0},   {"256:135", L("17:9（DCI 1.90:1）"), 0},
            {"1.85:1", L("1.85:1（ビスタ）"), 0},        {"2:1", "2:1", 0},
            {"64:27", L("21:9（2.37:1）"), 0},           {"2.39:1", L("2.39:1（シネマスコープ）"), 0},
            {"3:2", L("3:2（写真）"), 0},                {"4:3", "4:3", 0},
            {"5:4", "5:4", 0},                           {"1:1", L("1:1（正方形）"), 0},
            {"4:5", L("4:5（縦）"), 0},                  {"9:16", L("9:16（縦・スマートフォン）"), 0},
            {"original", L("写真と同じ"), 0}};
}

QVector<Choice> frameRates() {
    QVector<Choice> out;
    for (const char* f : {"23.976", "24", "25", "29.97", "30", "48", "50", "59.94", "60", "100", "119.88", "120"})
        out << Choice{QString::fromLatin1(f), QString::fromLatin1(f) + QStringLiteral(" fps"), 0};
    return out;
}

QVector<Format> formats() {
    QVector<Format> f = {{"h264", L("MP4（H.264）"), "mp4", true},
                         {"hevc", L("MP4（HEVC / H.265）"), "mp4", true},
                         {"hevcmov", L("MOV（HEVC / H.265）"), "mov", true},
                         {"hevc10", L("MP4（HEVC 10 bit）"), "mp4", true},
                         {"hevc10mov", L("MOV（HEVC 10 bit）"), "mov", true},
                         {"prores422", L("MOV（ProRes 422・10 bit）"), "mov", true},
                         {"prores422hq", L("MOV（ProRes 422 HQ・10 bit）"), "mov", true},
                         {"prores4444", L("MOV（ProRes 4444・12 bit）"), "mov", true},
                         {"tiff16", L("連番 TIFF（16 bit）"), "tif", false},
                         {"png", L("連番 PNG（8 bit）"), "png", false},
                         {"jpeg", L("連番 JPEG"), "jpg", false}};
    return f;
}

Format format(const QString& id) {
    for (const Format& f : formats())
        if (f.id == id) return f;
    return formats().first();
}

std::optional<double> ratio(const QString& aspect) {
    const QStringList parts = aspect.split(QLatin1Char(':'));
    if (parts.size() != 2) return std::nullopt;
    bool a = false, b = false;
    const double x = parts[0].toDouble(&a), y = parts[1].toDouble(&b);
    if (!a || !b || y <= 0) return std::nullopt;
    return x / y;
}

int even(double v) { return std::max(2, int(std::lround(v / 2)) * 2); }

QSize size(const TLOutput& o, QSize photo, QSizeF cropSize) {
    if (o.resolution == QLatin1String("custom"))
        return QSize(even(std::max(16, o.customWidth)), even(std::max(16, o.customHeight)));
    const double r = o.aspect == QLatin1String("original")
                         ? (photo.height() > 0 ? double(photo.width()) / photo.height() : 1.5)
                         : ratio(o.aspect).value_or(16.0 / 9);
    if (o.resolution == QLatin1String("original")) {
        const double w = std::max(16.0, cropSize.width());
        return QSize(even(w), even(w / r));
    }
    int longSide = 3840;
    for (const Choice& c : resolutions())
        if (c.id == o.resolution && c.value > 0) longSide = c.value;
    return r >= 1 ? QSize(even(longSide), even(longSide / r)) : QSize(even(longSide * r), even(longSide));
}

Rate rate(const TLOutput& o) {
    struct R {
        const char* id;
        int scale;
        qint64 duration;
    };
    static const R rates[] = {{"23.976", 24000, 1001}, {"24", 24000, 1000},   {"25", 25000, 1000},
                              {"29.97", 30000, 1001},  {"30", 30000, 1000},   {"48", 48000, 1000},
                              {"50", 50000, 1000},     {"59.94", 60000, 1001}, {"60", 60000, 1000},
                              {"100", 100000, 1000},   {"119.88", 120000, 1001}, {"120", 120000, 1000}};
    R f = rates[4];
    for (const R& r : rates)
        if (o.fps == QLatin1String(r.id)) f = r;
    return Rate{double(f.scale) / double(f.duration), f.scale, f.duration};
}

long bitrate(const TLOutput& o, int w, int h, double fps, double efficiency) {
    if (o.bitrate > 0) return long(o.bitrate * 1000000);
    const double q = std::clamp(o.quality / 100, 0.0, 1.0);
    const double bpp = (0.05 + 0.34 * q * q) * efficiency;
    return std::max(1000000L, long(double(w) * h * fps * bpp));
}
}  // namespace TLVideo

TLTiming::TLTiming(const TLOutput& o, const QVector<TLFrame>& frames) {
    const int n = frames.size();
    const int a = std::min(std::max(0, o.startFrame - 1), std::max(0, n - 1));
    const int b = o.endFrame > 0 ? std::min(n - 1, o.endFrame - 1) : n - 1;
    if (n > 0 && b >= a)
        for (int i = a; i <= b; ++i) photos << i;
    fps = TLVideo::rate(o).fps;
    sampling = o.sampling;
    const int count = photos.size();
    if (o.timing == QLatin1String("duration")) {
        videoFrames = count == 0 ? 0 : std::max(1, int(std::lround(o.duration * fps)));
    } else if (o.timing == QLatin1String("speed")) {
        const double real = double(count) * interval(o, frames, photos);
        videoFrames = count == 0 ? 0 : std::max(1, int(std::lround(real / std::max(0.001, o.speed) * fps)));
    } else {
        videoFrames = count * std::max(1, o.hold);
    }
}

double TLTiming::interval(const TLOutput& o, const QVector<TLFrame>& frames, const QVector<int>& photos) {
    if (o.interval > 0) return o.interval;
    QVector<double> d;
    for (int k = 1; k < photos.size(); ++k) {
        const double t0 = frames[photos[k - 1]].time, t1 = frames[photos[k]].time;
        if (t0 > 0 && t1 > 0 && t1 - t0 > 0) d << t1 - t0;
    }
    if (d.isEmpty()) return 1;
    std::sort(d.begin(), d.end());
    return d[d.size() / 2];
}

TLTiming::Source TLTiming::source(int v) const {
    const int count = photos.size();
    if (count == 0 || videoFrames <= 0) return {};
    const double p = double(v) * count / videoFrames;
    const int i = std::min(count - 1, int(std::floor(p)));
    // slowed down (several video frames per photo): cross-fade to the next photo
    if (sampling == QLatin1String("blend") && videoFrames > count && i + 1 < count) {
        const double t = p - i;
        if (t > 1e-6) return {photos[i], photos[i + 1], t};
    }
    return {photos[i], photos[i], 0};
}
