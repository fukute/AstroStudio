#include "LiveStackModel.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlEngine>
#include <QSettings>
#include <QThread>
#include <QtConcurrent>
#include <algorithm>
#include <cmath>

#include "FileAccess.h"
#include "I18n.h"
#include "KeepAwake.h"
#include "Sites.h"

// ---------------------------------------------------------------- the core's stacker

class LiveStacker {
public:
    static std::shared_ptr<LiveStacker> create(const QString& json, QString* error) {
        char err[512] = {0};
        ASLive* h = as_live_create(json.toUtf8().constData(), err, sizeof err);
        if (!h) {
            if (error) *error = QString::fromUtf8(err);
            return nullptr;
        }
        return std::shared_ptr<LiveStacker>(new LiveStacker(h));
    }
    ~LiveStacker() { as_live_free(h_); }
    LiveStackModel::Report addFile(const QString& path) {
        char* p = nullptr;
        as_live_add_file(h_, path.toUtf8().constData(), &p);
        return LiveStackModel::reportFrom(p, QFileInfo(path).fileName());
    }
    LiveStackModel::Report add(const CoreImage& img, const QString& name) {
        char* p = nullptr;
        as_live_add_image(h_, img.get(), name.toUtf8().constData(), &p);
        return LiveStackModel::reportFrom(p, name);
    }
    CoreImage snapshot() const { return wrapImage(as_live_snapshot(h_)); }
    int stacked() const { return as_live_stacked(h_); }
    int rejected() const { return as_live_rejected(h_); }
    double exposure() const { return as_live_exposure(h_); }
    void reset() { as_live_reset(h_); }

private:
    explicit LiveStacker(ASLive* h) : h_(h) {}
    ASLive* h_;
};

LiveStackModel::Report LiveStackModel::reportFrom(char* json, const QString& name) {
    Report r;
    r.name = name;
    if (!json) {
        r.reason = L("処理できません");
        return r;
    }
    const QJsonObject o = QJsonDocument::fromJson(QByteArray(json)).object();
    as_string_free(json);
    if (o.isEmpty()) {
        r.reason = L("処理できません");
        return r;
    }
    r.accepted = o.value("accepted").toDouble() != 0 || o.value("accepted").toBool();
    r.reason = o.value("reason").toString();
    if (!o.value("name").toString().isEmpty()) r.name = o.value("name").toString();
    r.stars = o.value("stars").toInt();
    r.fwhm = o.value("fwhm").toDouble();
    r.dx = o.value("dx").toDouble();
    r.dy = o.value("dy").toDouble();
    r.rotation = o.value("rotation").toDouble();
    r.background = o.value("background").toDouble();
    r.seconds = o.value("seconds").toDouble();
    r.exposure = o.value("exposure").toDouble();
    return r;
}

namespace {

const char* kOutputFolder = "LiveStack";

// settings kept between runs (key -> QSettings key)
const std::pair<const char*, const char*> kStored[] = {
    {"exposureSeconds", "live/exposure"}, {"objectName", "live/object"},   {"captureFolder", "live/captureFolder"},
    {"indiEnabled", "indi/enabled"},      {"indiHost", "indi/host"},       {"indiPort", "indi/port"},
    {"zwoLibrary", "zwo/library"},        {"playerOneLibrary", "playerone/library"}, {"sdkFolder", "sdk/folder"},
    {"alpacaEnabled", "alpaca/enabled"},  {"alpacaHost", "alpaca/host"},   {"alpacaPort", "alpaca/port"},
    {"source", "live/source"},       {"cameraId", "live/camera"}};

QVariantList histogramOf(const CoreImage& img) {
    QVariantList out;
    if (!img) return out;
    constexpr int bins = 256;
    std::vector<uint32_t> h(size_t(4) * bins, 0);
    if (as_image_histogram4(img.get(), bins, h.data()) <= 0) return out;
    for (int c = 0; c < 4; ++c) {
        uint32_t peak = 1;
        for (int k = 1; k < bins - 1; ++k) peak = std::max(peak, h[size_t(c) * bins + k]);
        QVariantList ch;
        for (int k = 0; k < bins; ++k) ch << std::min(1.0, double(h[size_t(c) * bins + k]) / peak);
        out << QVariant(ch);
    }
    return out;
}

// the histograms of a shown picture (8 bit): R, G, B, L (the curve editor)
QVariantList histogramOf(const QImage& img) {
    QVariantList out;
    if (img.isNull()) return out;
    std::vector<uint32_t> h(4 * 256, 0);
    for (int y = 0; y < img.height(); ++y) {
        const uint8_t* p = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x, p += 4) {
            ++h[p[0]];
            ++h[256 + p[1]];
            ++h[512 + p[2]];
            ++h[768 + ((p[0] * 54 + p[1] * 183 + p[2] * 19) >> 8)];
        }
    }
    for (int c = 0; c < 4; ++c) {
        uint32_t peak = 1;
        for (int k = 1; k < 255; ++k) peak = std::max(peak, h[size_t(c) * 256 + k]);
        QVariantList ch;
        for (int k = 0; k < 256; ++k) ch << std::min(1.0, double(h[size_t(c) * 256 + k]) / peak);
        out << QVariant(ch);
    }
    return out;
}

QVariantMap defaultDisplay() {
    const QVariantMap ch{{"black", 0.0}, {"mid", 1.0}, {"white", 1.0}};
    return {{"auto", true}, {"black", 0.0}, {"mid", 0.25}, {"white", 1.0}, {"r", ch}, {"g", ch}, {"b", ch},
            {"curves", QVariantMap()}};
}

QString stamp(const QDateTime& t) { return t.toString(QStringLiteral("yyyyMMdd_HHmmss")); }

}  // namespace

// ---------------------------------------------------------------- the model

