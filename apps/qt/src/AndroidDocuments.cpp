#include "AndroidDocuments.h"

#ifdef Q_OS_ANDROID

#include <QCoreApplication>
#include <QFile>
#include <QJniEnvironment>
#include <QJniObject>
#include <QtCore/private/qandroidextras_p.h>
#include <atomic>

namespace AndroidDocuments {
namespace {

// the text of a Java exception that is pending (cleared); "": none
QString takeException(JNIEnv* env) {
    if (!env->ExceptionCheck()) return QString();
    jthrowable raw = env->ExceptionOccurred();
    env->ExceptionClear();
    const QJniObject e = QJniObject::fromLocalRef(raw);
    QString text = e.callObjectMethod<jstring>("getLocalizedMessage").toString();
    const QString kind = e.callObjectMethod("getClass", "()Ljava/lang/Class;").callObjectMethod<jstring>("getSimpleName").toString();
    if (text.isEmpty()) return kind.isEmpty() ? QStringLiteral("Java exception") : kind;
    return kind.isEmpty() ? text : kind + QStringLiteral(": ") + text;
}

// a method that gives an object; the text of its exception in `error` (QJniObject only prints it)
QJniObject call(const QJniObject& o, const char* method, const char* signature, QString* error, const jvalue* args) {
    QJniEnvironment env;
    if (!o.isValid()) return QJniObject();
    jclass cls = env->GetObjectClass(o.object());
    const jmethodID id = env->GetMethodID(cls, method, signature);
    env->DeleteLocalRef(cls);
    if (!id) {
        const QString e = takeException(env.jniEnv());
        if (error) *error = e;
        return QJniObject();
    }
    jobject result = env->CallObjectMethodA(o.object(), id, args);
    const QString e = takeException(env.jniEnv());
    if (!e.isEmpty()) {
        if (error) *error = e;
        return QJniObject();
    }
    return result ? QJniObject::fromLocalRef(result) : QJniObject();
}

QJniObject resolver() {
    const QJniObject context = QNativeInterface::QAndroidApplication::context();
    return context.callObjectMethod("getContentResolver", "()Landroid/content/ContentResolver;");
}

QJniObject uriOf(const QUrl& url) {
    const QJniObject text = QJniObject::fromString(url.toString(QUrl::FullyEncoded));
    return QJniObject::callStaticObjectMethod("android/net/Uri", "parse", "(Ljava/lang/String;)Landroid/net/Uri;", text.object<jstring>());
}

constexpr const char* kContract = "android/provider/DocumentsContract";
constexpr const char* kUriWithId = "(Landroid/net/Uri;Ljava/lang/String;)Landroid/net/Uri;";

// the id of the folder a tree URL names (the folder chosen in the picker, or a folder in it); invalid: not a tree
QJniObject folderId(const QUrl& url, const QJniObject& uri) {
    const QString text = url.toString(QUrl::FullyEncoded);
    if (!text.contains(QLatin1String("/tree/"))) return QJniObject();
    return QJniObject::callStaticObjectMethod(kContract, text.contains(QLatin1String("/document/")) ? "getDocumentId" : "getTreeDocumentId",
                                              "(Landroid/net/Uri;)Ljava/lang/String;", uri.object());
}

}  // namespace

Info info(const QUrl& url) {
    Info out;
    QJniEnvironment env;
    const QJniObject r = resolver();
    QJniObject uri = uriOf(url);
    if (!r.isValid() || !uri.isValid()) return out;
    const QJniObject id = folderId(url, uri);  // (a tree cannot be asked itself, its folder can)
    if (id.isValid())
        uri = QJniObject::callStaticObjectMethod(kContract, "buildDocumentUriUsingTree", kUriWithId, uri.object(), id.object<jstring>());
    if (!uri.isValid()) return out;
    jvalue one[1];
    one[0].l = uri.object();
    out.mime = call(r, "getType", "(Landroid/net/Uri;)Ljava/lang/String;", nullptr, one).toString();
    jvalue q[5];
    q[0].l = uri.object();
    q[1].l = q[2].l = q[3].l = q[4].l = nullptr;  // (all columns: some apps refuse the ones they do not have)
    const QJniObject cursor =
        call(r, "query", "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;",
             &out.error, q);
    if (!cursor.isValid()) return out;
    if (cursor.callMethod<jboolean>("moveToFirst")) {
        out.found = true;
        auto column = [&](const char* name) -> int {
            const int i = cursor.callMethod<jint>("getColumnIndex", "(Ljava/lang/String;)I", QJniObject::fromString(QString::fromLatin1(name)).object<jstring>());
            return i >= 0 && !cursor.callMethod<jboolean>("isNull", "(I)Z", jint(i)) ? i : -1;
        };
        const int name = column("_display_name"), size = column("_size"), modified = column("last_modified");
        if (name >= 0) out.name = cursor.callObjectMethod("getString", "(I)Ljava/lang/String;", jint(name)).toString();
        if (size >= 0) out.size = qint64(cursor.callMethod<jlong>("getLong", "(I)J", jint(size)));
        if (modified >= 0) out.modified = qint64(cursor.callMethod<jlong>("getLong", "(I)J", jint(modified)));
        if (out.size <= 0) out.size = -1;  // (some clouds say 0 for "unknown")
    }
    cursor.callMethod<void>("close");
    takeException(env.jniEnv());
    return out;
}

QList<Child> list(const QUrl& folder, QString* error) {
    QList<Child> out;
    QJniEnvironment env;
    const QJniObject r = resolver(), tree = uriOf(folder);
    if (!r.isValid() || !tree.isValid()) return out;
    const QJniObject id = folderId(folder, tree);
    if (!id.isValid()) return out;
    const QJniObject children =
        QJniObject::callStaticObjectMethod(kContract, "buildChildDocumentsUriUsingTree", kUriWithId, tree.object(), id.object<jstring>());
    if (!children.isValid()) return out;
    jvalue q[5];
    q[0].l = children.object();
    q[1].l = q[2].l = q[3].l = q[4].l = nullptr;
    const QJniObject cursor =
        call(r, "query", "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)Landroid/database/Cursor;",
             error, q);
    if (!cursor.isValid()) return out;
    auto column = [&](const char* name) -> jint {
        return cursor.callMethod<jint>("getColumnIndex", "(Ljava/lang/String;)I", QJniObject::fromString(QString::fromLatin1(name)).object<jstring>());
    };
    const jint cId = column("document_id"), cName = column("_display_name"), cType = column("mime_type"), cSize = column("_size"),
               cModified = column("last_modified");
    auto text = [&](jint c) { return c < 0 ? QJniObject() : cursor.callObjectMethod("getString", "(I)Ljava/lang/String;", c); };
    auto number = [&](jint c) { return c < 0 ? qint64(0) : qint64(cursor.callMethod<jlong>("getLong", "(I)J", c)); };
    while (cId >= 0 && cursor.callMethod<jboolean>("moveToNext")) {
        if (text(cType).toString() == QLatin1String("vnd.android.document/directory")) continue;
        const QJniObject doc = text(cId);
        if (!doc.isValid()) continue;
        const QJniObject uri =
            QJniObject::callStaticObjectMethod(kContract, "buildDocumentUriUsingTree", kUriWithId, tree.object(), doc.object<jstring>());
        if (!uri.isValid()) continue;
        Child c;
        c.url = QUrl(uri.toString());
        c.name = text(cName).toString();
        c.size = number(cSize);
        c.modified = number(cModified);
        out << c;
    }
    cursor.callMethod<void>("close");
    takeException(env.jniEnv());
    return out;
}

bool copy(const QUrl& url, QFile& out, qint64 size, const std::function<bool(qint64, qint64)>& progress, QString* error) {
    QJniEnvironment env;
    const QJniObject r = resolver(), uri = uriOf(url);
    jvalue one[1];
    one[0].l = uri.object();
    QString why;
    // (a cloud downloads the file first: this may take a while)
    const QJniObject in = call(r, "openInputStream", "(Landroid/net/Uri;)Ljava/io/InputStream;", &why, one);
    if (!in.isValid()) {
        if (error) *error = why.isEmpty() ? QStringLiteral("openInputStream") : why;
        return false;
    }
    constexpr int kChunk = 1 << 20;
    jbyteArray buffer = env->NewByteArray(kChunk);
    jclass cls = env->GetObjectClass(in.object());
    const jmethodID read = env->GetMethodID(cls, "read", "([B)I");
    env->DeleteLocalRef(cls);
    bool ok = buffer && read;
    if (!ok) why = takeException(env.jniEnv());
    QByteArray bytes(kChunk, Qt::Uninitialized);
    qint64 done = 0;
    while (ok) {
        const jint n = env->CallIntMethod(in.object(), read, buffer);
        why = takeException(env.jniEnv());
        if (!why.isEmpty()) ok = false;
        if (!ok || n < 0) break;
        env->GetByteArrayRegion(buffer, 0, n, reinterpret_cast<jbyte*>(bytes.data()));
        if (out.write(bytes.constData(), n) != n) {
            why = out.errorString();
            ok = false;
            break;
        }
        done += n;
        if (progress && !progress(done, size)) {
            why.clear();  // (stopped by the user)
            ok = false;
        }
    }
    if (buffer) env->DeleteLocalRef(buffer);
    in.callMethod<void>("close");
    takeException(env.jniEnv());
    if (!ok && error) *error = why;
    return ok;
}

void pick(bool folder, bool multiple, std::function<void(const QList<QUrl>&)> done) {
    auto constant = [](const char* name) {
        return QJniObject::getStaticObjectField("android/content/Intent", name, "Ljava/lang/String;");
    };
    const QJniObject intent("android/content/Intent", "(Ljava/lang/String;)V",
                            constant(folder ? "ACTION_OPEN_DOCUMENT_TREE" : "ACTION_OPEN_DOCUMENT").object<jstring>());
    if (!folder) {
        intent.callObjectMethod("addCategory", "(Ljava/lang/String;)Landroid/content/Intent;", constant("CATEGORY_OPENABLE").object<jstring>());
        intent.callObjectMethod("setType", "(Ljava/lang/String;)Landroid/content/Intent;", QJniObject::fromString(QStringLiteral("*/*")).object<jstring>());
        intent.callObjectMethod("putExtra", "(Ljava/lang/String;Z)Landroid/content/Intent;",
                                constant("EXTRA_ALLOW_MULTIPLE").object<jstring>(), jboolean(multiple));
    }
    static std::atomic<int> next{0};
    const int request = 20480 + (next++ % 1024);
    QtAndroidPrivate::startActivity(intent, request, [done, folder](int, int result, const QJniObject& data) {
        QList<QUrl> urls;
        if (result == -1 && data.isValid()) {  // RESULT_OK
            auto add = [&urls, folder](const QJniObject& uri) {
                if (!uri.isValid()) return;
                const QUrl url(uri.toString());
                if (!url.isEmpty() && !urls.contains(url)) urls << url;
                // the document stays readable after a restart (apps that do not offer it: now only)
                QJniEnvironment env;
                const QJniObject r = resolver();
                jclass cls = env->GetObjectClass(r.object());
                const jmethodID take = env->GetMethodID(cls, "takePersistableUriPermission", "(Landroid/net/Uri;I)V");
                env->DeleteLocalRef(cls);
                // FLAG_GRANT_READ_URI_PERMISSION, folders also _WRITE_
                if (take) env->CallVoidMethod(r.object(), take, uri.object(), jint(folder ? 3 : 1));
                if (!takeException(env.jniEnv()).isEmpty() && folder && take)
                    env->CallVoidMethod(r.object(), take, uri.object(), jint(1));
                takeException(env.jniEnv());
            };
            const QJniObject clip = data.callObjectMethod("getClipData", "()Landroid/content/ClipData;");
            const int n = clip.isValid() ? clip.callMethod<jint>("getItemCount") : 0;
            for (int i = 0; i < n; ++i)
                add(clip.callObjectMethod("getItemAt", "(I)Landroid/content/ClipData$Item;", jint(i))
                        .callObjectMethod("getUri", "()Landroid/net/Uri;"));
            if (urls.isEmpty()) add(data.callObjectMethod("getData", "()Landroid/net/Uri;"));
        }
        QMetaObject::invokeMethod(qApp, [done, urls] { done(urls); }, Qt::QueuedConnection);
    });
}

}  // namespace AndroidDocuments

#endif
