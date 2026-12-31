#include "TimelapseModel.h"

#include <QBuffer>
#include <QSysInfo>
#include <QStandardPaths>
#include <QGuiApplication>
#include <QDesktopServices>
#include <QClipboard>
#include <QCollator>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQmlEngine>
#include <QSettings>
#include <QThread>
#include <QUuid>
#include <QtConcurrent/QtConcurrent>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <numeric>
#include <set>
#include <thread>

#include "Exif.h"
#include "FileAccess.h"
#include "I18n.h"
#include "KeepAwake.h"
#include "Icon.h"
#include "VideoWriter.h"

namespace {

using Cancel = std::shared_ptr<std::atomic<bool>>;

QString jsonText(const QJsonObject& o) { return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)); }
QString jsonText(const QJsonArray& a) { return QString::fromUtf8(QJsonDocument(a).toJson(QJsonDocument::Compact)); }

void onMain(std::function<void()> fn) {
    if (QCoreApplication* app = QCoreApplication::instance()) QMetaObject::invokeMethod(app, std::move(fn), Qt::QueuedConnection);
}

QString coreString(char* p) {
    const QString s = p ? QString::fromUtf8(p) : QString();
    as_string_free(p);
    return s;
}

// ---------------------------------------------------------------- the files

QStringList appExtensions() {
    // decoded by the app (Qt's image readers); RAW, FITS and TIFF by the core
    QStringList list;
    for (const QByteArray& f : QImageReader::supportedImageFormats()) {
        const QString e = QString::fromLatin1(f).toLower();
        if (e == "jpg" || e == "jpeg" || e == "png" || e == "bmp" || e == "webp" || e == "heic" || e == "heif") list << e;
    }
    return list;
}

bool isCoreFormat(const QString& path) {
    static const QStringList core = Catalog::instance().supportedExtensions();
    return core.contains(QFileInfo(path).suffix().toLower());
}

bool isSupported(const QString& path) {
    static const QStringList app = appExtensions();
    const QString e = QFileInfo(path).suffix().toLower();
    return isCoreFormat(path) || app.contains(e);
}

// the file for the core: its path, or the picture decoded by the app (JPEG, PNG …)
struct Source {
    QString path;
    CoreImage image;
};

bool loadSource(const QString& path, Source& s, QString* error) {
    if (isCoreFormat(path)) {
        s.path = path;
        return true;
    }
    QImageReader reader(path);
    reader.setAutoTransform(true);
    QImage img = reader.read();
    if (img.isNull()) {
        *error = L("画像を読めません: ") + QFileInfo(path).fileName();
        return false;
    }
    img = img.convertToFormat(QImage::Format_RGBA64);
    const int w = img.width(), h = img.height();
    std::vector<uint16_t> px(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) std::memcpy(px.data() + size_t(y) * w * 4, img.constScanLine(y), size_t(w) * 8);
    s.image = wrapImage(as_image_from_rgb16(w, h, 4, px.data(), 1));
    if (!s.image) {
        *error = L("画像を読めません: ") + QFileInfo(path).fileName();
        return false;
    }
    return true;
}

CoreImage render(const Source& src, const QString& steps, const QString& options, QString* error) {
    char err[1024] = {0};
    CoreImage img = wrapImage(as_tl_render(src.path.isEmpty() ? nullptr : src.path.toUtf8().constData(), src.image.get(),
                                           steps.toUtf8().constData(), options.toUtf8().constData(), err, sizeof err));
    if (!img && error) *error = QString::fromUtf8(err);
    return img;
}

// a process with a tone curve
bool hasCurve(const QString& componentId) {
    for (const QVariant& p : Catalog::instance().component(componentId).value("params").toList())
        if (p.toMap().value("type").toInt() == 8)  // (the core's type of tone curves)
            return true;
    return false;
}

CoreImage renderFrom(const CoreImage& input, const QString& steps, const QString& options, QString* error) {
    return render(Source{QString(), input}, steps, options, error);
}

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

QByteArray jpegOf(const CoreImage& img) {
    ASImageInfo i{};
    as_image_get_info(img.get(), &i);
    if (i.width <= 0) return {};
    QImage q(i.width, i.height, QImage::Format_ARGB32);
    if (as_image_get_bgra8(img.get(), q.bits(), int(q.bytesPerLine())) != 1) return {};
    QByteArray out;
    QBuffer buf(&out);
    buf.open(QIODevice::WriteOnly);
    q.convertToFormat(QImage::Format_RGB888).save(&buf, "JPG", 80);
    return out;
}

// how many photos at the same time: one per core (RAW decoding is single threaded), as far as the memory allows
int parallelJobs(double perItemMB) {
    const int cores = std::max(1, QThread::idealThreadCount());
    const double budget = Catalog::instance().physicalMemoryMB() * 0.35;
    const int byMemory = int(budget / std::max(30.0, perItemMB));
    return std::max(1, std::min({std::min(std::max(2, cores), 8), byMemory}));
}

// produce(i) on several threads (at most `limit` in work or waiting), consume(i, result) on the calling thread
// in order; false from consume or the cancel flag stops. Returns false when stopped or failed (error set).
template <typename T>
bool orderedParallel(int count, int limit, const Cancel& cancel, const std::function<T(int, QString*)>& produce,
                     const std::function<bool(int, T&, QString*)>& consume, QString* error) {
    if (count <= 0) return true;
    struct Result {
        T value;
        QString error;
        bool ok = false;
    };
    std::mutex m;
    std::condition_variable cv;
    std::map<int, Result> results;
    int next = 0, consumed = 0;
    bool stop = false;
    auto worker = [&]() {
        for (;;) {
            int i;
            {
                std::unique_lock<std::mutex> l(m);
                cv.wait(l, [&] { return stop || next >= count || next - consumed < limit; });
                if (stop || next >= count) return;
                i = next++;
            }
            Result r;
            if (!cancel->load()) {
                // (an exception left in this thread would end the program)
                try {
                    r.value = produce(i, &r.error);
                    r.ok = r.error.isEmpty();
                } catch (const std::bad_alloc&) {
                    r.error = L("メモリが足りません");
                } catch (const std::exception& e) {
                    r.error = QString::fromUtf8(e.what());
                } catch (...) {
                    r.error = L("処理できませんでした");
                }
            } else {
                r.error = L("中止しました");
            }
            std::lock_guard<std::mutex> l(m);
            results[i] = std::move(r);
            cv.notify_all();
        }
    };
    std::vector<std::thread> threads;
    try {
        for (int k = 0; k < std::min(limit, count); ++k) threads.emplace_back(worker);
    } catch (...) {
        // no more threads now: the started ones do the work
    }
    if (threads.empty()) {
        if (error) *error = L("メモリが足りません");
        return false;
    }
    bool ok = true;
    // (the threads are joined below whatever happens here)
    try {
    for (int i = 0; i < count && ok; ++i) {
        Result r;
        {
            std::unique_lock<std::mutex> l(m);
            while (!results.count(i)) {
                if (cancel->load()) break;
                cv.wait_for(l, std::chrono::milliseconds(200));
            }
            if (!results.count(i)) {
                ok = false;
                if (error) *error = L("中止しました");
                break;
            }
            r = std::move(results[i]);
            results.erase(i);
            ++consumed;
            cv.notify_all();
        }
        if (!r.ok) {
            ok = false;
            if (error) *error = r.error;
            break;
        }
        if (!consume(i, r.value, error)) ok = false;
    }
    } catch (const std::bad_alloc&) {
        ok = false;
        if (error) *error = L("メモリが足りません");
    } catch (const std::exception& e) {
        ok = false;
        if (error) *error = QString::fromUtf8(e.what());
    }
    {
        std::lock_guard<std::mutex> l(m);
        stop = true;
        cv.notify_all();
    }
    for (auto& t : threads) t.join();
    return ok && !cancel->load();
}

QSize scaledEven(QSize v, double maxSide) {
    const double f = std::min(1.0, maxSide / std::max(1, std::max(v.width(), v.height())));
    return QSize(TLVideo::even(v.width() * f), TLVideo::even(v.height() * f));
}

// ---------------------------------------------------------------- 調整のちらつき防止 (TimelapseAdaptive.swift)
// Adjustments that measure the whole photo (カブリ補正（自動）, 霞の除去, automatic stretches …) measure every
// photo anew; the small differences flicker in a video. The measurements are kept per photo and smoothed
// over the neighbouring photos.

namespace Adaptive {
constexpr double evTolerance = 0.15;

QString hash(const QString& s) {
    quint64 h = 0xcbf29ce484222325ULL;
    for (char b : s.toUtf8()) {
        h ^= quint64(uint8_t(b));
        h *= 0x00000100000001b3ULL;
    }
    return QString::number(h, 16);
}

QString shared(const TLProject& p, const TLParams& crop) {
    const TLDevelop& d = p.develop;
    QStringList keys = crop.keys();
    keys.sort();
    QStringList c;
    for (const QString& k : keys) c << k + QLatin1Char('=') + crop.value(k);
    // the ground too (no background samples there)
    QStringList g;
    for (const QPointF& q : p.ground) g << QString::asprintf("%.4f,%.4f", q.x(), q.y());
    return QStringLiteral("%1|%2|%3|%4|%5|%6")
               .arg(d.debayer, d.wb, d.matrix ? "true" : "false", d.highlights, d.fast ? "true" : "false", c.join(QLatin1Char(';'))) +
           (g.isEmpty() ? QString() : QStringLiteral("|ground ") + g.join(QLatin1Char(';')));
}

QString signature(const TLProject& p, const QString& sh, int i) { return hash(sh + QLatin1Char('|') + p.stepsJson(i)); }

bool isValid(const TLAdaptive* e, const TimelapseModel::Plan& plan, const QString& sh, int i) {
    return e && std::abs(e->ev - plan.offset(i)) <= evTolerance && e->sig == signature(plan.project, sh, i);
}

const TLAdaptive* find(const TimelapseModel::Plan& plan, int i) {
    auto it = plan.project.adaptive.constFind(plan.frames[i].name);
    return it == plan.project.adaptive.constEnd() ? nullptr : &it.value();
}

// measured only every n-th photo (the setting; 0: automatic, from the width of the smoothing). The core joins the
// photos between with the line between their neighbours before smoothing: with a wide smoothing the result is the
// same, and the measuring before an export takes a fraction of the time
int autoInterval(int window) { return std::max(1, std::min(8, window / 8)); }
int interval(const TLProject& p) {
    return p.deflicker.measureEvery > 0 ? p.deflicker.measureEvery : autoInterval(p.deflicker.smoothWindow);
}
// every n-th of the photos (by their number), and the first and the last
QVector<int> thinned(const QVector<int>& photos, int n) {
    if (n <= 1 || photos.isEmpty()) return photos;
    QVector<int> out;
    for (int i : photos)
        if (i % n == 0 || i == photos.first() || i == photos.last()) out << i;
    return out;
}

QVector<int> missing(const TimelapseModel::Plan& plan, const QVector<int>& photos) {
    const QString sh = shared(plan.project, plan.crop);
    QVector<int> out;
    for (int i : photos)
        if (i < plan.frames.size() && !isValid(find(plan, i), plan, sh, i)) out << i;
    return out;
}

QVector<std::optional<QJsonObject>> usable(const TimelapseModel::Plan& plan) {
    const QString sh = shared(plan.project, plan.crop);
    QVector<std::optional<QJsonObject>> out(plan.frames.size());
    for (int i = 0; i < plan.frames.size(); ++i) {
        const TLAdaptive* e = find(plan, i);
        if (isValid(e, plan, sh, i)) out[i] = e->values;
    }
    return out;
}

QVector<std::optional<QJsonObject>> smoothList(const QVector<std::optional<QJsonObject>>& list, int window) {
    QJsonArray a;
    for (const auto& v : list) a.append(v ? QJsonValue(*v) : QJsonValue());
    const QString out = coreString(as_tl_smooth_measures(jsonText(a).toUtf8().constData(), window));
    QVector<std::optional<QJsonObject>> r(list.size());
    const QJsonArray res = QJsonDocument::fromJson(out.toUtf8()).array();
    for (int i = 0; i < std::min(int(res.size()), int(r.size())); ++i)
        if (res[i].isObject()) r[i] = res[i].toObject();
    return r;
}

QVector<std::optional<QJsonObject>> smoothed(const TimelapseModel::Plan& plan) {
    if (!plan.project.deflicker.smoothAdjust) return {};
    const auto u = usable(plan);
    bool any = false;
    for (const auto& v : u) any = any || v.has_value();
    if (!any) return {};
    return smoothList(u, std::max(1, plan.project.deflicker.smoothWindow));
}

std::optional<QJsonObject> smoothedAt(const TimelapseModel::Plan& plan, int i) {
    if (!plan.project.deflicker.smoothAdjust || i < 0 || i >= plan.frames.size()) return std::nullopt;
    const int half = std::max(0, plan.project.deflicker.smoothWindow / 2);
    const int lo = std::max(0, i - half), hi = std::min(int(plan.frames.size()) - 1, i + half);
    const QString sh = shared(plan.project, plan.crop);
    QVector<std::optional<QJsonObject>> part;
    bool any = false;
    for (int j = lo; j <= hi; ++j) {
        const TLAdaptive* e = find(plan, j);
        part << (isValid(e, plan, sh, j) ? std::optional<QJsonObject>(e->values) : std::nullopt);
        any = any || part.last().has_value();
    }
    if (!any) return std::nullopt;
    const auto r = smoothList(part, 2 * half + 1);
    return i - lo < r.size() ? r[i - lo] : std::nullopt;
}

std::mutex probeLock;
QHash<QString, QPair<int, int>> probes;

QPair<int, int> probe(const QString& componentId, const TLParams& params) {
    QStringList keys = params.keys();
    keys.sort();
    QString key = componentId + QLatin1Char('|');
    for (const QString& k : keys) key += k + QLatin1Char('=') + params.value(k) + QLatin1Char(';');
    {
        std::lock_guard<std::mutex> l(probeLock);
        auto it = probes.constFind(key);
        if (it != probes.constEnd()) return *it;
    }
    QJsonObject p;
    for (auto it = params.constBegin(); it != params.constEnd(); ++it) p.insert(it.key(), it.value());
    int unsmoothable = 0;
    const int count = as_tl_step_measures(jsonText(QJsonObject{{"id", componentId}, {"params", p}}).toUtf8().constData(),
                                          &unsmoothable);
    std::lock_guard<std::mutex> l(probeLock);
    if (probes.size() > 2000) probes.clear();
    probes.insert(key, qMakePair(count, unsmoothable));
    return qMakePair(count, unsmoothable);
}

QVector<TLStep> measuringSteps(const TLProject& p) {
    QSet<int> at = {0};
    for (const TLKeyframe& k : p.keyframes) at.insert(k.frame);
    QHash<int, TLStepParams> params;
    for (int f : at) params.insert(f, p.params(f));
    QVector<TLStep> out;
    for (const TLStep& s : p.steps) {
        if (!s.enabled) continue;
        for (int f : at)
            if (probe(s.componentId, params.value(f).value(s.id)).first > 0) {
                out << s;
                break;
            }
    }
    return out;
}

// the whole-photo measurements of photo i (rendered small, measured anew)
std::optional<QJsonObject> renderMeasure(const TimelapseModel::Plan& plan, int i, QString* error) {
    Source src;
    if (!loadSource(plan.frames[i].path, src, error)) return std::nullopt;
    const double cw = plan.crop.value("w", "1").toDouble(), ch = plan.crop.value("h", "1").toDouble();
    const int maxDim = std::max(400, int(std::lround(640 * 1.25 / std::max(0.05, std::min(cw, ch)))));
    if (!render(src, plan.project.stepsJson(i), plan.options(i, 0, 0, true, true, QJsonObject{{"maxDim", maxDim}}), error))
        return std::nullopt;
    int given = 0, unsmoothable = 0;
    return QJsonDocument::fromJson(coreString(as_tl_last_measures(&given, &unsmoothable)).toUtf8()).object();
}

// measures the photos on several threads; progress(done, total). 中止: what was measured so far
QHash<QString, TLAdaptive> measure(const TimelapseModel::Plan& plan, const QVector<int>& photos, const Cancel& cancel,
                                   const std::function<void(int, int)>& progress, QString* error) {
    QHash<QString, TLAdaptive> out;
    if (photos.isEmpty()) return out;
    const QString sh = shared(plan.project, plan.crop);
    const double photo = plan.frames.isEmpty() ? 24e6 : double(std::max(1, plan.frames[0].width * plan.frames[0].height));
    std::function<QJsonObject(int, QString*)> produce = [&](int k, QString* e) {
        auto r = renderMeasure(plan, photos[k], e);
        return r ? *r : QJsonObject();
    };
    std::function<bool(int, QJsonObject&, QString*)> consume = [&](int k, QJsonObject& values, QString*) {
        const int i = photos[k];
        out.insert(plan.frames[i].name, TLAdaptive{signature(plan.project, sh, i), plan.offset(i), values});
        progress(k + 1, int(photos.size()));
        return true;
    };
    orderedParallel<QJsonObject>(int(photos.size()), parallelJobs(photo * 12 / 1048576 + 20), cancel, produce, consume, error);
    return out;
}

// before a video preview / an export: the photos of the video (and their neighbours) without usable measurements
// are measured; the plan gets the smoothed measurements
QHash<QString, TLAdaptive> prepare(TimelapseModel::Plan& plan, const QVector<int>& photos, const Cancel& cancel,
                                   const std::function<void(int, int)>& progress) {
    QHash<QString, TLAdaptive> fresh;
    if (!plan.project.deflicker.smoothAdjust || photos.isEmpty() || measuringSteps(plan.project).isEmpty()) return fresh;
    const int half = std::max(0, plan.project.deflicker.smoothWindow / 2);
    std::set<int> wanted;
    for (int i : photos)
        if (i >= 0 && i < plan.frames.size())
            for (int j = std::max(0, i - half); j <= std::min(int(plan.frames.size()) - 1, i + half); ++j) wanted.insert(j);
    const QVector<int> need = missing(plan, thinned(QVector<int>(wanted.begin(), wanted.end()), interval(plan.project)));
    if (!need.isEmpty()) {
        QString error;
        fresh = measure(plan, need, cancel, progress, &error);
        for (auto it = fresh.constBegin(); it != fresh.constEnd(); ++it) plan.project.adaptive.insert(it.key(), it.value());
    }
    plan.measures = smoothed(plan);
    return fresh;
}
}  // namespace Adaptive

