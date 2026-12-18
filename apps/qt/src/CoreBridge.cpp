#include "CoreBridge.h"

#include <QJsonDocument>
#include <QJsonObject>

#include "Icon.h"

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

ImageHandle::ImageHandle(CoreImage image, int colorMode, const ASDisplayStretch& stretch,
                         std::shared_ptr<const ToneTable> table, int overviewMax, QObject* parent)
    : QObject(parent), image_(std::move(image)), table_(std::move(table)), colorMode_(colorMode), stretch_(stretch) {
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
    QImage out = renderRegion(image_, colorMode_, stretch_, x, y, w, h, outW, outH);
    if (table_ && !out.isNull()) {
        const ToneTable& t = *table_;
        for (int yy = 0; yy < out.height(); ++yy) {
            uint8_t* p = out.scanLine(yy);
            for (int xx = 0; xx < out.width(); ++xx, p += 4) {
                p[0] = t[p[0]];
                p[1] = t[256 + p[1]];
                p[2] = t[512 + p[2]];
            }
        }
    }
    return out;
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
    // レイヤー (the macOS app's ComponentCatalog.layer): the blend mode and opacity of イメージブレンド
    QVariantMap mode{{"key", "mode"}, {"label", L("描画モード")}, {"description", QString()}, {"type", AS_PARAM_ENUM},
                     {"defaultValue", "normal"}, {"min", 0}, {"max", 0}, {"bounded", false},
                     {"options", QVariantList{QVariantMap{{"value", "normal"}, {"label", L("通常")}}}}};
    QVariantMap opacity{{"key", "opacity"}, {"label", L("不透明度 (%)")}, {"description", QString()}, {"type", AS_PARAM_FLOAT},
                        {"defaultValue", "100"}, {"min", 0.0}, {"max", 100.0}, {"bounded", true}, {"options", QVariantList()}};
    if (index_.contains(QStringLiteral("blend.image")))
        for (const QVariant& v : components_[index_.value(QStringLiteral("blend.image"))].toMap().value("params").toList()) {
            const QVariantMap spec = v.toMap();
            if (spec.value("key") == QLatin1String("mode")) mode = spec;
            if (spec.value("key") == QLatin1String("opacity")) opacity = spec;
        }
    auto spec = [](const char* key, const QString& label, const QString& description, int type, const char* value,
                   QVariantList options = {}) {
        return QVariantMap{{"key", key},         {"label", label}, {"description", description}, {"type", type},
                           {"defaultValue", value}, {"min", 0},     {"max", 0},                  {"bounded", false},
                           {"options", options}};
    };
    layer_ = QVariantMap{
        {"id", "layer.group"},
        {"name", L("レイヤー")},
        {"category", "レイヤー"},
        {"categoryTitle", L("レイヤー")},
        {"description", L("下の画像に、このレイヤーの画像（中に入れた処理を適用したもの）を描画モードと不透明度で重ねます。") +
                            L("比較（明）で星や流星を重ね、比較（暗）で明るいものを除き、スクリーンでやわらかく明るく重ねます。") +
                            L("レイヤーマスクで重ねる範囲（空だけ・地上だけ・星だけ …）を限定できます。")},
        {"transform", true},
        {"maskOperation", false},
        {"geometry", false},
        {"acceptsBayer", true},
        {"params", QVariantList{
                       spec("name", L("名前"), L("履歴に表示する名前"), AS_PARAM_STRING, ""),
                       spec("source", L("レイヤーの画像"), L("下の画像の複製か、ほかの画像ファイル"), AS_PARAM_ENUM, "this",
                            {QVariantMap{{"value", "this"}, {"label", L("下の画像を複製")}},
                             QVariantMap{{"value", "file"}, {"label", L("画像ファイル")}}}),
                       spec("path", L("画像ファイル"), L("重ねる画像（FITS・TIFF・カメラRAW・DNG）。大きさが違うときは合わせて重ねます"),
                            AS_PARAM_FILE, ""),
                       mode, opacity}}};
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

QVariantList Catalog::workspaceGroups() const {
    QVariantList list;
    const QString basic = QStringLiteral("基本補正"), lens = QStringLiteral("レンズ補正");  // i18n: key
    const QString masks = QStringLiteral("マスク"), geometry = QStringLiteral("変形");      // i18n: key
    auto item = [this](const QString& id) {
        const QVariantMap c = component(id);
        return QVariantMap{{"id", id}, {"name", c.value("name")}, {"description", c.value("description")},
                           {"icon", Icon::componentIcon(id)}};
    };
    for (const QVariant& gv : groups()) {
        QVariantMap g = gv.toMap();
        const QString cat = g.value("category").toString();
        if (cat == masks || cat == geometry) continue;
        QVariantList items;
        for (const QVariant& iv : g.value("items").toList()) {
            const QVariantMap c = iv.toMap();
            const QString id = c.value("id").toString();
            if (!c.value("transform").toBool() || id.startsWith(QLatin1String("calib."))) continue;
            items << item(id);
        }
        if (cat == basic && index_.contains(QStringLiteral("tone.curves"))) {
            // 露出・コントラスト → ハイライト・シャドウ → カーブ
            int at = int(items.size());
            for (int k = 0; k < items.size(); ++k)
                if (items[k].toMap().value("id").toString() == QLatin1String("adjust.tone")) at = k + 1;
            items.insert(at, item(QStringLiteral("tone.curves")));
        }
        if (items.isEmpty()) continue;
        g.insert("items", items);
        g.insert("icon", Icon::categoryIcon(cat));
        g.insert("tintId", items.first().toMap().value("id"));
        list << g;
    }
    QVariantList head, rest;
    for (const QString& c : {basic, lens})
        for (const QVariant& g : list)
            if (g.toMap().value("category").toString() == c) head << g;
    for (const QVariant& g : list) {
        const QString c = g.toMap().value("category").toString();
        if (c != basic && c != lens) rest << g;
    }
    return head + rest;
}

QVariantList Catalog::composites() const {
    QVariantList out;
    for (const QVariant& v : components_) {
        const QVariantMap c = v.toMap();
        if (c.value("id").toString().startsWith(QLatin1String("compose.")))
            out << QVariantMap{{"id", c.value("id")}, {"name", c.value("name")}, {"description", c.value("description")}};
    }
    return out;
}

QString Catalog::componentIcon(const QString& id) const { return Icon::componentIcon(id); }

QString Catalog::categoryIcon(const QString& category) const { return Icon::categoryIcon(category); }

QVariantList Catalog::transferCurve(const QString& id, const QVariantMap& params, int channel, int n) const {
    QJsonObject o;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) o.insert(it.key(), it.value().toString());
    const QByteArray js = QJsonDocument(o).toJson(QJsonDocument::Compact);
    std::vector<float> c(size_t(std::max(2, n)));
    QVariantList out;
    if (as_component_transfer_curve(id.toUtf8().constData(), js.constData(), nullptr, channel, int(c.size()), c.data()) == 1)
        for (float v : c) out << double(v);
    return out;
}

QVariantMap Catalog::component(const QString& id) const {
    if (id == QLatin1String("layer.group")) return layer_;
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
