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
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>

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
    return QJsonObject{{"id", it.uid},          {"componentId", it.componentId}, {"title", it.title},
                       {"params", params},      {"enabled", it.enabled},         {"failed", it.failed},
                       {"children", children}};
}

AdjustModel::Item itemFromJson(const QJsonObject& o) {
    AdjustModel::Item it;
    it.uid = o.value("id").toString();
    if (QUuid(it.uid).isNull()) it.uid = newUid();
    it.componentId = o.value("componentId").toString();
    it.title = o.value("title").toString();
    const QJsonObject params = o.value("params").toObject();
    for (auto p = params.constBegin(); p != params.constEnd(); ++p) it.params.insert(p.key(), p.value().toString());
    it.enabled = o.value("enabled").toBool(true);
    it.failed = o.value("failed").toBool(false);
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

}  // namespace

// ================================================================ the model

AdjustModel::AdjustModel(QObject* parent) : QObject(parent) {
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
    const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    if (path.isEmpty()) return;
    if (!activeId_.isEmpty()) leaveActive();
    const bool document = QFileInfo(path).suffix().toLower() == QLatin1String("astrostudio");
    setStatus(L("読み込み中…"));
    setBusy(true);
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([self, path, document]() {
        QString error, json;
        CoreImage img;
        if (document) {
            char* text = nullptr;
            char err[1024] = {0};
            img = wrapImage(as_document_load(path.toUtf8().constData(), &text, err, sizeof err));
            if (text) json = QString::fromUtf8(text);
            as_string_free(text);
            if (!img) error = QString::fromUtf8(err);
        } else {
            img = loadImage(path, &error);
        }
        QMetaObject::invokeMethod(
            qApp,
            [self, img, error, path, json, document]() {
                if (!self) return;
                self->setBusy(false);
                if (!img) {
                    self->setStatus(QString());
                    self->setMessage(L("読み込めません: %@", error));
                    return;
                }
                if (!document) {
                    self->source_ = path;
                    self->start(img, QFileInfo(path).fileName(), {}, QString());
                    return;
                }
                const QJsonObject doc = QJsonDocument::fromJson(json.toUtf8()).object();
                std::vector<Item> items;
                bool layers = false;
                for (const QJsonValue& v : doc.value("items").toArray()) {
                    Item it = itemFromJson(v.toObject());
                    if (isLayer(it.componentId)) layers = true;
                    items.push_back(it);
                }
                const QString d = doc.value("display").toString();
                if (d == QLatin1String("automatic") || d == QLatin1String("stretch") || d == QLatin1String("asIs"))
                    self->display_ = d;
                self->source_ = doc.value("source").toString();
                const QString title = doc.value("title").toString();
                self->start(img, title.isEmpty() ? QFileInfo(path).fileName() : title, std::move(items), path);
                if (layers)
                    self->setMessage(L("レイヤーは Windows / Linux 版ではまだ使えません（計算から外して表示しています）"));
            },
            Qt::QueuedConnection);
    });
}

void AdjustModel::openImage(ImageHandle* image, const QString& title) {
    if (!image || !image->image()) return;
    if (!activeId_.isEmpty()) leaveActive();
    source_.clear();
    start(image->image(), title, {}, QString());
}

