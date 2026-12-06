#include "CoreBridge.h"

#include <QDir>
#include <QUrl>
#include <QFileInfo>
#include <QPointer>
#include <QSettings>
#include <QtConcurrent/QtConcurrent>
#include <cmath>

#include "I18n.h"

namespace {

QString cstr(const char* s) { return s ? QString::fromUtf8(s) : QString(); }

QString cfaName(int cfa) {
    switch (cfa) {
    case AS_CFA_RGGB: return QStringLiteral("RGGB");
    case AS_CFA_BGGR: return QStringLiteral("BGGR");
    case AS_CFA_GRBG: return QStringLiteral("GRBG");
    case AS_CFA_GBRG: return QStringLiteral("GBRG");
    default: return QString();
    }
}

}  // namespace

const FrameRoleInfo kFrameRoles[5] = {
    {AS_ROLE_LIGHT, "lights", "ライト"},
    {AS_ROLE_DARK, "darks", "ダーク"},
    {AS_ROLE_FLAT, "flats", "フラット"},
    {AS_ROLE_BIAS, "bias", "バイアス"},
    {AS_ROLE_DARKFLAT, "darkflats", "ダークフラット"},
};

CoreImage wrapImage(ASImage* image) {
    return image ? CoreImage(image, [](ASImage* p) { as_image_free(p); }) : CoreImage();
}

CoreImage loadImage(const QString& path, QString* error) {
    char err[1024] = {0};
    ASImage* img = as_image_load(path.toUtf8().constData(), err, sizeof err);
    if (!img && error) *error = QString::fromUtf8(err);
    return wrapImage(img);
}

QStringList expandImageFiles(const QVariantList& urls) {
    const QStringList exts = Catalog::instance().supportedExtensions();
    QStringList out;
    for (const QVariant& v : urls) {
        const QString path = v.canConvert<QUrl>() && v.toUrl().isLocalFile() ? v.toUrl().toLocalFile() : v.toString();
        const QFileInfo fi(path);
        if (fi.isDir()) {
            for (const QFileInfo& f : QDir(path).entryInfoList(QDir::Files, QDir::Name))
                if (exts.contains(f.suffix().toLower())) out << QDir::toNativeSeparators(f.absoluteFilePath());
        } else if (fi.isFile() && exts.contains(fi.suffix().toLower())) {
            out << QDir::toNativeSeparators(fi.absoluteFilePath());
        }
    }
    return out;
}

QString imageSummary(const ASImageInfo& i) {
    QStringList parts;
    parts << QStringLiteral("%1×%2").arg(i.width).arg(i.height);
    parts << (i.channels == 3 ? QStringLiteral("RGB") : (i.cfa == AS_CFA_NONE ? QStringLiteral("Mono") : cfaName(i.cfa)));
    if (i.format[0]) parts << QString::fromUtf8(i.format);
    if (i.camera[0]) parts << QString::fromUtf8(i.camera);
    if (i.exposure > 0) parts << QString::asprintf("%.3gs", i.exposure);
    if (i.iso > 0) parts << QStringLiteral("ISO%1").arg(int(i.iso));
    if (std::isfinite(i.gain)) parts << QStringLiteral("Gain %1").arg(i.gain);
    if (std::isfinite(i.temperature)) parts << QString::asprintf("%.1f℃", i.temperature);
    if (i.stackCount > 1) parts << L("%@枚スタック", i.stackCount);
    return parts.join(QStringLiteral("  "));
}

QString statisticsText(const ASImage* image) {
    ASStats s{};
    if (!image || as_image_stats(image, &s) != 1) return QString();
    const char* names1[] = {"L"};
    const char* names3[] = {"R", "G", "B"};
    QStringList lines;
    const QString fmt = L("%@ 中央値 %.1f  σ %.1f  最大 %.0f");
    for (int g = 0; g < s.groups && g < 3; ++g) {
        QString line = fmt;
        line.replace(QStringLiteral("%@"), QString::fromLatin1(s.groups == 1 ? names1[0] : names3[g]));
        line = QString::asprintf(line.toUtf8().constData(), s.median[g] * 65535, 1.4826 * s.mad[g] * 65535,
                                 s.max[g] * 65535);
        lines << line;
    }
    return lines.join(QLatin1Char('\n')) + L("  (ADU換算)");
}