// ---------------------------------------------------------------- where the time of a frame goes (TLTimes)

struct Times {
    double load = 0, develop = 0, adjust = 0, finish = 0, write = 0;
    int quick = 0, frames = 0, gpuFrames = 0;
    int gpuMissed = 0;   // frames the GPU (on) could not do
    QString gpuProblem;  // why (the last one)
    struct Part {
        double seconds = 0;
        int count = 0, gpu = 0;
        double amount = 0;
        double gpuSeconds = 0;  // of the frames done on the GPU
    };
    QHash<QString, Part> parts;
    QStringList order;

    static Times last() {
        Times t;
        double c[5] = {0, 0, 0, 0, 0};
        as_tl_last_timings(c);
        t.load = c[0];
        t.develop = c[1];
        t.adjust = c[2];
        t.finish = c[3];
        t.quick = c[4] > 0.5 ? 1 : 0;
        t.frames = 1;
        t.gpuFrames = as_tl_last_on_gpu() == 1 ? 1 : 0;
        t.gpuProblem = coreString(as_tl_last_gpu_problem());
        t.gpuMissed = t.gpuProblem.isEmpty() ? 0 : 1;
        for (const QString& line : coreString(as_tl_last_steps()).split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
            const QStringList f = line.split(QLatin1Char('\t'));
            if (f.size() < 3) continue;
            const bool onGpu = f[2] == QLatin1String("1");
            const double s = f[1].toDouble();
            t.addPart(f[0], s, 1, onGpu ? 1 : 0, f.size() > 3 ? f[3].toDouble() : 0, onGpu ? s : 0);
        }
        return t;
    }
    void addPart(const QString& id, double s, int count, int gpu, double amount, double gpuSeconds) {
        if (!parts.contains(id)) order << id;
        Part& p = parts[id];
        p.seconds += s;
        p.count += count;
        p.gpu += gpu;
        p.amount += amount;
        p.gpuSeconds += gpuSeconds;
    }
    void add(const Times& o) {
        load += o.load;
        develop += o.develop;
        adjust += o.adjust;
        finish += o.finish;
        write += o.write;
        quick += o.quick;
        frames += o.frames;
        gpuFrames += o.gpuFrames;
        gpuMissed += o.gpuMissed;
        if (!o.gpuProblem.isEmpty()) gpuProblem = o.gpuProblem;
        for (const QString& id : o.order) {
            const Part& p = o.parts[id];
            addPart(id, p.seconds, p.count, p.gpu, p.amount, p.gpuSeconds);
        }
    }
    static QString partName(const QString& id) {
        static const QHash<QString, const char*> names = {
            {"develop.levels", "黒・白レベルとWB"}, {"develop.demosaic", "色の補間"},    {"develop.copy", "画像の準備"},
            {"develop.resize", "縮小"},            {"develop.calm", "カラーノイズの低減"},
                       {"develop.matrix", "カラーマトリクス"}, {"develop.exposure", "露出補正"},
            {"develop.crop", "切り抜き"},          {"finish.resize", "動画の大きさへ"},   {"finish.display", "表示用の階調"},
            {"gpu.download", "GPU から受け取り"},  {"gpu.upload", "GPU へ送り直し"},  {"gpu.wait", "GPU の順番待ち"},     {"load.read", "ファイルの読み込み"},
            {"load.file", "ファイルの読み込み"},   {"load.wait", "ディスクの順番待ち"},  {"load.streams", "同時に読むファイル"},
            {"load.unpack", "RAW の展開（LibRaw）"}, {"load.convert", "RAW の変換"}, {"memory.wait", "メモリの空き待ち"},
            {"memory.retry", "メモリ不足でやり直し"}};
        auto it = names.constFind(id);
        return it != names.constEnd() ? L(*it) : Catalog::instance().name(id);
    }
    QString summary() const {
        if (frames <= 0) return {};
        const double n = frames;
        QString s = QString::asprintf(
            L("1 枚あたり：RAW の読み込み %.2f・現像 %.2f・調整 %.2f・仕上げ %.2f・書き込み %.3f 秒").toUtf8().constData(),
            load / n, develop / n, adjust / n, finish / n, write / n);
        if (quick > 0) s += L("（%@ 高速現像）", quick == frames ? L("すべて") : L("%@ 枚", quick));
        if (gpuFrames > 0 && gpuFrames < frames) s += L("（GPU %@ 枚・CPU %@ 枚）", gpuFrames, frames - gpuFrames);
        QStringList items;
        for (const QString& id : order) {
            const Part& p = parts[id];
            if (id == QLatin1String("load.streams") || p.count <= 0) continue;
            const QString place = p.gpu == p.count ? "GPU" : (p.gpu == 0 ? "CPU" : "GPU/CPU");
            QString item = partName(id) + QStringLiteral(" %1 ").arg(p.seconds / n, 0, 'f', 3) + place;
            if (p.gpu > 0 && p.gpu < p.count)  // some frames on each: how many, how long each takes
                item += L("（GPU %@ 枚 %@・CPU %@ 枚 %@）", p.gpu, QString::number(p.gpuSeconds / p.gpu, 'f', 3), p.count - p.gpu,
                          QString::number((p.seconds - p.gpuSeconds) / (p.count - p.gpu), 'f', 3));
            items << item;
        }
        if (!items.isEmpty()) s += L("\n内訳（秒・1 枚あたり）：") + items.join(L("・"));
        if (gpuMissed > 0) {
            s += L("\nGPU で処理できず CPU で処理した %@ 枚：%@", gpuMissed, gpuProblem);
            if (gpuProblem.contains(QStringLiteral("-4")) || gpuProblem.contains(L("GPU のメモリが足りません")))
                s += L("（画面やほかのアプリも GPU のメモリを使います。ブラウザーなど GPU を使うアプリを閉じると、GPU で処理できることがあります）");
        }
        return s;
    }
};

}  // namespace

// ================================================================ the frame table and the preview pictures

int TLFrameList::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(rows_.size()); }

QVector<int> TLFrameList::wanted() const {
    const int n = int(model_->frameData().size());
    QVector<int> rows;
    if (keyframesOnly_) {
        for (const TLKeyframe& k : model_->project().sortedKeyframes())
            if (k.frame >= 0 && k.frame < n) rows << k.frame;
    } else {
        rows.resize(n);
        std::iota(rows.begin(), rows.end(), 0);
    }
    return rows;
}

void TLFrameList::reset() {
    beginResetModel();
    rows_ = wanted();
    endResetModel();
}

void TLFrameList::refresh() {
    if (wanted() != rows_) reset();
    else if (rowCount() > 0) emit dataChanged(index(0), index(rowCount() - 1));
}

void TLFrameList::setKeyframesOnly(bool on) {
    keyframesOnly_ = on;
    reset();
}

QHash<int, QByteArray> TLFrameList::roleNames() const {
    return {{Qt::UserRole + 1, "frame"},     {Qt::UserRole + 2, "name"},       {Qt::UserRole + 3, "time"},
            {Qt::UserRole + 4, "exposure"},  {Qt::UserRole + 5, "measured"},   {Qt::UserRole + 6, "hg"},
            {Qt::UserRole + 7, "transition"}, {Qt::UserRole + 8, "deflicker"}, {Qt::UserRole + 9, "result"},
            {Qt::UserRole + 10, "keyframe"}, {Qt::UserRole + 11, "path"}};
}

QVariant TLFrameList::data(const QModelIndex& index, int role) const {
    const int i = frameAt(index.row());
    const auto& frames = model_->frameData();
    if (i < 0 || i >= frames.size()) return {};
    const TLFrame& f = frames[i];
    const TLBrightness& b = model_->brightness();
    auto opt = [](const QVector<std::optional<double>>& v, int i) -> QVariant {
        return i < v.size() && v[i] ? QVariant(*v[i]) : QVariant();
    };
    auto val = [](const QVector<double>& v, int i) -> QVariant { return i < v.size() ? QVariant(v[i]) : QVariant(); };
    switch (role - Qt::UserRole) {
    case 1: return i;
    case 2: return f.name;
    case 3: return f.time > 0 ? QDateTime::fromMSecsSinceEpoch(qint64(f.time * 1000)).toString(QStringLiteral("HH:mm:ss")) : QStringLiteral("—");
    case 4: return f.exposureText();
    case 5: return opt(b.measured, i);
    case 6: return val(b.holyGrail, i);
    case 7: return val(b.transition, i);
    case 8: {
        const QVariant d = val(b.deflicker, i);
        return d.isValid() ? QVariant(d.toDouble() + (i < b.visual.size() ? b.visual[i] : 0)) : d;
    }
    case 9: return opt(b.result, i);
    case 10: return model_->project().keyframeIndex(i) >= 0;
    case 11: return f.path;
    default: return {};
    }
}

QImage TLVideoImages::requestImage(const QString& id, QSize* size, const QSize&) {
    const QStringList p = id.split(QLatin1Char('/'));
    QByteArray data;
    if (p.size() >= 2) {
        QMutexLocker l(&lock_);
        auto it = store_.constFind(p[0].toInt());
        if (it != store_.constEnd()) data = p[1] == QLatin1String("b") ? it->second : it->first;
    }
    QImage img;
    if (!data.isEmpty()) img.loadFromData(data, "JPG");
    if (size) *size = img.size();
    return img;
}

void TLVideoImages::clear() {
    QMutexLocker l(&lock_);
    store_.clear();
}

void TLVideoImages::put(int photo, const QByteArray& after, const QByteArray& before) {
    QMutexLocker l(&lock_);
    store_.insert(photo, qMakePair(after, before));
}

bool TLVideoImages::has(int photo) const {
    QMutexLocker l(&lock_);
    return store_.contains(photo);
}

int TLVideoImages::count() const {
    QMutexLocker l(&lock_);
    return store_.size();
}

// ================================================================ the plan (rendering on other threads)

QJsonObject TimelapseModel::Plan::developDict() const {
    const TLDevelop& d = project.develop;
    return QJsonObject{{"debayer", d.debayer}, {"wb", d.wb}, {"matrix", d.matrix}, {"highlights", d.highlights}, {"fast", d.fast}};
}

namespace {
double frameMB(const TimelapseModel::Plan& plan, int previewSide = 0);
}

QString TimelapseModel::Plan::options(int i, int width, int height, bool corrected, bool measure, const QJsonObject& extra) const {
    QJsonObject o = developDict();
    // the memory of one frame: the core starts a frame when the memory can take it (as_tl_render)
    o.insert("memoryMB", width >= videoSize.width() && width > 0 ? frameMB(*this)
                                                                 : frameMB(*this, std::max({width, height, 640})));
    if (corrected) {
        o.insert("ev", offset(i));
        if (const QVector<double>* g = brightness.areaGrid(i)) {
            QJsonArray values;
            for (double v : *g) values.append(v);
            o.insert("grid", QJsonObject{{"cols", brightness.areaDivision}, {"rows", brightness.areaDivision}, {"values", values}});
        }
        if (!measure && i < measures.size() && measures[i] && !measures[i]->isEmpty()) o.insert("measures", *measures[i]);
    }
    o.insert("recordMeasures", measure);
    QJsonObject c;
    for (auto it = crop.constBegin(); it != crop.constEnd(); ++it) c.insert(it.key(), it.value());
    o.insert("crop", c);
    const QJsonObject g = project.groundOptions();
    for (auto it = g.constBegin(); it != g.constEnd(); ++it) o.insert(it.key(), it.value());
    o.insert("width", width);
    o.insert("height", height);
    for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) o.insert(it.key(), it.value());
    return jsonText(o);
}