LiveStackModel::LiveStackModel(QObject* parent) : QObject(parent) {
    cameraPool_.setMaxThreadCount(1);
    workPool_.setMaxThreadCount(1);
    renderPool_.setMaxThreadCount(1);
    cameraPool_.setExpiryTimeout(-1);

    QSettings st;
    settings_ = {{"exposureSeconds", 5.0},  {"frameLimit", 0},         {"saveFrames", true},      {"objectName", QString()},
                 {"captureFolder", QString()}, {"indiEnabled", false}, {"indiHost", QStringLiteral("localhost")},
                 {"indiPort", 7624},         {"zwoLibrary", QString()}, {"playerOneLibrary", QString()}, {"sdkFolder", QString()},
                 {"alpacaEnabled", false},   {"alpacaHost", QString()}, {"alpacaPort", 11111},
                 {"masterCount", 20},        {"flatExposure", 0.1},
                 {"flatAuto", true},         {"folder", QString()},     {"includeExisting", false},
                 {"includeSubfolders", false}, {"autoSave", true}};
    for (const auto& k : kStored) {
        const QVariant v = st.value(QLatin1String(k.second));
        if (!v.isValid()) continue;
        if (settings_.contains(QLatin1String(k.first))) {
            // (QSettings gives strings on some platforms: keep the type of the default)
            QVariant typed = v;
            typed.convert(settings_.value(QLatin1String(k.first)).metaType());
            settings_[QLatin1String(k.first)] = typed;
        }
    }
    // phones: the frames go into the app's folder (the folders of other apps cannot be written by path)
    if (FileAccess::instance().mobile()) settings_["captureFolder"] = FileAccess::documentsFolder();
    connect(this, &LiveStackModel::stateChanged, this, [this] { KeepAwake::set(this, watching_ || capturing_); });
    source_ = st.value(QStringLiteral("live/source"), QStringLiteral("camera")).toString();
    if (source_ != QLatin1String("folder")) source_ = QStringLiteral("camera");
    cameraId_ = st.value(QStringLiteral("live/camera")).toString();

    options_ = {{"align", true},           {"rotation", true},      {"sigmaClip", true},     {"kappa", 2.5},
                {"filterFwhm", true},      {"maxFwhmRatio", 1.6},   {"filterStars", true},   {"minStarsRatio", 0.4},
                {"matchBackground", true}, {"hotPixels", true},     {"dark", QString()},     {"flat", QString()},
                {"bias", QString()}};

    display_ = defaultDisplay();
    const QJsonObject saved = QJsonDocument::fromJson(st.value(QStringLiteral("live/display")).toByteArray()).object();
    if (!saved.isEmpty()) {
        const QVariantMap m = saved.toVariantMap();
        for (auto it = m.begin(); it != m.end(); ++it) display_[it.key()] = it.value();
    }

    pollTimer_.setInterval(1000);
    connect(&pollTimer_, &QTimer::timeout, this, &LiveStackModel::poll);
    controlTimer_.setInterval(5000);
    connect(&controlTimer_, &QTimer::timeout, this, &LiveStackModel::refreshControls);
    refreshTimer_.setSingleShot(true);
    refreshTimer_.setInterval(80);
    connect(&refreshTimer_, &QTimer::timeout, this, &LiveStackModel::refreshContent);
}

LiveStackModel::~LiveStackModel() {
    cancel_->store(true);
    pause_->store(false);
    cameraPool_.waitForDone(5000);
    workPool_.waitForDone();
    renderPool_.waitForDone();
}

void LiveStackModel::setStatus(const QString& s) {
    if (s == status_) return;
    status_ = s;
    emit statusChanged();
}

void LiveStackModel::setSource(const QString& s) {
    const QString v = s == QLatin1String("folder") ? s : QStringLiteral("camera");
    if (v == source_ || watching_ || cameraBusy()) return;
    source_ = v;
    QSettings().setValue(QStringLiteral("live/source"), v);
    emit stateChanged();
}

QVariantList LiveStackModel::cameras() const {
    QVariantList out;
    for (const CameraItem& c : listingResult_.cameras) out << c.toMap();
    return out;
}

void LiveStackModel::setCameraId(const QString& id) {
    if (id == cameraId_ || camera_) return;
    cameraId_ = id;
    QSettings().setValue(QStringLiteral("live/camera"), id);
    emit camerasChanged();
}

QVariantMap LiveStackModel::selectedCamera() const {
    for (const CameraItem& c : listingResult_.cameras)
        if (c.id == cameraId_) return c.toMap();
    return {};
}

QVariantList LiveStackModel::cameraControls() const {
    QVariantList out;
    for (const CameraControl& c : controls_)
        if (c.id != QLatin1String("exposure") && !c.id.startsWith(QLatin1String("sim_"))) out << c.toMap();
    return out;
}

QVariantList LiveStackModel::simulatorControls() const {
    QVariantList out;
    for (const CameraControl& c : controls_)
        if (c.id.startsWith(QLatin1String("sim_"))) out << c.toMap();
    return out;
}

double LiveStackModel::exposureMin() const {
    for (const CameraControl& c : controls_)
        if (c.id == QLatin1String("exposure")) return c.min;
    return 0.0001;
}

double LiveStackModel::exposureMax() const {
    for (const CameraControl& c : controls_)
        if (c.id == QLatin1String("exposure") && c.max > c.min) return c.max;
    return 3600;
}

void LiveStackModel::setPaused(bool p) {
    if (p == paused_) return;
    paused_ = p;
    pause_->store(p);
    emit stateChanged();
    if (!p) pump();
}

void LiveStackModel::setViewMode(const QString& m) {
    const QString v = m == QLatin1String("frame") ? m : QStringLiteral("stack");
    if (v == viewMode_) return;
    viewMode_ = v;
    emit displayChanged();
    refreshContent();
}

void LiveStackModel::setStretchMode(int m) {
    if (m == stretchMode_) return;
    stretchMode_ = m;
    emit displayChanged();
    refreshContent();
}

QVariantList LiveStackModel::entries() const {
    QVariantList out;
    out.reserve(entries_.size());
    for (int i = entries_.size() - 1; i >= 0; --i) {  // the newest first
        const Entry& e = entries_[i];
        QVariantMap m{{"id", e.id}, {"name", e.name}, {"state", e.state}, {"done", e.hasReport}};
        if (e.hasReport) {
            const Report& r = e.report;
            m["accepted"] = r.accepted;
            m["reason"] = r.reason;
            m["stars"] = r.stars;
            m["fwhm"] = r.fwhm;
            m["detail"] = r.accepted ? L("星 %@  FWHM %@ px  ずれ %@, %@  回転 %@°  %@ 秒", r.stars,
                                         QString::number(r.fwhm, 'f', 1),
                                         QString::asprintf("%+.1f", r.dx), QString::asprintf("%+.1f", r.dy),
                                         QString::asprintf("%+.2f", r.rotation), QString::number(r.seconds, 'f', 1))
                                     : r.reason;
        }
        out << m;
    }
    return out;
}

QString LiveStackModel::exposureText() const {
    const int s = int(std::lround(exposure_));
    if (s <= 0) return QStringLiteral("—");
    const int h = s / 3600, m = (s % 3600) / 60, sec = s % 60;
    auto two = [](int v) { return QStringLiteral("%1").arg(v, 2, 10, QLatin1Char('0')); };
    return h > 0 ? L("%@ 時間 %@ 分 %@ 秒", h, two(m), two(sec)) : m > 0 ? L("%@ 分 %@ 秒", m, two(sec)) : L("%@ 秒", sec);
}

void LiveStackModel::setSelection(int id) {
    if (id == selection_) return;
    selection_ = id;
    emit entriesChanged();
}

// ---------------------------------------------------------------- settings

