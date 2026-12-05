// AstroStudio (Qt): Windows / Linux (later Android, iPhone, iPad). The same core as the macOS app.
#include <QGuiApplication>
#include <QIcon>
#include <QPalette>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQmlExpression>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>
#include <QtQml>

#include "CoreBridge.h"
#include "I18n.h"
#include "ImageView.h"
#include "ProcessingModel.h"

namespace {

// a dark palette (photos of the night sky are judged on a dark background)
QPalette darkPalette() {
    QPalette p;
    const QColor window(38, 38, 41), base(28, 28, 30), text(228, 228, 232), dim(140, 140, 146);
    const QColor accent(64, 128, 232);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, QColor(44, 44, 47));
    p.setColor(QPalette::ToolTipBase, QColor(52, 52, 56));
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, QColor(54, 54, 58));
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::Light, QColor(70, 70, 75));
    p.setColor(QPalette::Midlight, QColor(60, 60, 64));
    p.setColor(QPalette::Mid, QColor(48, 48, 52));
    p.setColor(QPalette::Dark, QColor(24, 24, 26));
    p.setColor(QPalette::Shadow, Qt::black);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, QColor(110, 160, 255));
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, dim);
    p.setColor(QPalette::Disabled, QPalette::Button, QColor(46, 46, 50));
    return p;
}

}  // namespace

int main(int argc, char* argv[]) {
    QCoreApplication::setOrganizationName(QStringLiteral("AstroStudio"));
    QCoreApplication::setApplicationName(QStringLiteral("AstroStudio"));
    QGuiApplication app(argc, argv);
    QGuiApplication::setPalette(darkPalette());
    QQuickStyle::setStyle(QStringLiteral("Fusion"));

    // the language before anything of the core is read (names of the processes …)
    I18n::start();

    qmlRegisterSingletonInstance("AstroCore", 1, 0, "I18n", &I18n::instance());
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Catalog", &Catalog::instance());
    auto* studio = new ProcessingModel(&app);
    qmlRegisterSingletonInstance("AstroCore", 1, 0, "Studio", studio);
    qmlRegisterType<ImageView>("AstroCore", 1, 0, "AstroImageView");
    qmlRegisterAnonymousType<ImageHandle>("AstroCore", 1);

    QQmlApplicationEngine engine;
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
        QTimer::singleShot(600, root, [&engine, root, studio, eval]() {
            auto* context = new QQmlContext(engine.rootContext(), root);
            context->setContextProperty(QStringLiteral("Studio"), studio);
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
    return app.exec();
}