namespace {
// photos needed for the video (with light trails every photo of the range)
QVector<int> neededPhotos(const TimelapseModel::Plan& plan, const TLTiming& timing) {
    if (plan.project.trails.mode != QLatin1String("none")) return timing.photos;
    std::set<int> set;
    for (int v = 0; v < timing.videoFrames; ++v) {
        const auto s = timing.source(v);
        set.insert(s.a);
        set.insert(s.b);
    }
    return QVector<int>(set.begin(), set.end());
}

bool quickDevelopment(const TimelapseModel::Plan& plan) {
    if (!plan.project.develop.fast || plan.frames.isEmpty() || plan.frames[0].width <= 0) return false;
    const TLFrame& f = plan.frames[0];
    const double cw = plan.crop.value("w", "1").toDouble(), ch = plan.crop.value("h", "1").toDouble();
    const double required = std::max(plan.videoSize.width() / std::max(1.0, cw * f.width),
                                     plan.videoSize.height() / std::max(1.0, ch * f.height));
    return required <= 0.5;
}

double frameMB(const TimelapseModel::Plan& plan, int previewSide) {
    const double photo = plan.frames.isEmpty() ? 24e6 : double(std::max(1, plan.frames[0].width * plan.frames[0].height));
    if (previewSide > 0) return photo * 12 / 1048576 + double(previewSide) * previewSide * 40 / 1048576;
    // the photo while it is read and developed. On the CPU: the file, 16 bit, float and the development (super
    // pixels: a quarter of the pixels; full colour development: several full planes). Developed on the GPU (its
    // own memory), the CPU holds only the file, the 16-bit and the float CFA (about 8 bytes per pixel); 24 leaves
    // room for a photo that falls back to the CPU. (With 56, a 1 GB GPU and 8 GB of memory: two photos at a
    // time, the GPU and the CPU both half idle; 1121 MB estimated for about 600 MB used.)
    const double perPixel = as_gpu_enabled() == 1 ? (quickDevelopment(plan) ? 18.0 : 24.0) : 12.0;
    // then the video frame through the recipe, next to the photo as it was read (not both at their most at once)
    return std::max(photo * perPixel, photo * 4 + double(plan.videoSize.width()) * plan.videoSize.height() * 60) / 1048576;
}

ASTrails* makeTrails(const TLTrails& t) {
    const int mode = t.mode == QLatin1String("accumulate") ? 1 : t.mode == QLatin1String("window") ? 2 : t.mode == QLatin1String("decay") ? 3 : 0;
    return mode ? as_tl_trails_create(mode, t.length, t.decay / 100) : nullptr;
}

CoreImage trailsMask(const TLTrails& t, const CoreImage& like) {
    if (!t.useMask || t.mask.isEmpty()) return {};
    char err[512] = {0};
    return wrapImage(as_component_make_mask("mask.shape", t.mask.toUtf8().constData(), like.get(), err, sizeof err));
}
}  // namespace

// ================================================================ the model

TimelapseModel::TimelapseModel(QObject* parent) : QObject(parent) {
    list_ = new TLFrameList(this);
    list_->setParent(this);
    images_ = new TLVideoImages();
    latestBase_ = std::make_shared<std::atomic<int>>(-1);
    project_ = TLProject::standard();
    // the app is closed during an export or a preview: they stop at the next photo
    connect(qApp, &QCoreApplication::aboutToQuit, this, [this]() {
        if (cancel_) cancel_->store(true);
        if (previewCancel_) previewCancel_->store(true);
        if (loadCancel_) loadCancel_->store(true);
        ++previewGeneration_;
        latestBase_->store(-1);
    });
    previewTimer_ = new QTimer(this);
    previewTimer_->setSingleShot(true);
    connect(previewTimer_, &QTimer::timeout, this, &TimelapseModel::renderPreview);
    summaryTimer_ = new QTimer(this);
    summaryTimer_->setSingleShot(true);
    summaryTimer_->setInterval(400);
    connect(summaryTimer_, &QTimer::timeout, this, &TimelapseModel::refreshAdaptiveSummary);
    timer_ = new QTimer(this);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &TimelapseModel::tick);
    QSettings s;
    maxSide_ = s.value(QStringLiteral("timelapse/previewSide"), 640).toInt();
    const QString out = s.value(QStringLiteral("timelapse/output")).toString();
    if (!out.isEmpty()) {
        // the video settings of the last project
        const TLProject p = TLProject::fromJson(QJsonObject{{"output", QJsonDocument::fromJson(out.toUtf8()).object()}});
        project_.output = p.output;
        project_.output.crop.clear();
    }
}

TimelapseModel::~TimelapseModel() {
    if (cancel_) cancel_->store(true);
    if (previewCancel_) previewCancel_->store(true);
}

void TimelapseModel::showProblem(const QString& what) { setStatus(L("問題が起きました（記録しました）: ") + what); }

void TimelapseModel::setStatus(const QString& s) {
    if (s == status_) return;
    status_ = s;
    emit statusChanged();
}

void TimelapseModel::setProgress(double p) {
    progress_ = p;
    emit progressChanged();
}

void TimelapseModel::setBusyFlags(bool* flag, bool on) {
    *flag = on;
    KeepAwake::set(this, busy());
    emit busyChanged();
}

QString TimelapseModel::selectionText() const {
    if (selection_ < 0 || selection_ >= frames_.size()) return {};
    return QStringLiteral("%1 / %2  %3").arg(selection_ + 1).arg(frames_.size()).arg(frames_[selection_].name);
}

void TimelapseModel::setSelection(int i) {
    if (frames_.isEmpty()) return;
    i = std::clamp(i, 0, int(frames_.size()) - 1);
    if (i == selection_) return;
    selection_ = i;
    ++revision_;
    emit selectionChanged();
    emit brightnessChanged();  // (the correction of the selected photo)
    emit projectChanged();     // (the values at the selected frame)
    if (baseIndex_ == i) schedulePreview(0);
    else loadBase(i);
}

void TimelapseModel::setKeyframesOnly(bool on) {
    if (on == keyframesOnly()) return;
    list_->setKeyframesOnly(on);
    emit keyframesOnlyChanged();
}

void TimelapseModel::selectNeighbour(int delta) {
    const int row = list_->rowOf(selection_);
    const int to = list_->frameAt(row < 0 ? 0 : row + delta);
    if (to >= 0) setSelection(to);
}

// ---------------------------------------------------------------- folder and project

void TimelapseModel::openFolder(const QUrl& url) { loadFrames(url.isLocalFile() ? url.toLocalFile() : url.toString(QUrl::FullyEncoded), false); }

void TimelapseModel::loadFrames(const QString& folder, bool keepProject) {
    const bool foreign = FileAccess::isForeign(folder);  // Android: a folder of another app
    if (!FileAccess::isFolder(folder)) {
        setStatus(L("フォルダを読めません: ") + (foreign ? FileAccess::displayName(QUrl(folder)) : folder));
        return;
    }
    if (loadCancel_) loadCancel_->store(true);
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    loadCancel_ = cancel;
    setStatus(L("フォルダを読んでいます…"));
    // (not on the main thread: the app of the folder may take long, and Android ends apps that do not answer)
    QPointer<TimelapseModel> self(this);
    (void)QtConcurrent::run([self, folder, keepProject, cancel]() {
        const QVector<FileAccess::Listed> listed = FileAccess::listFolder(folder);
        onMain([self, folder, keepProject, cancel, listed]() {
            if (self && !cancel->load()) self->framesListed(folder, keepProject, listed, cancel);
        });
    });
}

void TimelapseModel::framesListed(const QString& folder, bool keepProject, const QVector<FileAccess::Listed>& listed,
                                  std::shared_ptr<std::atomic<bool>> cancel) {
    const bool foreign = FileAccess::isForeign(folder);
    QStringList names;
    QHash<QString, FileAccess::Listed> files;
    for (const FileAccess::Listed& f : listed)
        if (!f.name.startsWith(QLatin1Char('.')) && isSupported(f.name)) {
            names << f.name;
            files.insert(f.name, f);
        }
    if (names.isEmpty()) {
        setStatus(L("このフォルダには読み込める画像がありません"));
        return;
    }
    QCollator collator;
    collator.setNumericMode(true);
    std::sort(names.begin(), names.end(), [&](const QString& a, const QString& b) { return collator.compare(a, b) < 0; });
    // the most common format only (RAW + JPEG pairs: the RAW files)
    QHash<QString, int> byExt;
    for (const QString& n : names) byExt[QFileInfo(n).suffix().toLower()] += 1;
    QString pick;
    int best = -1;
    for (auto it = byExt.constBegin(); it != byExt.constEnd(); ++it) {
        const bool raw = isCoreFormat(QStringLiteral("x.") + it.key()) &&
                         !QStringList{"tif", "tiff", "fits", "fit", "fts"}.contains(it.key());
        if (raw && it.value() > best) {
            best = it.value();
            pick = it.key();
        }
    }
    if (pick.isEmpty())
        for (auto it = byExt.constBegin(); it != byExt.constEnd(); ++it)
            if (it.value() > best) {
                best = it.value();
                pick = it.key();
            }
    QStringList list;
    qint64 bytes = 0;
    for (const QString& n : names)
        if (QFileInfo(n).suffix().toLower() == pick) {
            list << files[n].path;
            bytes += files[n].size;
        }
    if (foreign && folder != copiedFolder_) {
        // the photos are copied into the app's storage: those of the folder before go first
        dropFrames();
        emit framesChanged();
        emit playerChanged();
        // (the same folder again after a restart: what was copied stays, the rest is added)
        QSettings store;
        const bool again = store.value(QStringLiteral("timelapse/copiedFolder")).toString() == folder;
        if (!again) FileAccess::cleanArea(QStringLiteral("timelapse"));
        store.setValue(QStringLiteral("timelapse/copiedFolder"), folder);
        copiedFolder_ = folder;
        const qint64 free = FileAccess::freeSpace();
        if (!again && free >= 0 && free < bytes + (qint64(512) << 20)) {
            setStatus(L("空き容量が足りません：写真を取り込むのに %@ GB 必要です（空き %@ GB）", QString::number(double(bytes) / 1073741824.0 + 0.5, 'f', 1),
                        QString::number(double(free) / 1073741824.0, 'f', 1)));
            return;
        }
    }
    if (!keepProject) {
        TLProject p = TLProject::standard();
        p.output = project_.output;
        p.output.crop.clear();
        p.output.startFrame = 1;
        p.output.endFrame = 0;
        p.develop = project_.develop;
        project_ = p;
        projectPath_.clear();
        emit projectPathChanged();
    }
    project_.folder = foreign ? folder : QDir(folder).absolutePath();
    setStatus(L("撮影データを読み込み中…"));
    base_.reset();
    baseIndex_ = -1;
    QPointer<TimelapseModel> self(this);
    (void)QtConcurrent::run([self, sources = list, pick, keepProject, foreign, cancel]() {
        QStringList list, failed;
        if (foreign) {
            for (int i = 0; i < sources.size(); ++i) {
                if (cancel->load()) return;
                if (i % 5 == 0)
                    onMain([self, cancel, i, n = int(sources.size())]() {
                        if (self && !cancel->load()) self->setStatus(L("写真を取り込み中… %@ / %@", i + 1, n));
                    });
                QString error;
                const QString p = FileAccess::readable(sources[i], &error, QStringLiteral("timelapse"));
                if (p.isEmpty()) failed << error;
                else list << p;
            }
            if (list.isEmpty()) {
                onMain([self, cancel, failed]() {
                    if (self && !cancel->load()) self->setStatus(failed.value(0));
                });
                return;
            }
        } else {
            list = sources;
        }
        QVector<TLFrame> out(list.size());
        QVector<int> idx(list.size());
        std::iota(idx.begin(), idx.end(), 0);
        QtConcurrent::blockingMap(idx, [&](int i) {
            const ShootingInfo s = readShootingInfo(list[i], isCoreFormat(list[i]));
            TLFrame& f = out[i];
            f.index = i;
            f.path = list[i];
            f.name = QFileInfo(list[i]).fileName();
            f.time = s.time;
            f.shutter = s.shutter;
            f.aperture = s.aperture;
            f.iso = s.iso;
            f.width = s.width;
            f.height = s.height;
        });
        onMain([self, out, pick, keepProject, cancel, failed]() {
            if (!self || cancel->load()) return;
            self->dropFrames();
            self->frames_ = out;
            self->list_->reset();
            self->setStatus(L("%@ 枚（%@）", int(out.size()), pick.toUpper()) + (failed.isEmpty() ? QString() : QStringLiteral("  ") + failed.first()));
            // the frame of the video follows its ratio
            if (!keepProject || self->project_.output.crop.value("aspect") != self->outputAspectKey())
                self->setCropAspect(self->outputAspectKey());
            emit self->framesChanged();
            emit self->playerChanged();
            self->changed(Settings | Brightness | Recipe);
            self->setSelection(0);
        });
    });
}

void TimelapseModel::openProject(const QUrl& url) {
    const QString path = FileAccess::isForeign(url) ? url.toString(QUrl::FullyEncoded) : FileAccess::fileNameOf(url);
    QFile f(FileAccess::fileNameOf(url));
    if (!f.open(QIODevice::ReadOnly)) {
        setStatus(L("開けません: ") + FileAccess::displayName(url));
        return;
    }
    QJsonParseError e;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &e);
    if (!doc.isObject()) {
        setStatus(L("開けません: ") + e.errorString());
        return;
    }
    // (nothing of the photos before stays with the new project: its keyframes, sizes and corrections are not theirs)
    if (previewCancel_) previewCancel_->store(true);
    dropFrames();
    emit framesChanged();
    emit playerChanged();
    project_ = TLProject::fromJson(doc.object());
    projectPath_ = path;
    emit projectPathChanged();
    loadFrames(project_.folder, true);
}

// lets go of the photos (others are coming): nothing drawn, played or still being worked on belongs to them any more
void TimelapseModel::dropFrames() {
    timer_->stop();
    previewTimer_->stop();
    ++loadGeneration_;
    ++previewGeneration_;
    ++playerGeneration_;
    latestBase_->store(-1);
    images_->clear();
    videoHistograms_.clear();
    position_ = 0;
    base_.reset();
    baseIndex_ = -1;
    baseLoading_ = -1;
    selection_ = -1;
    frames_.clear();
    brightness_ = pending_ = TLBrightness();
    beforeKey_.clear();
    inputKeys_.clear();
    list_->reset();
}

// the name of the photos' folder (Android: as the app of the folder shows it)
QString TimelapseModel::folderName() const {
    return FileAccess::isForeign(project_.folder) ? FileAccess::displayName(QUrl(project_.folder)) : QFileInfo(project_.folder).fileName();
}

QString TimelapseModel::suggestedName(const QString& extension) const {
    const QString base = folderName();
    return (base.isEmpty() ? QStringLiteral("timelapse") : base) + QLatin1Char('.') + extension;
}

void TimelapseModel::saveProject(const QUrl& url) {
    QString path = url.isEmpty() ? projectPath_ : FileAccess::isForeign(url) ? url.toString(QUrl::FullyEncoded) : FileAccess::fileNameOf(url);
    if (path.isEmpty()) return;
    const bool foreign = FileAccess::isForeign(path);  // (a document of another app keeps the name it has)
    if (!foreign && !path.endsWith(QLatin1String(".astrotl"), Qt::CaseInsensitive)) path += QStringLiteral(".astrotl");
    QFile f(foreign ? FileAccess::fileNameOf(QUrl(path)) : path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        setStatus(L("保存できません: ") + f.errorString());
        return;
    }
    f.write(QJsonDocument(project_.toJson()).toJson(QJsonDocument::Indented));
    projectPath_ = path;
    emit projectPathChanged();
    setStatus(L("保存しました: ") + (foreign ? FileAccess::displayName(QUrl(path)) : QFileInfo(path).fileName()));
}

