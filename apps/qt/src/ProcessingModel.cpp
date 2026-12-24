#include "ProcessingModel.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QQmlEngine>
#include <QSettings>

#include "FileAccess.h"
#include <QThread>
#include <QtConcurrent/QtConcurrent>
#include <algorithm>
#include <functional>
#include <vector>

#include "I18n.h"

namespace {

const char* kSettingsKey = "lastPipeline";

// text out of a (buf, len) function of the C API
QString fetch(const std::function<int(char*, int)>& f) {
    const int n = f(nullptr, 0);
    if (n <= 0) return QString();
    std::vector<char> buf(size_t(n) + 1, 0);
    f(buf.data(), n);
    return QString::fromUtf8(buf.data());
}

QByteArray u8(const QString& s) { return s.toUtf8(); }

struct RunContext {
    ProcessingModel* model;
    std::atomic<bool>* cancel;
    QElapsedTimer timer;
    qint64 last = -1000;
    QMutex lock;
    ASPipeline* core;
};

}  // namespace

ProcessingModel::ProcessingModel(QObject* parent) : QObject(parent) {
    core_ = as_pipeline_create(1);
    QSettings s;
    const QString json = s.value(kSettingsKey).toString();
    char err[512] = {0};
    if (json.isEmpty() || as_pipeline_from_json(core_, u8(json).constData(), err, sizeof err) != 1)
        as_pipeline_load_preset(core_, "stack_color");  // first start: the full sequence
    reloadSteps();
    selected_ = steps_.isEmpty() ? -1 : 0;
    status_ = L("準備完了");
    // phones: the results in the app's folder (the folders of the pickers are other apps' documents)
    if (FileAccess::instance().mobile()) {
        const QString out = FileAccess::documentsFolder() + QStringLiteral("/Processing");
        QDir().mkpath(out);
        if (QDir::cleanPath(outputDirectory()) != QDir::cleanPath(out)) setOutputDirectory(out);
    }
}

ProcessingModel::~ProcessingModel() {
    cancel_ = true;
    // the run thread ends at the next progress report; the pipeline is left to the process exit
}

// ---------------------------------------------------------------- steps

void ProcessingModel::reloadSteps() {
    const int n = as_pipeline_step_count(core_);
    stepStatus_.resize(n);
    QVariantList list;
    for (int i = 0; i < n; ++i) {
        const QString id = QString::fromUtf8(as_pipeline_step_component(core_, i));
        const QVariantMap c = Catalog::instance().component(id);
        list << QVariantMap{{"componentId", id},
                            {"name", c.value("name", id)},
                            {"category", c.value("category")},
                            {"categoryTitle", c.value("categoryTitle")},
                            {"enabled", as_pipeline_step_enabled(core_, i) != 0},
                            {"status", i < stepStatus_.size() ? stepStatus_[i] : 0},
                            {"summary", summary(i)}};
    }
    steps_ = list;
    emit stepsChanged();
}

void ProcessingModel::changed() {
    ++revision_;
    std::fill(stepStatus_.begin(), stepStatus_.end(), 0);  // the last run's status no longer applies
    reloadSteps();
    emit revisionChanged();
    QSettings s;
    s.setValue(kSettingsKey, fetch([this](char* b, int n) { return as_pipeline_to_json(core_, b, n); }));
}

void ProcessingModel::setSelected(int i) {
    if (i == selected_) return;
    selected_ = i;
    emit selectedChanged();
}

QString ProcessingModel::componentId(int index) const {
    if (index < 0 || index >= steps_.size()) return QString();
    return steps_[index].toMap().value("componentId").toString();
}

int ProcessingModel::firstInputStep() const {
    for (int i = 0; i < steps_.size(); ++i)
        if (componentId(i) == QLatin1String("input.files")) return i;
    return -1;
}

