#include "PlanetaryModel.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlEngine>
#include <QThread>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <cmath>
#include <vector>

#include "FileAccess.h"
#include "I18n.h"
#include "KeepAwake.h"

namespace {

QString takeString(char* p) {
    const QString s = p ? QString::fromUtf8(p) : QString();
    as_string_free(p);
    return s;
}

struct Progress {
    PlanetaryModel* model;
    std::atomic<bool>* cancel;
    QElapsedTimer timer;
    qint64 last = -1000;
};

}  // namespace

PlanetaryModel::PlanetaryModel(QObject* parent) : QObject(parent) {
    for (const QVariant& p : Catalog::instance().component(QStringLiteral("planetary.wavelet")).value("params").toList())
        wavelet_.insert(p.toMap().value("key").toString(), p.toMap().value("defaultValue").toString());
    status_ = L("動画（SER・AVI）か、連写した画像を開いてください");
}

PlanetaryModel::~PlanetaryModel() {
    cancel_ = true;
    // the core object is left to the process exit when a job still runs
    if (!running_) close();
}

void PlanetaryModel::close() {
    if (lucky_) as_lucky_free(lucky_);
    lucky_ = nullptr;
}

// ---------------------------------------------------------------- settings

int PlanetaryModel::bayer() const { return lucky_ ? as_lucky_bayer(lucky_) : 0; }

void PlanetaryModel::setBayer(int b) {
    if (!lucky_ || running_ || b == bayer()) return;
    as_lucky_set_bayer(lucky_, b);
    quality_.clear();
    rawQuality_.clear();
    emit openedChanged();
    emit analyzedChanged();
    loadFrame();
}

#define AS_SETTER(name, member, type)        \
    void PlanetaryModel::name(type v) {      \
        if (member == v) return;             \
        member = v;                          \
        emit settingsChanged();              \
    }
AS_SETTER(setTarget, target_, const QString&)
AS_SETTER(setKeepPercent, keepPercent_, double)
AS_SETTER(setApSize, apSize_, int)
AS_SETTER(setScale, scale_, double)
AS_SETTER(setLocalSelection, localSelection_, bool)
AS_SETTER(setNormalize, normalize_, bool)
#undef AS_SETTER

void PlanetaryModel::setRgbAlign(bool v) {
    if (rgbAlign_ == v) return;
    rgbAlign_ = v;
    emit settingsChanged();
    finish();
}

void PlanetaryModel::setWaveletOn(bool v) {
    if (waveletOn_ == v) return;
    waveletOn_ = v;
    emit settingsChanged();
    finish();
}

void PlanetaryModel::setValue(int, const QString& key, const QString& value) {
    if (wavelet_.value(key) == value) return;
    wavelet_.insert(key, value);
    ++revision_;
    emit settingsChanged();
    finish();
}

int PlanetaryModel::keepCount() const {
    int usable = 0;
    for (double q : rawQuality_) usable += q > 0;
    return usable == 0 ? 0 : std::max(1, int(std::lround(usable * keepPercent_ / 100.0)));
}

double PlanetaryModel::threshold() const {
    std::vector<double> q;
    for (double v : rawQuality_)
        if (v > 0) q.push_back(v);
    const int k = keepCount();
    if (q.empty() || k <= 0) return 0;
    std::sort(q.begin(), q.end(), std::greater<double>());
    const double best = q.front();
    return best > 0 ? q[size_t(std::min<int>(k, int(q.size())) - 1)] / best : 0;
}

// ---------------------------------------------------------------- open

static bool isMovie(const QString& name) {
    return QStringList{"mp4", "mov", "m4v"}.contains(QFileInfo(name).suffix().toLower());
}
static QString kNoMovies() {
    return L("MP4・MOV は Windows・Linux・Android 版ではまだ開けません（SER か無圧縮の AVI を使ってください）");
}

