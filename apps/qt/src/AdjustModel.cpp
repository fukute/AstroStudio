#include "AdjustModel.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>
#include <functional>

#include "FileAccess.h"
#include "I18n.h"
#include "Icon.h"

namespace {

constexpr int kPreviewSize = 1600;  // the same as the macOS app
constexpr int kBins = 256;

QMutex gPreviewLock, gFullLock;  // one computation of each kind at a time (the chains are reused)

size_t bytesOf(const CoreImage& img) {
    if (!img) return 0;
    ASImageInfo i{};
    as_image_get_info(img.get(), &i);
    return size_t(i.width) * size_t(i.height) * size_t(std::max(1, i.channels)) * sizeof(float);
}

QString lastMessages() {
    char* p = as_component_last_messages();
    const QString s = p ? QString::fromUtf8(p).trimmed() : QString();
    as_string_free(p);
    return s;
}

bool isCfa(const CoreImage& img) {
    if (!img) return false;
    ASImageInfo i{};
    as_image_get_info(img.get(), &i);
    return i.channels == 1 && i.cfa != AS_CFA_NONE;
}

QSize sizeOf(const CoreImage& img) {
    ASImageInfo i{};
    if (img) as_image_get_info(img.get(), &i);
    return QSize(i.width, i.height);
}

bool isMaskOp(const QString& id) { return as_component_is_mask_operation(id.toUtf8().constData()) == 1; }
bool isGeometry(const QString& id) { return as_component_changes_geometry(id.toUtf8().constData()) == 1; }
bool isLayer(const QString& id) { return id == QLatin1String("layer.group"); }

QString newUid() { return QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper(); }

QString fmt(double v) {
    QString t = QString::number(v, 'f', 4);
    while (t.contains(QLatin1Char('.')) && (t.endsWith(QLatin1Char('0')) || t.endsWith(QLatin1Char('.')))) t.chop(1);
    return t == QLatin1String("-0") ? QStringLiteral("0") : t;
}

// a histogram of 4 channels (R, G, B, luminance), each scaled to its peak (the end bins left out)
QVariantList histogramOf(const CoreImage& img) {
    QVariantList out;
    if (!img) return out;
    std::vector<uint32_t> h(size_t(4) * kBins, 0);
    if (as_image_histogram4(img.get(), kBins, h.data()) <= 0) return out;  // 3: colour, 1: mono
    for (int c = 0; c < 4; ++c) {
        uint32_t peak = 1;
        for (int k = 1; k < kBins - 1; ++k) peak = std::max(peak, h[size_t(c) * kBins + k]);
        QVariantList ch;
        ch.reserve(kBins);
        for (int k = 0; k < kBins; ++k) ch << std::min(1.0, double(h[size_t(c) * kBins + k]) / peak);
        out << QVariant(ch);
    }
    return out;
}

// display mapping of an image ("自動": linear images stretched, stretched ones as they are)
ASDisplayStretch stretchFor(const CoreImage& img, const QString& display) {
    ASDisplayStretch st{};
    const int mode = display == QLatin1String("asIs")      ? AS_STRETCH_LINEAR
                     : display == QLatin1String("stretch") ? AS_STRETCH_AUTO_LINKED
                                                           : AS_STRETCH_AUTOMATIC;
    as_image_display_stretch(img.get(), AS_PREVIEW_COLOR, mode, &st);
    return st;
}

// the processed image: the same mapping as its input, so the change is seen (stretched results as they are)
ASDisplayStretch outputStretch(const CoreImage& out, const ASDisplayStretch& input, const QString& display) {
    if (display == QLatin1String("asIs") ||
        (display == QLatin1String("automatic") && as_image_is_display_referred(out.get()) == 1)) {
        ASDisplayStretch st{};
        as_image_display_stretch(out.get(), AS_PREVIEW_COLOR, AS_STRETCH_LINEAR, &st);
        return st;
    }
    return input;
}

QJsonObject itemToJson(const AdjustModel::Item& it) {
    QJsonObject params;
    for (auto p = it.params.constBegin(); p != it.params.constEnd(); ++p) params.insert(p.key(), p.value());
    QJsonArray children;
    for (const auto& c : it.children) children.append(itemToJson(c));
    // the keys of HistoryItem of the macOS app ("component"), so both apps read the files
    QJsonObject o{{"id", it.uid}, {"component", it.componentId}, {"title", it.title}, {"params", params}, {"enabled", it.enabled}};
    if (!children.isEmpty()) o.insert("children", children);
    return o;
}

AdjustModel::Item itemFromJson(const QJsonObject& o) {
    AdjustModel::Item it;
    it.uid = o.value("id").toString();
    if (QUuid(it.uid).isNull()) it.uid = newUid();
    it.componentId = o.value("component").toString();
    if (it.componentId.isEmpty()) it.componentId = o.value("componentId").toString();  // (files of earlier Qt versions)
    it.title = o.value("title").toString();
    const QJsonObject params = o.value("params").toObject();
    for (auto p = params.constBegin(); p != params.constEnd(); ++p) it.params.insert(p.key(), p.value().toString());
    it.enabled = o.value("enabled").toBool(true);
    it.failed = false;
    for (const QJsonValue& c : o.value("children").toArray()) it.children.push_back(itemFromJson(c.toObject()));
    return it;
}

std::vector<AdjustModel::Item> withNewIds(std::vector<AdjustModel::Item> list) {
    for (auto& it : list) {
        it.uid = newUid();
        it.children = withNewIds(it.children);
    }
    return list;
}

QString libraryPath() {
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(dir).filePath(QStringLiteral("ProcessLibrary.json"));
}

// seconds since 2001-01-01 (the dates of Swift's JSONEncoder, so the macOS app reads the library)
double referenceSeconds() {
    return double(QDateTime::currentMSecsSinceEpoch()) / 1000.0 - 978307200.0;
}

// 効果: the same sets as the macOS app (EffectPresets)
struct Effect {
    const char* name;
    const char* icon;
    const char* note;
    std::vector<std::pair<QString, QHash<QString, QString>>> items;
};

const std::vector<Effect>& effectList() {
    static const std::vector<Effect> list = {
        {"ビビッド", "sun", "鮮やかでくっきり",
         {{"adjust.vibrance", {{"vibrance", "40"}, {"saturation", "10"}}},
          {"adjust.exposure", {{"contrast", "15"}}},
          {"adjust.clarity", {{"amount", "15"}}}}},
        {"暖かい", "flame", "夕方の光のような暖色",
         {{"adjust.white_balance", {{"temperature", "7800"}, {"tint", "6"}}}, {"adjust.vibrance", {{"vibrance", "10"}}}}},
        {"クール", "snowflake", "青みのある涼しい色",
         {{"adjust.white_balance", {{"temperature", "5300"}, {"tint", "-4"}}}, {"adjust.vibrance", {{"vibrance", "5"}}}}},
        {"高コントラスト", "halfLeft", "メリハリを強く",
         {{"adjust.exposure", {{"contrast", "40"}}},
          {"adjust.tone", {{"whites", "15"}, {"blacks", "-15"}}},
          {"adjust.clarity", {{"amount", "20"}}}}},
        {"ソフト", "cloud", "やわらかく明るい",
         {{"adjust.clarity", {{"amount", "-30"}}},
          {"adjust.exposure", {{"contrast", "-15"}}},
          {"adjust.tone", {{"highlights", "-20"}, {"shadows", "15"}}}}},
        {"モノクロ", "halfRight", "白黒（コントラスト強め）",
         {{"adjust.vibrance", {{"saturation", "-100"}}}, {"adjust.exposure", {{"contrast", "20"}}}}},
        {"セピア", "photo", "古い写真のような色",
         {{"adjust.vibrance", {{"saturation", "-100"}}},
          {"adjust.white_balance", {{"temperature", "11000"}, {"tint", "8"}}},
          {"adjust.exposure", {{"contrast", "10"}}}}},
        {"フェード（フィルム調）", "film", "黒を浮かせた落ち着いた色",
         {{"tone.curves", {{"curve", "0,0.08;0.5,0.5;1,0.94"}}}, {"adjust.vibrance", {{"saturation", "-20"}}}}},
        {"霞をとる（風景）", "mountain", "霞・光害の白っぽさを除いてくっきり",
         {{"adjust.dehaze", {{"amount", "40"}}},
          {"adjust.clarity", {{"amount", "15"}}},
          {"adjust.vibrance", {{"vibrance", "15"}}}}},
        {"星空くっきり", "sparkles", "天の川・星景向け",
         {{"adjust.dehaze", {{"amount", "20"}}},
          {"adjust.clarity", {{"amount", "25"}}},
          {"adjust.exposure", {{"contrast", "10"}}},
          {"adjust.tone", {{"blacks", "-10"}}},
          {"adjust.vibrance", {{"vibrance", "20"}}}}},
        {"夕景・朝焼け", "sunset", "空の色を豊かに",
         {{"adjust.white_balance", {{"temperature", "8500"}, {"tint", "10"}}},
          {"adjust.vibrance", {{"vibrance", "30"}}},
          {"adjust.tone", {{"highlights", "-20"}}}}},
        {"周辺減光（ビネット）", "circleDashed", "四隅を暗くして中央に視線を集める",
         {{"adjust.lens", {{"vignetting", "-40"}, {"midpoint", "40"}}}}},
    };
    return list;
}

// masks offered in the workspace (MaskKind of the macOS app)
struct MaskKindDef {
    const char* id;
    const char* name;
    const char* icon;
    const char* componentId;
    QHash<QString, QString> params;
    const char* help;
};

const std::vector<MaskKindDef>& maskKindList() {
    static const std::vector<MaskKindDef> list = {
        {"ellipse", "円形・楕円", "circleDashed", "mask.shape", {{"shape", "ellipse"}, {"feather", "30"}},
         "円・楕円の内側（境界をぼかせます）"},
        {"radial", "円形グラデーション", "circleCircle", "mask.shape",
         {{"shape", "ellipse"}, {"feather", "100"}, {"rx", "0.3"}, {"ry", "0.3"}}, "中心から外側へなめらかに弱くなる"},
        {"rect", "矩形", "rectDashed", "mask.shape", {{"shape", "rect"}, {"feather", "10"}}, "四角形の内側"},
        {"linear", "線形グラデーション", "squareTopHalf", "mask.shape", {{"shape", "linear"}},
         "始点から終点へなめらかに弱くなる（空・地上など）"},
        {"brush", "ブラシ（塗る）", "brush", "mask.shape", {{"shape", "brush"}}, "マウスで塗った部分（Alt で消す）"},
        {"stars", "星マスク", "sparkles", "mask.create", {{"type", "stars"}}, "検出した星（反転で星以外）"},
        {"range", "明るさの範囲", "halfLeft", "mask.create", {{"type", "range"}}, "指定した明るさの部分"},
    };
    return list;
}

// the name of a mask entry ("線形グラデーション")
QString maskName(const QString& componentId, const QHash<QString, QString>& p) {
    if (componentId == QLatin1String("mask.create"))
        return p.value("type") == QLatin1String("range") ? L("明るさの範囲") : L("星マスク");
    const QString shape = p.value("shape", QStringLiteral("ellipse"));
    if (shape == QLatin1String("rect")) return L("矩形");
    if (shape == QLatin1String("linear")) return L("線形グラデーション");
    if (shape == QLatin1String("brush")) return L("ブラシ");
    return p.value("feather").toDouble() >= 90 ? L("円形グラデーション") : L("楕円");
}

QString maskIcon(const QString& componentId, const QHash<QString, QString>& p) {
    if (componentId == QLatin1String("mask.create"))
        return p.value("type") == QLatin1String("range") ? QStringLiteral("halfLeft") : QStringLiteral("sparkles");
    const QString shape = p.value("shape", QStringLiteral("ellipse"));
    if (shape == QLatin1String("rect")) return QStringLiteral("rectDashed");
    if (shape == QLatin1String("linear")) return QStringLiteral("squareTopHalf");
    if (shape == QLatin1String("brush")) return QStringLiteral("brush");
    return p.value("feather").toDouble() >= 90 ? QStringLiteral("circleCircle") : QStringLiteral("circleDashed");
}

// the entry of a layer's image in the AstroStudio file (the macOS app: WorkspaceModel.layerEntryName)
QString layerEntryName(const QString& uid) { return QStringLiteral("layers/") + uid.toUpper() + QStringLiteral(".fits"); }

bool isLayerMaskKey(const QString& key) {
    return key == QLatin1String("mask") || key == QLatin1String("maskOn") || key.startsWith(QLatin1String("m."));
}

}  // namespace

// ================================================================ layers

// The images of the layers from image files (LayerImageStore of the macOS app): a layer keeps the image it
// was given (read once from its file, or from the AstroStudio file it was saved in), so the document stays the
// same when the file is moved or changed; a few files are kept for a layer whose file is being chosen, and
// downscaled copies for the preview. Thread-safe (the computations read, the main thread changes the layers).
struct AdjustModel::LayerStore {
    QMutex m;
    QHash<QString, CoreImage> byLayer, byPath, previews;
    QStringList pathOrder, previewOrder;