QString ProcessingModel::summary(int i) const {
    const QString id = QString::fromUtf8(as_pipeline_step_component(core_, i));
    if (id == QLatin1String("input.files")) {
        QStringList parts;
        for (const FrameRoleInfo& r : kFrameRoles) {
            const int n = value(i, QString::fromLatin1(r.key)).split(QLatin1Char('\n'), Qt::SkipEmptyParts).size();
            if (n > 0) parts << QStringLiteral("%1 %2").arg(L(r.label)).arg(n);
        }
        return parts.isEmpty() ? L("ファイル未指定") : parts.join(QStringLiteral(" / "));
    }
    const QVariantMap c = Catalog::instance().component(id);
    QStringList parts;
    const QVariantList params = c.value("params").toList();
    for (int k = 0; k < params.size() && k < 3; ++k) {
        const QVariantMap spec = params[k].toMap();
        const QString key = spec.value("key").toString();
        const QString v = value(i, key);
        switch (spec.value("type").toInt()) {
        case AS_PARAM_ENUM:
            for (const QVariant& o : spec.value("options").toList())
                if (o.toMap().value("value").toString() == v) parts << o.toMap().value("label").toString();
            break;
        case AS_PARAM_FILE:
            if (!v.isEmpty()) parts << QFileInfo(v).fileName();
            break;
        case AS_PARAM_STRING:
            if (!v.isEmpty() && key == QLatin1String("folder")) parts << v + QLatin1Char('/');
            if (!v.isEmpty() && key == QLatin1String("fileName")) parts << v;
            break;
        default:
            break;
        }
    }
    return parts.join(QStringLiteral(" · "));
}

void ProcessingModel::addStep(const QString& id) {
    insertStep(id, selected_ >= 0 ? selected_ + 1 : steps_.size());
}

void ProcessingModel::insertStep(const QString& id, int position) {
    if (running_) return;
    const int pos = std::clamp(position, 0, int(steps_.size()));
    const int idx = as_pipeline_add_step(core_, u8(id).constData(), pos < steps_.size() ? pos : -1);
    if (idx < 0) return;
    stepStatus_.insert(idx, 0);
    changed();
    selected_ = idx;
    emit selectedChanged();
}

void ProcessingModel::removeStep(int index) {
    if (running_ || index < 0 || index >= steps_.size()) return;
    as_pipeline_remove_step(core_, index);
    stepStatus_.remove(index);
    changed();
    if (selected_ >= steps_.size()) selected_ = steps_.size() - 1;
    emit selectedChanged();
}

void ProcessingModel::moveStep(int from, int to) {
    if (running_ || from < 0 || from >= steps_.size()) return;
    to = std::clamp(to, 0, int(steps_.size()) - 1);
    if (to == from) return;
    as_pipeline_move_step(core_, from, to);
    const bool wasSelected = selected_ == from;
    changed();
    if (wasSelected) {
        selected_ = to;
        emit selectedChanged();
    }
}

void ProcessingModel::setEnabled(int index, bool on) {
    if (index < 0 || index >= steps_.size()) return;
    as_pipeline_set_step_enabled(core_, index, on ? 1 : 0);
    changed();
}

void ProcessingModel::loadPreset(const QString& name) {
    if (running_) return;
    // keep the output folder and the files
    const QString out = outputDirectory();
    QHash<QString, QString> keep;
    const int in = firstInputStep();
    if (in >= 0)
        for (const FrameRoleInfo& r : kFrameRoles) keep.insert(r.key, value(in, QString::fromLatin1(r.key)));
    QString imagePath;
    for (int i = 0; i < steps_.size(); ++i)
        if (componentId(i) == QLatin1String("input.image")) imagePath = value(i, QStringLiteral("path"));
    if (as_pipeline_load_preset(core_, u8(name).constData()) != 1) return;
    as_pipeline_set_output_dir(core_, u8(out).constData());
    reloadSteps();
    const int in2 = firstInputStep();
    if (in2 >= 0)
        for (auto it = keep.constBegin(); it != keep.constEnd(); ++it)
            as_pipeline_set_param(core_, in2, u8(it.key()).constData(), u8(it.value()).constData());
    if (!imagePath.isEmpty())
        for (int i = 0; i < steps_.size(); ++i)
            if (componentId(i) == QLatin1String("input.image"))
                as_pipeline_set_param(core_, i, "path", u8(imagePath).constData());
    hasResults_ = false;
    emit resultsChanged();
    changed();
    selected_ = steps_.isEmpty() ? -1 : 0;
    emit selectedChanged();
}

