#include "FileAccess.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJSEngine>
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QtConcurrent/QtConcurrent>

#include "CoreBridge.h"
#include "I18n.h"

namespace {

// Tests on the desktop: ASTRO_FILES_TEST=android / ios behaves like that phone; URLs "astrotest:///path" are
// documents of another app (the file at that path)
enum class Test { None, Android, Ios };

Test testMode() {
    static const Test t = [] {
        const QByteArray v = qgetenv("ASTRO_FILES_TEST").toLower();
        return v == "android" ? Test::Android : v == "ios" ? Test::Ios : Test::None;
    }();
    return t;
}

const QString kTestScheme = QStringLiteral("astrotest");

bool isAndroid() {
#if defined(Q_OS_ANDROID)
    return true;
#else
    return testMode() == Test::Android;
#endif
}

// (iPhone / iPad are the SwiftUI app of the Mac now; the test mode stays for a picker without a save dialog)
bool isIos() { return testMode() == Test::Ios; }

// a file name for the app's storage (no folders, no characters the file systems refuse)
QString safeName(QString name, const QString& fallback) {
    for (QChar& c : name)
        if (c == QLatin1Char('/') || c == QLatin1Char('\\') || c == QLatin1Char(':') || c == QLatin1Char('*') ||
            c == QLatin1Char('?') || c == QLatin1Char('"') || c == QLatin1Char('<') || c == QLatin1Char('>') ||
            c == QLatin1Char('|') || c.unicode() < 32)
            c = QLatin1Char('_');
    name = name.trimmed();
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")) name = fallback;
    return name.isEmpty() ? QStringLiteral("file") : name;
}

QString cacheFolder() { return QStandardPaths::writableLocation(QStandardPaths::CacheLocation); }

QString outFolder() { return cacheFolder() + QStringLiteral("/saving"); }

QString sizeText(qint64 bytes) {
    return bytes >= (qint64(1) << 30) ? QString::number(double(bytes) / double(qint64(1) << 30), 'f', 1) + QStringLiteral(" GB")
                                      : QString::number((bytes + (1 << 20) - 1) >> 20) + QStringLiteral(" MB");
}

// copies `in` (open) into `out` (open); false with the error of the side that failed
// who follows a copy of this thread: done bytes of size (-1: not begun, the file is being opened); false: stop
thread_local std::function<bool(qint64 done, qint64 size)> copyProgress;

struct CopyProgress {
    explicit CopyProgress(std::function<bool(qint64, qint64)> f) { copyProgress = std::move(f); }
    ~CopyProgress() { copyProgress = nullptr; }
};

bool copyData(QFile& in, QFile& out, QString* error) {
    const qint64 size = in.size();
    qint64 done = 0;
    QByteArray buf(4 << 20, Qt::Uninitialized);
    for (;;) {
        const qint64 n = in.read(buf.data(), buf.size());
        if (n < 0) {
            if (error) *error = in.errorString();
            return false;
        }
        if (n == 0) return true;
        if (copyProgress && !copyProgress(done += n, size)) {
            if (error) *error = L("中止しました");
            return false;
        }
        if (out.write(buf.constData(), n) != n) {
            if (error) *error = out.errorString();
            return false;
        }
    }
}

}  // namespace

FileAccess& FileAccess::instance() {
    static FileAccess* a = new FileAccess;  // (lives until the process ends: QML and worker threads use it)
    return *a;
}

bool FileAccess::mobile() const { return isAndroid() || isIos(); }

bool FileAccess::saveDialogs() const { return !isIos(); }

bool FileAccess::folders() const { return !isIos(); }

QString FileAccess::busyText() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return busyText_;
}

QString FileAccess::busyFile() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return busyFile_;
}

QString FileAccess::busyAmount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return busyAmount_;
}

double FileAccess::busyFraction() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return busyFraction_;
}

std::shared_ptr<FileAccess::Import> FileAccess::beginImport() {
    auto job = std::make_shared<Import>();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        import_ = job;
    }
    setBusy(job, L("ファイルを取り込み中…"));
    return job;
}