QString pixelText(const ASImage* image, int x, int y) {
    if (!image) return QString();
    ASImageInfo i{};
    as_image_get_info(image, &i);
    if (x < 0 || y < 0 || x >= i.width || y >= i.height) return QString();
    const QString pos = QStringLiteral("x %1  y %2").arg(x).arg(y);
    auto v = [](float f) { return std::isnan(f) ? QStringLiteral("—") : QString::asprintf("%.4f", f); };
    if (i.channels >= 3)
        return pos + QStringLiteral("   R %1  G %2  B %3")
                         .arg(v(as_image_pixel(image, x, y, 0)), v(as_image_pixel(image, x, y, 1)),
                              v(as_image_pixel(image, x, y, 2)));
    if (i.cfa != AS_CFA_NONE) {
        const QString pattern = cfaName(i.cfa);
        const QString color = pattern.mid((y & 1) * 2 + (x & 1), 1);
        return pos + L("   %@ %@  (ベイヤー)", color, v(as_image_pixel(image, x, y, 0)));
    }
    return pos + QStringLiteral("   ") + v(as_image_pixel(image, x, y, 0));
}

// ---------------------------------------------------------------- ImageHandle

ImageHandle::ImageHandle(CoreImage image, int colorMode, int stretchMode, int overviewMax, QObject* parent)
    : QObject(parent), image_(std::move(image)), colorMode_(colorMode) {
    if (!image_) return;
    ASImageInfo info{};
    as_image_get_info(image_.get(), &info);
    width_ = info.width;
    height_ = info.height;
    as_image_display_stretch(image_.get(), colorMode_, stretchMode, &stretch_);
    makeOverview(overviewMax);
}

ImageHandle::ImageHandle(CoreImage image, int colorMode, const ASDisplayStretch& stretch, int overviewMax,
                         QObject* parent)
    : QObject(parent), image_(std::move(image)), colorMode_(colorMode), stretch_(stretch) {
    if (!image_) return;
    ASImageInfo info{};
    as_image_get_info(image_.get(), &info);
    width_ = info.width;
    height_ = info.height;
    makeOverview(overviewMax);
}

void ImageHandle::makeOverview(int overviewMax) {
    const double k = std::min(1.0, double(overviewMax) / std::max(1, std::max(width_, height_)));
    overview_ = renderRegion(0, 0, width_, height_, std::max(1, int(std::lround(width_ * k))),
                             std::max(1, int(std::lround(height_ * k))));
}

QImage ImageHandle::renderRegion(double x, double y, double w, double h, int outW, int outH) const {
    return renderRegion(image_, colorMode_, stretch_, x, y, w, h, outW, outH);
}

QImage ImageHandle::renderRegion(const CoreImage& image, int colorMode, const ASDisplayStretch& stretch, double x,
                                 double y, double w, double h, int outW, int outH) {
    if (!image || outW <= 0 || outH <= 0) return QImage();
    QImage out(outW, outH, QImage::Format_RGBA8888);
    if (as_image_render_region(image.get(), colorMode, &stretch, x, y, w, h, outW, outH, out.bits()) != 1)
        return QImage();
    return out;
}

// ---------------------------------------------------------------- Catalog

Catalog& Catalog::instance() {
    static Catalog* c = new Catalog();
    return *c;
}