    // the image of a layer: the one it already has, otherwise read from `path` (and kept for it; uid "":
    // the preview of a new layer)
    CoreImage image(const QString& uid, const QString& path, QString* error) {
        {
            QMutexLocker l(&m);
            const auto it = byLayer.constFind(uid);
            if (!uid.isEmpty() && it != byLayer.constEnd()) return it.value();
        }
        CoreImage img = file(path, error);
        if (img && !uid.isEmpty()) {
            QMutexLocker l(&m);
            if (!byLayer.contains(uid)) byLayer.insert(uid, img);
        }
        return img;
    }
    // what a layer has (none: not read yet)
    CoreImage current(const QString& uid) {
        QMutexLocker l(&m);
        return byLayer.value(uid);
    }
    // the file of the layer changed (or the layer was deleted)
    void forget(const QString& uid) {
        QMutexLocker l(&m);
        byLayer.remove(uid);
    }
    // another document: its layers (images stored in the AstroStudio file)
    void reset(const QHash<QString, CoreImage>& layers) {
        QMutexLocker l(&m);
        byLayer = layers;
        previews.clear();
        previewOrder.clear();
    }
    // a downscaled image for the preview, kept under `key`
    CoreImage preview(const QString& key, const std::function<CoreImage()>& make) {
        {
            QMutexLocker l(&m);
            const auto it = previews.constFind(key);
            if (it != previews.constEnd()) return it.value();
        }
        CoreImage p = make();
        if (!p) return p;
        QMutexLocker l(&m);
        previews.insert(key, p);
        previewOrder.removeAll(key);
        previewOrder.append(key);
        while (previewOrder.size() > 4) previews.remove(previewOrder.takeFirst());
        return p;
    }

private:
    CoreImage file(const QString& path, QString* error) {
        if (path.isEmpty()) {
            *error = L("重ねる画像ファイルを指定してください");
            return {};
        }
        {
            QMutexLocker l(&m);
            const auto it = byPath.constFind(path);
            if (it != byPath.constEnd()) {
                pathOrder.removeAll(path);
                pathOrder.append(path);
                return it.value();
            }
        }
        CoreImage img = loadImage(path, error);
        if (!img) return img;
        QMutexLocker l(&m);
        byPath.insert(path, img);
        pathOrder.removeAll(path);
        pathOrder.append(path);
        while (pathOrder.size() > 3) byPath.remove(pathOrder.takeFirst());  // the layers keep their own
        return img;
    }
};

// The image of a layer: a copy of the image below, or its file (the crop / rotate entries before the layer are
// applied to a file of the original's size, so it stays in register). In the preview chain the file is
// downscaled as the original was.
CoreImage AdjustModel::layerSource(const Step& s, const CoreImage& below, const RunContext& ctx, QString* error) {
    if (s.params.value("source") != QLatin1String("file")) return below;
    const QString path = s.params.value("path");
    const CoreImage full = ctx.layers->image(s.uid, path, error);
    if (!full) return full;
    const QSize fs = sizeOf(full);
    const bool registered = fs == ctx.original;
    CoreImage img = full;
    if (ctx.source != ctx.original && ctx.original.width() > 0) {
        const double scale = double(ctx.source.width()) / ctx.original.width();
        const int side = registered ? std::max(ctx.source.width(), ctx.source.height())
                                    : std::max(1, int(std::lround(std::max(fs.width(), fs.height()) * scale)));
        const QString key = s.uid + QLatin1Char('|') + path + QLatin1Char('|') + QString::number(side);
        const CoreImage small = ctx.layers->preview(key, [&]() { return wrapImage(as_image_preview(full.get(), side)); });
        if (small) img = small;
    }
    if (registered)
        for (const Step& g : s.geometry) {
            char err[512] = {0};
            const CoreImage out = wrapImage(as_component_apply_masked(g.id.toUtf8().constData(), json(g.params).toUtf8().constData(),
                                                                      img.get(), nullptr, err, sizeof err));
            if (out) img = out;
        }
    return img;
}

// the mask of a layer (its "mask" process and "m." settings) made from `image` (none: no mask, or switched off)
CoreImage AdjustModel::layerMaskOf(const QHash<QString, QString>& layer, const CoreImage& image, QString* error) {
    const QString id = layer.value("mask");
    if (id.isEmpty() || layer.value("maskOn") == QLatin1String("false") || !image) return {};
    QHash<QString, QString> p;
    for (auto it = layer.constBegin(); it != layer.constEnd(); ++it)
        if (it.key().startsWith(QLatin1String("m."))) p.insert(it.key().mid(2), it.value());
    char err[512] = {0};
    CoreImage m = wrapImage(as_component_make_mask(id.toUtf8().constData(), json(p).toUtf8().constData(), image.get(), err, sizeof err));
    if (!m && err[0]) *error = QString::fromUtf8(err);
    return m;
}

// the layer's image onto the image below (blend mode, opacity; only inside its mask)
CoreImage AdjustModel::blendLayer(const CoreImage& below, const CoreImage& above, const QHash<QString, QString>& layer,
                                  const CoreImage& mask, QString* error) {
    const double opacity = std::clamp(layer.value("opacity", QStringLiteral("100")).toDouble() / 100.0, 0.0, 1.0);
    char err[512] = {0};
    CoreImage out = wrapImage(as_image_blend_masked(below.get(), above.get(), layer.value("mode", QStringLiteral("normal")).toUtf8().constData(),
                                                    opacity, mask.get(), err, sizeof err));
    if (!out) *error = QString::fromUtf8(err);
    return out;
}

// ================================================================ the model

AdjustModel::AdjustModel(QObject* parent) : QObject(parent) {
    layers_ = std::make_shared<LayerStore>();
    previewChain_ = std::make_shared<Chain>();
    fullChain_ = std::make_shared<Chain>();
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(40);  // settles a burst of changes (slider, typing) into one computation
    connect(timer_, &QTimer::timeout, this, &AdjustModel::compute);
    QSettings s;
    cameraColors_ = s.value(QStringLiteral("cameraWBDisplay"), true).toBool();
    display_ = s.value(QStringLiteral("adjustDisplay"), display_).toString();
    as_preview_set_camera_wb(cameraColors_ ? 1 : 0);
    status_ = QString();
    loadLibrary();
}

AdjustModel::~AdjustModel() {
    ++generation_;
    if (compositeCancel_) compositeCancel_->store(true);
}

// ---------------------------------------------------------------- the image and documents

void AdjustModel::openFile(const QUrl& url) {
    if (url.isEmpty()) return;
    if (!activeId_.isEmpty()) leaveActive();
    const QString name = FileAccess::displayName(url);
    const QString suffix = QFileInfo(name).suffix().toLower();
    const bool document = suffix == QLatin1String("astrostudio");
    const bool foreign = FileAccess::isForeign(url);
    const QStringList exts = Catalog::instance().supportedExtensions();
    // (phones: any file can be chosen; a cloud may give a name without the extension)
    if (!document && !exts.contains(suffix) && !(foreign && !FileAccess::knownExtension(suffix))) {
        setMessage(L("対応していない形式です: %@", name));
        if (foreign) FileAccess::report(L("対応していない形式です: %@", name));
        return;
    }
    setStatus(foreign ? L("ファイルを取り込み中…") : L("読み込み中…"));
    setBusy(true);
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([self, url, name, document, foreign, exts]() {
        QString error, json;
        CoreImage img;
        QHash<QString, CoreImage> layers;
        // (phones: a document of another app is copied into the app's storage first)
        QString path = FileAccess::readable(url, &error);
        if (!path.isEmpty() && !document && !exts.contains(QFileInfo(path).suffix().toLower())) {
            error = L("対応していない形式です: %@", name);
            path.clear();
        }
        const bool unreadable = path.isEmpty();
        if (unreadable) {
            if (foreign) FileAccess::report(error);
        } else if (document) {
            char* text = nullptr;
            char err[1024] = {0};
            img = wrapImage(as_document_load(path.toUtf8().constData(), &text, err, sizeof err));
            if (text) json = QString::fromUtf8(text);
            as_string_free(text);
            if (!img) error = QString::fromUtf8(err);
            // the images of the file layers stored with it (older files: read from the files again)
            for (const QJsonValue& v : QJsonDocument::fromJson(json.toUtf8()).object().value("items").toArray()) {
                const QJsonObject o = v.toObject();
                const QString id = o.value("component").toString(o.value("componentId").toString());
                if (!isLayer(id) || o.value("params").toObject().value("source").toString() != QLatin1String("file")) continue;
                const QString uid = o.value("id").toString().toUpper();
                char e2[512] = {0};
                if (CoreImage li = wrapImage(as_document_load_image(path.toUtf8().constData(),
                                                                    layerEntryName(uid).toUtf8().constData(), e2, sizeof e2)))
                    layers.insert(uid, li);
            }
        } else {
            img = loadImage(path, &error);
        }
        QMetaObject::invokeMethod(
            qApp,
            [self, img, error, path, json, document, layers, url, name, foreign, unreadable]() {
                if (!self) return;
                self->setBusy(false);
                if (!img) {
                    self->setStatus(QString());
                    self->setMessage(unreadable ? error : L("読み込めません: %@", error));
                    return;
                }
                if (!document) {
                    self->layers_->reset({});
                    self->source_ = foreign ? name : path;
                    self->start(img, name, {}, QString());
                    return;
                }
                const QJsonObject doc = QJsonDocument::fromJson(json.toUtf8()).object();
                std::vector<Item> items;
                for (const QJsonValue& v : doc.value("items").toArray()) items.push_back(itemFromJson(v.toObject()));
                for (Item& it : items) it.uid = it.uid.toUpper();
                self->layers_->reset(layers);
                const QString d = doc.value("display").toString();
                if (d == QLatin1String("automatic") || d == QLatin1String("stretch") || d == QLatin1String("asIs"))
                    self->display_ = d;
                self->source_ = doc.value("source").toString();
                const QString title = doc.value("title").toString();
                self->start(img, title.isEmpty() ? name : title, std::move(items), foreign ? name : path,
                            foreign ? url : QUrl::fromLocalFile(path));
            },
            Qt::QueuedConnection);
    });
}

void AdjustModel::openImage(ImageHandle* image, const QString& title) {
    if (!image || !image->image()) return;
    if (!activeId_.isEmpty()) leaveActive();
    source_.clear();
    layers_->reset({});
    start(image->image(), title, {}, QString());
}

void AdjustModel::start(CoreImage image, const QString& title, std::vector<Item> items, const QString& document,
                        const QUrl& target) {
    ++generation_;
    documentTarget_ = target.isEmpty() && !document.isEmpty() ? QUrl::fromLocalFile(document) : target;
    original_ = std::move(image);
    originalPreview_ = wrapImage(as_image_preview(original_.get(), kPreviewSize));
    if (!originalPreview_) originalPreview_ = original_;
    title_ = title;
    documentPath_ = document;
    ASImageInfo i{};
    as_image_get_info(original_.get(), &i);
    imageInfo_ = imageSummary(i);
    previewChain_ = std::make_shared<Chain>();
    fullChain_ = std::make_shared<Chain>();
    items_ = std::move(items);
    // a RAW opened as it is: develop it first (the processes after it need colours), as the macOS app does
    if (items_.empty() && isCfa(original_)) {
        Item d;
        d.uid = newUid();
        d.componentId = QStringLiteral("color.debayer");
        d.title = Catalog::instance().name(d.componentId);
        d.params = defaults(d.componentId);
        items_.push_back(d);
    }
    activeId_.clear();
    editingId_.clear();
    editingLayerMask_.clear();
    params_.clear();
    selection_.clear();
    target_.clear();
    histogram_.clear();
    inputHistogram_.clear();
    curves_.clear();
    setMessage(QString());
    emit imageChanged();
    emit activeChanged();
    emit selectionChanged();
    emit displayChanged();
    setStatus(L("「%@」を開きました", title_));
    historyChanged();
}

QString AdjustModel::suggestedName(const QString& extension) const {
    QString stem = QFileInfo(title_.isEmpty() ? QStringLiteral("image") : title_).completeBaseName();
    if (stem.isEmpty()) stem = QStringLiteral("image");
    return stem + QLatin1Char('.') + extension;
}

bool AdjustModel::canSaveInPlace() const {
    if (documentTarget_.isEmpty()) return false;
    if (!FileAccess::instance().mobile() || FileAccess::isForeign(documentTarget_)) return true;
    // phones: files of the app's folder (iPhone / iPad: the picker gives copies — saved as new files)
    const QString docs = QDir::cleanPath(FileAccess::documentsFolder()) + QLatin1Char('/');
    return QDir::cleanPath(documentTarget_.toLocalFile()).startsWith(docs);
}