void FileAccess::setBusy(const std::shared_ptr<Import>& job, const QString& text, const QString& file, qint64 done,
                         qint64 size) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (job != import_) return;
        busyText_ = text;
        busyFile_ = file;
        busyFraction_ = done >= 0 && size > 0 ? std::min(1.0, double(done) / double(size)) : -1;
        busyAmount_ = done < 0 ? QString() : size > 0 ? sizeText(done) + QStringLiteral(" / ") + sizeText(size) : sizeText(done);
    }
    QMetaObject::invokeMethod(this, [this] { emit busyTextChanged(); }, Qt::QueuedConnection);
}

void FileAccess::endImport(const std::shared_ptr<Import>& job) {
    setBusy(job, QString());
    std::lock_guard<std::mutex> lock(mutex_);
    if (job == import_) import_.reset();
}

void FileAccess::cancelImport() {
    std::shared_ptr<Import> job;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job = import_;
    }
    if (!job) return;
    job->cancelled = true;
    endImport(job);  // (a cloud that is still downloading is not waited for)
}

void FileAccess::report(const QString& text) {
    FileAccess& a = instance();
    QMetaObject::invokeMethod(&a, [&a, text] { emit a.message(text); }, Qt::QueuedConnection);
}

// ---------------------------------------------------------------- names

bool FileAccess::isForeign(const QUrl& url) {
    if (url.isEmpty() || url.isLocalFile()) return false;
    const QString s = url.scheme();
    return s == QLatin1String("content") || (testMode() != Test::None && s == kTestScheme);
}

bool FileAccess::isForeign(const QString& s) {
    return s.startsWith(QLatin1String("content:")) || (testMode() != Test::None && s.startsWith(kTestScheme + QLatin1Char(':')));
}

QString FileAccess::fileNameOf(const QUrl& url) {
    if (url.isLocalFile()) return url.toLocalFile();
    if (testMode() != Test::None && url.scheme() == kTestScheme) return url.path();
    if (url.scheme() == QLatin1String("content")) return url.toString(QUrl::FullyEncoded);  // (Qt for Android opens these)
    return url.toString();
}

QString FileAccess::displayName(const QUrl& url) {
    if (!isForeign(url)) return QFileInfo(fileNameOf(url)).fileName();
    QString name = QFileInfo(fileNameOf(url)).fileName();  // Android: the name the document's app gives
    if (name.isEmpty() || name.startsWith(QLatin1String("content:"))) {
        name = url.fileName();
        const int colon = name.lastIndexOf(QLatin1Char(':'));
        if (colon >= 0) name = name.mid(colon + 1);
    }
    return name;
}

QString FileAccess::importFolder() { return cacheFolder() + QStringLiteral("/imported"); }

QString FileAccess::documentsFolder() {
    const QByteArray env = qgetenv("ASTRO_FILES_DOCS");  // (tests)
    if (!env.isEmpty()) return QString::fromLocal8Bit(env);
#if defined(Q_OS_ANDROID)
    // the app's folder of the shared storage (Android/data/<package>/files: no permission needed, seen by a
    // computer connected with USB); Qt's Documents is the public folder on Android 9 and 10
    for (const QString& p : QStandardPaths::standardLocations(QStandardPaths::AppDataLocation))
        if (p.contains(QLatin1String("/Android/data/"))) return p + QStringLiteral("/Documents");
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/Documents");
#else
    return QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
#endif
}

QString FileAccess::appFolderTitle() const {
    if (isIos()) return L("アプリのフォルダ（「ファイル」App の「このiPhone内」/「このiPad内」→ AstroStudio）");
    return L("アプリのフォルダ（パソコンに USB でつなぐと Android/data/io.github.fukute.astrostudio/files/Documents）");
}

// ---------------------------------------------------------------- reading

QString FileAccess::readable(const QString& s, QString* error, const QString& area) {
    return isForeign(s) ? readable(QUrl(s), error, area) : s;
}