QVariantList ProcessingModel::presets() const {
    return {QVariantMap{{"id", "calibration"}, {"title", L("キャリブレーションのみ")}},
            QVariantMap{{"id", "stack_color"}, {"title", L("キャリブレーション＋位置合わせ＋スタック＋カラー現像")}},
            QVariantMap{{"id", "calibration_color"}, {"title", L("キャリブレーション＋カラー現像（各フレーム）")}},
            QVariantMap{{"id", "develop_image"}, {"title", L("1枚の画像をカラー現像（スタック済みベイヤー画像など）")}},
            QVariantMap{{"id", "finish_image"}, {"title", L("1枚の画像を仕上げる（ストレッチ・トーンカーブ・レベル）")}}};
}

QVariantList ProcessingModel::outputModes() const {
    return {QVariantMap{{"id", "number"}, {"title", L("連番を付ける（上書きしない）")}},
            QVariantMap{{"id", "ask"}, {"title", L("実行前に確認する")}},
            QVariantMap{{"id", "overwrite"}, {"title", L("上書きする")}}};
}

QVariantList ProcessingModel::stretchModes() const {
    return {QVariantMap{{"id", AS_STRETCH_AUTOMATIC}, {"title", L("自動")},
                        {"help", L("リニア画像は表示用に引き伸ばし、階調処理済みの画像は値のまま表示します（TIFF保存の「自動」と同じ見え方）")}},
            QVariantMap{{"id", AS_STRETCH_AUTO_LINKED}, {"title", L("引き伸ばす（色を保つ）")},
                        {"help", L("常に表示用に引き伸ばします（R・G・Bを同じ量だけ。色のバランスは保存される画像と同じ）")}},
            QVariantMap{{"id", AS_STRETCH_AUTO}, {"title", L("引き伸ばす（色ごと）")},
                        {"help", L("常に色ごとに引き伸ばします（色かぶりを除いた見え方。保存される画像とは色が異なります）")}},
            QVariantMap{{"id", AS_STRETCH_LINEAR}, {"title", L("そのまま（保存される値）")},
                        {"help", L("値をそのまま表示します（保存されるTIFF・FITSの値と同じ）")}}};
}

// ---------------------------------------------------------------- settings

QString ProcessingModel::value(int step, const QString& key) const {
    if (step < 0) return QString();
    const QByteArray k = u8(key);
    return fetch([&](char* b, int n) { return as_pipeline_get_param(core_, step, k.constData(), b, n); });
}

void ProcessingModel::setValue(int step, const QString& key, const QString& v) {
    if (step < 0 || step >= steps_.size() || value(step, key) == v) return;
    as_pipeline_set_param(core_, step, u8(key).constData(), u8(v).constData());
    changed();
}

void ProcessingModel::resetParams(int step) {
    const QVariantMap c = Catalog::instance().component(componentId(step));
    for (const QVariant& p : c.value("params").toList()) {
        const QVariantMap spec = p.toMap();
        as_pipeline_set_param(core_, step, u8(spec.value("key").toString()).constData(),
                              u8(spec.value("defaultValue").toString()).constData());
    }
    changed();
}

QString ProcessingModel::outputDirectory() const {
    return fetch([this](char* b, int n) { return as_pipeline_get_output_dir(core_, b, n); });
}

void ProcessingModel::setOutputDirectory(const QString& dir) {
    as_pipeline_set_output_dir(core_, u8(QDir::toNativeSeparators(dir)).constData());
    changed();
}

QString ProcessingModel::outputMode() const {
    return fetch([this](char* b, int n) { return as_pipeline_get_output_mode(core_, b, n); });
}

void ProcessingModel::setOutputMode(const QString& mode) {
    as_pipeline_set_output_mode(core_, u8(mode).constData());
    changed();
}

