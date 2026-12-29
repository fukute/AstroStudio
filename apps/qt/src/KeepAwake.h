// The screen stays on while a long work runs (Android: the system slows an app down when the screen goes off).
// Computers and their own power settings are left alone.
#pragma once

#include <QSet>

#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniObject>
#endif

namespace KeepAwake {

// (called on the main thread; `who` may be on or off any number of times)
inline void set(const void* who, bool on) {
#ifdef Q_OS_ANDROID
    static QSet<const void*> users;
    const bool before = !users.isEmpty();
    if (on) users.insert(who);
    else users.remove(who);
    const bool now = !users.isEmpty();
    if (before == now) return;
    QNativeInterface::QAndroidApplication::runOnAndroidMainThread([now] {
        const QJniObject activity = QNativeInterface::QAndroidApplication::context();
        const QJniObject window = activity.isValid() ? activity.callObjectMethod("getWindow", "()Landroid/view/Window;") : QJniObject();
        if (window.isValid()) window.callMethod<void>(now ? "addFlags" : "clearFlags", "(I)V", jint(128));  // FLAG_KEEP_SCREEN_ON
    });
#else
    (void)who;
    (void)on;
#endif
}

}  // namespace KeepAwake