// ---------------------------------------------------------------- changes

void TimelapseModel::changed(int what) {
    ++revision_;
    if (what & Develop) {
        base_.reset();
        baseIndex_ = -1;
        if (selection_ >= 0) loadBase(selection_);
    }
    if (what & (Brightness | Recipe)) updateBrightness();
    if (what & (Recipe | Crop | Output)) schedulePreview(80);
    if (what & Output) {
        const QString key = outputAspectKey();
        if (cropValue("aspect") != key) setCropAspect(key);
        QSettings().setValue(QStringLiteral("timelapse/output"),
                             QString::fromUtf8(QJsonDocument(project_.toJson().value("output").toObject()).toJson(QJsonDocument::Compact)));
    }
    if (images_->count() > 0) {
        const bool stale = lookSignature() != playerSignature_;
        if (stale != playerStale_) {
            playerStale_ = stale;
            emit playerChanged();
        }
    }
    summaryTimer_->start();
    QString sig;
    for (const TLStep& s : project_.steps) sig += s.id + (s.enabled ? QLatin1Char('+') : QLatin1Char('-'));
    if (sig != stepsSignature_) {
        stepsSignature_ = sig;
        emit stepsChanged();
    }
    emit projectChanged();
    emit groundChanged();
    emit videoInfoChanged();
}

void TimelapseModel::updateBrightness() {
    TLBrightness::Input in;
    in.frames = frames_;
    const int n = frames_.size();
    in.measured.resize(n);
    in.visual.resize(n);
    for (int i = 0; i < n; ++i) {
        const QString& name = frames_[i].name;
        if (project_.measured.contains(name)) in.measured[i] = project_.measured.value(name);
        if (project_.visual.contains(name)) in.visual[i] = project_.visual.value(name);
    }
    if (project_.deflicker.division > 1) {
        in.grids.resize(n);
        for (int i = 0; i < n; ++i) {
            auto it = project_.measuredGrid.constFind(frames_[i].name);
            if (it != project_.measuredGrid.constEnd()) in.grids[i] = TLGrid::decode(*it);
        }
    }
    in.exposure = project_.recipeExposure(n);
    for (const TLKeyframe& k : project_.keyframes) in.keyframes << k.frame;
    in.interpolation = project_.interpolation;
    in.settings = project_.deflicker;
    pending_ = TLBrightness::compute(in);
    brightness_ = TLBrightness::applying(project_.applied, pending_, frames_);
    transitionDirty_ = TLBrightness::difference(pending_.transition, brightness_.transition) > 0.01;
    deflickerDirty_ = TLBrightness::deflickerDiffers(pending_, brightness_);
    list_->refresh();
    emit brightnessChanged();
    schedulePreview(50);
}

QString TimelapseModel::lookSignature() const {
    QString s = project_.lookSignature();
    for (double o : brightness_.offset) s += QString::number(o, 'f', 3) + QLatin1Char(',');
    return s + QString::number(brightness_.areaDivision) + QString::number(brightness_.areas.size()) +
           QStringLiteral("|adaptive %1").arg(project_.adaptive.size());
}

TimelapseModel::Plan TimelapseModel::plan() const {
    return Plan{project_, frames_, brightness_, cropParams(), videoSize(), {}};
}

// ---------------------------------------------------------------- settings by name

QVariant TimelapseModel::setting(const QString& name) const {
    const TLDevelop& d = project_.develop;
    const TLDeflicker& f = project_.deflicker;
    const TLTrails& t = project_.trails;
    const TLOutput& o = project_.output;
    static const QHash<QString, int> ids = {
        {"interpolation", 1}, {"develop.debayer", 2}, {"develop.wb", 3}, {"develop.matrix", 4}, {"develop.highlights", 5},
        {"develop.fast", 6}, {"deflicker.enabled", 10}, {"deflicker.holyGrail", 11}, {"deflicker.window", 12},
        {"deflicker.passes", 13}, {"deflicker.strength", 14}, {"deflicker.leveling", 15}, {"deflicker.trim", 16},
        {"deflicker.division", 17}, {"deflicker.areaStrength", 18}, {"deflicker.autoTransition", 19},
        {"deflicker.transitionStrength", 20}, {"deflicker.visual", 21}, {"deflicker.visualStrength", 22},
        {"deflicker.smoothAdjust", 23}, {"deflicker.smoothWindow", 24}, {"deflicker.measureEvery", 25},
        {"deflicker.autoMeasureEvery", 26}, {"trails.mode", 30}, {"trails.length", 31},
        {"trails.decay", 32}, {"trails.useMask", 33}, {"trails.mask", 34}, {"output.format", 40},
        {"output.resolution", 41}, {"output.aspect", 42}, {"output.customWidth", 43}, {"output.customHeight", 44},
        {"output.fps", 45}, {"output.timing", 46}, {"output.hold", 47}, {"output.duration", 48}, {"output.speed", 49},
        {"output.interval", 50}, {"output.sampling", 51}, {"output.startFrame", 52}, {"output.endFrame", 53},
        {"output.quality", 54}, {"output.bitrate", 55}};
    switch (ids.value(name, 0)) {
    case 1: return project_.interpolation;
    case 2: return d.debayer;
    case 3: return d.wb;
    case 4: return d.matrix;
    case 5: return d.highlights;
    case 6: return d.fast;
    case 10: return f.enabled;
    case 11: return f.holyGrail;
    case 12: return f.window;
    case 13: return f.passes;
    case 14: return f.strength;
    case 15: return f.leveling;
    case 16: return f.trim;
    case 17: return f.division;
    case 18: return f.areaStrength;
    case 19: return f.autoTransition;
    case 20: return f.transitionStrength;
    case 21: return f.visual;
    case 22: return f.visualStrength;
    case 23: return f.smoothAdjust;
    case 24: return f.smoothWindow;
    case 25: return f.measureEvery;
    case 26: return Adaptive::autoInterval(f.smoothWindow);
    case 30: return t.mode;
    case 31: return t.length;
    case 32: return t.decay;
    case 33: return t.useMask;
    case 34: return t.mask;
    case 40: return o.format;
    case 41: return o.resolution;
    case 42: return o.aspect;
    case 43: return o.customWidth;
    case 44: return o.customHeight;
    case 45: return o.fps;
    case 46: return o.timing;
    case 47: return o.hold;
    case 48: return o.duration;
    case 49: return o.speed;
    case 50: return o.interval;
    case 51: return o.sampling;
    case 52: return o.startFrame;
    case 53: return o.endFrame;
    case 54: return o.quality;
    case 55: return o.bitrate;
    default: return {};
    }
}

void TimelapseModel::setSetting(const QString& name, const QVariant& v) {
    if (setting(name) == v) return;
    TLDevelop& d = project_.develop;
    TLDeflicker& f = project_.deflicker;
    TLTrails& t = project_.trails;
    TLOutput& o = project_.output;
    int what = Settings;
    const QString s = v.toString();
    const int i = v.toInt();
    const double x = v.toDouble();
    const bool b = v.toBool();
    if (name == QLatin1String("interpolation")) { project_.interpolation = s; what |= Brightness | Recipe; }
    else if (name.startsWith(QLatin1String("develop."))) {
        what |= Develop;
        if (name == QLatin1String("develop.debayer")) d.debayer = s;
        else if (name == QLatin1String("develop.wb")) d.wb = s;
        else if (name == QLatin1String("develop.matrix")) d.matrix = b;
        else if (name == QLatin1String("develop.highlights")) d.highlights = s;
        else if (name == QLatin1String("develop.fast")) d.fast = b;
    } else if (name.startsWith(QLatin1String("deflicker."))) {
        what |= Brightness;
        const QString k = name.mid(10);
        if (k == QLatin1String("enabled")) f.enabled = b;
        else if (k == QLatin1String("holyGrail")) f.holyGrail = b;
        else if (k == QLatin1String("window")) f.window = std::clamp(i, 3, 301);
        else if (k == QLatin1String("passes")) f.passes = std::clamp(i, 1, 5);
        else if (k == QLatin1String("strength")) f.strength = x;
        else if (k == QLatin1String("leveling")) f.leveling = x;
        else if (k == QLatin1String("trim")) f.trim = x;
        else if (k == QLatin1String("division")) f.division = i;
        else if (k == QLatin1String("areaStrength")) f.areaStrength = x;
        else if (k == QLatin1String("autoTransition")) f.autoTransition = b;
        else if (k == QLatin1String("transitionStrength")) f.transitionStrength = x;
        else if (k == QLatin1String("visual")) f.visual = b;
        else if (k == QLatin1String("visualStrength")) f.visualStrength = x;
        else if (k == QLatin1String("smoothAdjust")) { f.smoothAdjust = b; what |= Recipe; }
        else if (k == QLatin1String("smoothWindow")) { f.smoothWindow = std::clamp(i, 3, 121); what |= Recipe; }
        else if (k == QLatin1String("measureEvery")) f.measureEvery = std::clamp(i, 0, 16);
    } else if (name.startsWith(QLatin1String("trails."))) {
        const QString k = name.mid(7);
        if (k == QLatin1String("mode")) t.mode = s;
        else if (k == QLatin1String("length")) t.length = std::clamp(i, 2, 500);
        else if (k == QLatin1String("decay")) t.decay = x;
        else if (k == QLatin1String("useMask")) t.useMask = b;
        else if (k == QLatin1String("mask")) t.mask = s;
    } else if (name.startsWith(QLatin1String("output."))) {
        const QString k = name.mid(7);
        what |= Output;
        if (k == QLatin1String("format")) o.format = s;
        else if (k == QLatin1String("resolution")) o.resolution = s;
        else if (k == QLatin1String("aspect")) o.aspect = s;
        else if (k == QLatin1String("customWidth")) o.customWidth = std::max(16, i);
        else if (k == QLatin1String("customHeight")) o.customHeight = std::max(16, i);
        else if (k == QLatin1String("fps")) o.fps = s;
        else if (k == QLatin1String("timing")) o.timing = s;
        else if (k == QLatin1String("hold")) o.hold = std::clamp(i, 1, 60);
        else if (k == QLatin1String("duration")) o.duration = std::max(0.1, x);
        else if (k == QLatin1String("speed")) o.speed = std::max(0.001, x);
        else if (k == QLatin1String("interval")) o.interval = std::max(0.0, x);
        else if (k == QLatin1String("sampling")) o.sampling = s;
        else if (k == QLatin1String("startFrame")) o.startFrame = std::clamp(i, 1, std::max(1, int(frames_.size())));
        else if (k == QLatin1String("endFrame")) o.endFrame = std::clamp(i, 0, int(frames_.size()));
        else if (k == QLatin1String("quality")) o.quality = x;
        else if (k == QLatin1String("bitrate")) o.bitrate = std::max(0.0, x);
        if (k == QLatin1String("fps") && timer_->isActive()) timer_->setInterval(int(1000 / TLVideo::rate(o).fps));
    }
    changed(what);
}

// ---------------------------------------------------------------- the recipe

QVariantList TimelapseModel::steps() const {
    QVariantList out;
    for (const TLStep& s : project_.steps) {
        const QVariantMap c = Catalog::instance().component(s.componentId);
        out << QVariantMap{{"id", s.id},
                           {"componentId", s.componentId},
                           {"name", c.value("name", s.componentId)},
                           {"enabled", s.enabled},
                           {"icon", Icon::componentIcon(s.componentId)},
                           {"params", c.value("params")}};
    }
    return out;
}

QVariantList TimelapseModel::keyframes() const {
    QVariantList out;
    for (const TLKeyframe& k : project_.sortedKeyframes()) out << k.frame;
    return out;
}

QVariantList TimelapseModel::addableGroups() const {
    // processes that make sense for every frame of a video
    QVariantList out;
    for (const QVariant& gv : Catalog::instance().workspaceGroups()) {
        QVariantMap g = gv.toMap();
        QVariantList items;
        for (const QVariant& iv : g.value("items").toList()) {
            const QString id = iv.toMap().value("id").toString();
            if (id.startsWith(QLatin1String("snapshot.")) ||
                QStringList{"blend.image", "repair.heal", "tone.autostretch", "math.pixel"}.contains(id))
                continue;
            bool fileList = false;
            for (const QVariant& p : Catalog::instance().component(id).value("params").toList())
                fileList = fileList || p.toMap().value("type").toInt() == AS_PARAM_FILELIST;
            if (!fileList) items << iv;
        }
        if (items.isEmpty()) continue;
        g.insert("items", items);
        out << g;
    }
    return out;
}

QString TimelapseModel::value(int step, const QString& key) const {
    if (step < 0) return cropValue(key);
    if (step >= project_.steps.size()) return {};
    const TLStep& s = project_.steps[step];
    const int f = std::max(0, selection_);
    const int k = project_.keyframeIndex(f);
    if (k >= 0) {
        auto it = project_.keyframes[k].params.constFind(s.id);
        if (it != project_.keyframes[k].params.constEnd() && it->contains(key)) return it->value(key);
    }
    return project_.params(f).value(s.id).value(key);
}

void TimelapseModel::setValue(int step, const QString& key, const QString& v) {
    if (step < 0) {
        if (cropValue(key) == v) return;
        project_.output.crop.insert(key, v);
        changed(Crop);
        return;
    }
    if (step >= project_.steps.size() || value(step, key) == v) return;
    const TLStep& s = project_.steps[step];
    if (project_.keyframes.isEmpty()) {
        project_.base[s.id].insert(key, v);
    } else {
        const int k = project_.keyframeIndex(std::max(0, selection_)) >= 0 ? project_.keyframeIndex(std::max(0, selection_))
                                                                           : addKeyframe(std::max(0, selection_));
        project_.keyframes[k].params[s.id].insert(key, v);
        emit selectionChanged();  // (editingKeyframe)
    }
    changed(Recipe | (s.componentId == QLatin1String("adjust.exposure") ? Brightness : 0));
}

void TimelapseModel::addStep(const QString& componentId) {
    project_.steps << TLStep{QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper(), componentId, true};
    changed(Recipe);
}

void TimelapseModel::removeStep(int step) {
    if (step < 0 || step >= project_.steps.size()) return;
    const QString id = project_.steps[step].id;
    project_.steps.removeAt(step);
    project_.base.remove(id);
    for (TLKeyframe& k : project_.keyframes) k.params.remove(id);
    changed(Recipe | Brightness);
}

void TimelapseModel::moveStep(int step, int delta) {
    const int to = step + delta;
    if (step < 0 || step >= project_.steps.size() || to < 0 || to >= project_.steps.size()) return;
    project_.steps.move(step, to);
    changed(Recipe);
}

