#include "AdjustModel.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QQmlEngine>
#include <QThread>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>

#include "I18n.h"

namespace {

constexpr int kPreviewSize = 1600;  // the same as the macOS app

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

}  // namespace

AdjustModel::AdjustModel(QObject* parent) : QObject(parent) {
    previewChain_ = std::make_shared<Chain>();
    fullChain_ = std::make_shared<Chain>();
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    timer_->setInterval(40);  // settles a burst of changes (slider, typing) into one computation
    connect(timer_, &QTimer::timeout, this, &AdjustModel::compute);
    status_ = L("画像を開いてください");
}

AdjustModel::~AdjustModel() { ++generation_; }

// ---------------------------------------------------------------- the image

void AdjustModel::openFile(const QUrl& url) {
    const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    setStatus(L("読み込み中…"));
    setBusy(true);
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([self, path]() {
        QString error;
        CoreImage img = loadImage(path, &error);
        QMetaObject::invokeMethod(
            qApp,
            [self, img, error, path]() {
                if (!self) return;
                self->setBusy(false);
                if (!img) {
                    self->setStatus(L("読み込めません: %@", error));
                    return;
                }
                self->start(img, QFileInfo(path).fileName());
            },
            Qt::QueuedConnection);
    });
}

void AdjustModel::openImage(ImageHandle* image, const QString& title) {
    if (!image || !image->image()) return;
    start(image->image(), title);
}

void AdjustModel::start(CoreImage image, const QString& title) {
    ++generation_;
    original_ = std::move(image);
    originalPreview_ = wrapImage(as_image_preview(original_.get(), kPreviewSize));
    if (!originalPreview_) originalPreview_ = original_;
    title_ = title;
    ASImageInfo i{};
    as_image_get_info(original_.get(), &i);
    imageInfo_ = imageSummary(i);
    previewChain_ = std::make_shared<Chain>();
    fullChain_ = std::make_shared<Chain>();
    // a RAW opened as it is: develop it first (the processes after it need colors), as the macOS app does
    steps_.clear();
    if (isCfa(original_)) {
        Step s;
        s.id = QStringLiteral("color.debayer");
        for (const QVariant& p : Catalog::instance().component(s.id).value("params").toList())
            s.params.insert(p.toMap().value("key").toString(), p.toMap().value("defaultValue").toString());
        steps_.push_back(s);
    }
    selected_ = steps_.empty() ? -1 : 0;
    emit imageChanged();
    emit selectedChanged();
    setStatus(title_);
    changed();
}

// ---------------------------------------------------------------- the history

QVariantList AdjustModel::steps() const {
    QVariantList list;
    bool inMask = false;  // the processes after a mask (until "マスク解除") are shown inside it
    for (const Step& s : steps_) {
        const QVariantMap c = Catalog::instance().component(s.id);
        const bool maskOp = c.value("maskOperation").toBool();
        const bool clear = s.id == QLatin1String("mask.clear");
        const bool indented = inMask && !maskOp;
        if (maskOp && s.enabled) inMask = !clear;
        list << QVariantMap{{"componentId", s.id},
                            {"name", c.value("name", s.id)},
                            {"categoryTitle", c.value("categoryTitle")},
                            {"enabled", s.enabled},
                            {"maskOperation", maskOp},
                            {"indented", indented},
                            {"summary", summary(s)}};
    }
    return list;
}

QString AdjustModel::summary(const Step& s) const {
    const QVariantList params = Catalog::instance().component(s.id).value("params").toList();
    QStringList parts;
    for (int k = 0; k < params.size() && parts.size() < 3; ++k) {
        const QVariantMap spec = params[k].toMap();
        const QString v = s.params.value(spec.value("key").toString());
        const int type = spec.value("type").toInt();
        if (type == AS_PARAM_ENUM) {
            for (const QVariant& o : spec.value("options").toList())
                if (o.toMap().value("value").toString() == v) parts << o.toMap().value("label").toString();
        } else if (type == AS_PARAM_INT || type == AS_PARAM_FLOAT) {
            if (v != spec.value("defaultValue").toString()) parts << spec.value("label").toString() + QLatin1Char(' ') + v;
        }
    }
    return parts.join(QStringLiteral(" · "));
}

QString AdjustModel::componentId(int index) const {
    return index >= 0 && size_t(index) < steps_.size() ? steps_[size_t(index)].id : QString();
}