void AdjustModel::saveDocument(const QUrl& url) {
    if (!original_) return;
    QUrl target = url.isEmpty() ? documentTarget_ : url;
    if (target.isEmpty()) return;
    if (!FileAccess::isForeign(target)) {  // (Android: the name is the one of the document chosen)
        QString p = target.isLocalFile() ? target.toLocalFile() : target.toString();
        if (!p.endsWith(QLatin1String(".astrostudio"), Qt::CaseInsensitive)) p += QStringLiteral(".astrostudio");
        target = QUrl::fromLocalFile(p);
    }
    const FileAccess::Output out = FileAccess::output(target, suggestedName(QStringLiteral("astrostudio")));
    const QString path = out.path;
    const QString shownName = FileAccess::displayName(target);
    if (!activeId_.isEmpty()) leaveActive();
    QJsonArray list;
    for (const Item& it : items_) list.append(itemToJson(it));
    const QJsonObject doc{{"format", "AstroStudio"},
                          {"version", 1},
                          {"title", title_},
                          {"source", source_},
                          {"saved", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                          {"items", list},
                          {"display", display_}};
    const QByteArray json = QJsonDocument(doc).toJson(QJsonDocument::Indented);
    const CoreImage orig = original_, result = afterImage_;
    std::vector<std::pair<QString, QString>> fileLayers;  // uid, path
    for (const Item& it : items_)
        if (isLayer(it.componentId) && it.params.value("source") == QLatin1String("file"))
            fileLayers.push_back({it.uid, it.params.value("path")});
    const std::shared_ptr<LayerStore> store = layers_;
    setBusy(true);
    setStatus(L("保存中…"));
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([=]() {
        QByteArray jpeg;
        if (result) {  // a small picture of the result (shown by file browsers that know the format)
            CoreImage pv = wrapImage(as_image_preview(result.get(), 1024));
            if (pv) {
                ImageHandle h(pv, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, 1024);
                QImage q = h.renderRegion(0, 0, h.width(), h.height(), h.width(), h.height());
                QBuffer buf(&jpeg);
                buf.open(QIODevice::WriteOnly);
                q.convertToFormat(QImage::Format_RGB888).save(&buf, "JPG", 85);
            }
        }
        // the images of the file layers (as they were read: the document stays the same when the files move)
        std::vector<CoreImage> images;
        std::vector<QByteArray> names;
        for (const auto& l : fileLayers) {
            QString e;
            if (CoreImage img = store->image(l.first, l.second, &e)) {
                images.push_back(img);
                names.push_back(layerEntryName(l.first).toUtf8());
            }
        }
        std::vector<const char*> np;
        std::vector<const ASImage*> ip;
        for (size_t k = 0; k < images.size(); ++k) {
            np.push_back(names[k].constData());
            ip.push_back(images[k].get());
        }
        char err[1024] = {0};
        bool ok = as_document_save_with_images(path.toUtf8().constData(), json.constData(), orig.get(), np.data(),
                                               ip.data(), int(ip.size()),
                                               reinterpret_cast<const uint8_t*>(jpeg.constData()), int(jpeg.size()),
                                               err, sizeof err) == 1;
        QString error = QString::fromUtf8(err);
        // (Android: copied into the document chosen; iPhone / iPad: "ファイルに保存" for a new file)
        if (ok) ok = FileAccess::finish(out, &error);
        QMetaObject::invokeMethod(qApp, [self, ok, error, path, out, target, shownName]() {
            if (!self) return;
            self->setBusy(false);
            if (ok) {
                self->documentPath_ = out.foreign ? shownName : path;
                self->documentTarget_ = target;
                emit self->imageChanged();
                self->setStatus(L("保存しました: %@", shownName));
            } else {
                self->setStatus(QString());
                self->setMessage(L("保存できません: %@", error));
            }
        }, Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------- items

QHash<QString, QString> AdjustModel::defaults(const QString& componentId) const {
    QHash<QString, QString> p;
    for (const QVariant& v : Catalog::instance().component(componentId).value("params").toList())
        p.insert(v.toMap().value("key").toString(), v.toMap().value("defaultValue").toString());
    return p;
}

AdjustModel::Item* AdjustModel::find(const QString& uid, Item** parent) {
    for (Item& it : items_) {
        if (it.uid == uid) {
            if (parent) *parent = nullptr;
            return &it;
        }
        for (Item& c : it.children)
            if (c.uid == uid) {
                if (parent) *parent = &it;
                return &c;
            }
    }
    return nullptr;
}

const AdjustModel::Item* AdjustModel::find(const QString& uid) const {
    return const_cast<AdjustModel*>(this)->find(uid, nullptr);
}

// "比較（明） · 100% · IMG_0012.NEF · 処理 2 件 · マスク: 線形グラデーション" (LayerText.summary of the macOS app)
QString AdjustModel::layerSummary(const Item& l) const {
    const QString mode = l.params.value("mode", QStringLiteral("normal"));
    QString modeName = mode;
    for (const QVariant& v : Catalog::instance().component(QStringLiteral("layer.group")).value("params").toList()) {
        if (v.toMap().value("key") != QLatin1String("mode")) continue;
        for (const QVariant& o : v.toMap().value("options").toList())
            if (o.toMap().value("value").toString() == mode) modeName = o.toMap().value("label").toString();
    }
    QStringList parts{modeName, QString::number(std::lround(std::clamp(l.params.value("opacity", QStringLiteral("100")).toDouble(), 0.0, 100.0))) +
                                    QLatin1Char('%')};
    parts << (l.params.value("source") == QLatin1String("file") ? QFileInfo(l.params.value("path")).fileName() : L("複製"));
    parts << (l.children.empty() ? L("処理なし") : L("処理 %@ 件", int(l.children.size())));
    const QString mask = l.params.value("mask");
    if (!mask.isEmpty()) {
        QHash<QString, QString> mp;
        for (auto k = l.params.constBegin(); k != l.params.constEnd(); ++k)
            if (k.key().startsWith(QLatin1String("m."))) mp.insert(k.key().mid(2), k.value());
        parts << L("マスク: ") + maskName(mask, mp) + (l.params.value("maskOn") == QLatin1String("false") ? L("（オフ）") : QString());
    }
    if (!l.enabled) parts << L("非表示");
    return parts.join(QStringLiteral(" · "));
}

QString AdjustModel::summary(const Item& it) const {
    if (isLayer(it.componentId)) return layerSummary(it);
    if (isMaskOp(it.componentId)) {
        QStringList parts;
        if (it.params.value("invert") == QLatin1String("true")) parts << L("反転");
        const QString amount = it.params.value("amount");
        if (!amount.isEmpty() && amount != QLatin1String("100")) parts << L("強さ %@%", amount);
        parts << L("%@ 件の処理", int(it.children.size()));
        return parts.join(QStringLiteral(" · "));
    }
    const QVariantList params = Catalog::instance().component(it.componentId).value("params").toList();
    QStringList parts;
    for (int k = 0; k < params.size() && parts.size() < 3; ++k) {
        const QVariantMap spec = params[k].toMap();
        const QString key = spec.value("key").toString();
        const QString v = it.params.value(key);
        const int type = spec.value("type").toInt();
        if (v == spec.value("defaultValue").toString()) continue;
        if (type == AS_PARAM_ENUM) {
            for (const QVariant& o : spec.value("options").toList())
                if (o.toMap().value("value").toString() == v) parts << o.toMap().value("label").toString();
        } else if (type == AS_PARAM_INT || type == AS_PARAM_FLOAT) {
            parts << spec.value("label").toString() + QLatin1Char(' ') + v;
        } else if (type == AS_PARAM_BOOL && v == QLatin1String("true")) {
            parts << spec.value("label").toString();
        }
    }
    return parts.join(QStringLiteral(" · "));
}

QVariantList AdjustModel::rows() const {
    QVariantList list;
    // the mask of a layer: a row of its own below the layer (LayerMaskRow of the macOS app)
    auto maskRow = [&](const Item& l) {
        const bool editing = editingLayerMask_ == l.uid;
        QString id = l.params.value("mask");
        QHash<QString, QString> mp;
        for (auto k = l.params.constBegin(); k != l.params.constEnd(); ++k)
            if (k.key().startsWith(QLatin1String("m."))) mp.insert(k.key().mid(2), k.value());
        if (editing) {  // while it is drawn: the kind being drawn
            id = activeId_;
            mp = params_;
        }
        const bool on = l.params.value("maskOn") != QLatin1String("false");
        // (the panel is narrow: the kind as the title, "レイヤーマスク" in the note)
        QStringList note{L("レイヤーマスク")};
        if (editing && l.params.value("mask").isEmpty()) {
            note << L("編集中（「レイヤーマスクを設定」で決定）");
        } else {
            note << (editing ? L("編集中") : L("重ねる範囲"));
            if (mp.value("invert") == QLatin1String("true") || mp.value("invert") == QLatin1String("1")) note << L("反転");
            const double amount = mp.value("amount", QStringLiteral("100")).toDouble();
            if (amount < 100) note << L("強さ %@%", int(amount));
            if (!editing && !on) note << L("オフ（画像全体に重ねる）");
        }
        list << QVariantMap{{"uid", l.uid + QStringLiteral(":mask")},
                            {"parent", l.uid},
                            {"layer", l.uid},
                            {"depth", 1},
                            {"componentId", id},
                            {"title", maskName(id, mp)},
                            {"summary", note.join(QStringLiteral(" · "))},
                            {"icon", maskIcon(id, mp)},
                            {"enabled", on},
                            {"shown", l.enabled && (on || editing)},
                            {"editing", editing},
                            {"hasMask", !l.params.value("mask").isEmpty()},
                            {"isMask", false},
                            {"isLayer", false},
                            {"isLayerMask", true},
                            {"inLayer", true},
                            {"failed", false}};
    };
    auto row = [&](const Item& it, const Item* parent) {
        const bool mask = isMaskOp(it.componentId);
        const QString icon = mask ? maskIcon(it.componentId, it.params) : Icon::componentIcon(it.componentId);
        list << QVariantMap{{"uid", it.uid},
                            {"parent", parent ? parent->uid : QString()},
                            {"depth", parent ? 1 : 0},
                            {"componentId", it.componentId},
                            {"title", it.title.isEmpty() ? Catalog::instance().name(it.componentId) : it.title},
                            {"summary", summary(it)},
                            {"icon", icon},
                            {"enabled", it.enabled},
                            {"shown", it.enabled && (!parent || parent->enabled)},
                            {"isMask", mask},
                            {"isLayer", isLayer(it.componentId)},
                            {"hasMask", isLayer(it.componentId) && !it.params.value("mask").isEmpty()},
                            {"inLayer", parent && isLayer(parent->componentId)},
                            {"isLayerMask", false},
                            {"failed", it.failed}};
    };
    for (const Item& it : items_) {
        row(it, nullptr);
        if (isLayer(it.componentId) && (!it.params.value("mask").isEmpty() || editingLayerMask_ == it.uid)) maskRow(it);
        for (const Item& c : it.children) row(c, &it);
    }
    return list;
}

void AdjustModel::setSelection(const QString& uid) {
    if (uid == selection_) return;
    selection_ = uid;
    emit selectionChanged();
}

QString AdjustModel::targetTitle() const {
    const Item* t = find(target_);
    return t ? t->title : QString();
}

QString AdjustModel::activeLayerTitle() const {
    if (activeId_.isEmpty() || isMaskOp(activeId_) || isGeometry(activeId_) || isLayer(activeId_)) return QString();
    if (!editingId_.isEmpty()) {
        Item* parent = nullptr;
        const_cast<AdjustModel*>(this)->find(editingId_, &parent);
        return parent && isLayer(parent->componentId) ? parent->title : QString();
    }
    return targetIsLayer() ? targetTitle() : QString();
}

bool AdjustModel::targetIsLayer() const {
    const Item* t = find(target_);
    return t && isLayer(t->componentId);
}

QVariantList AdjustModel::layers() const {
    QVariantList out;
    for (const Item& l : items_) {
        if (!isLayer(l.componentId)) continue;
        const QString mask = l.params.value("mask");
        QHash<QString, QString> mp;
        for (auto k = l.params.constBegin(); k != l.params.constEnd(); ++k)
            if (k.key().startsWith(QLatin1String("m."))) mp.insert(k.key().mid(2), k.value());
        out << QVariantMap{{"uid", l.uid},
                           {"title", l.title},
                           {"summary", layerSummary(l)},
                           {"enabled", l.enabled},
                           {"file", l.params.value("source") == QLatin1String("file")},
                           {"mask", mask},
                           {"maskOn", l.params.value("maskOn") != QLatin1String("false")},
                           {"maskName", mask.isEmpty() ? QString() : maskName(mask, mp)},
                           {"maskIcon", mask.isEmpty() ? QString() : maskIcon(mask, mp)},
                           {"count", int(l.children.size())}};
    }
    return out;
}

void AdjustModel::setTarget(const QString& uid) {
    const Item* t = uid.isEmpty() ? nullptr : find(uid);
    const QString v = t && (isMaskOp(t->componentId) || isLayer(t->componentId)) ? uid : QString();
    if (v == target_) return;
    target_ = v;
    emit itemsChanged();
}

bool AdjustModel::activeInMask() const {
    if (activeId_.isEmpty() || isMaskOp(activeId_) || isGeometry(activeId_) || isLayer(activeId_)) return false;
    if (!editingId_.isEmpty()) {
        Item* parent = nullptr;
        const_cast<AdjustModel*>(this)->find(editingId_, &parent);
        return parent != nullptr && isMaskOp(parent->componentId);
    }
    return !target_.isEmpty() && !targetIsLayer();
}

QString AdjustModel::activeTitle() const {
    if (activeId_.isEmpty()) return QString();
    if (!editingLayerMask_.isEmpty()) return L("レイヤーマスク：") + maskName(activeId_, params_);
    if (isLayer(activeId_)) return editing() ? L("レイヤーの設定") : L("レイヤーを追加");
    if (isMaskOp(activeId_))
        return editing() ? L("マスクを編集") : L("マスクを追加：") + maskName(activeId_, params_);
    return Catalog::instance().name(activeId_);
}

void AdjustModel::setMaskTool(const QString& t) {
    if (t == maskTool_) return;
    maskTool_ = t;
    emit maskToolChanged();
}

// ---------------------------------------------------------------- choosing and setting up a process

bool AdjustModel::developFirst(const QString& componentId) {
    if (!isCfa(original_)) return false;
    // (切り抜き・回転 can only cut a mosaic along its pixels: turning and mirroring need the developed image too)
    if (!isGeometry(componentId) && Catalog::instance().component(componentId).value("acceptsBayer").toBool()) return false;
    for (const Item& it : items_)
        if (it.enabled && it.componentId == QLatin1String("color.debayer")) return false;
    Item d;
    d.uid = newUid();
    d.componentId = QStringLiteral("color.debayer");
    d.title = Catalog::instance().name(d.componentId);
    d.params = defaults(d.componentId);
    items_.insert(items_.begin(), d);
    emit itemsChanged();
    setStatus(L("RAW のため、先に「%@」を追加しました", d.title));
    return true;
}

void AdjustModel::select(const QString& componentId) {
    if (!original_) return;
    if (isMaskOp(componentId)) {
        for (const auto& k : maskKindList())
            if (componentId == QLatin1String(k.componentId)) return selectMask(QString::fromUtf8(k.id));
        return;
    }
    if (isGeometry(componentId)) return selectCrop();
    if (!activeId_.isEmpty()) leaveActive();
    developFirst(componentId);
    begin(componentId, {}, Catalog::instance().name(componentId));
}

void AdjustModel::selectMask(const QString& kindId) {
    if (!original_) return;
    // a layer is chosen: masks do not go into a layer, so the mask is where the layer is blended
    if (targetIsLayer()) return editLayerMask(target_, kindId);
    for (const auto& k : maskKindList()) {
        if (kindId != QLatin1String(k.id)) continue;
        if (!activeId_.isEmpty()) leaveActive();
        const QString id = QString::fromUtf8(k.componentId);
        developFirst(id);
        setMaskTool(k.params.value("shape") == QLatin1String("brush") ? QStringLiteral("paint") : QStringLiteral("shape"));
        begin(id, k.params, maskName(id, k.params));
        return;
    }
}

void AdjustModel::selectCrop() {
    if (!original_) return;
    if (!activeId_.isEmpty()) leaveActive();
    // a crop is set up again rather than added twice
    for (const Item& it : items_)
        if (it.componentId == QLatin1String("geometry.crop") && it.enabled) return edit(it.uid);
    developFirst(QStringLiteral("geometry.crop"));
    begin(QStringLiteral("geometry.crop"), {}, Catalog::instance().name(QStringLiteral("geometry.crop")));
}

void AdjustModel::begin(const QString& componentId, const QHash<QString, QString>& preset, const QString& title) {
    activeId_ = componentId;
    editingId_.clear();
    editingLayerMask_.clear();
    activeTitle_ = title;
    if (componentId == QLatin1String("repair.heal")) setMaskTool(QStringLiteral("paint"));
    params_ = defaults(componentId);
    for (auto it = preset.constBegin(); it != preset.constEnd(); ++it) params_.insert(it.key(), it.value());
    showMask_ = true;
    setMessage(QString());
    emit activeChanged();
    emit displayChanged();
    changed();
}

void AdjustModel::edit(const QString& uid) {
    if (uid == editingId_) return;
    if (!activeId_.isEmpty()) leaveActive();
    const Item* it = find(uid);
    if (!it) return;
    activeId_ = it->componentId;
    editingId_ = uid;
    editingLayerMask_.clear();
    activeTitle_ = it->title;
    params_ = defaults(it->componentId);
    for (auto p = it->params.constBegin(); p != it->params.constEnd(); ++p) params_.insert(p.key(), p.value());
    if (it->componentId == QLatin1String("repair.heal")) setMaskTool(QStringLiteral("paint"));
    if (isMaskOp(it->componentId)) {
        target_ = uid;
        setMaskTool(params_.value("shape") == QLatin1String("brush") ? QStringLiteral("paint") : QStringLiteral("shape"));
        emit itemsChanged();
    }
    if (isLayer(it->componentId)) {  // its processes go into it afterwards
        target_ = uid;
        emit itemsChanged();
    }
    showMask_ = true;
    selection_ = uid;
    setMessage(QString());
    emit selectionChanged();
    emit activeChanged();
    emit displayChanged();
    changed();
}

void AdjustModel::apply() {
    if (activeId_.isEmpty() || !original_) return;
    if (!editingLayerMask_.isEmpty()) {  // the mask of a layer
        if (Item* l = find(editingLayerMask_, nullptr)) {
            for (auto k = l->params.begin(); k != l->params.end();) k = k.key().startsWith(QLatin1String("m.")) ? l->params.erase(k) : std::next(k);
            l->params.insert(QStringLiteral("mask"), activeId_);
            l->params.insert(QStringLiteral("maskOn"), QStringLiteral("true"));
            for (auto k = params_.constBegin(); k != params_.constEnd(); ++k) l->params.insert(QStringLiteral("m.") + k.key(), k.value());
            setStatus(L("レイヤー「%@」のマスクを設定しました", l->title));
        }
        endActive();
        historyChanged();
        return;
    }
    if (isLayer(activeId_)) return addLayer(params_, editingId_);
    const bool mask = isMaskOp(activeId_);
    if (!editingId_.isEmpty()) {
        if (Item* it = find(editingId_, nullptr)) {
            it->params = params_;
            it->failed = false;
            if (mask) it->title = maskName(activeId_, params_);
        }
        setStatus(L("「%@」を変更しました", activeTitle()));
    } else {
        Item it;
        it.uid = newUid();
        it.componentId = activeId_;
        it.params = params_;
        it.title = mask ? maskName(activeId_, params_) : Catalog::instance().name(activeId_);
        Item* t = target_.isEmpty() ? nullptr : find(target_, nullptr);
        if (t && !mask && !isGeometry(activeId_)) {
            t->children.push_back(it);
        } else {
            items_.push_back(it);
        }
        if (mask) target_ = it.uid;  // the next processes go into the new mask
        selection_ = it.uid;
        emit selectionChanged();
        setStatus(L("「%@」を適用しました", it.title));
    }
    endActive();
    historyChanged();
}

void AdjustModel::cancel() {
    if (activeId_.isEmpty()) return;
    endActive();
    historyChanged();
}

void AdjustModel::leaveActive() {
    if (activeId_.isEmpty()) return;
    bool changedParams = !editingId_.isEmpty() || isMaskOp(activeId_) || isLayer(activeId_);
    if (!changedParams) {
        const QHash<QString, QString> d = defaults(activeId_);
        for (auto it = params_.constBegin(); it != params_.constEnd(); ++it)
            if (it.key() != QLatin1String("shape") && it.key() != QLatin1String("type") && d.value(it.key()) != it.value())
                changedParams = true;
    }
    if (changedParams) apply();
    else cancel();
}

void AdjustModel::endActive() {
    activeId_.clear();
    editingId_.clear();
    editingLayerMask_.clear();
    activeTitle_.clear();
    params_.clear();
    curves_.clear();
    inputHistogram_.clear();
    emit activeChanged();
    emit displayChanged();
}

void AdjustModel::autoLevels(bool linked) {
    const CoreImage input = inputPreview_ ? inputPreview_ : beforeImage_;
    if (!input || activeId_ != QLatin1String("tone.levels")) return;
    double b[3] = {0, 0, 0}, m[3] = {0.5, 0.5, 0.5}, w[3] = {1, 1, 1};
    as_image_auto_stretch(input.get(), linked ? 1 : 0, 0.25, 2.8, b, m, w);
    if (linked) {
        params_.insert("black", fmt(b[1]));
        params_.insert("mid", fmt(m[1]));
        params_.insert("white", fmt(w[1]));
        for (const char* s : {"R", "G", "B"}) {
            params_.insert(QStringLiteral("black") + s, "0");
            params_.insert(QStringLiteral("mid") + s, "0.5");
            params_.insert(QStringLiteral("white") + s, "1");
        }
    } else {
        const char* sfx[3] = {"R", "G", "B"};
        for (int k = 0; k < 3; ++k) {
            params_.insert(QStringLiteral("black") + sfx[k], fmt(b[k]));
            params_.insert(QStringLiteral("mid") + sfx[k], fmt(m[k]));
            params_.insert(QStringLiteral("white") + sfx[k], fmt(w[k]));
        }
        params_.insert("black", "0");
        params_.insert("mid", "0.5");
        params_.insert("white", "1");
    }
    changed();
}

void AdjustModel::pick(int x, int y, int shownWidth, int shownHeight) {
    if (activeId_.isEmpty() || x < 0 || y < 0) return;
    if (activeId_ == QLatin1String("repair.pixelmap")) {
        // a defective pixel: in pixels of the full image
        const QSize full = sizeOf(original_), shown(shownWidth, shownHeight);
        const double s = afterIsFull_ || shown.width() <= 0 ? 1.0 : double(full.width()) / sizeOf(originalPreview_).width();
        const QString entry = QStringLiteral("%1,%2").arg(int(x * s)).arg(int(y * s));
        const QString old = params_.value("points");
        setValue(-1, QStringLiteral("points"), old.isEmpty() ? entry : old + QLatin1Char(';') + entry);
        return;
    }
    if (!params_.contains(QStringLiteral("point"))) return;
    const CoreImage img = inputImage_;
    if (!img) return;
    ASImageInfo i{};
    as_image_get_info(img.get(), &i);
    // the shown image may be the preview or the full one
    const int px = shownWidth > 0 ? int(double(x) * i.width / shownWidth) : x;
    const int py = shownHeight > 0 ? int(double(y) * i.height / shownHeight) : y;
    if (px >= i.width || py >= i.height) return;
    double v;
    if (i.channels >= 3)
        v = 0.2126 * as_image_pixel(img.get(), px, py, 0) + 0.7152 * as_image_pixel(img.get(), px, py, 1) +
            0.0722 * as_image_pixel(img.get(), px, py, 2);
    else
        v = as_image_pixel(img.get(), px, py, 0);
    if (std::isnan(v)) return;
    setValue(-1, QStringLiteral("point"), fmt(std::clamp(v, 0.0, 1.0)));
}

void AdjustModel::addStroke(const QString& stroke) {
    if (stroke.isEmpty()) return;
    const QString old = params_.value("strokes");
    setValue(-1, QStringLiteral("strokes"), old.isEmpty() ? stroke : old + QLatin1Char('|') + stroke);
}

void AdjustModel::undoStroke() {
    QStringList list = params_.value("strokes").split(QLatin1Char('|'), Qt::SkipEmptyParts);
    if (list.isEmpty()) return;
    list.removeLast();
    setValue(-1, QStringLiteral("strokes"), list.join(QLatin1Char('|')));
}

// ---------------------------------------------------------------- layers

// New layer: a copy of the image (no file) or an image file. The settings open first (blend mode, opacity —
// the preview shows the result); "レイヤーを追加" adds it.
void AdjustModel::newLayer(const QUrl& file) {
    if (!original_) return;
    if (!activeId_.isEmpty()) leaveActive();
    int n = 1;
    for (const Item& it : items_) n += isLayer(it.componentId) ? 1 : 0;
    QHash<QString, QString> p{{QStringLiteral("name"), L("レイヤー %@", n)}};
    QString error;  // (QML copies documents of other apps first: Files.importFile)
    const QString path = file.isEmpty() ? QString() : FileAccess::readable(file, &error);
    if (!file.isEmpty() && path.isEmpty()) {
        setMessage(error);
        return;
    }
    if (!path.isEmpty()) {
        p.insert(QStringLiteral("source"), QStringLiteral("file"));
        p.insert(QStringLiteral("path"), path);
        p.insert(QStringLiteral("mode"), QStringLiteral("lighten"));  // 比較（明）: stars / meteors of another frame
    }
    begin(QStringLiteral("layer.group"), p, p.value("name"));
}

// "レイヤーを追加" / "変更を適用" of the layer settings. A file is read first (a RAW mosaic gets カラー現像
// inside the layer); when it cannot be read the settings stay open.
void AdjustModel::addLayer(QHash<QString, QString> p, const QString& editing) {
    const Item* old = editing.isEmpty() ? nullptr : find(editing);
    const bool file = p.value("source") == QLatin1String("file");
    const bool sourceChanged = old && (old->params.value("source") != p.value("source") ||
                                       (file && old->params.value("path") != p.value("path")));
    const QString uid = old ? editing : newUid();
    bool bayer = false;
    if (file && (!old || sourceChanged)) {
        if (sourceChanged) layers_->forget(uid);
        QString error;
        // (normally read already for the preview)
        const CoreImage img = layers_->image(uid, p.value("path"), &error);
        if (!img) {
            setMessage(L("レイヤーの画像を読み込めません: ") + error);
            return;
        }
        bayer = isCfa(img);
    }
    auto debayer = [&]() {
        Item d;
        d.uid = newUid();
        d.componentId = QStringLiteral("color.debayer");
        d.title = Catalog::instance().name(d.componentId);
        d.params = defaults(d.componentId);
        return d;
    };
    QString name = p.value("name").trimmed();
    if (!old) {
        if (name.isEmpty()) {
            int n = 1;
            for (const Item& it : items_) n += isLayer(it.componentId) ? 1 : 0;
            name = L("レイヤー %@", n);
            p.insert(QStringLiteral("name"), name);
        }
        Item it;
        it.uid = uid;
        it.componentId = QStringLiteral("layer.group");
        it.title = name;
        it.params = p;
        if (bayer) it.children.push_back(debayer());
        items_.push_back(it);
        target_ = uid;  // the next processes go into the layer
        selection_ = uid;
        emit selectionChanged();
        setStatus(L("レイヤー「%@」を追加しました。左の処理を選ぶと、このレイヤーの画像に適用されます", name) +
                  (bayer ? L("（RAW のため、先にカラー現像を入れました）") : QString()));
    } else if (Item* it = find(uid, nullptr)) {
        // the settings panel holds the layer's own settings: its mask stays
        for (auto k = it->params.constBegin(); k != it->params.constEnd(); ++k)
            if (isLayerMaskKey(k.key())) p.insert(k.key(), k.value());
        for (auto k = p.begin(); k != p.end();)  // a removed mask stays removed
            k = isLayerMaskKey(k.key()) && !it->params.contains(k.key()) ? p.erase(k) : std::next(k);
        it->params = p;
        it->failed = false;
        if (!name.isEmpty()) it->title = name;
        if (bayer && (it->children.empty() || it->children.front().componentId != QLatin1String("color.debayer")))
            it->children.insert(it->children.begin(), debayer());
        setStatus(L("レイヤー「%@」の設定を変更しました", it->title));
    }
    endActive();
    historyChanged();
}

// Draws the mask of a layer (kindId: a new mask of this kind, "": the layer's mask as it is). The preview shows
// the layer blended inside the mask; "レイヤーマスクを設定" keeps it.
void AdjustModel::editLayerMask(const QString& layerUid, const QString& kindId) {
    if (!original_) return;
    const Item* l = find(layerUid);
    if (!l || !isLayer(l->componentId)) return;
    if (!activeId_.isEmpty()) {
        leaveActive();
        l = find(layerUid);
        if (!l) return;
    }
    QString componentId = l->params.value("mask");
    QHash<QString, QString> preset;
    const MaskKindDef* kind = nullptr;
    for (const auto& k : maskKindList())
        if (kindId == QLatin1String(k.id)) kind = &k;
    if (kind) {
        componentId = QString::fromUtf8(kind->componentId);
        preset = kind->params;
    } else if (!componentId.isEmpty()) {
        for (auto k = l->params.constBegin(); k != l->params.constEnd(); ++k)
            if (k.key().startsWith(QLatin1String("m."))) preset.insert(k.key().mid(2), k.value());
    } else {
        componentId = QStringLiteral("mask.shape");
        preset = maskKindList().front().params;
    }
    begin(componentId, preset, maskName(componentId, preset));
    editingLayerMask_ = layerUid;
    target_ = layerUid;
    setMaskTool(params_.value("shape") == QLatin1String("brush") ? QStringLiteral("paint") : QStringLiteral("shape"));
    emit itemsChanged();
    emit activeChanged();
    changed();
}

// switches the mask of a layer on (1) / off (0), or removes it (-1)
void AdjustModel::setLayerMaskOn(const QString& layerUid, int state) {
    Item* l = find(layerUid, nullptr);
    if (!l || !isLayer(l->componentId) || l->params.value("mask").isEmpty()) return;
    if (!activeId_.isEmpty()) leaveActive();
    l = find(layerUid, nullptr);
    if (!l) return;
    QString what;
    if (state < 0) {
        for (auto k = l->params.begin(); k != l->params.end();) k = isLayerMaskKey(k.key()) ? l->params.erase(k) : std::next(k);
        what = L("削除しました");
    } else {
        l->params.insert(QStringLiteral("maskOn"), state > 0 ? QStringLiteral("true") : QStringLiteral("false"));
        what = state > 0 ? L("オンにしました") : L("オフにしました");
    }
    setStatus(L("レイヤー「%@」のマスクを", l->title) + what);
    historyChanged();
}

// ---------------------------------------------------------------- the history

void AdjustModel::toggle(const QString& uid) {
    Item* it = find(uid, nullptr);
    if (!it) return;
    it->enabled = !it->enabled;
    historyChanged();
}

void AdjustModel::remove(const QString& uid) {
    if (uid == editingId_ || uid == editingLayerMask_) endActive();
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].uid == uid) {
            if (isLayer(items_[i].componentId)) layers_->forget(uid);
            items_.erase(items_.begin() + long(i));
            if (!editingId_.isEmpty() && !find(editingId_)) endActive();  // a process inside it was being set up
            break;
        }
        auto& ch = items_[i].children;
        auto it = std::find_if(ch.begin(), ch.end(), [&](const Item& c) { return c.uid == uid; });
        if (it != ch.end()) {
            ch.erase(it);
            break;
        }
    }
    if (target_ == uid || !find(target_)) target_.clear();
    if (selection_ == uid) {
        selection_.clear();
        emit selectionChanged();
    }
    historyChanged();
}

void AdjustModel::removeAll() {
    if (!activeId_.isEmpty()) endActive();
    items_.clear();
    layers_->reset({});
    target_.clear();
    selection_.clear();
    emit selectionChanged();
    historyChanged();
}

void AdjustModel::moveRow(int from, int to) {
    // the rows as (top index, child index or -1)
    // (the mask row of a layer: child -2; it is not moved, a process dropped on it goes into the layer)
    std::vector<std::pair<int, int>> rows;
    for (int i = 0; i < int(items_.size()); ++i) {
        const Item& it = items_[size_t(i)];
        rows.push_back({i, -1});
        if (isLayer(it.componentId) && (!it.params.value("mask").isEmpty() || editingLayerMask_ == it.uid)) rows.push_back({i, -2});
        for (int c = 0; c < int(it.children.size()); ++c) rows.push_back({i, c});
    }
    if (from < 0 || from >= int(rows.size()) || to < 0 || to > int(rows.size()) || to == from || to == from + 1) return;
    const auto src = rows[size_t(from)];
    if (src.second == -2) return;
    // where it goes: before the row `to` (inside a mask when that row is inside one)
    int destTop = to < int(rows.size()) ? rows[size_t(to)].first : int(items_.size());
    int destChild = to < int(rows.size()) ? std::max(-1, rows[size_t(to)].second) : -1;
    if (to < int(rows.size()) && rows[size_t(to)].second == -2) destChild = 0;
    Item moving = src.second < 0 ? items_[size_t(src.first)] : items_[size_t(src.first)].children[size_t(src.second)];
    const bool topOnly = isMaskOp(moving.componentId) || isGeometry(moving.componentId) || isLayer(moving.componentId);
    if (topOnly && destChild >= 0) destChild = -1;  // masks stay on the top level (before the mask it was dropped in)
    // a process dropped right below a mask without processes goes into it
    if (!topOnly && destChild < 0 && to > 0 && to <= int(rows.size())) {
        const auto prev = rows[size_t(to - 1)];
        if (prev.second < 0 &&
            (isMaskOp(items_[size_t(prev.first)].componentId) || isLayer(items_[size_t(prev.first)].componentId)) &&
            items_[size_t(prev.first)].children.empty() && prev.first != src.first) {
            destTop = prev.first;
            destChild = 0;
        }
    }
    // remove, then insert (indices after the removal)
    if (src.second < 0) {
        items_.erase(items_.begin() + src.first);
        if (destTop > src.first) --destTop;
    } else {
        auto& ch = items_[size_t(src.first)].children;
        ch.erase(ch.begin() + src.second);
        if (destChild >= 0 && destTop == src.first && destChild > src.second) --destChild;
    }
    if (destChild >= 0 && destTop < int(items_.size())) {
        auto& ch = items_[size_t(destTop)].children;
        ch.insert(ch.begin() + std::clamp(destChild, 0, int(ch.size())), moving);
    } else {
        items_.insert(items_.begin() + std::clamp(destTop, 0, int(items_.size())), moving);
    }
    historyChanged();
}

QVariantList AdjustModel::enabledSteps() const {
    QVariantList out;
    auto add = [&](const QString& id, const QHash<QString, QString>& p) {
        QVariantMap params;
        for (auto it = p.constBegin(); it != p.constEnd(); ++it) params.insert(it.key(), it.value());
        out << QVariantMap{{"componentId", id}, {"params", params}};
    };
    for (const Item& it : items_) {
        if (!it.enabled) continue;
        std::vector<const Item*> kids;
        for (const Item& c : it.children)
            if (c.enabled) kids.push_back(&c);
        if (isLayer(it.componentId)) {
            // スナップショット (the image below) → the layer's image and its processes → スナップショット →
            // back to the image below → (its mask) → イメージブレンド
            const bool file = it.params.value("source") == QLatin1String("file");
            // a RAW file needs its own development, which the sequence cannot do for a second image
            if (file && std::any_of(kids.begin(), kids.end(), [](const Item* c) { return c->componentId == QLatin1String("color.debayer"); }))
                continue;
            const QString key = it.uid.left(8).toUpper();
            const QString below = QStringLiteral("layer-") + key + QStringLiteral("-below"), above = QStringLiteral("layer-") + key;
            add(QStringLiteral("snapshot.take"), {{"name", below}});
            if (file) add(QStringLiteral("math.pixel"), {{"expr", "s"}, {"source", "file"}, {"path", it.params.value("path")}});
            for (const Item* c : kids) add(c->componentId, c->params);
            add(QStringLiteral("snapshot.take"), {{"name", above}});
            add(QStringLiteral("math.pixel"), {{"expr", "s"}, {"source", "snapshot"}, {"snapshot", below}});
            // レイヤーマスク: the blend only inside it (a star / brightness mask is made from the image below there:
            // the sequence has only one current image)
            const QString mask = it.params.value("mask");
            const bool masked = !mask.isEmpty() && it.params.value("maskOn") != QLatin1String("false");
            if (masked) {
                QHash<QString, QString> mp;
                for (auto k = it.params.constBegin(); k != it.params.constEnd(); ++k)
                    if (k.key().startsWith(QLatin1String("m."))) mp.insert(k.key().mid(2), k.value());
                add(mask, mp);
            }
            add(QStringLiteral("blend.image"), {{"source", "snapshot"},
                                                {"snapshot", above},
                                                {"mode", it.params.value("mode", QStringLiteral("normal"))},
                                                {"opacity", it.params.value("opacity", QStringLiteral("100"))}});
            if (masked) add(QStringLiteral("mask.clear"), {});
        } else if (isMaskOp(it.componentId)) {
            if (kids.empty()) continue;
            add(it.componentId, it.params);
            for (const Item* c : kids) add(c->componentId, c->params);
            add(QStringLiteral("mask.clear"), {});
        } else {
            add(it.componentId, it.params);
        }
    }
    return out;
}

void AdjustModel::addItems(std::vector<Item> list) {
    Item* t = target_.isEmpty() ? nullptr : find(target_, nullptr);
    QString last;
    for (Item& it : list) {
        if (it.title.isEmpty())
            it.title = isMaskOp(it.componentId) ? maskName(it.componentId, it.params) : Catalog::instance().name(it.componentId);
        const bool top = isMaskOp(it.componentId) || isGeometry(it.componentId) || isLayer(it.componentId);
        last = it.uid;
        if (t && !top) t->children.push_back(it);
        else items_.push_back(it);
    }
    if (!last.isEmpty()) {
        selection_ = last;
        emit selectionChanged();
    }
    historyChanged();
}

// ---------------------------------------------------------------- 効果 and ライブラリ

QVariantList AdjustModel::effects() const {
    QVariantList out;
    for (const Effect& e : effectList()) {
        QStringList names;
        for (const auto& p : e.items) names << Catalog::instance().name(p.first);
        out << QVariantMap{{"name", L(e.name)}, {"note", L(e.note)}, {"icon", e.icon}, {"processes", names.join(QStringLiteral("・"))}};
    }
    return out;
}

QVariantList AdjustModel::maskKinds() const {
    QVariantList out;
    for (const auto& k : maskKindList())
        out << QVariantMap{{"id", k.id}, {"name", L(k.name)}, {"icon", k.icon}, {"componentId", k.componentId}, {"help", L(k.help)}};
    return out;
}

void AdjustModel::applyEffect(int index) {
    if (!original_ || index < 0 || size_t(index) >= effectList().size()) return;
    if (!activeId_.isEmpty()) leaveActive();
    const Effect& e = effectList()[size_t(index)];
    std::vector<Item> list;
    for (const auto& p : e.items) {
        developFirst(p.first);
        Item it;
        it.uid = newUid();
        it.componentId = p.first;
        it.params = defaults(p.first);
        for (auto v = p.second.constBegin(); v != p.second.constEnd(); ++v) it.params.insert(v.key(), v.value());
        list.push_back(it);
    }
    setStatus(L("効果「%@」を適用しました", L(e.name)));
    addItems(std::move(list));
}

QVariantList AdjustModel::library() const { return library_; }

void AdjustModel::loadLibrary() {
    library_.clear();
    QFile f(libraryPath());
    if (!f.open(QIODevice::ReadOnly)) return;
    for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).array()) {
        const QJsonObject o = v.toObject();
        if (o.value("name").toString().isEmpty()) continue;
        QStringList names;
        for (const QJsonValue& i : o.value("items").toArray()) names << i.toObject().value("title").toString();
        QVariantMap m = o.toVariantMap();
        m.insert("count", names.size());
        m.insert("processes", names.join(QStringLiteral("・")));
        library_ << m;
    }
}