void TimelapseModel::resetStep(int step) {
    if (step < 0 || step >= project_.steps.size()) return;
    const TLStep& s = project_.steps[step];
    if (project_.keyframes.isEmpty()) {
        project_.base.remove(s.id);
    } else {
        const int k = project_.keyframeIndex(std::max(0, selection_));
        if (k >= 0) {
            TLParams p;
            for (const QVariant& sv : Catalog::instance().component(s.componentId).value("params").toList()) {
                const QVariantMap spec = sv.toMap();
                p.insert(spec.value("key").toString(),
                         project_.baseValue(s, spec.value("key").toString(), spec.value("defaultValue").toString()));
            }
            project_.keyframes[k].params.insert(s.id, p);
        }
    }
    changed(Recipe | Brightness);
}

void TimelapseModel::setStepEnabled(int step, bool on) {
    if (step < 0 || step >= project_.steps.size() || project_.steps[step].enabled == on) return;
    project_.steps[step].enabled = on;
    changed(Recipe | Brightness);
}

bool TimelapseModel::stepMeasures(int step) const {
    return step >= 0 && step < project_.steps.size() &&
           adaptiveSummary_.value("stepKeys").toStringList().contains(project_.steps[step].id);
}

bool TimelapseModel::stepUnsmoothable(int step) const {
    return step >= 0 && step < project_.steps.size() &&
           adaptiveSummary_.value("unsmoothableKeys").toStringList().contains(project_.steps[step].id);
}

// ---------------------------------------------------------------- keyframes

int TimelapseModel::addKeyframe(int frame) {
    const int k = project_.keyframeIndex(frame);
    if (k >= 0) return k;
    project_.keyframes << TLKeyframe{frame, project_.params(frame)};
    std::sort(project_.keyframes.begin(), project_.keyframes.end(),
              [](const TLKeyframe& a, const TLKeyframe& b) { return a.frame < b.frame; });
    return project_.keyframeIndex(frame);
}

void TimelapseModel::toggleKeyframe(int frame) {
    if (frame < 0 || frame >= frames_.size()) return;
    const int k = project_.keyframeIndex(frame);
    if (k >= 0) {
        if (project_.keyframes.size() == 1) project_.base = project_.keyframes[0].params;  // its values stay for all
        project_.keyframes.removeAt(k);
    } else {
        addKeyframe(frame);
    }
    list_->refresh();
    emit selectionChanged();
    changed(Recipe | Brightness);
}

void TimelapseModel::selectKeyframe(bool next) {
    const int cur = std::max(0, selection_);
    int pick = -1;
    for (const TLKeyframe& k : project_.sortedKeyframes()) {
        if (next && k.frame > cur) {
            pick = k.frame;
            break;
        }
        if (!next && k.frame < cur) pick = k.frame;
    }
    if (pick >= 0) setSelection(pick);
}

void TimelapseModel::makeKeyframes(int count, bool byBrightness) {
    const int n = frames_.size();
    if (n == 0) return;
    const int c = std::max(2, std::min(count, n));
    QVector<int> at;
    int measured = 0;
    for (const auto& m : brightness_.measured) measured += m ? 1 : 0;
    if (byBrightness && measured >= 2) {
        // cumulative change of brightness (after Holy Grail): keyframes where it changes most
        QVector<double> cum(n, 0.0);
        std::optional<double> prev;
        for (int i = 0; i < n; ++i) {
            std::optional<double> v;
            if (brightness_.measured[i]) v = *brightness_.measured[i] + brightness_.holyGrail[i];
            cum[i] = (i > 0 ? cum[i - 1] : 0) + (v && prev ? std::abs(*v - *prev) : 0);
            if (v) prev = v;
        }
        const double total = std::max(1e-9, cum[n - 1]);
        for (int k = 0; k < c; ++k) {
            const double goal = total * k / (c - 1);
            int f = n - 1;
            for (int i = 0; i < n; ++i)
                if (cum[i] >= goal - 1e-9) {
                    f = i;
                    break;
                }
            at << f;
        }
    } else {
        for (int k = 0; k < c; ++k) at << int(std::lround(double(k) * (n - 1) / (c - 1)));
    }
    std::set<int> unique(at.begin(), at.end());
    QVector<TLKeyframe> keep = project_.keyframes, next;
    for (int f : unique) {
        bool found = false;
        for (const TLKeyframe& k : keep)
            if (k.frame == f) {
                next << k;
                found = true;
            }
        if (!found) next << TLKeyframe{f, project_.params(f)};
    }
    project_.keyframes = next;
    list_->refresh();
    emit selectionChanged();
    changed(Recipe | Brightness);
}

void TimelapseModel::removeAllKeyframes() {
    const auto keys = project_.sortedKeyframes();
    if (!keys.isEmpty()) project_.base = keys.first().params;
    project_.keyframes.clear();
    list_->refresh();
    emit selectionChanged();
    changed(Recipe | Brightness);
}

QVariantList TimelapseModel::copySources() const {
    std::set<int> s = {std::max(0, selection_)};
    for (const TLKeyframe& k : project_.keyframes) s.insert(k.frame);
    QVariantList out;
    for (int f : s)
        out << QVariantMap{{"frame", f},
                           {"keyframe", project_.keyframeIndex(f) >= 0},
                           {"name", f < frames_.size() ? frames_[f].name : QString()}};
    return out;
}

QVariantList TimelapseModel::copyItems(int frame) const {
    TLStepParams src = project_.params(frame);
    const int k = project_.keyframeIndex(frame);
    if (k >= 0)
        for (auto it = project_.keyframes[k].params.constBegin(); it != project_.keyframes[k].params.constEnd(); ++it)
            for (auto p = it->constBegin(); p != it->constEnd(); ++p) src[it.key()].insert(p.key(), p.value());
    QVariantList out;
    for (const TLStep& s : project_.steps) {
        const QVariantMap c = Catalog::instance().component(s.componentId);
        QVariantList params;
        for (const QVariant& sv : c.value("params").toList()) {
            const QVariantMap spec = sv.toMap();
            const QString key = spec.value("key").toString();
            QString v = src.value(s.id).value(key, spec.value("defaultValue").toString());
            const int type = spec.value("type").toInt();
            if (type == AS_PARAM_BOOL) v = v == QLatin1String("true") ? L("オン") : L("オフ");
            else if (type == AS_PARAM_ENUM) {
                for (const QVariant& o : spec.value("options").toList())
                    if (o.toMap().value("value").toString() == v) v = o.toMap().value("label").toString();
            } else if (type == AS_PARAM_FLOAT || type == AS_PARAM_INT) {
                bool ok = false;
                const double d = v.toDouble(&ok);
                if (ok) v = QString::number(d, 'g', 4);
            } else if (v.size() > 24) {
                v = v.left(24) + QStringLiteral("…");
            }
            params << QVariantMap{{"item", s.id + QLatin1Char('/') + key}, {"label", spec.value("label")}, {"value", v}};
        }
        out << QVariantMap{{"step", s.id}, {"name", c.value("name", s.componentId)}, {"enabled", s.enabled},
                           {"icon", Icon::componentIcon(s.componentId)}, {"params", params}};
    }
    return out;
}

QVariantList TimelapseModel::copyTargets(int frame) const {
    QVariantList out;
    for (const TLKeyframe& k : project_.sortedKeyframes())
        if (k.frame != frame)
            out << QVariantMap{{"frame", k.frame}, {"name", k.frame < frames_.size() ? frames_[k.frame].name : QString()}};
    return out;
}

QStringList TimelapseModel::stepItems(int step) const {
    QStringList out;
    if (step < 0 || step >= project_.steps.size()) return out;
    const TLStep& s = project_.steps[step];
    for (const QVariant& sv : Catalog::instance().component(s.componentId).value("params").toList())
        out << s.id + QLatin1Char('/') + sv.toMap().value("key").toString();
    return out;
}

void TimelapseModel::copyAdjustments(int frame, const QStringList& items, const QVariantList& targets) {
    TLStepParams src = project_.params(frame);
    const int sk = project_.keyframeIndex(frame);
    if (sk >= 0)
        for (auto it = project_.keyframes[sk].params.constBegin(); it != project_.keyframes[sk].params.constEnd(); ++it)
            for (auto p = it->constBegin(); p != it->constEnd(); ++p) src[it.key()].insert(p.key(), p.value());
    QSet<int> to;
    for (const QVariant& t : targets) to.insert(t.toInt());
    int changedCount = 0;
    for (TLKeyframe& k : project_.keyframes) {
        if (!to.contains(k.frame) || k.frame == frame) continue;
        for (const QString& item : items) {
            const int slash = item.indexOf(QLatin1Char('/'));
            if (slash < 0) continue;
            const QString step = item.left(slash), key = item.mid(slash + 1);
            if (src.value(step).contains(key)) k.params[step].insert(key, src.value(step).value(key));
        }
        ++changedCount;
    }
    if (changedCount == 0) return;
    setStatus(L("フレーム %@ の調整（%@ 項目）を %@ 個のキーフレームにコピーしました", frame + 1, int(items.size()), changedCount));
    changed(Recipe | Brightness);
}

void TimelapseModel::copyStepToAllKeyframes(int step) {
    const int f = std::max(0, selection_);
    QVariantList targets;
    for (const QVariant& t : copyTargets(f)) targets << t.toMap().value("frame");
    copyAdjustments(f, stepItems(step), targets);
}

// ---------------------------------------------------------------- brightness for the panel and the graph

QVariantMap TimelapseModel::graph() const {
    const TLBrightness& b = brightness_;
    const int n = frames_.size();
    auto opt = [&](const QVector<std::optional<double>>& v) {
        QVariantList l;
        for (int i = 0; i < n; ++i) l << (i < v.size() && v[i] ? QVariant(*v[i]) : QVariant());
        return l;
    };
    auto val = [&](const QVector<double>& v) {
        QVariantList l;
        for (int i = 0; i < n; ++i) l << (i < v.size() ? v[i] : 0.0);
        return l;
    };
    QVariantList hgCurve, deflickerVisual, pendingDeflicker;
    bool hasHG = false, hasVisual = false;
    for (int i = 0; i < n; ++i) {
        const double hg = i < b.holyGrail.size() ? b.holyGrail[i] : 0;
        hasHG = hasHG || hg != 0;
        hasVisual = hasVisual || (i < b.visual.size() && b.visual[i] != 0);
        hgCurve << (i < b.measured.size() && b.measured[i] ? QVariant(*b.measured[i] + hg + b.exposure.value(i)) : QVariant());
        pendingDeflicker << pending_.deflicker.value(i) + pending_.visual.value(i);
    }
    QVariantList keyLevels;
    for (const auto& k : b.keyLevels) keyLevels << QVariantMap{{"frame", k.first}, {"value", k.second}};
    return QVariantMap{{"count", n},
                       {"measured", opt(b.measured)},
                       {"hg", hasHG ? hgCurve : QVariantList()},
                       {"smooth", opt(b.smooth)},
                       {"target", project_.deflicker.autoTransition || project_.deflicker.leveling > 0 ? opt(b.target) : QVariantList()},
                       {"result", opt(b.result)},
                       {"pendingResult", transitionDirty_ || deflickerDirty_ ? opt(pending_.result) : QVariantList()},
                       {"holyGrail", hasHG ? val(b.holyGrail) : QVariantList()},
                       {"transition", val(b.transition)},
                       {"deflicker", val(b.deflicker)},
                       {"visual", hasVisual ? val(b.visual) : QVariantList()},
                       {"pendingTransition", transitionDirty_ ? val(pending_.transition) : QVariantList()},
                       {"pendingDeflicker", deflickerDirty_ ? pendingDeflicker : QVariantList()},
                       {"keyLevels", keyLevels},
                       {"keyframes", keyframes()}};
}

QVariantMap TimelapseModel::counts() const {
    int measured = 0, grids = 0, visual = 0, cameraChanges = 0;
    for (const auto& m : brightness_.measured) measured += m ? 1 : 0;
    std::optional<double> prev;
    for (const TLFrame& f : frames_) {
        if (project_.measuredGrid.contains(f.name)) ++grids;
        if (project_.visual.contains(f.name)) ++visual;
        if (auto e = f.exposureEV()) {
            if (prev && std::abs(*e - *prev) > 0.01) ++cameraChanges;
            prev = e;
        }
    }
    auto date = [](const std::optional<double>& d) {
        return d ? QDateTime::fromMSecsSinceEpoch(qint64((*d + 978307200.0) * 1000)).toString(QStringLiteral("M/d HH:mm")) : QString();
    };
    return QVariantMap{{"measured", measured},
                       {"grids", grids},
                       {"visual", visual},
                       {"cameraChanges", cameraChanges},
                       {"transitionApplied", date(project_.applied.transitionDate)},
                       {"deflickerApplied", date(project_.applied.deflickerDate)}};
}

QVariantMap TimelapseModel::correction() const {
    const int i = std::max(0, selection_);
    const TLBrightness& b = brightness_;
    return QVariantMap{{"hg", b.holyGrail.value(i)},
                       {"transition", b.transition.value(i)},
                       {"deflicker", b.deflicker.value(i) + b.visual.value(i)},
                       {"areas", b.areaGrid(i) != nullptr ? b.areaDivision : 0}};
}

void TimelapseModel::refreshAdaptiveSummary() {
    const Plan p = plan();
    QPointer<TimelapseModel> self(this);
    (void)QtConcurrent::run([self, p]() {
        const QVector<TLStep> steps = Adaptive::measuringSteps(p.project);
        const TLStepParams first = p.project.params(0);
        QStringList names, unsmoothable, keys, unsmoothableKeys;
        for (const TLStep& s : steps) {
            const QString name = Catalog::instance().name(s.componentId);
            names << name;
            keys << s.id;
            if (Adaptive::probe(s.componentId, first.value(s.id)).second > 0) {
                unsmoothable << name;
                unsmoothableKeys << s.id;
            }
        }
        // (the photos measured: every n-th)
        QVector<int> every(p.frames.size());
        std::iota(every.begin(), every.end(), 0);
        const QVector<int> targets = Adaptive::thinned(every, Adaptive::interval(p.project));
        int valid = 0;
        if (!steps.isEmpty()) {
            const auto u = Adaptive::usable(p);
            for (int i : targets) valid += i < u.size() && u[i] ? 1 : 0;
        }
        const QVariantMap summary{{"steps", names},       {"unsmoothable", unsmoothable}, {"stepKeys", keys},
                                  {"unsmoothableKeys", unsmoothableKeys}, {"valid", valid}, {"total", int(targets.size())}};
        onMain([self, summary]() {
            if (!self || self->adaptiveSummary_ == summary) return;
            self->adaptiveSummary_ = summary;
            emit self->adaptiveSummaryChanged();
        });
    });
}

// ---------------------------------------------------------------- measurement and applying