void LiveStackModel::setSetting(const QString& key, const QVariant& value) {
    if (!settings_.contains(key) || settings_.value(key) == value) return;
    QVariant v = value;
    if (key == QLatin1String("folder") || key == QLatin1String("captureFolder")) {
        const QUrl u = value.toUrl();
        if (u.isLocalFile()) v = QDir::toNativeSeparators(u.toLocalFile());
        else if (FileAccess::isForeign(u)) v = u.toString(QUrl::FullyEncoded);  // (Android: a folder of another app)
        else v = QDir::toNativeSeparators(value.toString());
        if (key == QLatin1String("folder") && watching_) stop();
    } else {
        v.convert(settings_.value(key).metaType());
    }
    settings_[key] = v;
    for (const auto& k : kStored)
        if (key == QLatin1String(k.first)) QSettings().setValue(QLatin1String(k.second), v);
    if (key == QLatin1String("folder") && !v.toString().isEmpty()) setStatus(L("フォルダ: %@", folderTitle(v.toString())));
    emit settingsChanged();
}

void LiveStackModel::setOption(const QString& key, const QVariant& value) {
    if (!options_.contains(key) || options_.value(key) == value) return;
    QVariant v = value;
    v.convert(options_.value(key).metaType());
    options_[key] = v;
    optionChanged();
}

void LiveStackModel::setFolder(const QUrl& url) { setSetting(QStringLiteral("folder"), url); }

void LiveStackModel::setMaster(const QString& kind, const QUrl& url) {
    if (FileAccess::isForeign(url)) {
        const QStringList exts = Catalog::instance().supportedExtensions();
        FileAccess::instance().importFiles({url}, exts, this, [this, kind](const QStringList& files) { setOption(kind, files.first()); });
        return;
    }
    const QString path = url.isEmpty() ? QString() : QDir::toNativeSeparators(url.isLocalFile() ? url.toLocalFile() : url.toString());
    setOption(kind, path);
}

void LiveStackModel::optionChanged() {
    if (stacker_) optionsPending_ = true;
    emit optionsChanged();
}

QString LiveStackModel::optionsJson() const {
    auto on = [&](const char* k) { return options_.value(QLatin1String(k)).toBool() ? 1 : 0; };
    QJsonObject o{{"align", on("align")},
                  {"rotation", on("rotation")},
                  {"sigmaClip", on("sigmaClip")},
                  {"kappa", options_.value("kappa").toDouble()},
                  {"maxFwhmRatio", on("filterFwhm") ? options_.value("maxFwhmRatio").toDouble() : 0.0},
                  {"minStarsRatio", on("filterStars") ? options_.value("minStarsRatio").toDouble() : 0.0},
                  {"matchBackground", on("matchBackground")},
                  {"hotPixels", on("hotPixels")}};
    const QString dark = options_.value("dark").toString(), flat = options_.value("flat").toString(),
                  bias = options_.value("bias").toString();
    if (!dark.isEmpty()) o["dark"] = dark;
    if (!flat.isEmpty()) o["flat"] = flat;
    if (!bias.isEmpty() && !flat.isEmpty()) o["bias"] = bias;
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

QString LiveStackModel::kindLabel(const QString& kind) const {
    return kind == QLatin1String("dark") ? L("ダーク") : kind == QLatin1String("flat") ? L("フラット") : L("バイアス");
}

// ---------------------------------------------------------------- running

bool LiveStackModel::makeStacker() {
    QString error;
    auto s = LiveStacker::create(optionsJson(), &error);
    if (!s) {
        setStatus(L("始められません: %@", error));
        return false;
    }
    stacker_ = s;  // a frame still in progress on the old one is ignored when it finishes
    optionsPending_ = false;
    stackImage_.reset();
    stacked_ = rejected_ = 0;
    exposure_ = 0;
    emit optionsChanged();
    emit entriesChanged();
    emit imageChanged();
    return true;
}

void LiveStackModel::start() {
    const QString folder = settings_.value("folder").toString();
    if (folder.isEmpty()) {
        setStatus(L("撮影ソフトがフレームを保存するフォルダを選んで「始める」を押してください"));
        return;
    }
    if (!stacker_ && !makeStacker()) return;  // changed settings apply at リセット (the stack so far is kept)
    const QVector<Listed> existing = listFiles(folder, settings_.value("includeSubfolders").toBool());
    sizes_.clear();
    if (settings_.value("includeExisting").toBool()) {
        QVector<Listed> sorted = existing;
        std::sort(sorted.begin(), sorted.end(), [](const Listed& a, const Listed& b) {
            return a.date != b.date ? a.date < b.date : a.path < b.path;
        });
        for (const Listed& f : sorted)
            if (!seen_.contains(f.path)) enqueue(f.path, f.name);
    } else {
        for (const Listed& f : existing) seen_.insert(f.path);
    }
    watching_ = true;
    paused_ = false;
    pause_->store(false);
    if (!startedAt_.isValid()) startedAt_ = QDateTime::currentDateTime();
    pollTimer_.start();
    setStatus(settings_.value("includeExisting").toBool() && !waiting_.isEmpty()
                  ? L("フォルダを見ています（今ある %@ 枚から重ねます）", int(waiting_.size()))
                  : L("フォルダを見ています。新しいフレームを待っています…"));
    emit stateChanged();
    emit entriesChanged();
    pump();
}

void LiveStackModel::stop() {
    pollTimer_.stop();
    watching_ = false;
    setStatus(L("止めました（%@ 枚を重ねた像はそのままです）", stacked_));
    emit stateChanged();
    if (settings_.value("autoSave").toBool()) autoSaveWhenDone();
}

// the frames still waiting are stacked first
void LiveStackModel::autoSaveWhenDone() {
    if (working_ || !waiting_.isEmpty()) {
        autoSavePending_ = true;
        return;
    }
    autoSavePending_ = false;
    if (stacked_ > 0) autoSaveStack();
}

void LiveStackModel::reset() {
    const bool wasRunning = watching_ || capturing_;
    if (optionsPending_ || !stacker_) {
        if (!makeStacker()) return;
    } else {
        auto s = stacker_;
        workPool_.start([s] { s->reset(); });  // after the frame in progress (which the core drops)
    }
    ++generation_;
    autoSavePending_ = false;
    stackImage_.reset();
    frameImage_.reset();
    if (image_) image_->deleteLater();
    image_ = nullptr;
    histogram_.clear();
    displayHistogram_.clear();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [](const Entry& e) { return e.state == 2; }),
                   entries_.end());
    stacked_ = rejected_ = 0;
    exposure_ = 0;
    startedAt_ = wasRunning ? QDateTime::currentDateTime() : QDateTime();
    setStatus(wasRunning ? L("リセットしました。次のフレームが新しい基準になります") : L("リセットしました"));
    emit imageChanged();
    emit entriesChanged();
    emit stateChanged();
}

