#include "Theme.h"

#include "FileAccess.h"

#include <QGuiApplication>
#include <QPalette>
#include <QSettings>
#include <QStyleHints>

Theme& Theme::instance() {
    static Theme* t = new Theme();
    return *t;
}

int Theme::controlHeight() const { return FileAccess::instance().mobile() ? 34 : 28; }

bool Theme::systemDark() const {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const Qt::ColorScheme s = QGuiApplication::styleHints()->colorScheme();
    if (s != Qt::ColorScheme::Unknown) return s == Qt::ColorScheme::Dark;
#endif
#if defined(Q_OS_WIN)
    // Settings > Personalization > Colors > "Choose your default app mode"
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize"),
                  QSettings::NativeFormat);
    return reg.value(QStringLiteral("AppsUseLightTheme"), 1).toInt() == 0;
#else
    return startDark_;
#endif
}

void Theme::start() {
    appearance_ = QSettings().value(QStringLiteral("appearance"), QStringLiteral("system")).toString();
    if (!started_) {
        started_ = true;
        startDark_ = QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, [this]() {
            if (appearance_ == QLatin1String("system")) apply();
        });
#endif
    }
    apply();
}

void Theme::setAppearance(const QString& a) {
    if (a == appearance_) return;
    appearance_ = a;
    QSettings().setValue(QStringLiteral("appearance"), a);
    apply();
}

void Theme::apply() {
    dark_ = appearance_ == QLatin1String("dark") || (appearance_ != QLatin1String("light") && systemDark());
    QPalette p;
    const QColor disabledText = dark_ ? QColor(110, 110, 112) : QColor(170, 170, 170);
    p.setColor(QPalette::Window, window());
    p.setColor(QPalette::WindowText, text());
    p.setColor(QPalette::Base, panel());
    p.setColor(QPalette::AlternateBase, dark_ ? QColor(48, 48, 52) : QColor(244, 245, 245));
    p.setColor(QPalette::ToolTipBase, dark_ ? QColor(58, 58, 60) : QColor(250, 250, 250));
    p.setColor(QPalette::ToolTipText, text());
    p.setColor(QPalette::PlaceholderText, secondary());
    p.setColor(QPalette::Text, text());
    p.setColor(QPalette::Button, dark_ ? QColor(66, 66, 70) : QColor(255, 255, 255));
    p.setColor(QPalette::ButtonText, text());
    p.setColor(QPalette::BrightText, Qt::white);
    p.setColor(QPalette::Light, dark_ ? QColor(100, 100, 102) : QColor(255, 255, 255));
    p.setColor(QPalette::Midlight, dark_ ? QColor(75, 75, 77) : QColor(242, 242, 242));
    p.setColor(QPalette::Mid, dark_ ? QColor(60, 60, 62) : QColor(200, 200, 200));
    p.setColor(QPalette::Dark, dark_ ? QColor(30, 30, 30) : QColor(170, 170, 170));
    p.setColor(QPalette::Shadow, dark_ ? Qt::black : QColor(120, 120, 120));
    p.setColor(QPalette::Highlight, accent());
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, accent());
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, disabledText);
    p.setColor(QPalette::Disabled, QPalette::Button, dark_ ? QColor(60, 60, 62) : QColor(246, 246, 246));
    QGuiApplication::setPalette(p);
    emit changed();
}

QColor Theme::stepColor(const QString& componentId) const {
    const QString c = componentId.section(QLatin1Char('.'), 0, 0);
    auto rgb = [](double r, double g, double b) { return QColor::fromRgbF(float(r), float(g), float(b)); };
    if (c == QLatin1String("input")) return rgb(0.25, 0.55, 0.95);
    if (c == QLatin1String("master") || c == QLatin1String("calib")) return rgb(0.95, 0.58, 0.18);
    if (c == QLatin1String("register") || c == QLatin1String("stack")) return rgb(0.62, 0.42, 0.92);
    if (c == QLatin1String("color")) return rgb(0.22, 0.72, 0.4);
    if (c == QLatin1String("tone")) return rgb(0.92, 0.36, 0.62);
    if (c == QLatin1String("background")) return rgb(0.78, 0.62, 0.28);
    if (c == QLatin1String("filter")) return rgb(0.18, 0.7, 0.78);
    if (c == QLatin1String("mask")) return rgb(0.9, 0.3, 0.3);
    if (c == QLatin1String("output")) return rgb(0.5, 0.55, 0.62);
    if (c == QLatin1String("compose")) return rgb(0.95, 0.74, 0.2);
    if (c == QLatin1String("adjust")) return rgb(0.98, 0.48, 0.33);
    if (c == QLatin1String("geometry")) return rgb(0.45, 0.6, 0.85);
    if (c == QLatin1String("snapshot") || c == QLatin1String("blend") || c == QLatin1String("math"))
        return rgb(0.62, 0.45, 0.9);
    if (c == QLatin1String("repair")) return rgb(0.35, 0.72, 0.62);
    if (c == QLatin1String("layer")) return rgb(0.38, 0.42, 0.98);
    return accent();
}
