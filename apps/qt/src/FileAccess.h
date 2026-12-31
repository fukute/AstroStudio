// Files on Android phones and tablets. The core reads and writes files by path; the file pickers of Android give
// documents of other apps (content:// — the files of the device, Google Drive …). So:
//  - reading: a document of another app is copied into the app's storage first (in the background, with progress);
//    files the core can open (desktop) are used where they are
//  - saving: written into the app's storage, then copied to the document the user chose (Android "保存先")
// The desktop apps use their files directly, as before. (iPhone / iPad are the SwiftUI app of the Mac.
// ASTRO_FILES_TEST=ios still tests a picker without a save dialog: saved in the app's folder, then offered.)
#pragma once

#include <atomic>
#include <memory>
#include <QDateTime>
#include <QJSValue>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVector>
#include <functional>
#include <mutex>

class FileAccess : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool mobile READ mobile CONSTANT)
    // the system has a dialog that saves where the user chooses (desktop, Android; not iPhone / iPad)
    Q_PROPERTY(bool saveDialogs READ saveDialogs CONSTANT)
    // the file dialogs can filter by extension (the pickers of phones know few of the formats: everything is shown,
    // the app checks the files)
    Q_PROPERTY(bool nameFilters READ nameFilters CONSTANT)
    // Android: OpenDialog.qml asks the system's picker with pick() (Qt's dialog drops the documents of clouds)
    Q_PROPERTY(bool ownPicker READ ownPicker CONSTANT)
    // folders can be chosen as sources (iPhone / iPad: files only)
    Q_PROPERTY(bool folders READ folders CONSTANT)
    // phones: where the results are (the folder of documentsFolder() in words)
    Q_PROPERTY(QString appFolderTitle READ appFolderTitle CONSTANT)
    // "ファイルを取り込み中… 3 / 40" while documents of other apps are copied ("": nothing)
    Q_PROPERTY(QString busyText READ busyText NOTIFY busyTextChanged)
    // the file being copied: its name, and how much of it is here (0…1; -1: opening, a cloud downloads it first)
    Q_PROPERTY(QString busyFile READ busyFile NOTIFY busyTextChanged)
    Q_PROPERTY(QString busyAmount READ busyAmount NOTIFY busyTextChanged)
    Q_PROPERTY(double busyFraction READ busyFraction NOTIFY busyTextChanged)

public:
    static FileAccess& instance();

    bool mobile() const;
    bool saveDialogs() const;
    bool nameFilters() const { return !mobile(); }
    bool ownPicker() const;
    bool folders() const;
    QString appFolderTitle() const;
    QString busyText() const;
    QString busyFile() const;
    QString busyAmount() const;
    double busyFraction() const;
    // chosen([urls]) with the documents or the folder chosen in the system's picker (nothing: cancelled)
    Q_INVOKABLE void pick(bool folder, bool multiple, const QJSValue& chosen);
    // stops the copying (what is already here is not used)
    Q_INVOKABLE void cancelImport();
    // the value of a slider moved by a finger (style Slider.qml): the bindings of the page stay
    Q_INVOKABLE void setSliderValue(QObject* slider, double value) { if (slider) slider->setProperty("value", value); }
    // an error to show in a window (any thread)
    static void report(const QString& text);

    // a document of another app that the core cannot open by path (Android content://)
    static bool isForeign(const QUrl& url);
    static bool isForeign(const QString& pathOrUrl);
    // the name of the file (documents of other apps: the name the app shows)
    static QString displayName(const QUrl& url);
    // an extension of the files the app reads (others: a document's content tells, once it is copied)
    static bool knownExtension(const QString& lowerCase);
    // the name for QFile (local path or the document's URL)
    static QString fileNameOf(const QUrl& url);
    // a path the core can read; documents of other apps are copied first (any thread, blocks while copying)
    // (area: a folder of its own for the copies, emptied with cleanArea() and at the start; "": the shared one)
    static QString readable(const QUrl& url, QString* error = nullptr, const QString& area = QString());
    static QString readable(const QString& pathOrUrl, QString* error = nullptr, const QString& area = QString());
    // the copies of an area go, but for these paths
    static void cleanArea(const QString& area, const QStringList& keep = {});
    static qint64 freeSpace();  // of the storage of the copies (-1: unknown)

    // the files of a folder (also one of another app, whose files are given as URLs for readable())
    struct Listed {
        QString path, name;
        qint64 size = 0;
        QDateTime date;
    };
    static QVector<Listed> listFolder(const QString& pathOrUrl);
    static bool isFolder(const QString& pathOrUrl);

    // saving: write to `path`, then finish() (copies into the document chosen; iPhone / iPad: offers
    // "ファイルに保存" for a file of newOutput())
    struct Output {
        QString path;
        QUrl target;
        bool foreign = false;
    };
    static Output output(const QUrl& target, const QString& fallbackName = QString());
    static bool finish(const Output& out, QString* error);  // any thread

    // phones: the app's folder for results (iPhone / iPad: shown as "AstroStudio" in the Files app)
    static QString documentsFolder();
    // phones: a new file of that name in the app's folder (unique name); saved files are offered with
    // "ファイルに保存" (iPhone / iPad)
    Q_INVOKABLE QUrl newOutput(const QString& name);
    // phones: a new folder of that name there, for several files (unique name)
    Q_INVOKABLE QUrl newOutputFolder(const QString& name);
    Q_INVOKABLE QUrl toUrl(const QString& path) const { return QUrl::fromLocalFile(path); }
    // a file for QML (ParamEditor, layer image): done(path) when it can be read ("" when not)
    Q_INVOKABLE void importFile(const QUrl& url, const QJSValue& done);
    // image files for QML (folders: their image files): done([paths]) when they can be read
    Q_INVOKABLE void importImageFiles(const QVariantList& urls, const QJSValue& done);

    // image files of the URLs (folders: their image files) as paths the core reads; documents of other apps
    // are copied in the background, done() is called on the thread of `context` (right away when nothing is
    // copied)
    void importImages(const QVariantList& urls, QObject* context, std::function<void(const QStringList&)> done);
    // the same for files with these extensions
    void importFiles(const QVariantList& urls, const QStringList& exts, QObject* context,
                     std::function<void(const QStringList&)> done);
    static bool anyForeign(const QVariantList& urls);

    // at the start: copies of documents that no setting refers to any more go (texts: the saved settings)
    void cleanImports(const QStringList& keepTexts);

signals:
    void busyTextChanged();
    void message(const QString& text);  // an error of reading / saving to show

private:
    FileAccess() = default;
    struct Import {  // a copy in the background
        std::atomic<bool> cancelled{false};
    };
    std::shared_ptr<Import> beginImport();
    // (worker thread) nothing once it was cancelled or another one began
    void setBusy(const std::shared_ptr<Import>& job, const QString& text, const QString& file = QString(),
                 qint64 done = -1, qint64 size = 0);
    void endImport(const std::shared_ptr<Import>& job);
    static QString importFolder();
    static QStringList expand(const QVariantList& urls, const QStringList& exts);  // (worker thread)
    void offerExport(const QString& path);

    mutable std::mutex mutex_;
    QString busyText_, busyFile_, busyAmount_;
    double busyFraction_ = -1;
    std::shared_ptr<Import> import_;
    QSet<QString> offers_;  // files of newOutput() (iPhone / iPad: "ファイルに保存" after saving)
};