void LiveStackModel::addFiles(const QVariantList& urls) {
    if (FileAccess::anyForeign(urls)) {
        FileAccess::instance().importImages(urls, this, [this](const QStringList& files) {
            QVariantList local;
            for (const QString& f : files) local << QUrl::fromLocalFile(f);
            addFiles(local);
        });
        return;
    }
    if (!stacker_ && !makeStacker()) return;
    const QStringList exts = Catalog::instance().supportedExtensions();
    int n = 0;
    for (const QVariant& v : urls) {
        const QUrl u = v.toUrl();
        const QString path = QDir::toNativeSeparators(u.isLocalFile() ? u.toLocalFile() : v.toString());
        const QFileInfo fi(path);
        if (fi.isDir()) {
            // a folder dropped: watched (not stacked as files)
            if (urls.size() == 1) setSetting(QStringLiteral("folder"), path);
            continue;
        }
        if (!exts.contains(fi.suffix().toLower())) continue;
        ++n;
        if (!seen_.contains(path)) enqueue(path);
    }
    if (n == 0 && !(urls.size() == 1 && QFileInfo(urls.first().toUrl().toLocalFile()).isDir()))
        setStatus(L("重ねられるファイルがありません（FITS・TIFF・RAW など）"));
    emit entriesChanged();
    pump();
}

void LiveStackModel::enqueue(const QString& path, const QString& name) {
    seen_.insert(path);
    Entry e;
    e.id = ++nextId_;
    e.path = path;
    e.name = name.isEmpty() ? QFileInfo(path).fileName() : name;
    entries_.push_back(e);
    waiting_.push_back(e.id);
}

QVector<LiveStackModel::Listed> LiveStackModel::listFiles(const QString& folder, bool subfolders) {
    QVector<Listed> out;
    const QStringList exts = Catalog::instance().supportedExtensions();
    if (FileAccess::isForeign(folder)) {  // (Android: the folder itself, without its subfolders)
        for (const FileAccess::Listed& f : FileAccess::listFolder(folder))
            if (exts.contains(QFileInfo(f.name).suffix().toLower())) out.push_back({f.path, f.name, f.size, f.date});
        return out;
    }
    auto take = [&](const QFileInfo& fi) {
        if (!fi.isFile() || !exts.contains(fi.suffix().toLower())) return;
        out.push_back({QDir::toNativeSeparators(fi.absoluteFilePath()), fi.fileName(), fi.size(), fi.lastModified()});
    };
    if (subfolders) {
        const QString root = QDir(folder).absolutePath();
        QDirIterator it(folder, QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const QFileInfo fi = it.fileInfo();
            const QString rel = QDir(root).relativeFilePath(fi.absoluteFilePath());
            if (rel.split(QLatin1Char('/')).contains(QLatin1String(kOutputFolder))) continue;
            if (rel.count(QLatin1Char('/')) > 4) continue;
            if (fi.fileName().startsWith(QLatin1Char('.'))) continue;
            take(fi);
        }
    } else {
        for (const QFileInfo& fi : QDir(folder).entryInfoList(QDir::Files | QDir::NoDotAndDotDot)) take(fi);
    }
    return out;
}

// new files are taken once their size has not changed for a while (the capture program has finished writing)
void LiveStackModel::poll() {
    const QString folder = settings_.value("folder").toString();
    if (!watching_ || scanning_ || folder.isEmpty()) return;
    scanning_ = true;
    const QSet<QString> seenNow = seen_;
    const bool sub = settings_.value("includeSubfolders").toBool();
    (void)QtConcurrent::run([this, folder, seenNow, sub] {
        QVector<Listed> files;
        for (const Listed& f : listFiles(folder, sub))
            if (!seenNow.contains(f.path)) files.push_back(f);
        onMain([this, files] {
            scanning_ = false;
            if (!watching_) return;
            const QDateTime now = QDateTime::currentDateTime();
            QVector<Listed> ready;
            QHash<QString, Pending> next;
            for (const Listed& f : files) {
                auto old = sizes_.constFind(f.path);
                if (old != sizes_.constEnd() && old->size == f.size && old->date == f.date && f.size > 0) {
                    if (old->since.msecsTo(now) >= 1500) {
                        ready.push_back(f);
                        continue;
                    }
                    next.insert(f.path, *old);
                } else {
                    next.insert(f.path, Pending{f.size, f.date, now});
                }
            }
            sizes_ = next;
            std::sort(ready.begin(), ready.end(), [](const Listed& a, const Listed& b) {
                return a.date != b.date ? a.date < b.date : a.path < b.path;
            });
            for (const Listed& f : ready) enqueue(f.path, f.name);
            if (!ready.isEmpty()) {
                emit entriesChanged();
                pump();
            }
        });
    });
}

void LiveStackModel::pump() {
    if (working_ || paused_ || !stacker_ || waiting_.isEmpty()) return;
    const int id = waiting_.first();
    auto it = std::find_if(entries_.begin(), entries_.end(), [id](const Entry& e) { return e.id == id; });
    waiting_.removeFirst();
    if (it == entries_.end()) {
        pump();
        return;
    }
    working_ = true;
    it->state = 1;
    const QString source = it->path, name = it->name;
    const CoreImage image = pendingImages_.take(id);  // a camera frame (in memory)
    backlog_->store(int(waiting_.size()) + 1);
    const bool wantFrame = viewMode_ == QLatin1String("frame");
    const int gen = generation_;
    auto s = stacker_;
    emit stateChanged();
    emit entriesChanged();
    workPool_.start([=] {
        // (Android: a file of another app is copied for the time it is read)
        const bool foreign = !image && FileAccess::isForeign(source);
        QString copyError;
        const QString path = foreign ? FileAccess::readable(source, &copyError, QStringLiteral("live")) : source;
        Report r;
        if (path.isEmpty() && !image) {
            r.name = name;
            r.reason = copyError;
        } else {
            r = image ? s->add(image, name) : s->addFile(path);
        }
        const CoreImage snap = r.accepted ? s->snapshot() : nullptr;
        CoreImage frame = image;
        if (!frame && wantFrame) frame = loadImage(path, nullptr);
        if (foreign) FileAccess::cleanArea(QStringLiteral("live"));
        const int st = s->stacked(), rj = s->rejected();
        const double ex = s->exposure();
        onMain([=] {
            working_ = false;
            backlog_->store(int(waiting_.size()));
            auto k = std::find_if(entries_.begin(), entries_.end(), [id](const Entry& e) { return e.id == id; });
            if (k != entries_.end()) {
                k->state = 2;
                k->hasReport = true;
                k->report = r;
            }
            if (s != stacker_ || gen != generation_) {
                if (k != entries_.end()) entries_.erase(k);
                emit stateChanged();
                emit entriesChanged();
                pump();
                return;
            }
            stacked_ = st;
            rejected_ = rj;
            exposure_ = ex;
            setStatus(r.accepted ? L("%@: 重ねました（%@ 枚目、%@ 秒）", r.name, st, QString::number(r.seconds, 'f', 1))
                                 : L("%@: 外しました — %@", r.name, r.reason));
            if (snap) stackImage_ = snap;
            if (frame) frameImage_ = frame;
            emit stateChanged();
            emit entriesChanged();
            refreshContent();
            pump();
            if (autoSavePending_ && !working_ && waiting_.isEmpty()) autoSaveWhenDone();
        });
    });
}

// ---------------------------------------------------------------- the view

void LiveStackModel::scheduleRefresh() { refreshTimer_.start(); }