void FileAccess::cleanArea(const QString& area, const QStringList& keep) {
    if (area.isEmpty()) return;
    QSet<QString> used;
    for (const QString& k : keep) used.insert(QFileInfo(k).absoluteDir().dirName());
    for (const QFileInfo& d : QDir(cacheFolder() + QLatin1Char('/') + area).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (!used.contains(d.fileName())) QDir(d.absoluteFilePath()).removeRecursively();
}

qint64 FileAccess::freeSpace() {
    QDir().mkpath(cacheFolder());
    return QStorageInfo(cacheFolder()).bytesAvailable();
}

bool FileAccess::isFolder(const QString& s) { return QFileInfo(isForeign(s) ? fileNameOf(QUrl(s)) : s).isDir(); }

QVector<FileAccess::Listed> FileAccess::listFolder(const QString& folder) {
    QVector<Listed> out;
    const QUrl url(folder);
    const bool foreign = isForeign(folder);
    for (const QFileInfo& f : QDir(foreign ? fileNameOf(url) : folder).entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name)) {
        QString path = f.absoluteFilePath();  // (Android: the document's URL)
        if (foreign && url.scheme() == kTestScheme) {
            QUrl u = QUrl::fromLocalFile(path);
            u.setScheme(kTestScheme);
            path = u.toString(QUrl::FullyEncoded);
        }
        out.push_back({path, f.fileName(), f.size(), f.lastModified()});
    }
    return out;
}

QString FileAccess::readable(const QUrl& url, QString* error, const QString& area) {
    if (!isForeign(url)) return url.isLocalFile() ? url.toLocalFile() : url.toString();
    QFile in(fileNameOf(url));
    const QString name = displayName(url);
    if (!in.open(QIODevice::ReadOnly)) {
        if (error) *error = L("読み込めません: %@", name);
        return QString();
    }
    const QFileInfo info(in.fileName());
    const qint64 size = in.size();
    // the same document again (same URL, size and time): the copy of before
    QCryptographicHash hash(QCryptographicHash::Sha1);
    hash.addData(url.toString(QUrl::FullyEncoded).toUtf8());
    hash.addData(QByteArray::number(size));
    hash.addData(QByteArray::number(info.lastModified().toMSecsSinceEpoch()));
    const QString dir = (area.isEmpty() ? importFolder() : cacheFolder() + QLatin1Char('/') + area) + QLatin1Char('/') + QString::fromLatin1(hash.result().toHex().left(16));
    const QString dest = dir + QLatin1Char('/') + safeName(name, QStringLiteral("image"));
    if (size > 0 && QFileInfo(dest).size() == size) return dest;
    if (!QDir().mkpath(dir)) {
        if (error) *error = L("アプリのフォルダに書き込めません");
        return QString();
    }
    const qint64 free = QStorageInfo(dir).bytesAvailable();
    if (free >= 0 && size > 0 && free < size + (qint64(64) << 20)) {
        if (error) *error = L("空き容量が足りません（%@ 必要です）", sizeText(size));
        return QString();
    }
    const QString part = dest + QStringLiteral(".part");
    QFile out(part);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = out.errorString();
        return QString();
    }
    QString e;
    const bool ok = copyData(in, out, &e);
    out.close();
    if (!ok || (size > 0 && QFileInfo(part).size() != size)) {
        QFile::remove(part);
        if (error) *error = e.isEmpty() ? L("読み込めません: %@", name) : e;
        return QString();
    }
    QFile::remove(dest);
    if (!QFile::rename(part, dest)) {
        QFile::remove(part);
        if (error) *error = L("アプリのフォルダに書き込めません");
        return QString();
    }
    return dest;
}