Catalog::Catalog() {
    gpuSetting_ = QSettings().value(QStringLiteral("gpuEnabled"), true).toBool();
    as_gpu_set_enabled(gpuSetting_ ? 1 : 0);
    const int n = as_component_count();
    for (int i = 0; i < n; ++i) {
        const char* idp = as_component_id(i);
        if (!idp) continue;
        QVariantList params;
        const int pc = as_component_param_count(idp);
        for (int k = 0; k < pc; ++k) {
            ASParamSpec s{};
            if (as_component_param(idp, k, &s) != 1) continue;
            QVariantList options;
            for (int o = 0; o < s.optionCount; ++o) {
                const char* label = nullptr;
                const char* value = as_component_param_option(idp, k, o, &label);
                options << QVariantMap{{"value", cstr(value)}, {"label", cstr(label)}};
            }
            params << QVariantMap{{"key", cstr(s.key)},
                                  {"label", cstr(s.label)},
                                  {"description", cstr(s.description)},
                                  {"type", s.type},
                                  {"defaultValue", cstr(s.defaultValue)},
                                  {"min", s.minValue},
                                  {"max", s.maxValue},
                                  {"bounded", s.maxValue > s.minValue},
                                  {"options", options}};
        }
        const QString category = cstr(as_component_category(idp));
        index_.insert(cstr(idp), components_.size());
        components_ << QVariantMap{{"id", cstr(idp)},
                                   {"name", cstr(as_component_name(idp))},
                                   {"category", category},
                                   {"categoryTitle", categoryTitle(category)},
                                   {"description", cstr(as_component_description(idp))},
                                   {"transform", as_component_kind(idp) == AS_KIND_TRANSFORM},
                                   {"maskOperation", as_component_is_mask_operation(idp) == 1},
                                   {"geometry", as_component_changes_geometry(idp) == 1},
                                   {"acceptsBayer", as_component_accepts_bayer(idp) == 1},
                                   {"params", params}};
    }
}

void Catalog::setGpuEnabled(bool on) {
    if (on == gpuSetting_) return;
    gpuSetting_ = on;
    QSettings().setValue(QStringLiteral("gpuEnabled"), on);
    as_gpu_set_enabled(on ? 1 : 0);
    emit gpuChanged();
    refreshGpu();
}

void Catalog::refreshGpu() {
    if (gpuStatus_.isEmpty()) {
        gpuStatus_ = L("GPU を確認しています…");
        emit gpuChanged();
    }
    // the first call runs the GPU self test (a second or two)
    (void)QtConcurrent::run([this]() {
        char* p = as_gpu_status();
        const QString status = cstr(p);
        as_string_free(p);
        const bool inUse = as_gpu_enabled() == 1;
        QMetaObject::invokeMethod(
            this,
            [this, status, inUse]() {
                gpuStatus_ = status;
                gpuInUse_ = inUse;
                emit gpuChanged();
            },
            Qt::QueuedConnection);
    });
}

QString Catalog::version() const { return cstr(as_version()); }
bool Catalog::rawSupport() const { return as_has_raw_support() != 0; }
int Catalog::physicalMemoryMB() const { return as_physical_memory_mb(); }
int Catalog::autoMemoryMB() const { return as_auto_memory_budget_mb(); }

QStringList Catalog::supportedExtensions() const {
    return cstr(as_supported_extensions()).split(QLatin1Char(','), Qt::SkipEmptyParts);
}

QVariantList Catalog::groups() const {
    QVariantList out;
    QHash<QString, int> at;
    for (const QVariant& v : components_) {
        const QVariantMap c = v.toMap();
        const QString cat = c.value("category").toString();
        if (!at.contains(cat)) {
            at.insert(cat, out.size());
            out << QVariantMap{{"category", cat}, {"title", categoryTitle(cat)}, {"items", QVariantList()}};
        }
        QVariantMap g = out[at.value(cat)].toMap();
        QVariantList items = g.value("items").toList();
        items << QVariantMap{{"id", c.value("id")},
                             {"name", c.value("name")},
                             {"description", c.value("description")},
                             {"transform", c.value("transform")}};
        g.insert("items", items);
        out[at.value(cat)] = g;
    }
    return out;
}

QVariantMap Catalog::component(const QString& id) const {
    const auto it = index_.constFind(id);
    return it == index_.constEnd() ? QVariantMap() : components_[it.value()].toMap();
}

QString Catalog::name(const QString& id) const {
    const QVariantMap c = component(id);
    return c.isEmpty() ? id : c.value("name").toString();
}

QString Catalog::categoryTitle(const QString& category) const {
    const QString t = coreText(category);
    return t != category ? t : I18n::instance().t(category);
}