// the levels of the display: automatic (from the picture) or as set, and the adjustments of each colour
ASDisplayStretch LiveStackModel::stretchFor(const CoreImage& img, int mode, const QVariantMap& d, QVariantMap* shown) {
    ASDisplayStretch s{};
    as_image_display_stretch(img.get(), AS_PREVIEW_COLOR, mode, &s);
    if (shown) *shown = d;
    if (d.value("auto").toBool()) {
        // the main levels shown: those of green (the middle colour)
        if (shown) {
            (*shown)["black"] = s.c0[1];
            (*shown)["white"] = s.c0[1] + 1 / std::max(1e-9, s.scale[1]);
            (*shown)["mid"] = s.mid[1];
        }
    } else {
        const double c0 = d.value("black").toDouble();
        const double sc = 1 / std::max(1e-6, d.value("white").toDouble() - c0);
        const double mid = std::min(0.999, std::max(1e-5, d.value("mid").toDouble()));
        for (int c = 0; c < 3; ++c) {
            s.c0[c] = c0;
            s.scale[c] = sc;
            s.mid[c] = mid;
        }
    }
    const char* keys[3] = {"r", "g", "b"};
    for (int c = 0; c < 3; ++c) {
        const QVariantMap ch = d.value(QLatin1String(keys[c])).toMap();
        const double black = s.c0[c] + ch.value("black", 0.0).toDouble();
        const double white = std::max(black + 1e-6, (s.c0[c] + 1 / std::max(1e-9, s.scale[c])) * ch.value("white", 1.0).toDouble());
        s.c0[c] = black;
        s.scale[c] = 1 / (white - black);
        s.mid[c] = std::min(0.999, std::max(1e-5, s.mid[c] * ch.value("mid", 1.0).toDouble()));
    }
    s.linear = 0;
    return s;
}

// the tone curve as an 8-bit table (null when it changes nothing): RGB first, then each colour
std::shared_ptr<const ImageHandle::ToneTable> LiveStackModel::toneTable() const {
    const QVariantMap curves = display_.value("curves").toMap();
    bool any = false;
    for (auto it = curves.begin(); it != curves.end(); ++it) {
        const QString t = it.value().toString().trimmed();
        any = any || (!t.isEmpty() && t != QLatin1String("0,0;1,1"));
    }
    if (!any) return nullptr;
    const QByteArray json = QJsonDocument(QJsonObject::fromVariantMap(curves)).toJson(QJsonDocument::Compact);
    float lut[4][256];
    for (int c = 0; c < 4; ++c)
        if (as_component_transfer_curve("tone.curves", json.constData(), nullptr, c, 256, lut[c]) != 1)
            for (int k = 0; k < 256; ++k) lut[c][k] = float(k) / 255;
    auto t = std::make_shared<ImageHandle::ToneTable>();
    bool identity = true;
    for (int c = 0; c < 3; ++c)
        for (int k = 0; k < 256; ++k) {
            const float a = lut[0][k];
            const int ai = std::clamp(int(std::lround(a * 255)), 0, 255);
            const int v = std::clamp(int(std::lround(lut[c + 1][ai] * 255)), 0, 255);
            (*t)[size_t(c) * 256 + k] = uint8_t(v);
            identity = identity && v == k;
        }
    return identity ? nullptr : t;
}

void LiveStackModel::refreshContent() {
    const int serial = ++contentSerial_;
    const CoreImage img = viewMode_ == QLatin1String("stack") ? stackImage_ : (frameImage_ ? frameImage_ : stackImage_);
    if (!img) {
        if (image_) image_->deleteLater();
        image_ = nullptr;
        histogram_.clear();
        emit imageChanged();
        return;
    }
    const int mode = stretchMode_;
    const QVariantMap d = display_;
    const auto table = toneTable();
    const bool needHistogram = viewMode_ == QLatin1String("stack");
    QThread* main = QCoreApplication::instance()->thread();
    renderPool_.start([=] {
        QVariantMap shown;
        const ASDisplayStretch s = stretchFor(img, mode, d, &shown);
        auto* h = new ImageHandle(img, AS_PREVIEW_COLOR, s, table, 4096);
        h->moveToThread(main);
        // the shown picture before the tone curve (the curve editor's histogram)
        const double k = std::min(1.0, 1024.0 / std::max(1, std::max(h->width(), h->height())));
        const QImage small = ImageHandle::renderRegion(img, AS_PREVIEW_COLOR, s, 0, 0, h->width(), h->height(),
                                                       std::max(1, int(h->width() * k)), std::max(1, int(h->height() * k)));
        const QVariantList dh = histogramOf(small);
        const QVariantList hist = needHistogram ? histogramOf(img) : QVariantList();
        onMain([=] {
            if (serial != contentSerial_) {
                delete h;
                return;
            }
            QQmlEngine::setObjectOwnership(h, QQmlEngine::CppOwnership);
            h->setParent(this);
            if (image_) image_->deleteLater();
            image_ = h;
            if (needHistogram) histogram_ = hist;
            displayHistogram_ = dh;
            // the automatic levels shown on the sliders (without drawing again)
            if (d.value("auto").toBool() && display_.value("auto").toBool()) {
                bool changed = false;
                for (const char* key : {"black", "white", "mid"}) {
                    const QString k2 = QLatin1String(key);
                    if (std::fabs(display_.value(k2).toDouble() - shown.value(k2).toDouble()) > 1e-9) {
                        display_[k2] = shown.value(k2);
                        changed = true;
                    }
                }
                if (changed) emit displayChanged();
            }
            emit imageChanged();
        });
    });
}

void LiveStackModel::showFrame(int entryId) {
    auto it = std::find_if(entries_.begin(), entries_.end(), [entryId](const Entry& e) { return e.id == entryId; });
    if (it == entries_.end()) return;
    selection_ = entryId;
    viewMode_ = QStringLiteral("frame");
    emit entriesChanged();
    emit displayChanged();
    const QString path = it->path;
    const bool saved = it->saved;
    renderPool_.start([=] {
        const CoreImage f = saved ? loadImage(path, nullptr) : nullptr;
        onMain([=] {
            if (selection_ != entryId) return;
            if (f) frameImage_ = f;  // a camera frame not saved: the last one stays
            refreshContent();
        });
    });
}

void LiveStackModel::saveDisplay() const {
    QSettings().setValue(QStringLiteral("live/display"),
                         QJsonDocument(QJsonObject::fromVariantMap(display_)).toJson(QJsonDocument::Compact));
}

void LiveStackModel::setDisplayAuto(bool on) {
    if (display_.value("auto").toBool() == on) return;
    display_["auto"] = on;
    saveDisplay();
    emit displayChanged();
    scheduleRefresh();
}

void LiveStackModel::setLevel(const QString& key, double value) {
    display_["auto"] = false;
    display_[key] = value;
    saveDisplay();
    emit displayChanged();
    scheduleRefresh();
}