void AdjustModel::saveLibrary() {
    QJsonArray list;
    for (const QVariant& v : library_) {
        QJsonObject o = QJsonObject::fromVariantMap(v.toMap());
        o.remove("count");
        o.remove("processes");
        list.append(o);
    }
    QDir().mkpath(QFileInfo(libraryPath()).absolutePath());
    QFile f(libraryPath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(list).toJson(QJsonDocument::Indented));
    loadLibrary();
    emit libraryChanged();
}

bool AdjustModel::saveToLibrary(const QString& name, const QString& note, bool onlySelected) {
    if (name.trimmed().isEmpty()) return false;
    QJsonArray items;
    for (const Item& it : items_) {
        if (onlySelected) {
            if (it.uid == selection_) items.append(itemToJson(it));
            for (const Item& c : it.children)
                if (c.uid == selection_) items.append(itemToJson(c));
        } else if (it.enabled) {
            items.append(itemToJson(it));
        }
    }
    if (items.isEmpty()) return false;
    const QJsonObject set{{"format", "AstroStudio process set"},
                          {"id", newUid()},
                          {"name", name.trimmed()},
                          {"note", note},
                          {"created", referenceSeconds()},
                          {"items", items},
                          {"icon", "wand.and.stars"}};
    library_ << set.toVariantMap();
    saveLibrary();
    setStatus(L("ライブラリに「%@」を保存しました", name.trimmed()));
    return true;
}