void AdjustModel::setSelected(int i) {
    if (i == selected_) return;
    selected_ = i;
    emit selectedChanged();
}

void AdjustModel::addStep(const QString& componentId) {
    if (!original_) return;
    const QVariantMap c = Catalog::instance().component(componentId);
    if (c.isEmpty()) return;
    size_t pos = selected_ >= 0 ? size_t(selected_) + 1 : steps_.size();
    pos = std::min(pos, steps_.size());
    // a process that needs colors on a RAW that is not developed yet: "カラー現像" first
    if (isCfa(original_) && !c.value("acceptsBayer").toBool()) {
        bool developed = false;
        for (size_t i = 0; i < pos; ++i)
            if (steps_[i].enabled && steps_[i].id == QLatin1String("color.debayer")) developed = true;
        if (!developed) {
            Step d;
            d.id = QStringLiteral("color.debayer");
            for (const QVariant& p : Catalog::instance().component(d.id).value("params").toList())
                d.params.insert(p.toMap().value("key").toString(), p.toMap().value("defaultValue").toString());
            steps_.insert(steps_.begin() + long(pos), d);
            ++pos;
        }
    }
    Step s;
    s.id = componentId;
    for (const QVariant& p : c.value("params").toList())
        s.params.insert(p.toMap().value("key").toString(), p.toMap().value("defaultValue").toString());
    steps_.insert(steps_.begin() + long(pos), s);
    selected_ = int(pos);
    emit selectedChanged();
    changed();
}

void AdjustModel::removeStep(int index) {
    if (index < 0 || size_t(index) >= steps_.size()) return;
    steps_.erase(steps_.begin() + index);
    if (selected_ >= int(steps_.size())) selected_ = int(steps_.size()) - 1;
    emit selectedChanged();
    changed();
}

void AdjustModel::removeAll() {
    steps_.clear();
    selected_ = -1;
    emit selectedChanged();
    changed();
}

void AdjustModel::moveStep(int from, int to) {
    if (from < 0 || size_t(from) >= steps_.size()) return;
    to = std::clamp(to, 0, int(steps_.size()) - 1);
    if (to == from) return;
    Step s = steps_[size_t(from)];
    steps_.erase(steps_.begin() + from);
    steps_.insert(steps_.begin() + to, s);
    if (selected_ == from) {
        selected_ = to;
        emit selectedChanged();
    }
    changed();
}

void AdjustModel::setEnabled(int index, bool on) {
    if (index < 0 || size_t(index) >= steps_.size() || steps_[size_t(index)].enabled == on) return;
    steps_[size_t(index)].enabled = on;
    changed();
}

QVariantList AdjustModel::enabledSteps() const {
    QVariantList out;
    for (const Step& s : steps_) {
        if (!s.enabled) continue;
        QVariantMap params;
        for (auto it = s.params.constBegin(); it != s.params.constEnd(); ++it) params.insert(it.key(), it.value());
        out << QVariantMap{{"componentId", s.id}, {"params", params}};
    }
    return out;
}

// ---------------------------------------------------------------- settings

QString AdjustModel::value(int step, const QString& key) const {
    return step >= 0 && size_t(step) < steps_.size() ? steps_[size_t(step)].params.value(key) : QString();
}

void AdjustModel::setValue(int step, const QString& key, const QString& v) {
    if (step < 0 || size_t(step) >= steps_.size() || steps_[size_t(step)].params.value(key) == v) return;
    steps_[size_t(step)].params.insert(key, v);
    changed();
}

void AdjustModel::resetParams(int step) {
    if (step < 0 || size_t(step) >= steps_.size()) return;
    Step& s = steps_[size_t(step)];
    for (const QVariant& p : Catalog::instance().component(s.id).value("params").toList())
        s.params.insert(p.toMap().value("key").toString(), p.toMap().value("defaultValue").toString());
    changed();
}

