// AstroStudio (Qt): Windows / Linux, Android. The same core as the macOS app.
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QThreadPool>
#include <QTimer>
#include <QStandardPaths>
#include <QtQml>

#include <exception>

#include "CoreBridge.h"
#include "FileAccess.h"
#include "I18n.h"
#include "Icon.h"
#include "ImageView.h"
#include "ParamStore.h"
#include "AdjustModel.h"
#include "PlanetaryModel.h"
#include "TimelapseModel.h"
#include "LiveStackModel.h"
#include "PolarAlignModel.h"
#include "Sites.h"
#include "MapService.h"
#include "ProcessingModel.h"
#include "Theme.h"

namespace {

// errors nobody took care of, with the time, beside the reports of the time-lapse (logs/errors.log)
void logProblem(const QString& text) {
    const QString path = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath(QStringLiteral("logs/errors.log"));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::Append | QIODevice::Text))
        f.write((QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss  ")) + text + QLatin1Char('\n')).toUtf8());
    qWarning("%s", qPrintable(text));
}

// An exception in the handling of an event (a click, a timer, the result of a work) ended the program. It is
// written down and shown, and the app goes on.
class Application : public QGuiApplication {
public:
    using QGuiApplication::QGuiApplication;
    std::function<void(const QString&)> problem;
    bool notify(QObject* receiver, QEvent* event) override {
        const int type = event ? int(event->type()) : 0;
        const char* who = receiver ? receiver->metaObject()->className() : "";
        QString what;
        try {
            return QGuiApplication::notify(receiver, event);
        } catch (const std::exception& e) {
            what = QString::fromLocal8Bit(e.what());
        } catch (...) {
            what = QStringLiteral("unknown exception");
        }
        logProblem(QStringLiteral("%1 (%2, event %3)").arg(what, QString::fromLatin1(who)).arg(type));
        if (problem) problem(what);
        return false;
    }
};

}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication::setOrganizationName(QStringLiteral("AstroStudio"));
    QCoreApplication::setApplicationName(QStringLiteral("AstroStudio"));
    Application app(argc, argv);
    std::set_terminate([]() {
        QString what = QStringLiteral("terminate");
        if (const std::exception_ptr e = std::current_exception()) {
            try {
                std::rethrow_exception(e);
            } catch (const std::exception& x) {
                what += QStringLiteral(": ") + QString::fromLocal8Bit(x.what());
            } catch (...) {
            }
        }
        logProblem(what);
        std::abort();
    });
    {
        QIcon icon;  // the app icon in its sizes (the title bar, the task bar, Alt+Tab)
        for (int px : {16, 24, 32, 48, 64, 128, 256, 512})
            icon.addFile(QStringLiteral(":/icons/astrostudio-%1.png").arg(px), QSize(px, px));
        app.setWindowIcon(icon);
    }
    // the app's own controls (style/AstroStyle); the few it does not have come from Fusion
    QQuickStyle::setStyle(QStringLiteral("AstroStyle"));
    QQuickStyle::setFallbackStyle(QStringLiteral("Fusion"));
    Theme::instance().start();  // the colors of macOS, light or dark like the system

    // the language before anything of the core is read (names of the processes …)
    I18n::start();

    qmlRegisterSingletonInstance("AstroCore", 1, 0, "I18n", &I18n::instance());
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Theme", &Theme::instance());
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Catalog", &Catalog::instance());
    Catalog::instance().refreshGpu();
    auto* studio = new ProcessingModel(&app);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Studio", studio);
    auto* adjust = new AdjustModel(&app);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Adjust", adjust);
    auto* planetary = new PlanetaryModel(&app);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Planetary", planetary);
    auto* timelapse = new TimelapseModel(&app);
    app.problem = [timelapse](const QString& what) { timelapse->showProblem(what); };
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Timelapse", timelapse);
    auto* live = new LiveStackModel(&app);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Live", live);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Sites", &Sites::instance());
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Maps", &MapService::instance());
    auto* polar = new PolarAlignModel(&app);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Polar", polar);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Files", &FileAccess::instance());
    {   // phones: copies of documents of other apps that no saved setting uses any more go
        QSettings settings;
        QStringList texts;
        for (const QString& k : settings.allKeys()) texts << settings.value(k).toString();
        FileAccess::instance().cleanImports(texts);
    }
    qmlRegisterType<ImageView>("AstroCore", 1, 0, "AstroImageView");
    qmlRegisterType<Icon>("AstroCore", 1, 0, "Icon");
    qmlRegisterType<ParamStore>("AstroCore", 1, 0, "ParamStore");
    qmlRegisterAnonymousType<ImageHandle>("AstroCore", 1);

    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/qt/qml"));  // (AstroStyle)
    AstroNetworkFactory networkFactory;  // the map tiles: the app's User-Agent, a disk cache
    engine.setNetworkAccessManagerFactory(&networkFactory);
    engine.addImageProvider(QStringLiteral("tlvideo"), timelapse->imageProvider());
    engine.addImageProvider(QStringLiteral("polar"), polar->imageProvider());  // (the engine owns it)
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreated, &app,
        [](QObject* obj, const QUrl&) {
            if (!obj) QCoreApplication::exit(1);
        },
        Qt::QueuedConnection);
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/qml/Main.qml")));

    // ASTRO_AUTORUN=1: run the sequence at start (checks with a saved flow)
    if (qEnvironmentVariableIsSet("ASTRO_AUTORUN")) QTimer::singleShot(300, studio, [studio]() { studio->run(); });

    // ASTRO_EVAL="…": JavaScript run on the main window after start, e.g. "Studio.selected = 12" (checks of the
    // screens without clicking)
    const QString eval = qEnvironmentVariable("ASTRO_EVAL");
    if (!eval.isEmpty() && !engine.rootObjects().isEmpty()) {
        QObject* root = engine.rootObjects().first();
        QTimer::singleShot(600, root, [&engine, root, studio, adjust, planetary, timelapse, live, polar, eval]() {
            auto* context = new QQmlContext(engine.rootContext(), root);
            context->setContextProperty(QStringLiteral("Studio"), studio);
            context->setContextProperty(QStringLiteral("Adjust"), adjust);
            context->setContextProperty(QStringLiteral("Planetary"), planetary);
            context->setContextProperty(QStringLiteral("Timelapse"), timelapse);
            context->setContextProperty(QStringLiteral("Live"), live);
            context->setContextProperty(QStringLiteral("Polar"), polar);
            context->setContextProperty(QStringLiteral("Sites"), &Sites::instance());
            context->setContextProperty(QStringLiteral("Catalog"), &Catalog::instance());
            context->setContextProperty(QStringLiteral("Maps"), &MapService::instance());
            context->setContextProperty(QStringLiteral("Files"), &FileAccess::instance());
            QQmlExpression expr(context, root, eval);
            expr.evaluate();
            if (expr.hasError()) qWarning("ASTRO_EVAL: %s", qPrintable(expr.error().toString()));
        });
    }

    // ASTRO_SCREENSHOT=file.png[:milliseconds]: save the window and quit (checks of the layout, CI)
    const QString shot = qEnvironmentVariable("ASTRO_SCREENSHOT");
    if (!shot.isEmpty() && !engine.rootObjects().isEmpty()) {
        const int colon = shot.lastIndexOf(QLatin1Char(':'));
        bool ok = false;
        const int ms = colon > 1 ? shot.mid(colon + 1).toInt(&ok) : 0;
        const QString file = ok ? shot.left(colon) : shot;
        auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().first());
        QTimer::singleShot(ok ? ms : 1500, &app, [window, file]() {
            if (window) window->grabWindow().save(file);
            QCoreApplication::quit();
        });
    }
    const int code = app.exec();
    // what is still being worked on (a preview, an export) ends before the app goes: its results come back through the
    // application object, and with that gone the program ended with an error
    QThreadPool::globalInstance()->clear();
    QThreadPool::globalInstance()->waitForDone(20000);
    return code;
}