void TimelapseModel::analyze(bool all) {
    if (frames_.isEmpty() || busy()) return;
    QVector<int> jobs;
    for (const TLFrame& f : frames_)
        if (all || !project_.measured.contains(f.name)) jobs << f.index;
    if (jobs.isEmpty()) {
        updateBrightness();
        return;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    cancel_ = cancel;
    setBusyFlags(&analyzing_, true);
    setProgress(0);
    setStatus(L("明るさを測定中…"));
    const Plan p = plan();
    const QString options = jsonText([&] {
        QJsonObject o = p.developDict();
        o.insert("maxDim", 480);
        o.insert("linear", true);
        return o;
    }());
    const double trim = project_.deflicker.trim / 100;
    const bool measureAdjust = project_.deflicker.smoothAdjust && !Adaptive::measuringSteps(project_).isEmpty();
    const QString shared = Adaptive::shared(p.project, p.crop);
    const double photo = frames_.isEmpty() ? 24e6 : double(std::max(1, frames_[0].width * frames_[0].height));
    const int limit = parallelJobs(photo * 12 / 1048576 + 20);
    QPointer<TimelapseModel> self(this);
    (void)QtConcurrent::run([=]() {
        struct Out {
            std::optional<double> v;
            QString grid;
            std::optional<TLAdaptive> adaptive;
        };
        QHash<QString, double> results;
        QHash<QString, QString> grids;
        QHash<QString, TLAdaptive> adaptive;
        int failed = 0;
        std::function<Out(int, QString*)> produce = [&](int k, QString*) {
            Out o;
            const TLFrame& f = p.frames[jobs[k]];
            Source src;
            QString e;
            if (!loadSource(f.path, src, &e)) return o;
            CoreImage img = render(src, QStringLiteral("[]"), options, &e);
            if (!img) return o;
            o.v = std::log2(std::max(1e-7, as_tl_luminance(img.get(), trim)));
            QVector<double> g(TLGrid::size * TLGrid::size);
            as_tl_luminance_grid(img.get(), trim, TLGrid::size, TLGrid::size, g.data());
            for (double& x : g) x = std::log2(std::max(1e-7, x));
            o.grid = TLGrid::encode(g);
            if (measureAdjust && !cancel->load() &&
                renderFrom(img, p.project.stepsJson(f.index), p.options(f.index, 0, 0, true, true), &e)) {
                int given = 0, unsmoothable = 0;
                o.adaptive = TLAdaptive{Adaptive::signature(p.project, shared, f.index), p.offset(f.index),
                                        QJsonDocument::fromJson(coreString(as_tl_last_measures(&given, &unsmoothable)).toUtf8()).object()};
            }
            return o;
        };
        std::function<bool(int, Out&, QString*)> consume = [&](int k, Out& o, QString*) {
            const QString name = p.frames[jobs[k]].name;
            if (o.v) results.insert(name, *o.v);
            else ++failed;
            if (!o.grid.isEmpty()) grids.insert(name, o.grid);
            if (o.adaptive) adaptive.insert(name, *o.adaptive);
            const double done = double(k + 1) / jobs.size();
            const bool snapshot = (k + 1) % 16 == 0;
            const auto r = snapshot ? results : QHash<QString, double>();
            const auto g = snapshot ? grids : QHash<QString, QString>();
            onMain([self, done, snapshot, r, g]() {
                if (!self) return;
                self->setProgress(done);
                if (snapshot) {  // the graph grows while it measures
                    for (auto it = r.constBegin(); it != r.constEnd(); ++it) self->project_.measured.insert(it.key(), it.value());
                    for (auto it = g.constBegin(); it != g.constEnd(); ++it) self->project_.measuredGrid.insert(it.key(), it.value());
                    self->changed(Brightness);
                }
            });
            return true;
        };
        QString error;
        const bool ok = orderedParallel<Out>(int(jobs.size()), limit, cancel, produce, consume, &error);
        onMain([self, results, grids, adaptive, failed, ok]() {
            if (!self) return;
            for (auto it = results.constBegin(); it != results.constEnd(); ++it) self->project_.measured.insert(it.key(), it.value());
            for (auto it = grids.constBegin(); it != grids.constEnd(); ++it) self->project_.measuredGrid.insert(it.key(), it.value());
            for (auto it = adaptive.constBegin(); it != adaptive.constEnd(); ++it) self->project_.adaptive.insert(it.key(), it.value());
            self->setBusyFlags(&self->analyzing_, false);
            self->setProgress(0);
            self->setStatus(!ok ? L("測定を中止しました（測り終えた %@ 枚の結果は残しています）", int(results.size()))
                                : (failed > 0 ? L("明るさを測定しました（%@ 枚は読めませんでした）", failed) : L("明るさを測定しました")) +
                                      L(" — Auto Transition・デフリッカーは「適用」ボタンで写真に反映されます"));
            self->changed(Brightness);
        });
    });
}

void TimelapseModel::measureAdaptive(bool all) {
    if (frames_.isEmpty() || busy()) return;
    const Plan p = plan();
    QVector<int> every(frames_.size());
    std::iota(every.begin(), every.end(), 0);
    const QVector<int> photos = Adaptive::thinned(every, Adaptive::interval(p.project));  // every n-th
    const QVector<int> need = all ? photos : Adaptive::missing(p, photos);
    if (need.isEmpty()) {
        setStatus(L("調整のちらつき防止：すべての写真を測定済みです"));
        return;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    cancel_ = cancel;
    setBusyFlags(&measuringAdaptive_, true);
    setProgress(0);
    setStatus(L("調整のちらつき防止の測定中…"));
    QPointer<TimelapseModel> self(this);
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    (void)QtConcurrent::run([=]() {
        QString error;
        const auto result = Adaptive::measure(p, need, cancel, [self](int d, int n) {
            onMain([self, d, n]() {
                if (!self) return;
                self->setProgress(double(d) / n);
                self->setStatus(L("調整のちらつき防止の測定中… %@ / %@", d, n));
            });
        }, &error);
        const bool cancelled = cancel->load();
        onMain([self, result, cancelled, started]() {
            if (!self) return;
            for (auto it = result.constBegin(); it != result.constEnd(); ++it) self->project_.adaptive.insert(it.key(), it.value());
            self->setBusyFlags(&self->measuringAdaptive_, false);
            self->setProgress(0);
            self->setStatus(cancelled ? L("測定を中止しました（測り終えた %@ 枚は残しています）", int(result.size()))
                                      : QString::asprintf(L("調整のちらつき防止：%d 枚を測りました（%.0f 秒）").toUtf8().constData(),
                                                          int(result.size()), (QDateTime::currentMSecsSinceEpoch() - started) / 1000.0));
            self->changed(Recipe);
        });
    });
}

static double nowReference() { return double(QDateTime::currentMSecsSinceEpoch()) / 1000.0 - 978307200.0; }

void TimelapseModel::applyTransition() {
    TLApplied& a = project_.applied;
    a.transition.clear();
    for (int i = 0; i < frames_.size() && i < pending_.transition.size(); ++i)
        if (std::abs(pending_.transition[i]) > 1e-5) a.transition.insert(frames_[i].name, pending_.transition[i]);
    a.transitionDate = nowReference();
    setStatus(a.transition.isEmpty()
                  ? L("Auto Transition の補正はありません（キーフレーム・設定を確認してください）")
                  : L("Auto Transition を適用しました（%@ 枚）— 写真のプレビューに反映。書き出しに使われます。動画プレビューは作り直すと反映",
                      int(a.transition.size())));
    changed(Brightness);
}

void TimelapseModel::clearTransition() {
    project_.applied.transition.clear();
    project_.applied.transitionDate.reset();
    setStatus(L("Auto Transition の適用を解除しました"));
    changed(Brightness);
}

void TimelapseModel::applyDeflicker() {
    TLApplied& a = project_.applied;
    a.deflicker.clear();
    a.visual.clear();
    a.areas.clear();
    a.areaDivision = pending_.areas.isEmpty() ? 1 : pending_.areaDivision;
    for (int i = 0; i < frames_.size(); ++i) {
        const QString& name = frames_[i].name;
        if (i < pending_.deflicker.size() && std::abs(pending_.deflicker[i]) > 1e-5) a.deflicker.insert(name, pending_.deflicker[i]);
        if (i < pending_.visual.size() && std::abs(pending_.visual[i]) > 1e-5) a.visual.insert(name, pending_.visual[i]);
        if (a.areaDivision > 1 && i < pending_.areas.size()) {
            bool any = false;
            for (double v : pending_.areas[i]) any = any || std::abs(v) > 1e-4;
            if (any) a.areas.insert(name, TLGrid::encode(pending_.areas[i]));
        }
    }
    a.deflickerDate = nowReference();
    QStringList parts;
    if (!a.deflicker.isEmpty()) parts << L("画面全体");
    if (!a.areas.isEmpty()) parts << L("%@×%@ 区画", a.areaDivision, a.areaDivision);
    if (!a.visual.isEmpty()) parts << L("見た目");
    setStatus(parts.isEmpty() ? L("デフリッカーの補正はありません（明るさの測定・設定を確認してください）")
                              : L("デフリッカーを適用しました（") + parts.join(L("・")) +
                                    L("）— 写真のプレビューに反映。書き出しに使われます。動画プレビューは作り直すと反映"));
    changed(Brightness);
}

void TimelapseModel::clearDeflicker() {
    TLApplied& a = project_.applied;
    a.deflicker.clear();
    a.visual.clear();
    a.areas.clear();
    a.areaDivision = 1;
    a.deflickerDate.reset();
    setStatus(L("デフリッカーの適用を解除しました"));
    changed(Brightness);
}

void TimelapseModel::cancel() {
    if (cancel_) cancel_->store(true);
    if (previewCancel_) previewCancel_->store(true);
    // frames waiting for the disk or the GPU give up (the core)
    as_cancel_waiting_frames();
}

// ---------------------------------------------------------------- framing (crop)

QSize TimelapseModel::photoSize() const {
    if (!frames_.isEmpty() && frames_[0].width > 0) return QSize(frames_[0].width, frames_[0].height);
    if (base_) {
        ASImageInfo i{};
        as_image_get_info(base_.get(), &i);
        return QSize(i.width, i.height);
    }
    return QSize(1500, 1000);
}

QString TimelapseModel::outputAspectKey() const {
    const TLOutput& o = project_.output;
    if (o.resolution == QLatin1String("custom"))
        return QStringLiteral("%1:%2").arg(std::max(16, o.customWidth)).arg(std::max(16, o.customHeight));
    if (o.aspect == QLatin1String("original")) {
        const QSize z = photoSize();
        return QStringLiteral("%1:%2").arg(z.width()).arg(z.height());
    }
    return o.aspect;
}

QSize TimelapseModel::videoSize() const {
    const QSize z = photoSize();
    const double w = cropValue("w").toDouble(), h = cropValue("h").toDouble();
    return TLVideo::size(project_.output, z, QSizeF(z.width() * w, z.height() * h));
}

QString TimelapseModel::cropValue(const QString& key) const {
    auto it = project_.output.crop.constFind(key);
    if (it != project_.output.crop.constEnd()) return *it;
    if (key == QLatin1String("cx") || key == QLatin1String("cy")) return QStringLiteral("0.5");
    if (key == QLatin1String("w") || key == QLatin1String("h")) return QStringLiteral("1");
    if (key == QLatin1String("angle")) return QStringLiteral("0");
    if (key == QLatin1String("inside")) return QStringLiteral("1");
    if (key == QLatin1String("aspect")) return QStringLiteral("free");
    return {};
}

TLParams TimelapseModel::cropParams() const {
    TLParams c;
    for (const char* k : {"cx", "cy", "w", "h", "angle"}) c.insert(QString::fromLatin1(k), cropValue(QString::fromLatin1(k)));
    c.insert("inside", "1");
    c.insert("aspect", "free");
    return c;
}

// the frame takes the ratio of the video, as large as the photo allows (turned 90°: along the other side)
void TimelapseModel::setCropAspect(const QString& aspect) {
    const QSize z = photoSize();
    const double W = std::max(1, z.width()), H = std::max(1, z.height());
    const double r = TLVideo::ratio(aspect).value_or(W / H);
    double angle = cropValue("angle").toDouble();
    const bool turned = std::abs(std::fmod(std::abs(angle), 180.0) - 90) < 45;
    const double spanW = turned ? H : W, spanH = turned ? W : H;  // the room along the frame's sides
    double wpx = spanW, hpx = wpx / r;
    if (hpx > spanH) {
        hpx = spanH;
        wpx = hpx * r;
    }
    TLParams& c = project_.output.crop;
    c.insert("w", tlFormat(wpx / W));
    c.insert("h", tlFormat(hpx / H));
    c.insert("cx", "0.5");
    c.insert("cy", "0.5");
    c.insert("aspect", aspect);
    ++revision_;
    emit projectChanged();
    emit videoInfoChanged();
    schedulePreview(80);
}

void TimelapseModel::resetCrop() {
    project_.output.crop.clear();
    setCropAspect(outputAspectKey());
    changed(Crop);
}

ImageHandle* TimelapseModel::trailsMaskPreview(const QString& json) {
    if (trailsMask_) trailsMask_->deleteLater();
    trailsMask_ = nullptr;
    if (!after_ || json.isEmpty()) return nullptr;
    char err[512] = {0};
    CoreImage mask = wrapImage(as_component_make_mask("mask.shape", json.toUtf8().constData(), after_->image().get(), err, sizeof err));
    if (!mask) return nullptr;
    ASDisplayStretch lin{};
    as_image_display_stretch(mask.get(), AS_PREVIEW_COLOR, AS_STRETCH_LINEAR, &lin);
    trailsMask_ = new ImageHandle(mask, AS_PREVIEW_COLOR, lin, 2400, this);
    QQmlEngine::setObjectOwnership(trailsMask_, QQmlEngine::CppOwnership);
    return trailsMask_;
}

void TimelapseModel::cropRotate90(bool clockwise) {
    double a = cropValue("angle").toDouble() + (clockwise ? 90 : -90);
    while (a > 180) a -= 360;
    while (a <= -180) a += 360;
    project_.output.crop.insert("angle", tlFormat(a));
    setCropAspect(outputAspectKey());
    changed(Crop);
}

// ---------------------------------------------------------------- the photo preview

void TimelapseModel::setFraming(bool on) {
    if (on == framing_) return;
    framing_ = on;
    if (on && groundEditing_) {
        groundEditing_ = false;
        emit groundEditingChanged();
    }
    emit framingChanged();
    schedulePreview(0);
}

// ---------------------------------------------------------------- the ground (地上マスク)

void TimelapseModel::setGroundEditing(bool on) {
    if (on == groundEditing_) return;
    groundEditing_ = on;
    if (on && framing_) {
        framing_ = false;
        emit framingChanged();
    }
    emit groundEditingChanged();
    schedulePreview(0);
}

QVariantList TimelapseModel::ground() const {
    QVariantList out;
    for (const QPointF& q : project_.ground) out.append(q);
    return out;
}

void TimelapseModel::setGroundPoints(const QVariantList& points) {
    QVector<QPointF> g;
    for (const QVariant& v : points) {
        const QPointF q = v.toPointF();
        g.append(QPointF(std::clamp(q.x(), 0.0, 1.0), std::clamp(q.y(), 0.0, 1.0)));
    }
    std::sort(g.begin(), g.end(), [](const QPointF& a, const QPointF& b) { return a.x() < b.x(); });
    if (g == project_.ground) return;
    project_.ground = g;
    changed(Crop);
}

void TimelapseModel::clearGround() {
    if (project_.ground.isEmpty()) return;
    setGroundPoints({});
}

void TimelapseModel::setCompare(const QString& c) {
    if (c == compare_) return;
    compare_ = c;
    emit compareChanged();
}

void TimelapseModel::loadBase(int i) {
    if (i < 0 || i >= frames_.size() || baseLoading_ == i) return;
    baseLoading_ = i;
    previewBusy_ = true;
    emit previewBusyChanged();
    const QString path = frames_[i].path;
    QJsonObject o = plan().developDict();
    o.insert("maxDim", 1800);
    o.insert("linear", true);
    const QString options = jsonText(o);
    auto latest = latestBase_;
    latest->store(i);
    QPointer<TimelapseModel> self(this);
    (void)QtConcurrent::run([self, i, path, options, latest, photos = loadGeneration_]() {
        // moved on to another frame meanwhile (dragging over the graph): skip this one
        if (latest->load() != i) {
            onMain([self, i, photos]() { if (self && self->loadGeneration_ == photos && self->baseLoading_ == i) self->baseLoading_ = -1; });
            return;
        }
        Source src;
        QString msg;
        CoreImage img;
        if (loadSource(path, src, &msg)) img = render(src, QStringLiteral("[]"), options, &msg);
        onMain([self, i, img, msg, photos]() {
            if (!self || self->loadGeneration_ != photos) return;
            if (self->baseLoading_ == i) self->baseLoading_ = -1;
            if (self->selection_ != i) {
                if (self->selection_ >= 0 && self->baseIndex_ != self->selection_) self->loadBase(self->selection_);
                return;
            }
            if (img) {
                self->base_ = img;
                self->baseIndex_ = i;
                self->renderPreview();
            } else {
                self->previewBusy_ = false;
                self->previewMessage_ = msg;
                emit self->previewBusyChanged();
                emit self->previewChanged();
            }
        });
    });
}

void TimelapseModel::schedulePreview(int delayMs) {
    if (frames_.isEmpty()) return;
    previewTimer_->start(delayMs);
}

void TimelapseModel::renderPreview() {
    const int i = selection_;
    if (i < 0 || !base_ || baseIndex_ != i) return;
    const CoreImage base = base_;
    const QString steps = project_.stepsJson(i);
    const bool framing = framing_ || groundEditing_;  // the whole photo
    Plan p = plan();
    QString after, beforeOptions = QStringLiteral("{}");
    if (!framing) {
        const QSize v = scaledEven(p.videoSize, 1600);
        // the whole-photo measurements of the adjustments smoothed over the neighbouring photos (as in the video)
        if (auto m = Adaptive::smoothedAt(p, i)) {
            p.measures = QVector<std::optional<QJsonObject>>(p.frames.size());
            p.measures[i] = *m;
        }
        after = p.options(i, v.width(), v.height());
        beforeOptions = p.options(i, v.width(), v.height(), false);
    } else {
        QJsonObject o = p.project.groundOptions();
        o.insert("ev", p.offset(i));
        if (const QVector<double>* g = p.brightness.areaGrid(i)) {
            QJsonArray values;
            for (double x : *g) values.append(x);
            o.insert("grid", QJsonObject{{"cols", p.brightness.areaDivision}, {"rows", p.brightness.areaDivision}, {"values", values}});
        }
        after = jsonText(o);
    }
    // 調整前 (developed only) changes only with the photo, the framing and the development
    const QString beforeKey = QStringLiteral("%1|%2|%3").arg(i).arg(framing).arg(beforeOptions);
    const bool needBefore = beforeKey != beforeKey_ || !before_;
    // the input of the tone curves: the steps before each (kept while those do not change)
    struct CurveInput {
        QString step, steps, key;
    };
    QVector<CurveInput> curveInputs;
    QJsonObject inputOptions = QJsonDocument::fromJson(after.toUtf8()).object();
    inputOptions.insert("linear", true);  // (as the curve gets it)
    const QString inputText = jsonText(inputOptions);
    for (int k = 0; k < project_.steps.size(); ++k) {
        if (!hasCurve(project_.steps[k].componentId)) continue;
        CurveInput in{project_.steps[k].id, project_.stepsJson(i, k), QString()};
        in.key = QStringLiteral("%1|%2|%3").arg(quintptr(base.get())).arg(in.steps, inputText);
        if (inputKeys_.value(in.step) != in.key) curveInputs << in;
    }
    const int gen = ++previewGeneration_;
    previewBusy_ = true;
    emit previewBusyChanged();
    QPointer<TimelapseModel> self(this);
    static QMutex previewLock;  // one preview at a time (the newest wins)
    (void)QtConcurrent::run([=]() {
        QMutexLocker l(&previewLock);
        if (!self || self->previewGeneration_ != gen) return;
        QString msg;
        CoreImage img = renderFrom(base, steps, after, &msg);
        CoreImage beforeImg;
        if (img && needBefore && !framing) beforeImg = renderFrom(base, QStringLiteral("[]"), beforeOptions, &msg);
        ImageHandle* a = img ? new ImageHandle(img, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, 2400) : nullptr;
        ImageHandle* b = beforeImg ? new ImageHandle(beforeImg, AS_PREVIEW_COLOR, AS_STRETCH_AUTOMATIC, 2400) : nullptr;
        for (ImageHandle* h : {a, b})
            if (h) h->moveToThread(qApp->thread());
        const QVariantList ah = histogramOf(img), bh = histogramOf(beforeImg);
        QVariantMap inputs;
        QHash<QString, QString> inputKeys;
        for (const CurveInput& c : curveInputs) {
            QString ignored;
            const CoreImage in = renderFrom(base, c.steps, inputText, &ignored);
            if (!in) continue;
            inputs.insert(c.step, histogramOf(in));
            inputKeys.insert(c.step, c.key);
        }
        onMain([self, inputs, inputKeys, gen, a, b, ah, bh, msg, beforeKey, framing]() {
            if (!self || self->previewGeneration_ != gen) {
                delete a;
                delete b;
                return;
            }
            self->previewBusy_ = false;
            self->previewMessage_ = msg;
            for (auto it = inputs.constBegin(); it != inputs.constEnd(); ++it) {
                self->inputHistograms_.insert(it.key(), it.value());
                self->inputKeys_.insert(it.key(), inputKeys.value(it.key()));
            }
            if (!inputs.isEmpty()) emit self->inputHistogramsChanged();
            if (a) {
                a->setParent(self);
                QQmlEngine::setObjectOwnership(a, QQmlEngine::CppOwnership);
                if (self->after_) self->after_->deleteLater();
                self->after_ = a;
                self->afterHistogram_ = ah;
            }
            if (b) {
                b->setParent(self);
                QQmlEngine::setObjectOwnership(b, QQmlEngine::CppOwnership);
                if (self->before_) self->before_->deleteLater();
                self->before_ = b;
                self->beforeHistogram_ = bh;
                self->beforeKey_ = beforeKey;
            } else if (framing && self->before_) {
                self->before_->deleteLater();
                self->before_ = nullptr;
                self->beforeKey_.clear();
            }
            emit self->previewBusyChanged();
            emit self->previewChanged();
        });
    });
}

// ---------------------------------------------------------------- the video

QVariantMap TimelapseModel::video() const {
    const QSize v = videoSize();
    const TLTiming t(project_.output, frames_);
    const double interval = TLTiming::interval(project_.output, frames_, t.photos);
    const double real = double(t.photos.size()) * interval;
    const TLOutput& o = project_.output;
    QString warning;
    if (o.format == QLatin1String("h264") && (v.width() > 4096 || v.height() > 4096))
        warning = L("H.264 は 4096 ピクセルまでです。HEVC か ProRes を選んでください");
    else if (o.format.startsWith(QLatin1String("hevc")) && (v.width() > 8192 || v.height() > 4320))
        warning = L("HEVC は 8192 × 4320 までです");
    const bool isVideo = TLVideo::format(o.format).video;
    return QVariantMap{{"width", v.width()},
                       {"height", v.height()},
                       {"frames", t.videoFrames},
                       {"seconds", t.seconds()},
                       {"fps", t.fps},
                       {"photos", int(t.photos.size())},
                       {"interval", interval},
                       {"realMinutes", real / 60},
                       {"speed", t.seconds() > 0 ? real / t.seconds() : 0.0},
                       {"perPhoto", t.photos.isEmpty() ? 0.0 : t.seconds() / t.photos.size()},
                       {"warning", warning},
                       {"isVideo", isVideo},
                       {"unavailable", ::formatUnavailable(o.format)},
                       {"bitrate", double(TLVideo::bitrate(o, v.width(), v.height(), t.fps,
                                                           o.format == QLatin1String("h264") ? 1.0 : 0.6)) / 1e6},
                       {"quick", quickDevelopment(plan())}};
}

QVariantList TimelapseModel::formats() const {
    QVariantList out;
    for (const auto& f : TLVideo::formats()) {
#ifdef Q_OS_ANDROID
        if (!::formatUnavailable(f.id).isEmpty()) continue;  // (ProRes: not on phones; 10 bit: where the chip has it)
#endif
        out << QVariantMap{{"id", f.id}, {"label", f.label}, {"ext", f.ext}, {"video", f.video}};
    }
    return out;
}

QVariantList TimelapseModel::resolutions() const {
    QVariantList out;
    for (const auto& c : TLVideo::resolutions()) out << QVariantMap{{"id", c.id}, {"label", c.label}};
    return out;
}

QVariantList TimelapseModel::aspects() const {
    QVariantList out;
    for (const auto& c : TLVideo::aspects()) out << QVariantMap{{"id", c.id}, {"label", c.label}};
    return out;
}

QVariantList TimelapseModel::frameRates() const {
    QVariantList out;
    for (const auto& c : TLVideo::frameRates()) out << QVariantMap{{"id", c.id}, {"label", c.label}};
    return out;
}

QString TimelapseModel::formatUnavailable(const QString& format) const { return ::formatUnavailable(format); }

QString TimelapseModel::exportName() const {
    const TLVideo::Format f = TLVideo::format(project_.output.format);
    const QString base = folderName().isEmpty() ? QStringLiteral("timelapse") : folderName();
    return f.video ? base + QLatin1Char('.') + f.ext : base;
}

// ---------------------------------------------------------------- the video preview

QVariantMap TimelapseModel::shownFrame() const {
    const TLTiming t(project_.output, frames_);
    if (t.videoFrames <= 0) return {};
    const auto s = t.source(std::min(position_, t.videoFrames - 1));
    return QVariantMap{{"a", s.a}, {"b", s.b}, {"t", s.t}, {"hasA", images_->has(s.a)}, {"hasB", s.b != s.a && images_->has(s.b)},
                       {"frames", t.videoFrames}, {"fps", t.fps}};
}

void TimelapseModel::setPosition(int p) {
    const TLTiming t(project_.output, frames_);
    p = std::clamp(p, 0, std::max(0, t.videoFrames - 1));
    if (p == position_) return;
    position_ = p;
    emit positionChanged();
}

void TimelapseModel::setLoop(bool on) {
    if (on == loop_) return;
    loop_ = on;
    emit positionChanged();
}

void TimelapseModel::setMaxSide(int s) {
    if (s == maxSide_) return;
    maxSide_ = s;
    QSettings().setValue(QStringLiteral("timelapse/previewSide"), s);
    emit playerChanged();
}

void TimelapseModel::togglePlay() {
    if (timer_->isActive()) {
        timer_->stop();
    } else {
        const TLTiming t(project_.output, frames_);
        if (t.videoFrames <= 0 || images_->count() == 0) return;
        if (position_ >= t.videoFrames - 1) position_ = 0;
        timer_->start(int(1000 / std::max(1.0, t.fps)));
    }
    emit positionChanged();
}

void TimelapseModel::step(int delta) {
    timer_->stop();
    setPosition(position_ + delta);
    emit positionChanged();
}

void TimelapseModel::tick() {
    const TLTiming t(project_.output, frames_);
    if (position_ + 1 >= t.videoFrames) {
        if (loop_) position_ = 0;
        else timer_->stop();
    } else {
        ++position_;
    }
    emit positionChanged();
}

QVariantList TimelapseModel::videoHistogram(int photo, bool before) const {
    auto it = videoHistograms_.constFind(photo);
    if (it == videoHistograms_.constEnd()) return {};
    return before ? it->second : it->first;
}

void TimelapseModel::buildVideoPreview() {
    if (frames_.isEmpty() || busy()) return;
    Plan base = plan();
    const TLTiming timing(project_.output, frames_);
    const QVector<int> photos = neededPhotos(base, timing);
    if (photos.isEmpty()) return;
    const QSize size = scaledEven(base.videoSize, maxSide_);
    timer_->stop();
    images_->clear();
    videoHistograms_.clear();
    position_ = 0;
    ++playerGeneration_;
    playerSignature_ = lookSignature();
    playerStale_ = false;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    previewCancel_ = cancel;
    setBusyFlags(&previewBuilding_, true);
    emit playerChanged();
    emit positionChanged();
    setStatus(L("動画プレビューを作成中…"));
    const double trim = project_.deflicker.trim / 100;
    const int limit = parallelJobs(frameMB(base, maxSide_));
    const qint64 started = QDateTime::currentMSecsSinceEpoch();
    QPointer<TimelapseModel> self(this);
    (void)QtConcurrent::run([=]() mutable {
        // 調整のちらつき防止: photos without the whole-photo measurements are measured first
        const auto fresh = Adaptive::prepare(base, photos, cancel, [self](int d, int n) {
            onMain([self, d, n]() {
                if (!self) return;
                self->setProgress(double(d) / n);
                self->setStatus(L("動画プレビュー：調整のちらつき防止の測定中… %@ / %@", d, n));
            });
        });
        if (!fresh.isEmpty())
            onMain([self, fresh]() {
                if (!self) return;
                for (auto it = fresh.constBegin(); it != fresh.constEnd(); ++it) self->project_.adaptive.insert(it.key(), it.value());
                self->playerSignature_ = self->lookSignature();  // (the preview is made with them: not old)
            });
        const double cw = base.crop.value("w", "1").toDouble(), ch = base.crop.value("h", "1").toDouble();
        const int need = std::max(400, int(std::lround(std::max(size.width(), size.height()) * 1.6 / std::max(0.05, std::min(cw, ch)))));
        struct Piece {
            CoreImage after;
            QByteArray afterJpeg, beforeJpeg;
            double luminance = 0;
            QVariantList afterHist, beforeHist;
        };
        ASTrails* trails = makeTrails(base.project.trails);
        CoreImage mask;
        QHash<QString, double> visual;
        std::function<Piece(int, QString*)> produce = [&](int k, QString* e) {
            Piece pc;
            const int i = photos[k];
            Source src;
            if (!loadSource(base.frames[i].path, src, e)) return pc;
            QJsonObject d = base.developDict();
            d.insert("linear", true);
            d.insert("maxDim", need);
            CoreImage developed = render(src, QStringLiteral("[]"), jsonText(d), e);
            if (!developed) return pc;
            pc.after = renderFrom(developed, base.project.stepsJson(i), base.options(i, size.width(), size.height()), e);
            CoreImage before = renderFrom(developed, QStringLiteral("[]"), base.options(i, size.width(), size.height(), false), e);
            if (!pc.after || !before) return pc;
            pc.luminance = as_tl_luminance(pc.after.get(), trim);
            if (!trails) {
                pc.afterJpeg = jpegOf(pc.after);
                pc.afterHist = histogramOf(pc.after);
            }
            pc.beforeJpeg = jpegOf(before);
            pc.beforeHist = histogramOf(before);
            return pc;
        };
        std::function<bool(int, Piece&, QString*)> consume = [&](int k, Piece& pc, QString*) {
            const int i = photos[k];
            if (trails) {
                if (!mask) mask = trailsMask(base.project.trails, pc.after);
                CoreImage with = wrapImage(as_tl_trails_add(trails, pc.after.get(), mask.get()));
                if (!with) with = pc.after;
                pc.afterJpeg = jpegOf(with);
                pc.afterHist = histogramOf(with);
            }
            if (pc.luminance > 0)
                visual.insert(base.frames[i].name, std::log2(pc.luminance) - base.offset(i) - base.brightness.exposure.value(i));
            const double done = double(k + 1) / photos.size();
            const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - started;
            const QByteArray a = pc.afterJpeg, b = pc.beforeJpeg;
            const QVariantList ah = pc.afterHist, bh = pc.beforeHist;
            const int total = int(photos.size());
            onMain([self, i, a, b, ah, bh, done, k, total, elapsed]() {
                if (!self) return;
                self->images_->put(i, a, b);
                self->videoHistograms_.insert(i, qMakePair(ah, bh));
                self->setProgress(done);
                const double left = done > 0.03 ? elapsed / 1000.0 / done * (1 - done) : 0;
                self->setStatus(L("動画プレビューを作成中… %@ / %@", k + 1, total) +
                                (left > 1 ? QString::asprintf(L("（残り約 %d 分 %02d 秒）").toUtf8().constData(), int(left) / 60, int(left) % 60)
                                          : QString()));
                emit self->playerChanged();
                emit self->positionChanged();
            });
            return true;
        };
        QString error;
        const bool ok = orderedParallel<Piece>(int(photos.size()), limit, cancel, produce, consume, &error);
        if (trails) as_tl_trails_free(trails);
        const QString message = ok ? QString() : (cancel->load() ? L("動画プレビューの作成を中止しました") : L("動画プレビューを作れません: ") + error);
        const int total = int(photos.size());
        onMain([self, visual, message, total, size, started]() {
            if (!self) return;
            self->setBusyFlags(&self->previewBuilding_, false);
            self->setProgress(0);
            if (!visual.isEmpty()) {
                for (auto it = visual.constBegin(); it != visual.constEnd(); ++it) self->project_.visual.insert(it.key(), it.value());
                self->changed(Brightness);
                self->playerStale_ = false;
            }
            self->setStatus(!message.isEmpty() ? message
                                               : QString::asprintf(L("動画プレビューを作りました（%d 枚、%d×%d、%.0f 秒）").toUtf8().constData(),
                                                                   total, size.width(), size.height(),
                                                                   (QDateTime::currentMSecsSinceEpoch() - started) / 1000.0));
            emit self->playerChanged();
            if (message.isEmpty()) self->togglePlay();
        });
    });
}

void TimelapseModel::cancelVideoPreview() {
    if (previewCancel_) previewCancel_->store(true);
    as_cancel_waiting_frames();
}

// ---------------------------------------------------------------- export

// the reports of the exports, one after the other (the one before: timelapse.1.log, about 1 MB each), to be
// looked at or pasted later
QString TimelapseModel::logPath() const {
    // (Windows: %LOCALAPPDATA%/AstroStudio/AstroStudio/logs, Linux: ~/.local/share/AstroStudio/AstroStudio/logs)
    return QDir::toNativeSeparators(
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("logs/timelapse.log")));
}

void TimelapseModel::writeLog(const QString& text) const {
    const QString path = logPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    if (QFileInfo(path).size() > (1 << 20)) {
        const QString older = QDir(QFileInfo(path).absolutePath()).filePath(QStringLiteral("timelapse.1.log"));
        QFile::remove(older);
        QFile::rename(path, older);
    }
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::Text)) f.write((text + QStringLiteral("\n\n")).toUtf8());
}