QStringList AdjustModel::files(int step, const QString& key) const {
    return value(step, key).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

void AdjustModel::addFiles(int step, const QString& key, const QVariantList& urls) {
    QStringList list = files(step, key);
    for (const QString& p : expandImageFiles(urls))
        if (!list.contains(p)) list << p;
    setValue(step, key, list.join(QLatin1Char('\n')));
}

void AdjustModel::removeFiles(int step, const QString& key, const QStringList& paths) {
    QStringList list = files(step, key);
    for (const QString& p : paths) list.removeAll(p);
    setValue(step, key, list.join(QLatin1Char('\n')));
}

void AdjustModel::clearFiles(int step, const QString& key) { setValue(step, key, QString()); }

// ---------------------------------------------------------------- computing

QString AdjustModel::json(const QHash<QString, QString>& params) {
    QJsonObject o;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) o.insert(it.key(), it.value());
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void AdjustModel::changed() {
    ++revision_;
    emit revisionChanged();
    emit stepsChanged();
    schedule();
}

void AdjustModel::schedule() {
    if (original_) timer_->start();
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
    chain.stages.resize(std::max(start, size_t(0)));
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
                // a mask from the image as it is here ("マスク解除": no mask)
                mask = wrapImage(as_component_make_mask(id.constData(), js.constData(), cur.get(), err, sizeof err));
                if (!mask && err[0]) notes << name + QStringLiteral(": ") + QString::fromUtf8(err);
            } else {
                CoreImage out = wrapImage(
                    as_component_apply_masked(id.constData(), js.constData(), cur.get(), mask.get(), err, sizeof err));
                const QString m = lastMessages();
                if (!m.isEmpty()) notes << name + QStringLiteral(": ") + m;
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
    // memory: keep the latest stages, drop the images of the earliest beyond the budget (the result stays)
    size_t total = 0;
    for (size_t i = chain.stages.size(); i > 0; --i) {
        Stage& st = chain.stages[i - 1];
        const bool shared = i >= 2 && chain.stages[i - 2].image == st.image;  // disabled / mask step: no own memory
        if (!shared) total += bytesOf(st.image);
        if (total > budgetBytes && i != chain.stages.size()) st.image.reset();
    }
    return cur;
}

void AdjustModel::compute() {
    if (!original_) return;
    const int gen = ++generation_;
    const std::vector<Step> steps = steps_;
    const CoreImage preview = originalPreview_, full = original_;
    std::shared_ptr<Chain> pchain = previewChain_, fchain = fullChain_;
    const size_t budget = size_t(std::clamp(Catalog::instance().physicalMemoryMB() / 4, 512, 6144)) << 20;
    const int stretch = stretchMode_;
    setBusy(true);
    QPointer<AdjustModel> self(this);
    std::atomic<int>* generation = &generation_;
    (void)QtConcurrent::run([=]() {
        QStringList notes;
        CoreImage p;
        {
            QMutexLocker l(&gPreviewLock);
            if (!self || generation->load() != gen) return;
            p = run(steps, preview, *pchain, size_t(256) << 20, *generation, gen, notes);
        }
        if (!p) return;
        const Shown sp = prepare(p, preview, false, stretch, notes);
        QMetaObject::invokeMethod(qApp, [self, sp, gen]() {
            if (self && self->generation_.load() == gen) self->publish(sp);
            else { delete sp.afterHandle; delete sp.beforeHandle; }
        }, Qt::QueuedConnection);
        // then the full image (the preview is shown meanwhile)
        if (preview == full) {
            QMetaObject::invokeMethod(qApp, [self, gen]() {
                if (self && self->generation_.load() == gen) self->setBusy(false);
            }, Qt::QueuedConnection);
            return;
        }
        QStringList fullNotes;
        CoreImage f;
        {
            QMutexLocker l(&gFullLock);
            if (!self || generation->load() != gen) return;
            f = run(steps, full, *fchain, budget, *generation, gen, fullNotes);
        }
        if (!f || generation->load() != gen) return;
        const Shown sf = prepare(f, full, true, stretch, fullNotes);
        QMetaObject::invokeMethod(qApp, [self, sf, gen]() {
            if (!self || self->generation_.load() != gen) {
                delete sf.afterHandle;
                delete sf.beforeHandle;
                return;
            }
            self->publish(sf);
            self->setBusy(false);
        }, Qt::QueuedConnection);
    });
}

AdjustModel::Shown AdjustModel::prepare(CoreImage after, CoreImage before, bool full, int stretch,
                                        const QStringList& notes) {
    Shown s;
    s.after = after;
    s.full = full;
    s.notes = notes;
    QThread* main = qApp->thread();
    s.afterHandle = new ImageHandle(after, AS_PREVIEW_COLOR, stretch, 2400);
    s.beforeHandle = new ImageHandle(before, AS_PREVIEW_COLOR, stretch, 2400);
    s.afterHandle->moveToThread(main);
    s.beforeHandle->moveToThread(main);
    if (!full) {  // the histogram of the result (the preview is enough and quick)
        constexpr int bins = 256;
        std::vector<uint32_t> h(size_t(4) * bins, 0);
        as_image_histogram4(after.get(), bins, h.data());
        for (int c = 0; c < 4; ++c) {
            uint32_t peak = 1;
            for (int k = 1; k < bins - 1; ++k) peak = std::max(peak, h[size_t(c) * bins + k]);
            QVariantList ch;
            for (int k = 0; k < bins; ++k) ch << std::min(1.0, double(h[size_t(c) * bins + k]) / peak);
            s.histogram << QVariant(ch);
        }
    }
    return s;
}

void AdjustModel::publish(const Shown& s) {
    afterImage_ = s.after;
    afterIsFull_ = s.full;
    messages_ = s.notes.join(QLatin1Char('\n'));
    if (!s.histogram.isEmpty()) histogram_ = s.histogram;
    for (ImageHandle* h : {s.afterHandle, s.beforeHandle}) {
        h->setParent(this);
        QQmlEngine::setObjectOwnership(h, QQmlEngine::CppOwnership);
    }
    if (after_) after_->deleteLater();
    if (before_) before_->deleteLater();
    after_ = s.afterHandle;
    before_ = s.beforeHandle;
    emit resultChanged();
    setStatus(s.full ? title_ : L("%@（プレビュー・全体を計算中…）", title_));
}

void AdjustModel::redisplay() {
    if (!afterImage_) return;
    const CoreImage after = afterImage_, before = afterIsFull_ ? original_ : originalPreview_;
    const bool full = afterIsFull_;
    const int stretch = stretchMode_;
    const QStringList notes = messages_.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const int gen = generation_.load();
    QPointer<AdjustModel> self(this);
    (void)QtConcurrent::run([=]() {
        Shown s = prepare(after, before, full, stretch, notes);
        QMetaObject::invokeMethod(qApp, [self, s, gen]() {
            if (self && self->generation_.load() == gen) self->publish(s);
            else { delete s.afterHandle; delete s.beforeHandle; }
        }, Qt::QueuedConnection);
    });
}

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

void AdjustModel::setView(const QString& v) {
    if (v == view_) return;
    view_ = v;
    emit displayChanged();
}

void AdjustModel::setStretchMode(int m) {
    if (m == stretchMode_) return;
    stretchMode_ = m;
    emit displayChanged();
    redisplay();
}

void AdjustModel::hover(int x, int y) {
    ImageHandle* h = view_ == QLatin1String("before") ? before_.data() : after_.data();
    const QString t = h && x >= 0 ? pixelText(h->image().get(), x, y) : QString();
    if (t == hoverText_) return;
    hoverText_ = t;
    emit hoverTextChanged();
}

// ---------------------------------------------------------------- export

bool AdjustModel::exportImage(const QUrl& url, const QString& format, bool asShown) {
    if (!original_) return false;
    const QString path = url.isLocalFile() ? url.toLocalFile() : url.toString();
    setStatus(L("書き出しています…"));
    setBusy(true);
    const std::vector<Step> steps = steps_;
    const CoreImage full = original_;
    const CoreImage ready = afterIsFull_ ? afterImage_ : CoreImage();
    const int stretch = stretchMode_;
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
        } else {  // png / jpg: as shown, 8 bit
            ImageHandle h(img, AS_PREVIEW_COLOR, stretch, 16);
            const QImage q = h.renderRegion(0, 0, h.width(), h.height(), h.width(), h.height());
            ok = !q.isNull() && q.convertToFormat(QImage::Format_RGB888).save(path, nullptr, 95);
            if (!ok) error = L("保存できません: %@", path);
        }
        if (!ok && error.isEmpty()) error = QString::fromUtf8(err);
        QMetaObject::invokeMethod(qApp, [self, ok, error, path]() {
            if (!self) return;
            self->setBusy(false);
            self->setStatus(ok ? L("保存しました: %@", QFileInfo(path).fileName()) : L("エラー: %@", error));
        }, Qt::QueuedConnection);
    });
    return true;
}