void AdjustModel::start(CoreImage image, const QString& title, std::vector<Item> items, const QString& document) {
    ++generation_;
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

void AdjustModel::saveDocument(const QUrl& url) {
    if (!original_) return;
    QString path = url.isEmpty() ? documentPath_ : (url.isLocalFile() ? url.toLocalFile() : url.toString());
    if (path.isEmpty()) return;
    if (!path.endsWith(QLatin1String(".astrostudio"), Qt::CaseInsensitive)) path += QStringLiteral(".astrostudio");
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
        char err[1024] = {0};
        const bool ok = as_document_save(path.toUtf8().constData(), json.constData(), orig.get(),
                                         reinterpret_cast<const uint8_t*>(jpeg.constData()), int(jpeg.size()), err,
                                         sizeof err) == 1;
        const QString error = QString::fromUtf8(err);
        QMetaObject::invokeMethod(qApp, [self, ok, error, path]() {
            if (!self) return;
            self->setBusy(false);
            if (ok) {
                self->documentPath_ = path;
                emit self->imageChanged();
                self->setStatus(L("保存しました: %@", QFileInfo(path).fileName()));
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

QString AdjustModel::summary(const Item& it) const {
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
                            {"failed", it.failed}};
    };
    for (const Item& it : items_) {
        row(it, nullptr);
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

void AdjustModel::setTarget(const QString& uid) {
    const Item* t = uid.isEmpty() ? nullptr : find(uid);
    const QString v = t && isMaskOp(t->componentId) ? uid : QString();
    if (v == target_) return;
    target_ = v;
    emit itemsChanged();
}

bool AdjustModel::activeInMask() const {
    if (activeId_.isEmpty() || isMaskOp(activeId_) || isGeometry(activeId_)) return false;
    if (!editingId_.isEmpty()) {
        const Item* parent = nullptr;
        const_cast<AdjustModel*>(this)->find(editingId_, const_cast<Item**>(&parent));
        return parent != nullptr;
    }
    return !target_.isEmpty();
}

QString AdjustModel::activeTitle() const {
    if (activeId_.isEmpty()) return QString();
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
    if (Catalog::instance().component(componentId).value("acceptsBayer").toBool()) return false;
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
    begin(QStringLiteral("geometry.crop"), {}, Catalog::instance().name(QStringLiteral("geometry.crop")));
}

void AdjustModel::begin(const QString& componentId, const QHash<QString, QString>& preset, const QString& title) {
    activeId_ = componentId;
    editingId_.clear();
    activeTitle_ = title;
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
    if (isLayer(it->componentId)) {
        setMessage(L("レイヤーは Windows / Linux 版ではまだ使えません"));
        return;
    }
    activeId_ = it->componentId;
    editingId_ = uid;
    activeTitle_ = it->title;
    params_ = defaults(it->componentId);
    for (auto p = it->params.constBegin(); p != it->params.constEnd(); ++p) params_.insert(p.key(), p.value());
    if (isMaskOp(it->componentId)) {
        target_ = uid;
        setMaskTool(params_.value("shape") == QLatin1String("brush") ? QStringLiteral("paint") : QStringLiteral("shape"));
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
    bool changedParams = !editingId_.isEmpty() || isMaskOp(activeId_);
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
    const CoreImage img = beforeImage_;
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

// ---------------------------------------------------------------- the history

void AdjustModel::toggle(const QString& uid) {
    Item* it = find(uid, nullptr);
    if (!it) return;
    it->enabled = !it->enabled;
    historyChanged();
}

void AdjustModel::remove(const QString& uid) {
    if (uid == editingId_) endActive();
    for (size_t i = 0; i < items_.size(); ++i) {
        if (items_[i].uid == uid) {
            items_.erase(items_.begin() + long(i));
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
    target_.clear();
    selection_.clear();
    emit selectionChanged();
    historyChanged();
}

void AdjustModel::moveRow(int from, int to) {
    // the rows as (top index, child index or -1)
    std::vector<std::pair<int, int>> rows;
    for (int i = 0; i < int(items_.size()); ++i) {
        rows.push_back({i, -1});
        for (int c = 0; c < int(items_[size_t(i)].children.size()); ++c) rows.push_back({i, c});
    }
    if (from < 0 || from >= int(rows.size()) || to < 0 || to > int(rows.size()) || to == from || to == from + 1) return;
    const auto src = rows[size_t(from)];
    // where it goes: before the row `to` (inside a mask when that row is inside one)
    int destTop = to < int(rows.size()) ? rows[size_t(to)].first : int(items_.size());
    int destChild = to < int(rows.size()) ? rows[size_t(to)].second : -1;
    Item moving = src.second < 0 ? items_[size_t(src.first)] : items_[size_t(src.first)].children[size_t(src.second)];
    const bool topOnly = isMaskOp(moving.componentId) || isGeometry(moving.componentId) || isLayer(moving.componentId);
    if (topOnly && destChild >= 0) destChild = -1;  // masks stay on the top level (before the mask it was dropped in)
    // a process dropped right below a mask without processes goes into it
    if (!topOnly && destChild < 0 && to > 0 && to <= int(rows.size())) {
        const auto prev = rows[size_t(to - 1)];
        if (prev.second < 0 && isMaskOp(items_[size_t(prev.first)].componentId) &&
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
        if (!it.enabled || isLayer(it.componentId)) continue;
        add(it.componentId, it.params);
        if (isMaskOp(it.componentId)) {
            for (const Item& c : it.children)
                if (c.enabled) add(c.componentId, c.params);
            add(QStringLiteral("mask.clear"), {});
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
        if (isLayer(it.componentId)) continue;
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
    QFile f(url.toLocalFile());
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    return true;
}

bool AdjustModel::importLibrary(const QUrl& url) {
    QFile f(url.toLocalFile());
    if (!f.open(QIODevice::ReadOnly)) return false;
    QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    if (o.value("name").toString().isEmpty() || !o.value("items").isArray()) {
        setMessage(L("処理セットのファイルではありません: ") + QFileInfo(f.fileName()).fileName());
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
        QMetaObject::invokeMethod(qApp, [self, result, failure, name, count]() {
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
    changed();
}

QStringList AdjustModel::files(int, const QString& key) const {
    return params_.value(key).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

void AdjustModel::addFiles(int, const QString& key, const QVariantList& urls) {
    QStringList list = files(0, key);
    for (const QString& p : expandImageFiles(urls))
        if (!list.contains(p)) list << p;
    setValue(0, key, list.join(QLatin1Char('\n')));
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

std::vector<AdjustModel::Step> AdjustModel::buildChain(int* activeIndex) const {
    std::vector<Step> steps;
    *activeIndex = -1;
    const bool fresh = !activeId_.isEmpty() && editingId_.isEmpty();
    const bool intoMask = fresh && !target_.isEmpty() && !isMaskOp(activeId_) && !isGeometry(activeId_);
    auto activeStep = [&]() {
        *activeIndex = int(steps.size());
        steps.push_back(Step{activeId_, params_, true});
    };
    auto add = [&](const Item& it, bool parentOn) {
        if (it.uid == editingId_ && !editingId_.isEmpty()) {
            *activeIndex = int(steps.size());
            steps.push_back(Step{it.componentId, params_, true});
        } else {
            steps.push_back(Step{it.componentId, it.params, it.enabled && parentOn});
        }
    };
    for (const Item& it : items_) {
        if (isLayer(it.componentId)) continue;  // not on Windows / Linux yet
        add(it, true);
        if (isMaskOp(it.componentId)) {
            for (const Item& c : it.children) add(c, it.enabled || it.uid == editingId_);
            if (intoMask && it.uid == target_) activeStep();
            steps.push_back(Step{QStringLiteral("mask.clear"), {}, it.enabled || it.uid == editingId_});
        }
        if (*activeIndex >= 0) break;  // nothing after the active process is needed
    }
    if (fresh && *activeIndex < 0) activeStep();
    if (*activeIndex >= 0) steps.resize(size_t(*activeIndex) + 1);
    return steps;
}

CoreImage AdjustModel::run(const std::vector<Step>& steps, const CoreImage& source, Chain& chain, size_t budgetBytes,
                           const std::atomic<int>& generation, int myGeneration, QStringList& notes) {
    // the signature of each stage: the steps up to it (a changed step changes every later signature)
    std::vector<QString> sigs;
    QString acc;
    for (const Step& s : steps) {
        acc += s.id + QLatin1Char(s.enabled ? '+' : '-') + json(s.params) + QLatin1Char('|');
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
    CoreImage cur = start > 0 ? chain.stages[start - 1].image : source;
    CoreImage mask = start > 0 ? chain.stages[start - 1].mask : CoreImage();
    for (size_t i = start; i < steps.size(); ++i) {
        if (generation.load() != myGeneration) return CoreImage();
        const Step& s = steps[i];
        if (s.enabled) {
            const QByteArray id = s.id.toUtf8(), js = json(s.params).toUtf8();
            char err[1024] = {0};
            const QString name = Catalog::instance().name(s.id);
            if (as_component_is_mask_operation(id.constData()) == 1) {
                // a mask from the image as it is here ("mask.clear": no mask)
                mask = wrapImage(as_component_make_mask(id.constData(), js.constData(), cur.get(), err, sizeof err));
                if (!mask && err[0]) notes << name + QStringLiteral(": ") + QString::fromUtf8(err);
            } else {
                CoreImage out = wrapImage(
                    as_component_apply_masked(id.constData(), js.constData(), cur.get(), mask.get(), err, sizeof err));
                const QString m = lastMessages();
                if (!m.isEmpty()) notes << (m.startsWith(name) ? m : name + QStringLiteral(": ") + m);
                if (out) {
                    cur = out;
                    if (as_component_changes_geometry(id.constData()) == 1) mask.reset();  // the mask no longer fits
                } else {
                    notes << name + QStringLiteral(": ") + QString::fromUtf8(err);
                }
            }
        }
        chain.stages.push_back(Stage{sigs[i], cur, mask});
    }
    // memory: keep the last two stages (the active process and its input), drop the images of the
    // earliest beyond the budget
    size_t total = 0;
    for (size_t i = chain.stages.size(); i > 0; --i) {
        Stage& st = chain.stages[i - 1];
        const bool shared = i >= 2 && chain.stages[i - 2].image == st.image;  // disabled / mask step: no own memory
        if (!shared) total += bytesOf(st.image);
        if (total > budgetBytes && i + 2 <= chain.stages.size()) st.image.reset();
    }
    return cur;
}

void AdjustModel::compute() {
    if (!original_) return;
    const int gen = ++generation_;
    int active = -1;
    const std::vector<Step> steps = buildChain(&active);
    const CoreImage preview = originalPreview_, full = original_;
    std::shared_ptr<Chain> pchain = previewChain_, fchain = fullChain_;
    const size_t budget = size_t(std::clamp(Catalog::instance().physicalMemoryMB() / 4, 512, 6144)) << 20;
    const QString display = display_, activeId = activeId_;
    const QHash<QString, QString> params = params_;
    const Mode md = mode();
    setBusy(true);
    QPointer<AdjustModel> self(this);
    std::atomic<int>* generation = &generation_;
    (void)QtConcurrent::run([=]() {
        QStringList notes;
        {
            QMutexLocker l(&gPreviewLock);
            if (!self || generation->load() != gen) return;
            if (!run(steps, preview, *pchain, size_t(320) << 20, *generation, gen, notes)) return;
        }
        Shown sp = prepare(*pchain, preview, active, md, false, display, activeId, params, notes);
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
        {
            QMutexLocker l(&gFullLock);
            if (!self || generation->load() != gen) return;
            if (!run(steps, full, *fchain, budget, *generation, gen, fullNotes)) return;
        }
        if (generation->load() != gen) return;
        Shown sf = prepare(*fchain, full, active, md, true, display, activeId, params, fullNotes);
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

AdjustModel::Shown AdjustModel::prepare(const Chain& chain, const CoreImage& source, int active, Mode mode, bool full,
                                        const QString& display, const QString& activeId,
                                        const QHash<QString, QString>& params, const QStringList& notes) {
    Shown s;
    s.full = full;
    s.notes = notes;
    const auto& st = chain.stages;
    CoreImage input, out, mask;
    if (active < 0) {
        out = st.empty() ? source : st.back().image;
        input = source;
    } else {
        input = active > 0 ? st[size_t(active) - 1].image : source;
        out = st[size_t(active)].image;
        mask = st[size_t(active)].mask;
        if (!input) input = source;  // dropped for memory (not expected: the last two are kept)
    }
    if (!out) out = input;
    s.after = out;
    s.before = input;
    QThread* main = qApp->thread();
    ASDisplayStretch shownStretch{};
    if (mode == Mode::Result) {
        shownStretch = stretchFor(out, display);
        s.afterHandle = new ImageHandle(out, AS_PREVIEW_COLOR, shownStretch, 2400);
        s.beforeHandle = new ImageHandle(input, AS_PREVIEW_COLOR, stretchFor(input, display), 2400);
    } else {
        const ASDisplayStretch in = stretchFor(input, display);
        shownStretch = in;
        s.beforeHandle = new ImageHandle(input, AS_PREVIEW_COLOR, in, 2400);
        s.afterHandle = new ImageHandle(out, AS_PREVIEW_COLOR,
                                        mode == Mode::Geometry ? stretchFor(out, display) : outputStretch(out, in, display),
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
    s.note = (shownStretch.linear == 1 ? L("値のまま表示") : L("リニア画像のため表示用に引き伸ばし")) +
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
    maskData_ = s.mask;
    if (!s.full) inputPreview_ = s.before;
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
    if (b == busy_) return;
    busy_ = b;
    emit busyChanged();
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

bool AdjustModel::exportImage(const QUrl& url, const QString& format, bool asShown) {
    if (!original_) return false;
    if (!activeId_.isEmpty()) leaveActive();
    const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    setStatus(L("書き出しています…"));
    setBusy(true);
    int active = -1;
    const std::vector<Step> steps = buildChain(&active);
    const CoreImage full = original_;
    const CoreImage ready = afterIsFull_ && activeId_.isEmpty() ? afterImage_ : CoreImage();
    const QString display = display_;
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([=]() {
        CoreImage img = ready;
        if (!img) {
            Chain chain;
            std::atomic<int> g{0};
            QStringList notes;
            img = run(steps, full, chain, 0, g, 0, notes);
        }
        QString error;
        bool ok = false;
        char err[1024] = {0};
        const QByteArray p = path.toUtf8();
        if (format == QLatin1String("tiff16") || format == QLatin1String("tiff32")) {
            ok = as_image_save_tiff(img.get(), p.constData(), format == QLatin1String("tiff16") ? 16 : 32,
                                    asShown ? 1 : 0, err, sizeof err) == 1;
        } else if (format == QLatin1String("fits")) {
            ok = as_image_export_fits(img.get(), p.constData(), -32, asShown ? 1 : 0, err, sizeof err) == 1;
        } else {  // png / jpg / bmp: as shown, 8 bit
            ImageHandle h(img, AS_PREVIEW_COLOR, stretchFor(img, display), 16);
            const QImage q = h.renderRegion(0, 0, h.width(), h.height(), h.width(), h.height());
            ok = !q.isNull() && q.convertToFormat(QImage::Format_RGB888).save(path, nullptr, 95);
            if (!ok) error = L("保存できません: %@", path);
        }
        if (!ok && error.isEmpty()) error = QString::fromUtf8(err);
        QMetaObject::invokeMethod(qApp, [self, ok, error, path]() {
            if (!self) return;
            self->setBusy(false);
            if (ok) self->setStatus(L("保存しました: %@", QFileInfo(path).fileName()));
            else {
                self->setStatus(QString());
                self->setMessage(L("エラー: %@", error));
            }
        }, Qt::QueuedConnection);
    });
    return true;
}