void LiveStackModel::setChannel(int channel, const QString& key, double value) {
    const QString c = QStringList{QStringLiteral("r"), QStringLiteral("g"), QStringLiteral("b")}.value(channel);
    if (c.isEmpty()) return;
    QVariantMap ch = display_.value(c).toMap();
    ch[key] = value;
    display_[c] = ch;
    saveDisplay();
    emit displayChanged();
    scheduleRefresh();
}

void LiveStackModel::resetDisplay() {
    QVariantMap curves = display_.value("curves").toMap();
    for (auto it = curves.begin(); it != curves.end(); ++it) it.value() = QStringLiteral("0,0;1,1");
    display_ = defaultDisplay();
    display_["curves"] = curves;
    ++revision_;
    saveDisplay();
    emit displayChanged();
    scheduleRefresh();
}

void LiveStackModel::resetChannels() {
    const QVariantMap ch{{"black", 0.0}, {"mid", 1.0}, {"white", 1.0}};
    display_["r"] = ch;
    display_["g"] = ch;
    display_["b"] = ch;
    saveDisplay();
    emit displayChanged();
    scheduleRefresh();
}

QString LiveStackModel::value(int, const QString& key) const {
    const QString v = display_.value("curves").toMap().value(key).toString();
    return v.isEmpty() ? QStringLiteral("0,0;1,1") : v;
}

void LiveStackModel::setValue(int, const QString& key, const QString& value) {
    QVariantMap curves = display_.value("curves").toMap();
    if (curves.value(key).toString() == value) return;
    curves[key] = value;
    display_["curves"] = curves;
    ++revision_;
    saveDisplay();
    emit displayChanged();
    scheduleRefresh();
}

// ---------------------------------------------------------------- saving

QString LiveStackModel::baseName() const {
    return L("LiveStack_%@_%@枚", stamp(startedAt_.isValid() ? startedAt_ : QDateTime::currentDateTime()), stacked_);
}

QString LiveStackModel::folderTitle(const QString& folder) {
    return FileAccess::isForeign(folder) ? FileAccess::displayName(QUrl(folder)) : folder;
}

QString LiveStackModel::suggestedName(const QString& ext) const {
    const QString dir = settings_.value("folder").toString();
    const QString name = baseName() + QLatin1Char('.') + ext;
    return dir.isEmpty() ? name : QDir(dir).filePath(name);
}

// FITS / TIFF: the linear stack (for later processing); PNG / JPEG: as it is shown
bool LiveStackModel::write(const CoreImage& img, const QString& path, QString* error) {
    const QString ext = QFileInfo(path).suffix().toLower();
    char err[512] = {0};
    if (ext == QLatin1String("fits") || ext == QLatin1String("fit") || ext == QLatin1String("fts")) {
        if (as_image_export_fits(img.get(), path.toUtf8().constData(), -32, 0, err, sizeof err) == 1) return true;
        if (error) *error = QString::fromUtf8(err);
        return false;
    }
    if (ext == QLatin1String("tif") || ext == QLatin1String("tiff")) {
        if (as_image_save_tiff(img.get(), path.toUtf8().constData(), 16, 0, err, sizeof err) == 1) return true;
        if (error) *error = QString::fromUtf8(err);
        return false;
    }
    const ASDisplayStretch s = stretchFor(img, stretchMode_, display_, nullptr);
    ImageHandle h(img, AS_PREVIEW_COLOR, s, toneTable(), 16);
    const QImage q = h.renderRegion(0, 0, h.width(), h.height(), h.width(), h.height());
    if (q.isNull()) {
        if (error) *error = L("画像を作れません");
        return false;
    }
    if (!q.convertToFormat(QImage::Format_RGB888).save(path, nullptr, 92)) {
        if (error) *error = L("書き込めません");
        return false;
    }
    return true;
}

bool LiveStackModel::save(const QUrl& url) {
    if (!stackImage_) return false;
    const FileAccess::Output out = FileAccess::output(url, suggestedName(QStringLiteral("fits")));
    QString error;
    if (write(stackImage_, out.path, &error) && FileAccess::finish(out, &error)) {
        setStatus(L("保存しました: %@", FileAccess::displayName(url)));
        return true;
    }
    setStatus(L("保存できません: %@", error));
    return false;
}

// when watching / taking frames stops: the stack as FITS into <folder>/LiveStack
void LiveStackModel::autoSaveStack() {
    const QString folder = !sessionFolder_.isEmpty() ? sessionFolder_ : settings_.value("folder").toString();
    if (!stackImage_ || folder.isEmpty()) return;
    const QString dir = QDir(FileAccess::isForeign(folder) ? FileAccess::documentsFolder() : folder).filePath(QLatin1String(kOutputFolder));
    const QString path = QDir(dir).filePath(baseName() + QStringLiteral(".fits"));
    QString error;
    if (QDir().mkpath(dir) && write(stackImage_, path, &error))
        setStatus(L("止めました。%@ 枚を重ねた像を保存しました: %@/%@", stacked_, QLatin1String(kOutputFolder), QFileInfo(path).fileName()));
    else
        setStatus(L("止めました（自動保存できません: %@）", error.isEmpty() ? dir : error));
}

ImageHandle* LiveStackModel::stackForAdjust() {
    if (!stackImage_) return nullptr;
    auto* h = new ImageHandle(stackImage_, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, 2400, this);
    QQmlEngine::setObjectOwnership(h, QQmlEngine::CppOwnership);
    return h;
}

QString LiveStackModel::adjustTitle() const { return L("ライブスタック（%@ 枚、%@）", stacked_, exposureText()); }

// ---------------------------------------------------------------- the camera

void LiveStackModel::setupCamera() {
    if (listing_ || connecting_ || camera_ || cameraId_.isEmpty()) return;
    listing_ = true;
    emit camerasChanged();
    (void)QtConcurrent::run([this, id = cameraId_] {
        QString error;
        const bool ok = CameraDevice::setup(id, &error);
        onMain([this, ok, error] {
            listing_ = false;
            if (!ok) setStatus(error);
            emit camerasChanged();
        });
    });
}

void LiveStackModel::refreshCameras() {
    if (listing_) return;
    listing_ = true;
    emit camerasChanged();
    CameraDevice::configure();
    (void)QtConcurrent::run([this] {
        const CameraListing l = CameraDevice::list();
        onMain([this, l] {
            listing_ = false;
            listingResult_ = l;
            bool found = false;
            for (const CameraItem& c : l.cameras) found = found || c.id == cameraId_;
            if (!found && !camera_) cameraId_ = l.cameras.isEmpty() ? QString() : l.cameras.first().id;
            setStatus(L("カメラ %@ 台", int(l.cameras.size())) +
                      (l.notes.isEmpty() ? QString() : L("（") + l.notes.join(QStringLiteral(" / ")) + L("）")));
            emit camerasChanged();
        });
    });
}