void AdjustModel::deleteFromLibrary(int index) {
    if (index < 0 || index >= library_.size()) return;
    library_.removeAt(index);
    saveLibrary();
}

void AdjustModel::applyLibrary(int index) {
    if (!original_ || index < 0 || index >= library_.size()) return;
    if (!activeId_.isEmpty()) leaveActive();
    const QVariantMap set = library_[index].toMap();
    std::vector<Item> list;
    for (const QVariant& v : set.value("items").toList()) {
        Item it = itemFromJson(QJsonObject::fromVariantMap(v.toMap()));
        if (!it.enabled) continue;
        developFirst(it.componentId);
        list.push_back(it);
    }
    setStatus(L("「%@」を適用しました", set.value("name").toString()));
    addItems(withNewIds(std::move(list)));
}

bool AdjustModel::exportLibrary(int index, const QUrl& url) {
    if (index < 0 || index >= library_.size()) return false;
    QJsonObject o = QJsonObject::fromVariantMap(library_[index].toMap());
    o.remove("count");
    o.remove("processes");
    o.insert("format", "AstroStudio process set");
    const FileAccess::Output out = FileAccess::output(url, QStringLiteral("set.json"));
    QFile f(out.path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    f.close();
    QString error;
    if (!FileAccess::finish(out, &error)) {
        setMessage(error);
        return false;
    }
    return true;
}

bool AdjustModel::importLibrary(const QUrl& url) {
    QFile f(FileAccess::fileNameOf(url));
    if (!f.open(QIODevice::ReadOnly)) return false;
    QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value("name").toString().isEmpty() || !o.value("items").isArray()) {
        setMessage(L("処理セットのファイルではありません: ") + FileAccess::displayName(url));
        return false;
    }
    o.insert("id", newUid());
    library_ << o.toVariantMap();
    saveLibrary();
    return true;
}