void PlanetaryModel::open(const QVariantList& urls) {
    if (running_ || urls.isEmpty()) return;
    if (FileAccess::anyForeign(urls)) {  // Android: documents of other apps are copied first
        const QStringList exts = Catalog::instance().supportedExtensions() + QStringList{"ser", "avi", "mp4", "mov", "m4v"};
        if (urls.size() == 1 && isMovie(FileAccess::displayName(urls.front().toUrl()))) {  // (not worth copying)
            openFailed(kNoMovies());
            return;
        }
        FileAccess::instance().importFiles(urls, exts, this, [this](const QStringList& files) {
            QVariantList local;
            for (const QString& f : files) local << QUrl::fromLocalFile(f);
            open(local);
        });
        return;
    }
    QStringList paths;
    for (const QVariant& v : urls)
        paths << (v.toUrl().isLocalFile() ? v.toUrl().toLocalFile() : v.toString());
    const QString first = paths.front();
    const QString ext = QFileInfo(first).suffix().toLower();
    if (paths.size() == 1 && isMovie(first)) {
        openFailed(kNoMovies());
        return;
    }
    const bool video = paths.size() == 1 && (ext == QLatin1String("ser") || ext == QLatin1String("avi"));
    const QStringList files = video ? paths : expandImageFiles(urls);
    // (a long video takes a while to look through: not on the screen's thread)
    opening_ = L("開いています: %@", QFileInfo(first).fileName());
    status_ = opening_;
    const int request = ++openRequest_;
    emit progressChanged();
    QPointer<PlanetaryModel> self(this);
    (void)QtConcurrent::run([self, video, files, paths, request]() {
        char err[1024] = {0};
        ASLucky* l = nullptr;
        if (video) {
            l = as_lucky_open_video(files.front().toUtf8().constData(), err, sizeof err);
        } else {
            std::vector<QByteArray> bytes;
            std::vector<const char*> ptrs;
            for (const QString& f : files) bytes.push_back(f.toUtf8());
            for (const QByteArray& b : bytes) ptrs.push_back(b.constData());
            if (ptrs.size() >= 2) l = as_lucky_open_images(ptrs.data(), int(ptrs.size()), err, sizeof err);
            else qstrncpy(err, L("2 枚以上の画像を選んでください").toUtf8().constData(), sizeof err);
        }
        const QString failure = QString::fromUtf8(err);
        QMetaObject::invokeMethod(qApp, [self, l, failure, paths, request]() {
            if (!self || request != self->openRequest_ || self->running_) {
                if (l) as_lucky_free(l);
                return;
            }
            self->opening_.clear();
            if (l) self->opened(l, paths);
            else self->openFailed(L("開けません: %@", QFileInfo(paths.front()).fileName() + QLatin1Char('\n') + failure));
        }, Qt::QueuedConnection);
    });
}

void PlanetaryModel::openFailed(const QString& why) {
    status_ = QString(why).replace(QLatin1Char('\n'), QLatin1Char(' '));
    emit progressChanged();
    FileAccess::report(why);
}

void PlanetaryModel::opened(ASLucky* l, const QStringList& paths) {
    const QString first = paths.front();
    close();
    lucky_ = l;
    sourceTitle_ = paths.size() == 1 ? QFileInfo(first).completeBaseName()
                                     : L("%@ ほか %@ 枚", QFileInfo(first).completeBaseName(), int(paths.size()) - 1);
    stackedFrames_ = 0;
    description_ = takeString(as_lucky_description(l));
    frameCount_ = as_lucky_count(l);
    char ferr[256] = {0};
    CoreImage f0 = wrapImage(as_lucky_frame(l, 0, ferr, sizeof ferr));
    ASImageInfo info{};
    if (f0) as_image_get_info(f0.get(), &info);
    mono_ = f0 && info.channels == 1;
    quality_.clear();
    rawQuality_.clear();
    damaged_ = 0;
    stacked_.reset();
    finished_.reset();
    resultMessage_.clear();
    frameIndex_ = 0;
    show_ = QStringLiteral("frame");
    status_ = description_;
    emit openedChanged();
    emit analyzedChanged();
    emit resultChanged();
    emit displayChanged();
    emit progressChanged();
    loadFrame();
}

// ---------------------------------------------------------------- frames

void PlanetaryModel::setFrameIndex(int i) {
    if (!lucky_) return;
    i = std::clamp(i, 0, std::max(0, frameCount_ - 1));
    if (i == frameIndex_ && frame_) return;
    frameIndex_ = i;
    show_ = QStringLiteral("frame");
    emit displayChanged();
    loadFrame();
}