void TimelapseModel::copyReport() const {
    if (!lastExportReport_.isEmpty()) QGuiApplication::clipboard()->setText(lastExportLog_.isEmpty() ? lastExportReport_ : lastExportLog_);
}

void TimelapseModel::openLogFolder() const {
    const QString dir = QFileInfo(logPath()).absolutePath();
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

void TimelapseModel::exportTo(const QUrl& url) {
    if (frames_.isEmpty() || busy()) return;
    const FileAccess::Output target = FileAccess::output(url, exportName());  // (Android: written, then copied to the document)
    const QString path = target.path;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    cancel_ = cancel;
    setBusyFlags(&rendering_, true);
    setProgress(0);
    setStatus(L("書き出し中…"));
    Plan base = plan();
    QPointer<TimelapseModel> self(this);
    (void)QtConcurrent::run([=]() mutable {
        const TLTiming timing(base.project.output, base.frames);
        QString setup;  // (for the log: the computer and what was exported)
        auto finishWith = [self, &setup](const QString& status, const QString& report, const QHash<QString, TLAdaptive>& fresh) {
            onMain([self, status, report, fresh, setup]() {
                if (!self) return;
                for (auto it = fresh.constBegin(); it != fresh.constEnd(); ++it) self->project_.adaptive.insert(it.key(), it.value());
                self->setBusyFlags(&self->rendering_, false);
                self->setProgress(0);
                const Catalog& cat = Catalog::instance();
                const QString head = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")) +
                                     QStringLiteral("  ") + cat.version() +
#ifdef QT_DEBUG
                                     L("  デバッグ版のビルド（とても遅くなります）") +
#endif
                                     QStringLiteral("  ") + QSysInfo::prettyProductName() +
                                     QStringLiteral("  ") + L("CPU %@ スレッド  メモリ %@ GB", QThread::idealThreadCount(), (cat.physicalMemoryMB() + 512) / 1024) +
                                     QStringLiteral("\nGPU: ") + (cat.gpuEnabled() ? cat.gpuStatus() : L("オフ")) + QStringLiteral("\n") + setup;
                self->writeLog(head + QStringLiteral("\n") + status + (report.isEmpty() ? QString() : QStringLiteral("\n") + report));
                if (!report.isEmpty()) {
                    self->lastExportReport_ = report;
                    self->lastExportLog_ = head + QStringLiteral("\n") + report;
                }
                self->setStatus(status);
                if (!fresh.isEmpty()) self->changed(Recipe);
                Catalog::instance().refreshGpu();  // a problem the GPU had shows in its status
            });
        };
        if (timing.videoFrames <= 0) return finishWith(L("書き出せません: ") + L("書き出すフレームがありません"), {}, {});
        const QVector<int> photos = neededPhotos(base, timing);
        const qint64 m0 = QDateTime::currentMSecsSinceEpoch();
        const auto fresh = Adaptive::prepare(base, photos, cancel, [self](int d, int n) {
            onMain([self, d, n]() {
                if (self) self->setStatus(L("調整のちらつき防止の測定中… %@ / %@（書き出しの前に、小さく現像して測ります）", d, n));
            });
        });
        const double adaptiveSeconds = fresh.isEmpty() ? 0 : (QDateTime::currentMSecsSinceEpoch() - m0) / 1000.0;
        if (cancel->load()) return finishWith(L("書き出しを中止しました"), {}, fresh);
        QString error;
        std::unique_ptr<FrameWriter> writer = makeFrameWriter(path, base.project.output, base.videoSize, &error);
        if (!writer) return finishWith(L("書き出せません: ") + error, {}, fresh);
        ASTrails* trails = makeTrails(base.project.trails);
        CoreImage mask;
        std::map<int, CoreImage> ready;
        int v = 0;
        const int total = timing.videoFrames;
        const int threads = parallelJobs(frameMB(base));
        {
            QStringList ids;
            const QJsonArray steps = QJsonDocument::fromJson(base.project.stepsJson(photos.isEmpty() ? 0 : photos[0]).toUtf8()).array();
            for (const QJsonValue& st : steps) ids << st.toObject().value(QStringLiteral("id")).toString();
            const TLFrame& f0 = base.frames[photos.isEmpty() ? 0 : photos[0]];
            setup = L("写真 %@ 枚（%@）→ %@ %@×%@・%@ フレーム、%@ 枚同時（1 枚 %@ MB の見積もり）", int(photos.size()),
                      f0.width > 0 ? QStringLiteral("%1×%2").arg(f0.width).arg(f0.height) : QStringLiteral("—"), QFileInfo(path).fileName(),
                      base.videoSize.width(), base.videoSize.height(), timing.videoFrames, threads, int(frameMB(base))) +
                    L("\n調整：") + (ids.isEmpty() ? L("なし") : ids.join(QStringLiteral(", ")));
        }
        Times times;
        int memoryFailures0 = 0, memoryRetried0 = 0;  // (frames out of memory during this export: the report)
        as_tl_memory_state(&memoryFailures0, &memoryRetried0, nullptr);
        as_tl_memory_watch(1, nullptr, nullptr, nullptr);  // the memory during this export (the report)
        double appFirst = 0;
        {
            double a = 0, b = 0;
            as_tl_memory_watch(0, &a, &b, &appFirst);
        }
        const qint64 started = QDateTime::currentMSecsSinceEpoch();
        struct Rendered {
            CoreImage image;
            Times times;
        };
        std::function<Rendered(int, QString*)> produce = [&](int k, QString* e) {
            Rendered r;
            Source src;
            if (!loadSource(base.frames[photos[k]].path, src, e)) return r;
            r.image = render(src, base.project.stepsJson(photos[k]),
                             base.options(photos[k], base.videoSize.width(), base.videoSize.height()), e);
            r.times = Times::last();
            return r;
        };
        std::function<bool(int, Rendered&, QString*)> consume = [&](int k, Rendered& r, QString* e) {
            times.add(r.times);
            CoreImage out = r.image;
            if (trails) {
                if (!mask) mask = trailsMask(base.project.trails, r.image);
                CoreImage with = wrapImage(as_tl_trails_add(trails, r.image.get(), mask.get()));
                if (with) out = with;
            }
            ready[photos[k]] = out;
            while (v < total) {
                if (cancel->load()) return false;
                const auto s = timing.source(v);
                if (!ready.count(s.a) || !ready.count(s.b)) break;
                CoreImage frame = ready[s.a];
                if (s.b != s.a) {
                    CoreImage mixed = wrapImage(as_image_mix(ready[s.a].get(), ready[s.b].get(), s.t));
                    if (mixed) frame = mixed;
                }
                const qint64 w0 = QDateTime::currentMSecsSinceEpoch();
                if (!writer->append(frame, v, e)) return false;
                times.write += (QDateTime::currentMSecsSinceEpoch() - w0) / 1000.0;
                ++v;
                for (auto it = ready.begin(); it != ready.end();) it = it->first < s.a ? ready.erase(it) : std::next(it);
                const double done = double(v) / total;
                const double elapsed = (QDateTime::currentMSecsSinceEpoch() - started) / 1000.0;
                const double left = done > 0.02 ? elapsed / done * (1 - done) : 0;
                const QString text =
                    QString::asprintf(L("書き出し中… %d / %d フレーム（%d 枚同時、%.2f フレーム/秒）").toUtf8().constData(), v, total,
                                      threads, v / std::max(0.001, elapsed)) +
                    (left > 1 ? QString::asprintf(L("　残り約 %d 分 %02d 秒").toUtf8().constData(), int(left) / 60, int(left) % 60) : QString());
                onMain([self, done, text]() {
                    if (!self) return;
                    self->setProgress(done);
                    self->setStatus(text);
                });
            }
            return true;
        };
        const bool ok = orderedParallel<Rendered>(int(photos.size()), threads, cancel, produce, consume, &error);
        if (trails) as_tl_trails_free(trails);
        const double seconds = (QDateTime::currentMSecsSinceEpoch() - started) / 1000.0;
        if (!ok || v != total) {
            writer->cancel();
            if (cancel->load()) return finishWith(L("書き出しを中止しました"), {}, fresh);
            if (error.isEmpty()) error = L("書き出せなかったフレームがあります（%@ / %@）", v, total);
            return finishWith(L("書き出せません: ") + error, {}, fresh);
        }
        if (!writer->finish(&error)) return finishWith(L("書き出せません: ") + error, {}, fresh);
        writer.reset();
        if (!FileAccess::finish(target, &error)) return finishWith(L("書き出せません: ") + error, {}, fresh);
        int smoothed = 0;
        for (int i : photos) smoothed += i < base.measures.size() && base.measures[i] ? 1 : 0;
        QString report = QString::asprintf(L("%@：%d 枚を %.0f 秒（%.2f 枚/秒、%d 枚同時、%@）\n").replace(QStringLiteral("%@"), QStringLiteral("%s"))
                                               .toUtf8().constData(),
                                           QFileInfo(path).fileName().toUtf8().constData(), times.frames, seconds,
                                           times.frames / std::max(0.001, seconds), threads,
                                           (times.gpuFrames > 0 ? L("GPU 使用") : L("CPU のみ")).toUtf8().constData()) +
                         times.summary();
        {
            int failures = 0, retried = 0, atATime = 0;
            as_tl_memory_state(&failures, &retried, &atATime);
            double freeFirst = 0, freeLowest = 0, appMost = 0;
            as_tl_memory_watch(0, &freeFirst, &freeLowest, &appMost);
            if (freeFirst > 0 || appMost > 0)
                report += L("\nメモリ：空き %@ GB（始め）・%@ GB（いちばん少ない時）、このアプリ %@ GB（始め）・%@ GB（いちばん多い時）",
                            QString::number(freeFirst / 1024, 'f', 1), QString::number(freeLowest / 1024, 'f', 1),
                            QString::number(appFirst / 1024, 'f', 1), QString::number(appMost / 1024, 'f', 1));
            if (failures > memoryFailures0)
                report += L("\nメモリが足りなくなった写真：%@ 枚（ほかの写真が終わるのを待って 1 枚ずつやり直しました。これからは同時に %@ 枚まで。アプリを起動し直すと元に戻ります）",
                            failures - memoryFailures0, atATime);
        }
        if (smoothed > 0)
            report += QString::asprintf(L("\n調整のちらつき防止：%d 枚の写真で、フレームごとに測る調整の測定値を前後 %d 枚でなめらかに%@")
                                            .replace(QStringLiteral("%@"), QStringLiteral("%s")).toUtf8().constData(),
                                        smoothed, base.project.deflicker.smoothWindow,
                                        fresh.isEmpty() ? ""
                                                        : QString::asprintf(L("（書き出しの前に %d 枚を測定、%.0f 秒）").toUtf8().constData(),
                                                                            int(fresh.size()), adaptiveSeconds).toUtf8().constData());
        const QString where = !target.foreign && FileAccess::instance().mobile() ? L("（アプリのフォルダ）") : QString();
        finishWith(L("書き出しました: ") + QFileInfo(path).fileName() + where + QString::asprintf(L("（%.0f 秒）").toUtf8().constData(), seconds),
                   report, fresh);
    });
}
