// The documents of other apps on Android (content://), read with the system's own classes: Google Drive and other
// clouds are not always files that Qt can open, their names may have no extension and their sizes may be unknown,
// and an error should say what the app of the document said.
#pragma once

#include <QList>
#include <QString>
#include <QUrl>
#include <functional>

class QFile;

namespace AndroidDocuments {

struct Info {
    bool found = false;   // the app of the document answered
    QString name, mime;
    qint64 size = -1;     // -1: unknown
    qint64 modified = 0;  // ms, 0: unknown
    QString error;
};

struct Child {
    QUrl url;
    QString name;
    qint64 size = 0, modified = 0;
};

#ifdef Q_OS_ANDROID
// the files of a folder (without its subfolders) in one question to its app: Qt asks several for each file, and with
// hundreds of photos the app did not answer for so long that Android ended it. Not on the main thread.
QList<Child> list(const QUrl& folder, QString* error);
Info info(const QUrl& url);
// the document's data into `out` (open for writing); progress(done, size) false: stop
bool copy(const QUrl& url, QFile& out, qint64 size, const std::function<bool(qint64, qint64)>& progress, QString* error);
// the picker of the system; done() on the main thread with what was chosen (nothing: cancelled)
void pick(bool folder, bool multiple, std::function<void(const QList<QUrl>&)> done);
#endif

}  // namespace AndroidDocuments
