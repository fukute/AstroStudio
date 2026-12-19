// Files on phones and tablets. The core reads and writes files by path; the file pickers of Android give documents
// of other apps (content:// — the files of the device, Google Drive …) and iPhone / iPad have no dialog that saves
// to a place the user chooses. So:
//  - reading: a document of another app is copied into the app's storage first (in the background, with progress);
//    files the core can open (desktop, the copies the iPhone / iPad picker makes) are used where they are
//  - saving: written into the app's storage, then copied to the document the user chose (Android "保存先"),
//    or offered with "ファイルに保存" of the system (iPhone / iPad; the app's folder is also in the Files app)
// The desktop apps use their files directly, as before.
#pragma once

#include <QJSValue>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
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
    // folders can be chosen as sources (iPhone / iPad: files only)
    Q_PROPERTY(bool folders READ folders CONSTANT)
    // phones: where the results are (the folder of documentsFolder() in words)
    Q_PROPERTY(QString appFolderTitle READ appFolderTitle CONSTANT)
    // "ファイルを取り込み中… 3 / 40" while documents of other apps are copied ("": nothing)
    Q_PROPERTY(QString busyText READ busyText NOTIFY busyTextChanged)

public:
    static FileAccess& instance();

    bool mobile() const;
    bool saveDialogs() const;
    bool nameFilters() const { return !mobile(); }
    bool folders() const;
    QString appFolderTitle() const;
    QString busyText() const;

    // a document of another app that the core cannot open by path (Android content://)
    static bool isForeign(const QUrl& url);
    static bool isForeign(const QString& pathOrUrl);
    // the name of the file (documents of other apps: the name the app shows)
    static QString displayName(const QUrl& url);
    // the name for QFile (local path or the document's URL)
    static QString fileNameOf(const QUrl& url);
    // a path the core can read; documents of other apps are copied first (any thread, blocks while copying)
    static QString readable(const QUrl& url, QString* error = nullptr);
    static QString readable(const QString& pathOrUrl, QString* error = nullptr);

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
    Q_INVOKABLE QUrl toUrl(const QString& path) const { return QUrl::fromLocalFile(path); }
    // a file for QML (ParamEditor, layer image): done(path) when it can be read ("" when not)
    Q_INVOKABLE void importFile(const QUrl& url, const QJSValue& done);
    // image files for QML (folders: their image files): done([paths]) when they can be read
    Q_INVOKABLE void importImageFiles(const QVariantList& urls, const QJSValue& done);

    // image files of the URLs (folders: their image files) as paths the core reads; documents of other apps
    // are copied in the background, done() is called on the thread of `context` (right away when nothing is
    // copied)
    void importImages(const QVariantList& urls, QObject* context, std::function<void(const QStringList&)> done);

    // at the start: copies of documents that no setting refers to any more go (texts: the saved settings)
    void cleanImports(const QStringList& keepTexts);

signals:
    void busyTextChanged();
    void message(const QString& text);  // an error of reading / saving to show

private:
    FileAccess() = default;
    void setBusyText(const QString& text);
    static QString importFolder();
    static QStringList expand(const QVariantList& urls, const QStringList& exts);  // (worker thread)
    void offerExport(const QString& path);

    mutable std::mutex mutex_;
    QString busyText_;
    QSet<QString> offers_;  // files of newOutput() (iPhone / iPad: "ファイルに保存" after saving)
};