QStringList FileAccess::expand(const QVariantList& urls, const QStringList& exts) {
    QStringList out;
    for (const QVariant& v : urls) {
        const QUrl url = v.canConvert<QUrl>() ? v.toUrl() : QUrl(v.toString());
        if (isForeign(url)) {
            if (QFileInfo(fileNameOf(url)).isDir()) {  // Android: a folder chosen in the picker (its files, by name)
                for (const Listed& f : listFolder(url.toString(QUrl::FullyEncoded)))
                    if (exts.contains(QFileInfo(f.name).suffix().toLower())) out << f.path;
            } else if (exts.contains(QFileInfo(displayName(url)).suffix().toLower())) {
                out << url.toString(QUrl::FullyEncoded);
            }
            continue;
        }
        const QString path = url.isLocalFile() ? url.toLocalFile() : v.toString();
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

void FileAccess::importImages(const QVariantList& urls, QObject* context, std::function<void(const QStringList&)> done) {
    importFiles(urls, Catalog::instance().supportedExtensions(), context, std::move(done));
}

bool FileAccess::anyForeign(const QVariantList& urls) {
    for (const QVariant& v : urls)
        if (isForeign(v.canConvert<QUrl>() ? v.toUrl() : QUrl(v.toString()))) return true;
    return false;
}

void FileAccess::importFiles(const QVariantList& urls, const QStringList& exts, QObject* context,
                             std::function<void(const QStringList&)> done) {
    if (!anyForeign(urls)) {
        done(expand(urls, exts));
        return;
    }
    const std::shared_ptr<Import> job = beginImport();
    QPointer<QObject> ctx(context);
    (void)QtConcurrent::run([this, urls, exts, ctx, done, job]() {
        const QStringList sources = expand(urls, exts);
        QStringList paths, failed;
        for (int i = 0; i < sources.size(); ++i) {
            if (job->cancelled) return;
            const QString text = sources.size() > 1 ? L("ファイルを取り込み中… %@ / %@", i + 1, sources.size())
                                                    : L("ファイルを取り込み中…");
            const QString name = displayName(QUrl(sources[i]));
            setBusy(job, text, name);
            const CopyProgress follow([&](qint64 d, qint64 size) {
                setBusy(job, text, name, d, size);
                return !job->cancelled;
            });
            QString error;
            const QString p = readable(sources[i], &error);
            if (p.isEmpty()) failed << error;
            else paths << QDir::toNativeSeparators(p);
        }
        if (job->cancelled) return;
        endImport(job);
        const bool none = sources.isEmpty();
        QMetaObject::invokeMethod(this, [this, ctx, done, paths, failed, none]() {
            if (none) emit message(L("対応している形式の画像ファイルがありません"));
            else if (!failed.isEmpty()) emit message(failed.join(QLatin1Char('\n')));
            if (ctx && !paths.isEmpty()) done(paths);
        }, Qt::QueuedConnection);
    });
}

void FileAccess::importFile(const QUrl& url, const QJSValue& done) {
    QJSValue f = done;
    if (!isForeign(url)) {
        if (f.isCallable()) f.call({QJSValue(url.isLocalFile() ? QDir::toNativeSeparators(url.toLocalFile()) : url.toString())});
        return;
    }
    // (a QJSValue stays on the QML thread: the worker gets a number)
    static int next = 0;
    static QHash<int, QJSValue> waiting;
    const int id = ++next;
    waiting.insert(id, f);
    const std::shared_ptr<Import> job = beginImport();
    (void)QtConcurrent::run([this, url, id, job]() {
        QString error;
        const QString name = displayName(url), text = L("ファイルを取り込み中…");
        setBusy(job, text, name);
        const CopyProgress follow([&](qint64 d, qint64 size) {
            setBusy(job, text, name, d, size);
            return !job->cancelled;
        });
        const QString p = readable(url, &error);
        const bool cancelled = job->cancelled;
        endImport(job);
        QMetaObject::invokeMethod(this, [this, p, error, id, cancelled]() {
            QJSValue cb = waiting.take(id);
            if (cancelled) return;
            if (p.isEmpty()) {
                emit message(error);
                return;
            }
            if (cb.isCallable()) cb.call({QJSValue(QDir::toNativeSeparators(p))});
        }, Qt::QueuedConnection);
    });
}

void FileAccess::importImageFiles(const QVariantList& urls, const QJSValue& done) {
    // (the QJSValue stays on the QML thread: importImages calls back on it)
    auto cb = std::make_shared<QJSValue>(done);
    importImages(urls, this, [this, cb](const QStringList& paths) {
        QJSEngine* engine = qjsEngine(this);  // (the engine QML called this with)
        if (!cb->isCallable() || !engine) return;
        QJSValue list = engine->newArray(uint(paths.size()));
        for (int i = 0; i < paths.size(); ++i) list.setProperty(quint32(i), paths[i]);
        cb->call({list});
    });
}

void FileAccess::cleanImports(const QStringList& keepTexts) {
    QDir(outFolder()).removeRecursively();  // (unfinished saves)
    cleanArea(QStringLiteral("timelapse"));
    cleanArea(QStringLiteral("live"));
    const QDir root(importFolder());
    for (const QFileInfo& d : root.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        bool used = false;
        for (const QString& t : keepTexts)
            if (t.contains(d.fileName())) {
                used = true;
                break;
            }
        if (!used) QDir(d.absoluteFilePath()).removeRecursively();
    }
}

// ---------------------------------------------------------------- saving

FileAccess::Output FileAccess::output(const QUrl& target, const QString& fallbackName) {
    Output o;
    o.target = target;
    if (!isForeign(target)) {
        o.path = target.isLocalFile() ? target.toLocalFile() : target.toString();
        return o;
    }
    o.foreign = true;
    const QString dir = outFolder() + QLatin1Char('/') + QString::number(QDateTime::currentMSecsSinceEpoch());
    QDir().mkpath(dir);
    o.path = dir + QLatin1Char('/') + safeName(displayName(target), safeName(fallbackName, QStringLiteral("image")));
    return o;
}

bool FileAccess::finish(const Output& out, QString* error) {
    if (out.foreign) {
        QFile in(out.path);
        QFile dest(fileNameOf(out.target));
        bool ok = in.open(QIODevice::ReadOnly);
        QString e;
        if (!ok) e = in.errorString();
        else if (!(ok = dest.open(QIODevice::WriteOnly | QIODevice::Truncate))) e = dest.errorString();
        else ok = copyData(in, dest, &e);
        if (ok) dest.resize(in.size());  // (some apps' documents keep their old end when written over)
        in.close();
        dest.close();
        QDir(QFileInfo(out.path).absolutePath()).removeRecursively();
        if (!ok && error) *error = L("保存先に書き込めません: %@", e);
        return ok;
    }
    bool offer = false;
    {
        std::lock_guard<std::mutex> lock(instance().mutex_);
        offer = instance().offers_.remove(QFileInfo(out.path).absoluteFilePath());
    }
    if (offer) instance().offerExport(out.path);
    return true;
}

QUrl FileAccess::newOutput(const QString& name) {
    const QString dir = documentsFolder();
    QDir().mkpath(dir);
    const QFileInfo fi(safeName(name, QStringLiteral("image")));
    QString path = dir + QLatin1Char('/') + fi.fileName();
    for (int n = 2; QFileInfo::exists(path); ++n)
        path = dir + QLatin1Char('/') + fi.completeBaseName() + QStringLiteral(" %1").arg(n) +
               (fi.suffix().isEmpty() ? QString() : QLatin1Char('.') + fi.suffix());
    if (isIos()) {
        std::lock_guard<std::mutex> lock(mutex_);
        offers_.insert(QFileInfo(path).absoluteFilePath());
    }
    return QUrl::fromLocalFile(path);
}

QUrl FileAccess::newOutputFolder(const QString& name) {
    const QString base = documentsFolder() + QLatin1Char('/') + safeName(name, QStringLiteral("AstroStudio"));
    QString path = base;
    for (int n = 2; QFileInfo::exists(path); ++n) path = base + QStringLiteral(" %1").arg(n);
    QDir().mkpath(path);
    return QUrl::fromLocalFile(path);
}

void FileAccess::offerExport(const QString& path) {
    qInfo("Save to Files: %s", qPrintable(path));  // (tests: ASTRO_FILES_TEST=ios)
}