// ---------------------------------------------------------------- multi-file composites

void AdjustModel::composite(const QStringList& files, const QString& componentId, const QVariantMap& params) {
    if (componentId.isEmpty() || compositeCancel_) return;
    if (!activeId_.isEmpty()) leaveActive();
    const QString name = Catalog::instance().name(componentId);
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    compositeCancel_ = cancel;
    setBusy(true);
    setMessage(QString());
    setStatus(name + QStringLiteral("…"));
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([=]() {
        ASPipeline* p = as_pipeline_create(0);
        const QString tmp = QDir(QDir::tempPath()).filePath(QStringLiteral("AstroStudioCompose"));
        QDir().mkpath(tmp);
        as_pipeline_set_output_dir(p, tmp.toUtf8().constData());
        as_pipeline_set_output_mode(p, "overwrite");
        if (!files.isEmpty()) {
            const int s0 = as_pipeline_add_step(p, "input.files", -1);
            as_pipeline_set_param(p, s0, "fit", "true");  // (photos: upright and across …)
            as_pipeline_set_param(p, s0, "lights", files.join(QLatin1Char('\n')).toUtf8().constData());
            if (params.value("align").toString() == QLatin1String("stars")) as_pipeline_add_step(p, "register.stars", -1);
        }
        const int s1 = as_pipeline_add_step(p, componentId.toUtf8().constData(), -1);
        for (auto it = params.constBegin(); it != params.constEnd(); ++it)
            as_pipeline_set_param(p, s1, it.key().toUtf8().constData(), it.value().toString().toUtf8().constData());
        struct Ctx {
            QPointer<AdjustModel> self;
            QString name;
            std::shared_ptr<std::atomic<bool>> cancel;
        } ctx{self, name, cancel};
        auto progress = [](void* user, double fraction, const char* message) -> int {
            auto* c = static_cast<Ctx*>(user);
            const QString text = c->name + QStringLiteral("  %1%  ").arg(int(fraction * 100)) + QString::fromUtf8(message);
            QPointer<AdjustModel> s = c->self;
            QMetaObject::invokeMethod(qApp, [s, text]() { if (s) s->setStatus(text); }, Qt::QueuedConnection);
            return c->cancel->load() ? 1 : 0;
        };
        auto log = [](void* user, int level, const char* message) {
            if (level < 1) return;
            auto* c = static_cast<Ctx*>(user);
            const QString text = QString::fromUtf8(message);
            QPointer<AdjustModel> s = c->self;
            QMetaObject::invokeMethod(qApp, [s, text]() { if (s) s->setMessage(text); }, Qt::QueuedConnection);
        };
        char err[1024] = {0};
        const int outcome = as_pipeline_run(p, progress, log, &ctx, err, sizeof err);
        CoreImage result;
        QString failure;
        if (outcome == AS_RUN_OK) {
            result = wrapImage(as_pipeline_get_image(p, AS_TARGET_RESULT, 0, err, sizeof err));
            if (!result) failure = QString::fromUtf8(err);
        } else {
            failure = outcome == AS_RUN_CANCELLED ? L("中止しました") : QString::fromUtf8(err);
        }
        as_pipeline_destroy(p);
        const int count = int(files.size());
        QMetaObject::invokeMethod(qApp, [self, result, failure, name, count, outcome]() {
            if (!self) return;
            self->compositeCancel_.reset();
            self->setBusy(false);
            if (result) {
                self->source_.clear();
                self->start(result, name + (count > 0 ? L("（%@ 枚）", count) : QString()), {}, QString());
                self->setStatus(name + L(" が完了しました"));
            } else {
                self->setStatus(QString());
                self->setMessage(failure);
                if (outcome != AS_RUN_CANCELLED) FileAccess::report(L("合成できませんでした") + QLatin1Char('\n') + failure);
            }
        }, Qt::QueuedConnection);
    });
}

void AdjustModel::cancelComposite() {
    if (compositeCancel_) compositeCancel_->store(true);
}

// ---------------------------------------------------------------- settings of the active process

QString AdjustModel::value(int, const QString& key) const { return params_.value(key); }

void AdjustModel::setValue(int, const QString& key, const QString& v) {
    if (activeId_.isEmpty() || (params_.contains(key) && params_.value(key) == v)) return;
    params_.insert(key, v);
    if (key == QLatin1String("shape") && isMaskOp(activeId_))
        setMaskTool(v == QLatin1String("brush") ? QStringLiteral("paint") : QStringLiteral("shape"));
    changed();
}

void AdjustModel::resetParams(int) {
    if (activeId_.isEmpty()) return;
    const QHash<QString, QString> keep = params_;
    params_ = defaults(activeId_);
    // a mask keeps its kind (shape / type)
    for (const char* k : {"shape", "type"})
        if (keep.contains(k)) params_.insert(k, keep.value(k));
    // a layer stays the same image (and keeps its mask)
    if (isLayer(activeId_))
        for (auto k = keep.constBegin(); k != keep.constEnd(); ++k)
            if (k.key() == QLatin1String("name") || k.key() == QLatin1String("source") || k.key() == QLatin1String("path") ||
                isLayerMaskKey(k.key()))
                params_.insert(k.key(), k.value());
    changed();
}