void PlanetaryModel::loadFrame() {
    if (!lucky_ || running_) return;
    const int gen = ++frameGeneration_;
    ASLucky* l = lucky_;
    const int index = frameIndex_;
    const bool graded = analyzed();
    QPointer<PlanetaryModel> self(this);
    (void)QtConcurrent::run([=]() {
        char err[512] = {0};
        CoreImage f = wrapImage(as_lucky_frame(l, index, err, sizeof err));
        const QString note = graded ? takeString(as_lucky_frame_note(l, index)) : QString();
        QMetaObject::invokeMethod(qApp, [self, f, note, gen, index]() {
            if (!self || gen != self->frameGeneration_) return;
            self->frame_ = f;
            double q = index < int(self->rawQuality_.size()) ? self->rawQuality_[size_t(index)] : -1;
            double best = 0;
            for (double v : self->rawQuality_) best = std::max(best, v);
            self->frameNote_ = L("フレーム %@ / %@", index + 1, self->frameCount_) +
                               (q >= 0 && best > 0 ? L("   良さ %@", QString::number(q / best, 'f', 3)) : QString()) +
                               (note.isEmpty() ? QString() : QStringLiteral("   ") + note);
            emit self->frameChanged();
            self->refreshShown();
        }, Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------- analyze, stack

int PlanetaryModel::progressCallback(void* user, double fraction, const char* message) {
    auto* p = static_cast<Progress*>(user);
    const qint64 now = p->timer.elapsed();
    if (now - p->last > 80 || fraction >= 1) {
        p->last = now;
        const QString msg = message ? QString::fromUtf8(message) : QString();
        PlanetaryModel* m = p->model;
        QMetaObject::invokeMethod(m, [m, fraction, msg]() { m->report(fraction, msg); }, Qt::QueuedConnection);
    }
    return p->cancel->load() ? 1 : 0;
}

void PlanetaryModel::report(double fraction, const QString& message) {
    progress_ = fraction;
    if (!message.isEmpty()) status_ = message;
    emit progressChanged();
}

void PlanetaryModel::setRunning(bool r) {
    if (r == running_) return;
    running_ = r;
    KeepAwake::set(this, r);
    emit runningChanged();
}

void PlanetaryModel::cancel() { cancel_ = true; }

void PlanetaryModel::analyze() {
    if (!lucky_ || running_) return;
    cancel_ = false;
    setRunning(true);
    report(0, L("フレームを評価しています…"));
    ASLucky* l = lucky_;
    const QByteArray opts =
        QJsonDocument(QJsonObject{{"target", target_}}).toJson(QJsonDocument::Compact);
    QThread* t = QThread::create([this, l, opts]() {
        Progress p{this, &cancel_, {}, -1000};
        p.timer.start();
        char err[1024] = {0};
        const int ok = as_lucky_analyze(l, opts.constData(), &PlanetaryModel::progressCallback, &p, err, sizeof err);
        std::vector<double> q(size_t(std::max(0, as_lucky_count(l))), 0.0);
        if (ok == 1) as_lucky_frame_info(l, q.data(), nullptr, nullptr, int(q.size()));
        const int damaged = ok == 1 ? as_lucky_damaged_count(l) : 0;
        std::vector<int> rank(q.size(), 0);
        const int nr = ok == 1 ? as_lucky_ranking(l, rank.data(), int(rank.size())) : 0;
        const QString error = QString::fromUtf8(err);
        QMetaObject::invokeMethod(this, [this, ok, q, damaged, rank, nr, error]() {
            setRunning(false);
            if (ok != 1) {
                report(0, cancel_ ? L("中止しました") : L("エラー: %@", error));
                return;
            }
            rawQuality_ = q;
            double best = 0;
            for (double v : q) best = std::max(best, v);
            QVariantList list;
            for (double v : q) list << (best > 0 ? v / best : 0.0);
            quality_ = list;
            damaged_ = damaged;
            emit analyzedChanged();
            emit settingsChanged();
            report(1, damaged > 0 ? L("評価しました（壊れた %@ 枚を除外）", damaged) : L("評価しました"));
            if (nr > 0) {
                frameIndex_ = rank[0];  // the best frame
                show_ = QStringLiteral("frame");
                emit displayChanged();
                loadFrame();
            }
        }, Qt::QueuedConnection);
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

void PlanetaryModel::stack() {
    if (!lucky_ || running_) return;
    cancel_ = false;
    setRunning(true);
    report(0, L("重ね合わせています…"));
    ASLucky* l = lucky_;
    const QByteArray opts = QJsonDocument(QJsonObject{{"keepPercent", keepPercent_},
                                                      {"apSize", apSize_},
                                                      {"localSelection", localSelection_},
                                                      {"scale", scale_},
                                                      {"normalize", normalize_}})
                                .toJson(QJsonDocument::Compact);
    QThread* t = QThread::create([this, l, opts]() {
        Progress p{this, &cancel_, {}, -1000};
        p.timer.start();
        char err[1024] = {0};
        CoreImage img =
            wrapImage(as_lucky_stack(l, opts.constData(), &PlanetaryModel::progressCallback, &p, err, sizeof err));
        const QString message = img ? takeString(as_lucky_stack_message(l)) : QString();
        const QString error = QString::fromUtf8(err);
        QMetaObject::invokeMethod(this, [this, img, message, error]() {
            setRunning(false);
            if (!img) {
                report(0, cancel_ ? L("中止しました") : L("エラー: %@", error));
                return;
            }
            stacked_ = img;
            finished_.reset();
            resultMessage_ = message;
            if (lucky_) {
                int x = 0, y = 0, w = 0, h = 0, anchor = 0, frames = 0;
                double s = 1;
                as_lucky_stack_roi(lucky_, &x, &y, &w, &h, &s, &anchor, &frames);
                stackedFrames_ = frames;
            }
            show_ = QStringLiteral("after");
            emit resultChanged();
            emit displayChanged();
            report(1, message);
            finish();
        }, Qt::QueuedConnection);
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

void PlanetaryModel::finish() {
    if (!stacked_) return;
    const int gen = ++finishGeneration_;
    const CoreImage src = stacked_;
    const bool rgb = rgbAlign_, wave = waveletOn_;
    QJsonObject wo;
    for (auto it = wavelet_.constBegin(); it != wavelet_.constEnd(); ++it) wo.insert(it.key(), it.value());
    const QByteArray wjs = QJsonDocument(wo).toJson(QJsonDocument::Compact);
    QPointer<PlanetaryModel> self(this);
    (void)QtConcurrent::run([=]() {
        CoreImage img = src;
        char err[512] = {0};
        if (rgb) {
            CoreImage a = wrapImage(as_component_apply("color.rgb_align", "{\"mode\":\"auto\"}", img.get(), err, sizeof err));
            if (a) img = a;
        }
        if (wave) {
            CoreImage w = wrapImage(as_component_apply("planetary.wavelet", wjs.constData(), img.get(), err, sizeof err));
            if (w) img = w;
        }
        QMetaObject::invokeMethod(qApp, [self, img, gen]() {
            if (!self || gen != self->finishGeneration_) return;
            self->finished_ = img;
            self->refreshShown();
        }, Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------- display

void PlanetaryModel::setShow(const QString& s) {
    if (s == show_) return;
    show_ = s;
    emit displayChanged();
    refreshShown();
}

void PlanetaryModel::setDisplay(const QString& d) {
    if (d == display_) return;
    display_ = d;
    emit displayChanged();
    refreshShown();
}

ASDisplayStretch PlanetaryModel::stretchFor(const CoreImage& img) const {
    ASDisplayStretch s{};
    if (display_ == QLatin1String("stretch")) {
        as_image_display_stretch(img.get(), AS_PREVIEW_COLOR, AS_STRETCH_AUTO_LINKED, &s);
    } else if (display_ == QLatin1String("brighten")) {
        // the brightest part (99.9 %) white, without a curve
        constexpr int bins = 1024;
        std::vector<uint32_t> h(size_t(4) * bins, 0);
        const int groups = as_image_histogram4(img.get(), bins, h.data());
        double top = 0;
        for (int c = (groups == 3 ? 0 : 3); c < (groups == 3 ? 3 : 4); ++c) {
            uint64_t total = 0, acc = 0;
            for (int k = 0; k < bins; ++k) total += h[size_t(c) * bins + k];
            for (int k = 0; k < bins; ++k) {
                acc += h[size_t(c) * bins + k];
                if (total && double(acc) >= 0.999 * double(total)) {
                    top = std::max(top, double(k) / (bins - 1));
                    break;
                }
            }
        }
        const double k = 0.95 / std::max(0.02, top);
        for (int c = 0; c < 3; ++c) {
            s.c0[c] = 0;
            s.scale[c] = k;
            s.mid[c] = 0.5;
        }
        s.linear = 0;
    } else {
        as_image_display_stretch(img.get(), AS_PREVIEW_COLOR, AS_STRETCH_LINEAR, &s);
    }
    return s;
}

void PlanetaryModel::refreshShown() {
    CoreImage main, other;
    if (show_ == QLatin1String("frame") || !stacked_) main = frame_;
    else if (show_ == QLatin1String("before")) main = stacked_;
    else if (show_ == QLatin1String("after")) main = finished_ ? finished_ : stacked_;
    else {
        main = finished_ ? finished_ : stacked_;
        other = stacked_;
    }
    if (!main) return;
    const int gen = ++shownGeneration_;
    const ASDisplayStretch sm = stretchFor(main), so = other ? stretchFor(other) : ASDisplayStretch{};
    QPointer<PlanetaryModel> self(this);
    (void)QtConcurrent::run([=]() {
        QThread* ui = qApp->thread();
        auto* a = new ImageHandle(main, AS_PREVIEW_COLOR, sm);
        ImageHandle* b = other ? new ImageHandle(other, AS_PREVIEW_COLOR, so) : nullptr;
        a->moveToThread(ui);
        if (b) b->moveToThread(ui);
        QMetaObject::invokeMethod(qApp, [self, a, b, gen]() {
            if (!self || gen != self->shownGeneration_) {
                delete a;
                delete b;
                return;
            }
            for (ImageHandle* h : {a, b})
                if (h) {
                    h->setParent(self);
                    QQmlEngine::setObjectOwnership(h, QQmlEngine::CppOwnership);
                }
            if (self->image_) self->image_->deleteLater();
            if (self->compare_) self->compare_->deleteLater();
            self->image_ = a;
            self->compare_ = b;
            emit self->imagesChanged();
        }, Qt::QueuedConnection);
    });
}

void PlanetaryModel::hover(int x, int y) {
    const QString t = image_ && x >= 0 ? pixelText(image_->image().get(), x, y) : QString();
    if (t == hoverText_) return;
    hoverText_ = t;
    emit hoverTextChanged();
}

ImageHandle* PlanetaryModel::finishedImage() const {
    const CoreImage img = finished_ ? finished_ : stacked_;
    if (!img) return nullptr;
    // a planetary stack is looked at as it is (not stretched like a deep sky image: "自動" of the Image
    // Adjustment showed the planet saturated), as on the Mac
    as_image_set_display_referred(img.get(), 1);
    auto* h = new ImageHandle(img, AS_PREVIEW_COLOR, AS_STRETCH_LINEAR, 64, const_cast<PlanetaryModel*>(this));
    QQmlEngine::setObjectOwnership(h, QQmlEngine::CppOwnership);
    return h;
}

QString PlanetaryModel::adjustTitle() const {
    return (sourceTitle_.isEmpty() ? L("月・惑星") : sourceTitle_) +
           L("（%@ 枚を重ねた結果）", stackedFrames_ > 0 ? stackedFrames_ : keepCount());
}

bool PlanetaryModel::save(const QUrl& url) {
    const CoreImage img = finished_ ? finished_ : stacked_;
    if (!img) return false;
    const FileAccess::Output out = FileAccess::output(url, QStringLiteral("stack.tif"));
    const QString path = out.path;
    char err[1024] = {0};
    const QByteArray p = path.toUtf8();
    const bool fits = QFileInfo(path).suffix().toLower().startsWith(QLatin1String("fit"));
    bool ok = fits ? as_image_export_fits(img.get(), p.constData(), -32, 0, err, sizeof err) == 1
                         : as_image_save_tiff(img.get(), p.constData(), 16, 0, err, sizeof err) == 1;
    QString error = QString::fromUtf8(err);
    if (ok) ok = FileAccess::finish(out, &error);
    report(progress_, ok ? L("保存しました: %@", FileAccess::displayName(url)) : L("エラー: %@", error));
    return ok;
}