void LiveStackModel::connectCamera() {
    CameraItem item;
    bool found = false;
    for (const CameraItem& c : listingResult_.cameras)
        if (c.id == cameraId_) {
            item = c;
            found = true;
        }
    if (!found || connecting_) return;
    disconnectCamera();
    connecting_ = true;
    setStatus(L("%@ につないでいます…", item.name));
    emit stateChanged();
    CameraDevice::configure();
    cameraPool_.start([this, item] {
        QString error;
        auto d = CameraDevice::open(item, &error);
        const QVector<CameraControl> c = d ? d->controls() : QVector<CameraControl>();
        onMain([this, d, c, error] {
            connecting_ = false;
            if (!d) {
                setStatus(L("つなげません: %@", error));
                emit stateChanged();
                return;
            }
            camera_ = d;
            controls_ = c;
            const double lo = exposureMin();
            if (settings_.value("exposureSeconds").toDouble() < lo) setSetting(QStringLiteral("exposureSeconds"), lo);
            const CameraItem& it = d->item();
            setStatus(L("%@ につなぎました（%@×%@・", it.name, it.width, it.height) + (it.color ? L("カラー") : L("モノクロ")) + L("）"));
            controlTimer_.start();
            emit stateChanged();
            emit controlsChanged();
        });
    });
}

void LiveStackModel::disconnectCamera() {
    stopCapture();
    controlTimer_.stop();
    if (!camera_) return;
    const QString name = camera_->item().name;
    camera_.reset();  // (closed after a frame in progress: the capture holds it)
    controls_.clear();
    setStatus(L("%@ を切り離しました", name));
    emit stateChanged();
    emit controlsChanged();
}

// the current values (sensor temperature, cooler power …)
void LiveStackModel::refreshControls() {
    auto c = camera_;
    if (!c) return;
    (void)QtConcurrent::run([this, c] {
        const QVector<CameraControl> v = c->controls();
        onMain([this, c, v] {
            if (camera_ != c) return;
            controls_ = v;
            emit controlsChanged();
        });
    });
}

void LiveStackModel::setControl(const QString& id, double value) {
    auto c = camera_;
    if (!c) return;
    for (CameraControl& k : controls_)
        if (k.id == id) k.value = value;  // shown at once
    emit controlsChanged();
    (void)QtConcurrent::run([this, c, id, value] {
        QString error;
        const bool ok = c->set(id, value, &error);
        const QVector<CameraControl> v = c->controls();
        onMain([this, c, v, ok, error] {
            if (!ok) setStatus(L("設定できません: %@", error));
            if (camera_ != c) return;
            controls_ = v;
            emit controlsChanged();
        });
    });
}

// frames are taken one after another, saved (FITS) and stacked while the next one is exposed
void LiveStackModel::startCapture() {
    auto cam = camera_;
    if (!cam || capturing_ || !makingMaster_.isEmpty()) return;
    QString folder;
    if (settings_.value("saveFrames").toBool()) {
        const QString base = settings_.value("captureFolder").toString();
        if (base.isEmpty()) {
            emit captureFolderNeeded(QStringLiteral("capture"));
            return;
        }
        const QString object = settings_.value("objectName").toString();
        QString name = (object.isEmpty() ? QStringLiteral("LiveStack") : object);
        name.replace(QLatin1Char('/'), QLatin1Char('-')).replace(QLatin1Char('\\'), QLatin1Char('-'));
        name += QLatin1Char('_') + stamp(QDateTime::currentDateTime());
        folder = QDir(base).filePath(name);
        if (!QDir().mkpath(folder)) {
            setStatus(L("保存先を作れません: %@", folder));
            return;
        }
        frameNumber_ = 0;  // Light_0001 … in the new folder
    }
    if (!stacker_ && !makeStacker()) return;
    sessionFolder_ = QDir::toNativeSeparators(folder);
    if (!startedAt_.isValid()) startedAt_ = QDateTime::currentDateTime();
    cancel_->store(false);
    pause_->store(paused_);
    capturing_ = true;
    const double seconds = settings_.value("exposureSeconds").toDouble();
    const int limit = settings_.value("frameLimit").toInt();
    const QString object = settings_.value("objectName").toString();
    const ObservingSite site = Sites::instance().current();
    const QVector<CameraControl> ctl = controls_;
    const int first = frameNumber_;
    setStatus(L("撮影を始めました（%@ 秒ずつ）", CameraDevice::secondsText(seconds)));
    emit stateChanged();
    auto cancel = cancel_, pause = pause_;
    auto backlog = backlog_;
    cameraPool_.start([=] {
        int n = 0;
        QString message;
        QElapsedTimer shown;
        shown.start();
        while (!cancel->load() && (limit == 0 || n < limit)) {
            if (pause->load()) {
                QThread::msleep(200);
                continue;
            }
            QString error;
            bool wasCancelled = false;
            const CoreImage img = cam->capture(
                seconds, false, [&] { return cancel->load(); },
                [&](double p) {
                    if (shown.elapsed() < 100) return;
                    shown.restart();
                    onMain([this, p, seconds] {
                        exposureProgress_ = p;
                        captureNote_ = L("露出中 %@ / %@ 秒", CameraDevice::secondsText(p * seconds), CameraDevice::secondsText(seconds));
                        emit progressChanged();
                    });
                },
                &error, &wasCancelled);
            if (wasCancelled) break;
            if (!img) {
                message = L("撮影を止めました: ") + error;
                break;
            }
            ++n;
            const QString name = QStringLiteral("Light_%1").arg(first + n, 4, 10, QLatin1Char('0'));
            // FITS keywords: the object, the site, the pixel size, the offset
            if (!object.isEmpty()) CameraDevice::setFitsCard(img, QStringLiteral("OBJECT"), object);
            CameraDevice::setFitsCard(img, QStringLiteral("SITENAME"), site.name);
            CameraDevice::setFitsCard(img, QStringLiteral("SITELAT"), QString::number(site.latitude, 'f', 6));
            CameraDevice::setFitsCard(img, QStringLiteral("SITELONG"), QString::number(site.longitude, 'f', 6));
            const CameraItem& it = cam->item();
            if (it.pixelSize > 0) {
                CameraDevice::setFitsCard(img, QStringLiteral("XPIXSZ"), QString::number(it.pixelSize, 'f', 3));
                CameraDevice::setFitsCard(img, QStringLiteral("YPIXSZ"), QString::number(it.pixelSize, 'f', 3));
            }
            for (const CameraControl& c : ctl) {
                if (c.id == QLatin1String("offset"))
                    CameraDevice::setFitsCard(img, QStringLiteral("OFFSET"), QString::number(c.value, 'f', 0));
                if (c.id == QLatin1String("iso") && int(c.value) >= 0 && int(c.value) < c.choices.size())
                    CameraDevice::setFitsCard(img, QStringLiteral("ISOSPEED"), c.choices[int(c.value)]);
            }
            CameraDevice::setFitsCard(img, QStringLiteral("SWCREATE"), QStringLiteral("AstroStudio"));
            QString path;
            if (!folder.isEmpty()) {
                path = QDir::toNativeSeparators(QDir(folder).filePath(name + QStringLiteral(".fits")));
                char err[512] = {0};
                if (as_image_export_fits(img.get(), path.toUtf8().constData(), 16, 0, err, sizeof err) != 1) {
                    message = L("撮影を止めました: ") + QString::fromUtf8(err);
                    break;
                }
            }
            onMain([this, img, name, path, first, n] {
                frameNumber_ = std::max(frameNumber_, first + n);
                stackCameraFrame(img, name, path);
            });
            // the stacking keeps up (at most two frames waiting)
            while (backlog->load() > 2 && !cancel->load()) QThread::msleep(100);
        }
        onMain([this, message, n] {
            capturing_ = false;
            exposureProgress_ = 0;
            captureNote_.clear();
            setStatus(message.isEmpty() ? L("撮影を止めました（%@ 枚）", n) : message);
            emit progressChanged();
            emit stateChanged();
            if (settings_.value("autoSave").toBool() && !sessionFolder_.isEmpty()) autoSaveWhenDone();
        });
    });
}