QStringList AdjustModel::files(int, const QString& key) const {
    return params_.value(key).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

void AdjustModel::addFiles(int, const QString& key, const QVariantList& urls) {
    // (documents of other apps on phones are copied first, in the background)
    FileAccess::instance().importImages(urls, this, [this, key](const QStringList& paths) {
        QStringList list = files(0, key);
        for (const QString& p : paths)
            if (!list.contains(p)) list << p;
        setValue(0, key, list.join(QLatin1Char('\n')));
    });
}

void AdjustModel::removeFiles(int, const QString& key, const QStringList& paths) {
    QStringList list = files(0, key);
    for (const QString& p : paths) list.removeAll(p);
    setValue(0, key, list.join(QLatin1Char('\n')));
}

void AdjustModel::clearFiles(int, const QString& key) { setValue(0, key, QString()); }

// ---------------------------------------------------------------- computing

QString AdjustModel::json(const QHash<QString, QString>& params) {
    QJsonObject o;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) o.insert(it.key(), it.value());
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void AdjustModel::changed() {
    ++revision_;
    emit revisionChanged();
    schedule();
}

void AdjustModel::historyChanged() {
    ++revision_;
    emit itemsChanged();
    emit revisionChanged();
    schedule();
}

void AdjustModel::schedule() {
    if (original_) timer_->start();
}

AdjustModel::Mode AdjustModel::mode() const {
    if (activeId_.isEmpty()) return Mode::Result;
    if (isMaskOp(activeId_)) return Mode::Mask;
    if (isGeometry(activeId_)) return Mode::Geometry;
    return Mode::Process;
}

std::vector<AdjustModel::Step> AdjustModel::buildChain(View* view) const {
    std::vector<Step> steps;
    View& v = *view;
    v = View();
    const bool layerSettings = isLayer(activeId_);
    const bool fresh = !activeId_.isEmpty() && editingId_.isEmpty() && editingLayerMask_.isEmpty();
    const Item* targetItem = target_.isEmpty() ? nullptr : find(target_);
    const bool intoTarget = fresh && !layerSettings && targetItem && !isMaskOp(activeId_) && !isGeometry(activeId_);
    // the layer being worked on: computed as shown even when it is hidden
    QString work;
    if (layerSettings && !editingId_.isEmpty()) work = editingId_;
    else if (!editingLayerMask_.isEmpty()) work = editingLayerMask_;
    else if (intoTarget && isLayer(targetItem->componentId)) work = target_;
    else if (!editingId_.isEmpty()) {
        Item* parent = nullptr;
        const_cast<AdjustModel*>(this)->find(editingId_, &parent);
        if (parent && isLayer(parent->componentId)) work = parent->uid;
    }
    auto activeStep = [&](const QString& id) {
        v.active = int(steps.size());
        v.before = v.active - 1;
        steps.push_back(Step{id, params_, true});
    };
    auto add = [&](const Item& it, bool parentOn) {
        if (!editingId_.isEmpty() && it.uid == editingId_) activeStep(it.componentId);
        else steps.push_back(Step{it.componentId, it.params, it.enabled && parentOn});
    };
    std::vector<Step> geometry;  // crop / rotate so far (a file layer of the original's size gets them too)
    for (const Item& it : items_) {
        if (isLayer(it.componentId)) {
            const bool on = it.enabled || it.uid == work;
            QHash<QString, QString> lp = it.params;
            if (layerSettings && it.uid == editingId_) {
                lp = params_;
                for (auto k = it.params.constBegin(); k != it.params.constEnd(); ++k)  // its mask stays
                    if (isLayerMaskKey(k.key())) lp.insert(k.key(), k.value());
            }
            if (it.uid == editingLayerMask_) {  // the mask being drawn
                for (auto k = lp.begin(); k != lp.end();) k = k.key().startsWith(QLatin1String("m.")) ? lp.erase(k) : std::next(k);
                lp.insert(QStringLiteral("mask"), activeId_);
                lp.insert(QStringLiteral("maskOn"), QStringLiteral("true"));
                for (auto k = params_.constBegin(); k != params_.constEnd(); ++k) lp.insert(QStringLiteral("m.") + k.key(), k.value());
            }
            const int begin = int(steps.size());
            steps.push_back(Step{it.componentId, lp, on, Step::LayerBegin, it.uid, geometry});
            for (const Item& c : it.children) {
                add(c, on);
                if (v.active >= 0) break;
            }
            if (v.active < 0 && intoTarget && it.uid == target_) activeStep(activeId_);
            if (it.uid == work) {
                if (v.active >= 0) {
                    // a process in the layer: shown blended onto the image below (as it will be)
                    v.blendLayer = true;
                    v.layer = lp;
                } else {
                    // the layer's settings or its mask: the blend, "before" the image below
                    v.active = int(steps.size());
                    v.before = begin - 1;
                    v.layerMask = !editingLayerMask_.isEmpty();
                }
            }
            if (v.active < 0 || v.active == int(steps.size()))
                steps.push_back(Step{it.componentId, lp, on, Step::LayerEnd, it.uid});
        } else {
            add(it, true);
            if (isMaskOp(it.componentId)) {
                for (const Item& c : it.children) add(c, it.enabled || it.uid == editingId_);
                if (intoTarget && it.uid == target_) activeStep(activeId_);
                steps.push_back(Step{QStringLiteral("mask.clear"), {}, it.enabled || it.uid == editingId_});
            }
            if (isGeometry(it.componentId) && it.enabled) geometry.push_back(Step{it.componentId, it.params, true});
        }
        if (v.active >= 0) break;  // nothing after the active process is needed
    }
    if (fresh && v.active < 0) {
        if (layerSettings) {  // a new layer: its image blended onto the result
            v.before = int(steps.size()) - 1;
            steps.push_back(Step{activeId_, params_, true, Step::LayerBegin, QString(), geometry});
            v.active = int(steps.size());
            steps.push_back(Step{activeId_, params_, true, Step::LayerEnd, QString()});
        } else {
            activeStep(activeId_);
        }
    }
    if (v.active >= 0) steps.resize(size_t(v.active) + 1);
    return steps;
}

CoreImage AdjustModel::run(const std::vector<Step>& steps, const CoreImage& source, Chain& chain, size_t budgetBytes,
                           const std::atomic<int>& generation, int myGeneration, QStringList& notes, const RunContext& ctx) {
    // the signature of each stage: the steps up to it (a changed step changes every later signature)
    std::vector<QString> sigs;
    QString acc;
    for (const Step& s : steps) {
        acc += QString::number(int(s.kind)) + s.uid + s.id + QLatin1Char(s.enabled ? '+' : '-') + json(s.params);
        for (const Step& g : s.geometry) acc += QLatin1Char('/') + g.id + json(g.params);
        acc += QLatin1Char('|');
        sigs.push_back(acc);
    }
    // the last stage still valid (with its image kept)
    size_t start = 0;
    for (size_t k = std::min(chain.stages.size(), steps.size()); k > 0; --k) {
        bool same = true;
        for (size_t j = 0; j < k && same; ++j) same = chain.stages[j].signature == sigs[j];
        if (same && chain.stages[k - 1].image) {
            start = k;
            break;
        }
    }
    chain.stages.resize(start);
    Stage st;
    if (start > 0) st = chain.stages[start - 1];
    else st.image = source;
    for (size_t i = start; i < steps.size(); ++i) {
        if (generation.load() != myGeneration) return CoreImage();
        const Step& s = steps[i];
        st.signature = sigs[i];
        st.layerMask.reset();
        const QString layerName = s.params.value("name").isEmpty() ? L("レイヤー") : s.params.value("name");
        if (s.kind == Step::LayerBegin) {
            if (s.enabled) {
                QString e;
                const CoreImage src = layerSource(s, st.image, ctx, &e);
                st.below = st.image;
                st.inLayer = true;
                st.mask.reset();
                st.dead = !src;
                st.source = src;
                if (src) st.image = src;
                else notes << layerName + QStringLiteral(": ") + e;
            }
        } else if (s.kind == Step::LayerEnd) {
            if (s.enabled && st.inLayer) {
                CoreImage out;
                if (!st.dead) {
                    CoreImage above = st.image;
                    if (isCfa(above)) {  // a RAW file without its カラー現像 (switched off): developed to be blended
                        char err[256] = {0};
                        const CoreImage d = wrapImage(as_component_apply_masked("color.debayer", "{}", above.get(), nullptr, err, sizeof err));
                        if (d) above = d;
                    }
                    QString e;
                    st.layerMask = layerMaskOf(s.params, st.source && !isCfa(st.source) ? st.source : above, &e);
                    if (!e.isEmpty()) notes << layerName + QStringLiteral(": ") + e;
                    e.clear();
                    out = blendLayer(st.below, above, s.params, st.layerMask, &e);
                    if (!out) notes << layerName + QStringLiteral(": ") + e;
                }
                st.image = out ? out : st.below;
            }
            st.inLayer = st.dead = false;
            st.below.reset();
            st.source.reset();
        } else if (s.enabled && !st.dead) {
            const QByteArray id = s.id.toUtf8(), js = json(s.params).toUtf8();
            char err[1024] = {0};
            const QString name = Catalog::instance().name(s.id);
            if (ctx.onStep && s.id != QLatin1String("mask.clear")) ctx.onStep(name);
            // out of memory: the kept images of the earlier stages are let go (computed again when they are
            // needed) and the process is tried once more
            auto again = [&]() {
                if (!as_last_out_of_memory()) return false;
                for (Stage& sg : chain.stages) {
                    sg.image.reset();
                    sg.layerMask.reset();
                }
                err[0] = 0;
                return true;
            };
            if (as_component_is_mask_operation(id.constData()) == 1) {
                // a mask from the image as it is here ("mask.clear": no mask)
                st.mask = wrapImage(as_component_make_mask(id.constData(), js.constData(), st.image.get(), err, sizeof err));
                if (!st.mask && err[0] && again())
                    st.mask = wrapImage(as_component_make_mask(id.constData(), js.constData(), st.image.get(), err, sizeof err));
                if (!st.mask && err[0]) notes << name + QStringLiteral(": ") + QString::fromUtf8(err);
            } else {
                CoreImage out = wrapImage(
                    as_component_apply_masked(id.constData(), js.constData(), st.image.get(), st.mask.get(), err, sizeof err));
                if (!out && again())
                    out = wrapImage(as_component_apply_masked(id.constData(), js.constData(), st.image.get(), st.mask.get(), err,
                                                              sizeof err));
                const QString m = lastMessages();
                if (!m.isEmpty()) notes << (m.startsWith(name) ? m : name + QStringLiteral(": ") + m);
                if (out) {
                    st.image = out;
                    if (as_component_changes_geometry(id.constData()) == 1) st.mask.reset();  // the mask no longer fits
                    // a RAW file layer: its own image is the developed one (its star / brightness mask)
                    if (st.inLayer && s.id == QLatin1String("color.debayer")) st.source = out;
                } else {
                    notes << name + QStringLiteral(": ") + QString::fromUtf8(err);
                }
            }
        }
        chain.stages.push_back(st);
    }
    // memory: keep the last two stages (the active process and its input), drop the images of the
    // earliest beyond the budget
    size_t total = 0;
    for (size_t i = chain.stages.size(); i > 0; --i) {
        Stage& sg = chain.stages[i - 1];
        const bool shared = i >= 2 && chain.stages[i - 2].image == sg.image;  // disabled / mask step: no own memory
        if (!shared) total += bytesOf(sg.image);
        if (total > budgetBytes && i + 2 <= chain.stages.size()) sg.image.reset();
    }
    return st.image;
}

void AdjustModel::compute() {
    if (!original_) return;
    const int gen = ++generation_;
    View view;
    const std::vector<Step> steps = buildChain(&view);
    const CoreImage preview = originalPreview_, full = original_;
    QPointer<AdjustModel> me(this);
    // (the full chain says which process it computes: a long one is not taken for a hang; also one of an
    // earlier state, which the new one waits for)
    auto onStep = [me](const QString& name) {
        QMetaObject::invokeMethod(qApp, [me, name]() {
            if (me && me->busy_) me->setWorking(name);
        }, Qt::QueuedConnection);
    };
    const RunContext pctx{sizeOf(full), sizeOf(preview), layers_, {}}, fctx{sizeOf(full), sizeOf(full), layers_, onStep};
    std::shared_ptr<Chain> pchain = previewChain_, fchain = fullChain_;
    // the images kept to compute again from the middle: a quarter of the memory, but no more than a third of
    // what is free now (the result of 画像処理, other apps …)
    int keepMB = Catalog::instance().physicalMemoryMB() / 4;
    if (const int freeMB = as_memory_for_work_mb(); freeMB > 0) keepMB = std::min(keepMB, freeMB / 3);
    const size_t budget = size_t(std::clamp(keepMB, 256, 6144)) << 20;
    const QString display = display_, activeId = activeId_;
    const QHash<QString, QString> params = params_;
    const Mode md = mode();
    setBusy(true);
    QPointer<AdjustModel> self(this);
    std::atomic<int>* generation = &generation_;
    (void)QtConcurrent::run([=]() {
        QStringList notes;
        Shown sp;
        {
            QMutexLocker l(&gPreviewLock);
            if (!self || generation->load() != gen) return;
            if (!run(steps, preview, *pchain, size_t(320) << 20, *generation, gen, notes, pctx)) return;
            sp = prepare(*pchain, preview, view, md, false, display, activeId, params, notes);
        }
        QMetaObject::invokeMethod(qApp, [self, sp, gen]() {
            if (self && self->generation_.load() == gen) self->publish(sp);
            else { delete sp.afterHandle; delete sp.beforeHandle; delete sp.maskHandle; }
        }, Qt::QueuedConnection);
        auto done = [self, gen]() {
            QMetaObject::invokeMethod(qApp, [self, gen]() {
                if (self && self->generation_.load() == gen) self->setBusy(false);
            }, Qt::QueuedConnection);
        };
        if (preview == full) return done();
        // then the full image, once the settings rest (a slider being dragged does not start it)
        for (int k = 0; k < 10; ++k) {
            QThread::msleep(40);
            if (generation->load() != gen) return;
        }
        QStringList fullNotes;
        Shown sf;
        {
            QMutexLocker l(&gFullLock);
            if (!self || generation->load() != gen) return;
            if (!run(steps, full, *fchain, budget, *generation, gen, fullNotes, fctx)) return;
            if (generation->load() != gen) return;
            sf = prepare(*fchain, full, view, md, true, display, activeId, params, fullNotes);
        }
        QMetaObject::invokeMethod(qApp, [self, sf, gen]() {
            if (!self || self->generation_.load() != gen) {
                delete sf.afterHandle;
                delete sf.beforeHandle;
                delete sf.maskHandle;
                return;
            }
            self->publish(sf);
            self->setBusy(false);
        }, Qt::QueuedConnection);
    });
}

AdjustModel::Shown AdjustModel::prepare(Chain& chain, const CoreImage& source, const View& view, Mode mode, bool full,
                                        const QString& display, const QString& activeId,
                                        const QHash<QString, QString>& params, const QStringList& notes) {
    Shown s;
    s.full = full;
    s.notes = notes;
    const auto& st = chain.stages;
    const int active = view.active;
    CoreImage input, out, mask;
    if (active < 0 || size_t(active) >= st.size()) {
        out = st.empty() ? source : st.back().image;
        input = source;
    } else {
        input = view.before >= 0 && size_t(view.before) < st.size() ? st[size_t(view.before)].image : source;
        out = st[size_t(active)].image;
        mask = view.layerMask ? st[size_t(active)].layerMask : st[size_t(active)].mask;
        if (!input) input = source;  // dropped for memory (not expected: the last two are kept)
    }
    if (!out) out = input;
    s.input = input;
    // a process inside a layer: the layer blended onto the image below, before and after (its histogram and
    // curves stay the layer's own); the layer's mask shown in red
    CoreImage shownIn = input, shownOut = out;
    if (view.blendLayer && active >= 0 && size_t(active) < st.size()) {
        const Stage& a = st[size_t(active)];
        if (a.inLayer && !a.dead && a.below) {
            const CoreImage from = a.source && !isCfa(a.source) ? a.source : out;
            const QString key = json(view.layer) + QString::number(quintptr(from.get()));
            if (key != chain.layerMaskKey) {
                QString e;
                chain.layerMask = layerMaskOf(view.layer, from, &e);
                chain.layerMaskKey = key;
            }
            QString e;
            if (!isCfa(out))
                if (const CoreImage b = blendLayer(a.below, out, view.layer, chain.layerMask, &e)) shownOut = b;
            if (!isCfa(input))
                if (const CoreImage b = blendLayer(a.below, input, view.layer, chain.layerMask, &e)) shownIn = b;
            if (!mask) mask = chain.layerMask;
        }
    }
    s.after = shownOut;
    s.before = shownIn;
    QThread* main = qApp->thread();
    ASDisplayStretch shownStretch{};
    if (mode == Mode::Result) {
        shownStretch = stretchFor(shownOut, display);
        s.afterHandle = new ImageHandle(shownOut, AS_PREVIEW_COLOR, shownStretch, 2400);
        s.beforeHandle = new ImageHandle(shownIn, AS_PREVIEW_COLOR, stretchFor(shownIn, display), 2400);
    } else {
        const ASDisplayStretch in = stretchFor(shownIn, display);
        shownStretch = in;
        s.beforeHandle = new ImageHandle(shownIn, AS_PREVIEW_COLOR, in, 2400);
        s.afterHandle = new ImageHandle(shownOut, AS_PREVIEW_COLOR,
                                        mode == Mode::Geometry ? stretchFor(shownOut, display) : outputStretch(shownOut, in, display),
                                        mode == Mode::Geometry ? 800 : 2400);
    }
    s.afterHandle->moveToThread(main);
    s.beforeHandle->moveToThread(main);
    if (mask && mode != Mode::Geometry) {
        s.mask = mask;
        ASDisplayStretch lin{};
        as_image_display_stretch(mask.get(), AS_PREVIEW_COLOR, AS_STRETCH_LINEAR, &lin);
        s.maskHandle = new ImageHandle(mask, AS_PREVIEW_COLOR, lin, 2400);
        s.maskHandle->moveToThread(main);
    }
    s.note = (shownStretch.linear == 1 ? L("値のまま表示")
              : shownStretch.camera == 1 ? L("RAW をカメラの仕上がりに近い見え方で表示")
                                         : L("リニア画像のため表示用に引き伸ばし")) +
             (as_image_display_camera_wb((mode == Mode::Result ? out : input).get()) == 1
                  ? L("・カメラの色で表示（データは未補正）")
                  : QString());
    if (!full) {  // the histograms and curves come from the preview (quick)
        s.histogram = histogramOf(mode == Mode::Process || mode == Mode::Result ? out : input);
        if (active >= 0) {
            s.inputHistogram = histogramOf(input);
            if (mode == Mode::Process) {
                const QByteArray id = activeId.toUtf8(), js = json(params).toUtf8();
                std::vector<float> c(kBins);
                QVariantList curves;
                for (int ch = 0; ch < 4; ++ch) {
                    QVariantList list;
                    if (as_component_transfer_curve(id.constData(), js.constData(), input.get(), ch, kBins, c.data()) == 1)
                        for (float v : c) list << double(v);
                    curves << QVariant(list);
                }
                if (!curves[0].toList().isEmpty()) s.curves = curves;
            }
            if (s.curves.isEmpty()) s.curves << QVariant(QVariantList());  // no curve (a list, so it replaces)
        }
    }
    return s;
}

void AdjustModel::publish(const Shown& s) {
    afterImage_ = s.after;
    beforeImage_ = s.before;
    inputImage_ = s.input ? s.input : s.before;
    maskData_ = s.mask;
    if (!s.full) inputPreview_ = inputImage_;
    afterIsFull_ = s.full;
    setMessage(s.notes.join(QLatin1Char('\n')));
    if (!s.histogram.isEmpty()) histogram_ = s.histogram;
    if (!s.full) {
        inputHistogram_ = s.inputHistogram;
        curves_ = s.curves.size() == 4 ? s.curves : QVariantList();
    }
    displayNote_ = s.note;
    for (ImageHandle* h : {s.afterHandle, s.beforeHandle, s.maskHandle}) {
        if (!h) continue;
        h->setParent(this);
        QQmlEngine::setObjectOwnership(h, QQmlEngine::CppOwnership);
    }
    if (after_) after_->deleteLater();
    if (before_) before_->deleteLater();
    if (mask_) mask_->deleteLater();
    after_ = s.afterHandle;
    before_ = s.beforeHandle;
    mask_ = s.maskHandle;
    emit resultChanged();
    if (!s.full && original_ != originalPreview_ && status_.isEmpty()) setStatus(L("全体を計算中…"));
    if (s.full && status_ == L("全体を計算中…")) setStatus(QString());
}

void AdjustModel::redisplay() { schedule(); }

void AdjustModel::setBusy(bool b) {
    if (!b) setWorking(QString());
    if (b == busy_) return;
    busy_ = b;
    emit busyChanged();
}

QString AdjustModel::working() const {
    if (workingStep_.isEmpty()) return QString();
    const qint64 sec = workingSince_.isValid() ? workingSince_.elapsed() / 1000 : 0;
    return sec >= 2 ? L("原寸で計算中：%@（%@ 秒）", workingStep_, int(sec)) : L("原寸で計算中：%@", workingStep_);
}

void AdjustModel::setWorking(const QString& step) {
    if (step == workingStep_ && !step.isEmpty()) return;
    workingStep_ = step;
    workingSince_.start();
    if (!workingTimer_) {
        workingTimer_ = new QTimer(this);
        workingTimer_->setInterval(1000);
        connect(workingTimer_, &QTimer::timeout, this, &AdjustModel::workingChanged);
    }
    if (step.isEmpty()) workingTimer_->stop();
    else workingTimer_->start();
    emit workingChanged();
}

void AdjustModel::setStatus(const QString& s) {
    if (s == status_) return;
    status_ = s;
    emit statusTextChanged();
}

void AdjustModel::setMessage(const QString& s) {
    if (s == message_) return;
    message_ = s;
    emit messageChanged();
}

void AdjustModel::setCompare(const QString& c) {
    if (c == compare_) return;
    compare_ = c;
    emit displayChanged();
}

void AdjustModel::setDisplay(const QString& d) {
    if (d == display_) return;
    display_ = d;
    QSettings().setValue(QStringLiteral("adjustDisplay"), d);
    emit displayChanged();
    redisplay();
}

void AdjustModel::setCameraColors(bool on) {
    if (on == cameraColors_) return;
    cameraColors_ = on;
    QSettings().setValue(QStringLiteral("cameraWBDisplay"), on);
    as_preview_set_camera_wb(on ? 1 : 0);
    emit displayChanged();
    // the cached images keep their display; compute the shown ones again
    previewChain_ = std::make_shared<Chain>();
    fullChain_ = std::make_shared<Chain>();
    redisplay();
}

void AdjustModel::setShowMask(bool on) {
    if (on == showMask_) return;
    showMask_ = on;
    emit displayChanged();
}

void AdjustModel::hover(int x, int y) {
    const bool before = mode() == Mode::Mask || mode() == Mode::Geometry ||
                        (mode() == Mode::Process && compare_ == QLatin1String("before"));
    ImageHandle* h = before ? before_.data() : after_.data();
    const QString t = h && x >= 0 ? pixelText(h->image().get(), x, y) : QString();
    if (t == hoverText_) return;
    hoverText_ = t;
    emit hoverTextChanged();
}

// ---------------------------------------------------------------- export

namespace {
// the image as shown with 16 bits a channel: rendered like the 16 bit TIFF (as on the Mac)
QImage rendered16(const CoreImage& img) {
    QTemporaryDir dir;
    const QByteArray file = QFile::encodeName(dir.filePath(QStringLiteral("export.tif")));
    char err[512] = {0};
    if (!dir.isValid() || as_image_save_tiff(img.get(), file.constData(), 16, 1, err, sizeof err) != 1) return QImage();
    const CoreImage shown = loadImage(QString::fromUtf8(file), nullptr);
    if (!shown) return QImage();
    const QSize z = sizeOf(shown);
    QImage q(z, QImage::Format_RGBX64);
    if (q.isNull()) return q;
    std::vector<uint8_t> argb(size_t(z.width()) * size_t(z.height()) * 8);
    if (as_image_get_argb64be(shown.get(), argb.data(), z.width() * 8) != 1) return QImage();
    for (int y = 0; y < z.height(); ++y) {
        const uint8_t* p = argb.data() + size_t(y) * size_t(z.width()) * 8;
        auto* o = reinterpret_cast<QRgba64*>(q.scanLine(y));
        for (int x = 0; x < z.width(); ++x, p += 8)
            o[x] = QRgba64::fromRgba64(quint16(p[2] << 8 | p[3]), quint16(p[4] << 8 | p[5]), quint16(p[6] << 8 | p[7]), 65535);
    }
    return q;
}
}  // namespace

bool AdjustModel::exportImage(const QUrl& url, const QString& format, int depth, bool asShown, int quality, int longSide) {
    if (!original_) return false;
    if (!activeId_.isEmpty()) leaveActive();
    const QString ext = format == QLatin1String("tiff") ? QStringLiteral("tif") : format;
    const FileAccess::Output out = FileAccess::output(url, suggestedName(ext));
    const QString path = out.path;
    const QString shownName = FileAccess::displayName(url);
    setStatus(L("書き出しています…"));
    setBusy(true);
    View view;
    const std::vector<Step> steps = buildChain(&view);
    const CoreImage full = original_;
    const RunContext ctx{sizeOf(full), sizeOf(full), layers_, {}};
    const CoreImage ready = afterIsFull_ && activeId_.isEmpty() ? afterImage_ : CoreImage();
    const QString display = display_;
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([=]() {
        CoreImage img = ready;
        if (!img) {
            Chain chain;
            std::atomic<int> g{0};
            QStringList notes;
            img = run(steps, full, chain, 0, g, 0, notes, ctx);
        }
        QString error;
        bool ok = false;
        char err[1024] = {0};
        const QByteArray p = path.toUtf8();
        if (img && longSide > 0) {
            const QSize z = sizeOf(img);
            if (const int side = std::max(z.width(), z.height()); side > longSide) {
                const double k = double(longSide) / side;
                CoreImage flat = img;
                if (isCfa(img))  // (a mosaic cannot be made smaller: developed first)
                    flat = wrapImage(as_image_preview(img.get(), longSide));
                img = isCfa(img) ? flat : wrapImage(as_image_resize(img.get(), std::max(1, int(std::lround(z.width() * k))),
                                                                    std::max(1, int(std::lround(z.height() * k)))));
            }
        }
        if (!img) {
            error = L("画像を作れません");
        } else if (format == QLatin1String("tiff")) {
            ok = as_image_save_tiff(img.get(), p.constData(), depth, asShown ? 1 : 0, err, sizeof err) == 1;
        } else if (format == QLatin1String("fits")) {
            ok = as_image_export_fits(img.get(), p.constData(), depth, asShown ? 1 : 0, err, sizeof err) == 1;
        } else {  // png / jpg / bmp: as shown
            ImageHandle h(img, AS_PREVIEW_COLOR, stretchFor(img, display), 16);
            QImage q;
            if (format == QLatin1String("png") && depth == 16) {
                // rendered as the 16 bit TIFF, then written as PNG
                q = rendered16(img);
            } else {
                q = h.renderRegion(0, 0, h.width(), h.height(), h.width(), h.height()).convertToFormat(QImage::Format_RGB888);
            }
            // (the format by name: the file of another app's document may have no extension)
            const char* kind = format == QLatin1String("png") ? "PNG" : format == QLatin1String("bmp") ? "BMP" : "JPG";
            ok = !q.isNull() && q.save(path, kind, format == QLatin1String("jpg") ? quality : -1);
            if (!ok) error = L("保存できません: %@", shownName);
        }
        if (!ok && error.isEmpty()) error = QString::fromUtf8(err);
        // (Android: copied into the document chosen; iPhone / iPad: "ファイルに保存")
        if (ok) ok = FileAccess::finish(out, &error);
        QMetaObject::invokeMethod(qApp, [self, ok, error, shownName]() {
            if (!self) return;
            self->setBusy(false);
            if (ok) self->setStatus(L("保存しました: %@", shownName));
            else {
                self->setStatus(QString());
                self->setMessage(L("エラー: %@", error));
            }
        }, Qt::QueuedConnection);
    });
    return true;
}