int ProcessingModel::memoryBudgetMB() const { return as_pipeline_get_memory_budget(core_); }

void ProcessingModel::setMemoryBudgetMB(int mb) {
    as_pipeline_set_memory_budget(core_, mb);
    changed();
}

// ---------------------------------------------------------------- file lists

QStringList ProcessingModel::files(int step, const QString& key) const {
    return value(step, key).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

QString ProcessingModel::urlToPath(const QUrl& url) const {
    return QDir::toNativeSeparators(url.isLocalFile() ? url.toLocalFile() : url.toString());
}

QUrl ProcessingModel::pathToUrl(const QString& path) const { return QUrl::fromLocalFile(path); }

QString ProcessingModel::fileName(const QString& path) const { return QFileInfo(path).fileName(); }

void ProcessingModel::addFiles(int step, const QString& key, const QVariantList& urls) {
    // (documents of other apps on phones are copied first, in the background)
    FileAccess::instance().importImages(urls, this, [this, step, key](const QStringList& paths) {
        if (step < 0 || step >= steps_.size()) return;
        QStringList list = files(step, key);
        for (const QString& p : paths)
            if (!list.contains(p)) list << p;
        setValue(step, key, list.join(QLatin1Char('\n')));
        loadHeaders(list);
    });
}

void ProcessingModel::removeFiles(int step, const QString& key, const QStringList& paths) {
    QStringList list = files(step, key);
    for (const QString& p : paths) list.removeAll(p);
    setValue(step, key, list.join(QLatin1Char('\n')));
}

void ProcessingModel::clearFiles(int step, const QString& key) { setValue(step, key, QString()); }

QString ProcessingModel::header(const QString& path) const {
    const auto it = headers_.constFind(path);
    if (it == headers_.constEnd()) {
        const_cast<ProcessingModel*>(this)->loadHeaders({path});
        return QString();
    }
    return it.value();
}

void ProcessingModel::loadHeaders(const QStringList& paths) {
    QStringList missing;
    for (const QString& p : paths)
        if (!headers_.contains(p)) {
            missing << p;
            headers_.insert(p, QString());  // being read
        }
    if (missing.isEmpty()) return;
    QPointer<ProcessingModel> self(this);
    (void)QtConcurrent::run([self, missing]() {
        QHash<QString, QString> read;
        for (const QString& p : missing) {
            ASImageInfo info{};
            char err[512] = {0};
            if (as_image_read_header(u8(p).constData(), &info, err, sizeof err) == 1) read.insert(p, imageSummary(info));
            else read.insert(p, QStringLiteral("!") + QString::fromUtf8(err));
        }
        QMetaObject::invokeMethod(
            qApp,
            [self, read]() {
                if (!self) return;
                for (auto it = read.constBegin(); it != read.constEnd(); ++it) self->headers_.insert(it.key(), it.value());
                emit self->headersChanged();
            },
            Qt::QueuedConnection);
    });
}

// ---------------------------------------------------------------- run

void ProcessingModel::setStatus(const QString& s) {
    if (s == status_) return;
    status_ = s;
    emit statusTextChanged();
}

void ProcessingModel::run() {
    if (running_) return;
    if (outputDirectory().isEmpty()) {
        emit outputDirectoryNeeded();
        return;
    }
    if (outputMode() == QLatin1String("ask")) {
        const QStringList existing =
            fetch([this](char* b, int n) { return as_pipeline_existing_outputs(core_, b, n); })
                .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        if (!existing.isEmpty()) {
            emit overwriteQuestion(existing, QString::asprintf("%04d", as_pipeline_next_run_number(core_)));
            return;
        }
    }
    startRun();
}

void ProcessingModel::runWithNaming(const QString& naming) {
    if (running_) return;
    as_pipeline_set_next_run_naming(core_, u8(naming).constData());
    startRun();
}

void ProcessingModel::cancel() { cancel_ = true; }

void ProcessingModel::applyStatuses() {
    bool any = false;
    for (int i = 0; i < stepStatus_.size(); ++i) {
        const int st = as_pipeline_step_status(core_, i);
        if (st != stepStatus_[i]) {
            stepStatus_[i] = st;
            any = true;
        }
    }
    if (!any) return;
    for (int i = 0; i < steps_.size() && i < stepStatus_.size(); ++i) {
        QVariantMap m = steps_[i].toMap();
        m.insert("status", stepStatus_[i]);
        steps_[i] = m;
    }
    emit stepsChanged();
}

void ProcessingModel::pageLeft() {
    releaseWanted_ = false;
    if (running_) return;  // (the run needs them; it is let go of at the next page change)
    if (previewLoading_) {  // an image of the pipeline is being read: after it
        releaseWanted_ = true;
        return;
    }
    const int keptMB = as_pipeline_frames_memory_kb(core_) / 1024;
    if (keptMB < 256) return;
    // short: less free than half of the memory (the frames of a run are allowed most of what was free)
    const int freeMB = as_memory_for_work_mb();
    if (freeMB > 0 && freeMB > Catalog::instance().physicalMemoryMB() / 2) return;
    const int letGo = as_pipeline_release_frames(core_) / 1024;
    if (letGo <= 0) return;
    log_ << QVariantMap{{"level", 0},
                        {"text", L("処理したフレーム（%@ MB）を、ほかの画面のためにメモリから外しました（もう一度実行すると見られます）", letGo)}};
    emit logChanged();
}

void ProcessingModel::startRun() {
    running_ = true;
    cancel_ = false;
    progress_ = 0;
    log_.clear();
    std::fill(stepStatus_.begin(), stepStatus_.end(), 0);
    // the shown image of the last run (up to a full RGB frame) is let go: the run needs the memory
    if (previewImage_ && !previewKey_.startsWith(QLatin1String("file:"))) {
        previewImage_->deleteLater();
        previewImage_ = nullptr;
        emit previewChanged();
    }
    emit runningChanged();
    emit progressChanged();
    emit logChanged();
    setStatus(L("実行中…"));

    auto* ctx = new RunContext{this, &cancel_, {}, -1000, {}, core_};
    ctx->timer.start();
    QPointer<ProcessingModel> self(this);
    QThread* thread = QThread::create([ctx, self]() {
        auto progressCb = [](void* user, double fraction, const char* message) -> int {
            auto* c = static_cast<RunContext*>(user);
            bool send;
            {
                QMutexLocker l(&c->lock);
                const qint64 now = c->timer.elapsed();
                send = now - c->last > 50 || fraction >= 1;
                if (send) c->last = now;
            }
            if (send) {
                const QString msg = message ? QString::fromUtf8(message) : QString();
                QVector<int> statuses;
                for (int i = 0, n = as_pipeline_step_count(c->core); i < n; ++i)
                    statuses << as_pipeline_step_status(c->core, i);
                ProcessingModel* m = c->model;
                QMetaObject::invokeMethod(
                    m,
                    [m, fraction, msg]() {
                        m->progress_ = fraction;
                        emit m->progressChanged();
                        if (!msg.isEmpty()) m->setStatus(msg);
                        m->applyStatuses();
                    },
                    Qt::QueuedConnection);
            }
            return c->cancel->load() ? 1 : 0;
        };
        auto logCb = [](void* user, int level, const char* message) {
            auto* c = static_cast<RunContext*>(user);
            const QString msg = message ? QString::fromUtf8(message) : QString();
            ProcessingModel* m = c->model;
            QMetaObject::invokeMethod(
                m,
                [m, level, msg]() {
                    m->log_ << QVariantMap{{"level", level}, {"text", msg}};
                    emit m->logChanged();
                },
                Qt::QueuedConnection);
        };
        char err[2048] = {0};
        const int outcome = as_pipeline_run(ctx->core, progressCb, logCb, ctx, err, sizeof err);
        const QString error = QString::fromUtf8(err);
        ProcessingModel* m = ctx->model;
        delete ctx;
        QMetaObject::invokeMethod(
            m,
            [m, outcome, error]() {
                m->running_ = false;
                m->hasResults_ = true;
                m->applyStatuses();
                if (outcome == AS_RUN_OK) {
                    m->progress_ = 1;
                    emit m->progressChanged();
                    m->setStatus(L("完了"));
                    if (m->previewKey_.isEmpty() || m->previewKey_.startsWith(QLatin1String("file:")))
                        m->previewKey_ = as_pipeline_has_result(m->core_)
                                             ? QStringLiteral("result")
                                             : (as_pipeline_frame_count(m->core_, AS_ROLE_LIGHT) > 0 ? QStringLiteral("light:0")
                                                                                                      : QString());
                } else if (outcome == AS_RUN_CANCELLED) {
                    m->setStatus(L("キャンセルしました"));
                } else {
                    m->setStatus(L("エラー: %@", error));
                }
                emit m->runningChanged();
                emit m->resultsChanged();
                m->refreshPreview();
            },
            Qt::QueuedConnection);
    });
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
    thread->start();
}

// ---------------------------------------------------------------- flow files

bool ProcessingModel::saveFlow(const QUrl& url) {
    const FileAccess::Output out = FileAccess::output(url, QStringLiteral("flow.json"));
    QFile f(out.path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setStatus(L("保存できません: %@", f.errorString()));
        return false;
    }
    f.write(u8(fetch([this](char* b, int n) { return as_pipeline_to_json(core_, b, n); })));
    f.close();
    QString error;
    if (!FileAccess::finish(out, &error)) {
        setStatus(L("保存できません: %@", error));
        return false;
    }
    setStatus(L("保存しました: %@", FileAccess::displayName(url)));
    return true;
}

bool ProcessingModel::openFlow(const QUrl& url) {
    if (running_) return false;
    QFile f(FileAccess::fileNameOf(url));
    if (!f.open(QIODevice::ReadOnly)) {
        setStatus(L("読み込めません: %@", f.errorString()));
        return false;
    }
    char err[1024] = {0};
    if (as_pipeline_from_json(core_, f.readAll().constData(), err, sizeof err) != 1) {
        setStatus(L("読み込めません: %@", QString::fromUtf8(err)));
        return false;
    }
    hasResults_ = false;
    emit resultsChanged();
    changed();
    selected_ = steps_.isEmpty() ? -1 : 0;
    emit selectedChanged();
    setStatus(L("読み込みました: %@", QFileInfo(f.fileName()).fileName()));
    return true;
}

// ---------------------------------------------------------------- preview

QVariantList ProcessingModel::previewSources() const {
    QVariantList list;
    if (!hasResults_ || running_) return list;
    if (as_pipeline_has_result(core_)) list << QVariantMap{{"key", "result"}, {"title", L("結果画像")}};
    for (const FrameRoleInfo& r : kFrameRoles) {
        if (r.role == AS_ROLE_LIGHT || !as_pipeline_has_master(core_, r.role)) continue;
        list << QVariantMap{{"key", QStringLiteral("master:%1").arg(r.role)}, {"title", L("マスター%@", L(r.label))}};
    }
    return list;
}

int ProcessingModel::processedLightCount() const {
    return hasResults_ && !running_ ? as_pipeline_frame_count(core_, AS_ROLE_LIGHT) : 0;
}

QString ProcessingModel::previewTitle() const {
    if (previewKey_ == QLatin1String("result")) return L("結果画像");
    if (previewKey_.startsWith(QLatin1String("light:"))) return L("処理後ライト #%@", previewKey_.mid(6).toInt() + 1);
    if (previewKey_.startsWith(QLatin1String("master:"))) {
        const int role = previewKey_.mid(7).toInt();
        for (const FrameRoleInfo& r : kFrameRoles)
            if (r.role == role) return L("マスター%@", L(r.label));
    }
    if (previewKey_.startsWith(QLatin1String("file:"))) return QFileInfo(previewKey_.mid(5)).fileName();
    return QString();
}

void ProcessingModel::show(const QString& key) {
    previewKey_ = key;
    refreshPreview();
}

void ProcessingModel::setColorPreview(bool on) {
    if (on == colorPreview_) return;
    colorPreview_ = on;
    emit displayChanged();
    refreshPreview();
}

void ProcessingModel::setStretchMode(int m) {
    if (m == stretchMode_) return;
    stretchMode_ = m;
    emit displayChanged();
    refreshPreview();
}

void ProcessingModel::refreshPreview() {
    if (previewKey_.isEmpty()) {
        previewImage_ = nullptr;
        previewInfo_.clear();
        previewStats_.clear();
        previewNote_.clear();
        emit previewChanged();
        return;
    }
    if (!previewKey_.startsWith(QLatin1String("file:")) && running_) return;
    const int generation = ++previewGeneration_;
    const QString key = previewKey_;
    const int color = colorPreview_ ? AS_PREVIEW_COLOR : AS_PREVIEW_MOSAIC;
    const int stretch = stretchMode_;
    ASPipeline* core = core_;
    QThread* main = thread();
    previewLoading_ = true;
    emit previewLoadingChanged();
    QPointer<ProcessingModel> self(this);
    (void)QtConcurrent::run([=]() {
        CoreImage img;
        QString error;
        char err[1024] = {0};
        if (key.startsWith(QLatin1String("file:"))) img = loadImage(key.mid(5), &error);
        else if (key == QLatin1String("result")) img = wrapImage(as_pipeline_get_image(core, AS_TARGET_RESULT, 0, err, sizeof err));
        else if (key.startsWith(QLatin1String("light:")))
            img = wrapImage(as_pipeline_get_image(core, AS_ROLE_LIGHT, key.mid(6).toInt(), err, sizeof err));
        else if (key.startsWith(QLatin1String("master:")))
            img = wrapImage(as_pipeline_get_image(core, key.mid(7).toInt(), 0, err, sizeof err));
        if (!img && error.isEmpty()) error = QString::fromUtf8(err);
        ImageHandle* handle = nullptr;
        QString info = error, stats, note;
        if (img) {
            ASImageInfo i{};
            as_image_get_info(img.get(), &i);
            info = imageSummary(i);
            stats = statisticsText(img.get());
            handle = new ImageHandle(img, color, stretch);
            const bool referred = as_image_is_display_referred(img.get()) != 0;
            if (handle->isLinearDisplay()) {
                note = referred ? L("表示: 階調処理済みの値のまま（保存されるTIFFと同じ見え方）")
                                : L("表示: 値のまま（リニア画像は暗く見えます）");
            } else if (handle->stretch().camera == 1) {
                note = L("表示: RAW をカメラの仕上がりに近い見え方で表示しています（値は変えていません）");
            } else {
                note = referred ? L("表示: 階調処理済みの画像をさらに表示用に引き伸ばしています（保存される画像より明るく見えます）")
                                : L("表示: リニア画像のため表示用に引き伸ばしています（値は変えていません）");
                if (stretch == AS_STRETCH_AUTO) note += L("・色ごと");
            }
            handle->moveToThread(main);
        }
        QMetaObject::invokeMethod(
            qApp,
            [self, generation, handle, info, stats, note]() {
                if (!self || generation != self->previewGeneration_) {
                    delete handle;
                    return;
                }
                if (self->previewImage_) self->previewImage_->deleteLater();
                if (handle) {
                    handle->setParent(self);
                    QQmlEngine::setObjectOwnership(handle, QQmlEngine::CppOwnership);
                }
                self->previewImage_ = handle;
                self->previewInfo_ = info;
                self->previewStats_ = stats;
                self->previewNote_ = note;
                self->previewLoading_ = false;
                emit self->previewLoadingChanged();
                emit self->previewChanged();
                if (self->releaseWanted_) self->pageLeft();  // the page was left while it was read
            },
            Qt::QueuedConnection);
    });
}

void ProcessingModel::hover(int x, int y) {
    const QString t = previewImage_ && x >= 0 ? pixelText(previewImage_->image().get(), x, y) : QString();
    if (t == hoverText_) return;
    hoverText_ = t;
    emit hoverTextChanged();
}