void LiveStackModel::stopCapture() { cancel_->store(true); }

void LiveStackModel::stackCameraFrame(CoreImage img, const QString& name, const QString& path) {
    Entry e;
    e.id = ++nextId_;
    e.name = name + QStringLiteral(".fits");
    e.path = path;
    e.saved = !path.isEmpty();
    entries_.push_back(e);
    pendingImages_.insert(e.id, img);
    waiting_.push_back(e.id);
    backlog_->store(int(waiting_.size()));
    emit entriesChanged();
    pump();
}

// dark / flat / bias frames taken with the camera and averaged into a master (used at once)
void LiveStackModel::captureMaster(const QString& kind) {
    auto cam = camera_;
    if (!cam || capturing_ || !makingMaster_.isEmpty()) return;
    const QString base = settings_.value("captureFolder").toString();
    if (base.isEmpty()) {
        emit captureFolderNeeded(QStringLiteral("master:") + kind);
        return;
    }
    const QString folder = QDir(base).filePath(QStringLiteral("Masters"));
    QDir().mkpath(folder);
    makingMaster_ = kind;
    cancel_->store(false);
    const int count = std::max(1, settings_.value("masterCount").toInt());
    const double darkSeconds = settings_.value("exposureSeconds").toDouble();
    const double minSeconds = std::max(0.0001, exposureMin() > 0 ? exposureMin() : 0.001);
    const double flatStart = settings_.value("flatExposure").toDouble();
    const bool flatAuto = settings_.value("flatAuto").toBool();
    double gain = -1;
    for (const CameraControl& c : controls_)
        if (c.id == QLatin1String("gain")) gain = c.value;
    const QString label = kindLabel(kind);
    setStatus(L("%@を撮影中…", label));
    emit stateChanged();
    auto cancel = cancel_;
    cameraPool_.start([=] {
        QString message, saved;
        double used = 0;
        QElapsedTimer shown;
        shown.start();
        auto progress = [this, &shown](double p) {
            if (shown.elapsed() < 100) return;
            shown.restart();
            onMain([this, p] {
                exposureProgress_ = p;
                emit progressChanged();
            });
        };
        auto cancelled = [&] { return cancel->load(); };
        bool stopped = false;
        QString error;
        double seconds = kind == QLatin1String("dark") ? darkSeconds : kind == QLatin1String("bias") ? minSeconds : flatStart;
        // the flat exposure that fills the sensor about half (test frames)
        if (kind == QLatin1String("flat") && flatAuto) {
            double t = std::max(minSeconds, flatStart);
            for (int i = 0; i < 7 && !stopped; ++i) {
                const CoreImage img = cam->capture(t, false, cancelled, [](double) {}, &error, &stopped);
                if (!img) break;
                std::vector<uint32_t> h(4 * 1024, 0);
                as_image_histogram4(img.get(), 1024, h.data());
                uint64_t total = 0, acc = 0;
                for (int k = 0; k < 1024; ++k) total += h[3 * 1024 + k];
                double median = 0.5;
                for (int k = 0; k < 1024; ++k) {
                    acc += h[3 * 1024 + k];
                    if (acc * 2 >= total) {
                        median = (k + 0.5) / 1024;
                        break;
                    }
                }
                const double tt = t, mm = median;
                onMain([this, tt, mm] {
                    setStatus(L("フラットの露出を合わせています：%@ 秒で %@%", CameraDevice::secondsText(tt), QString::number(mm * 100, 'f', 0)));
                });
                if (median > 0.35 && median < 0.6) break;
                t = median > 0.95 ? t / 4 : t * 0.45 / std::max(0.005, median);
                t = std::min(60.0, std::max(minSeconds, t));
            }
            seconds = t;
        }
        used = seconds;
        if (!stopped && error.isEmpty()) {
            QString err2;
            auto st = LiveStacker::create(QStringLiteral("{\"master\":1,\"kappa\":3}"), &err2);
            for (int k = 1; st && k <= count && !stopped; ++k) {
                const CoreImage img = cam->capture(seconds, kind != QLatin1String("flat"), cancelled, progress, &error, &stopped);
                if (!img) break;
                st->add(img, kind + QString::number(k));
                onMain([this, label, k, count] { setStatus(L("%@を撮影中… %@ / %@", label, k, count)); });
            }
            if (!st) error = err2;
            if (!stopped && error.isEmpty() && st) {
                const CoreImage m = st->snapshot();
                if (!m) {
                    error = L("マスターを作れません");
                } else {
                    const QString type = kind.toUpper();
                    CameraDevice::setFitsCard(m, QStringLiteral("IMAGETYP"), QStringLiteral("MASTER ") + type);
                    const QString name = QStringLiteral("Master_%1_%2s").arg(type, CameraDevice::secondsText(seconds)) +
                                         (gain >= 0 ? QStringLiteral("_g%1").arg(int(gain)) : QString()) + QLatin1Char('_') +
                                         stamp(QDateTime::currentDateTime()) + QStringLiteral(".fits");
                    const QString path = QDir::toNativeSeparators(QDir(folder).filePath(name));
                    char err[512] = {0};
                    if (as_image_export_fits(m.get(), path.toUtf8().constData(), -32, 0, err, sizeof err) == 1) {
                        saved = path;
                        message = L("%@のマスターを作りました（%@ 枚・%@ 秒）: %@", label, count, CameraDevice::secondsText(seconds), name);
                    } else {
                        error = QString::fromUtf8(err);
                    }
                }
            }
        }
        if (stopped) message = L("%@の撮影を中止しました", label);
        else if (!error.isEmpty()) message = L("%@を作れません: %@", label, error);
        onMain([this, kind, message, saved, used] {
            makingMaster_.clear();
            exposureProgress_ = 0;
            setStatus(message);
            if (!saved.isEmpty()) {
                setOption(kind, saved);
                if (kind == QLatin1String("flat")) setSetting(QStringLiteral("flatExposure"), used);
            }
            emit progressChanged();
            emit stateChanged();
        });
    });
}

void LiveStackModel::cancelMaster() { cancel_->store(true); }
