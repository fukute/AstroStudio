// The colors and measures of the app (light and dark, close to the macOS / iPhone version; the controls: style/AstroStyle), following the system's
// light / dark setting (Windows: "app mode"; Linux: the desktop's palette) unless chosen in the menu.
// QML singleton "Theme"; it also sets the palette of the controls.
#pragma once

#include <QSettings>
#include <QVariant>
#include <QColor>
#include <QObject>
#include <QString>

class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool dark READ dark NOTIFY changed)
    Q_PROPERTY(QString appearance READ appearance WRITE setAppearance NOTIFY changed)  // system / light / dark
    Q_PROPERTY(QColor window READ window NOTIFY changed)          // windowBackgroundColor
    Q_PROPERTY(QColor panel READ panel NOTIFY changed)            // controlBackgroundColor (lists, boxes)
    Q_PROPERTY(QColor sidebar READ sidebar NOTIFY changed)
    Q_PROPERTY(QColor text READ text NOTIFY changed)              // labelColor
    Q_PROPERTY(QColor secondary READ secondary NOTIFY changed)    // secondaryLabelColor
    Q_PROPERTY(QColor separator READ separator NOTIFY changed)
    Q_PROPERTY(QColor elevated READ elevated NOTIFY changed)      // menus, lists, dialogs (above the window)
    Q_PROPERTY(QColor segment READ segment NOTIFY changed)        // the chosen part of a segmented control
    Q_PROPERTY(int controlHeight READ controlHeight CONSTANT)     // buttons, fields … (phones: a finger)
    Q_PROPERTY(int radius READ radius CONSTANT)
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)          // controlAccentColor (blue)
    Q_PROPERTY(QColor imageBackground READ imageBackground NOTIFY changed)  // underPageBackgroundColor
    Q_PROPERTY(QColor success READ success NOTIFY changed)
    Q_PROPERTY(QColor failure READ failure NOTIFY changed)
    Q_PROPERTY(QColor warning READ warning NOTIFY changed)
public:
    // how the user arranged the screens (sizes, what a list shows)
    Q_INVOKABLE static QVariant kept(const QString& key, const QVariant& standard) { return QSettings().value(QStringLiteral("layout/") + key, standard); }
    Q_INVOKABLE static void keep(const QString& key, const QVariant& value) { QSettings().setValue(QStringLiteral("layout/") + key, value); }
    static Theme& instance();
    void start();  // the palette of the app (before the window is made)

    bool dark() const { return dark_; }
    QString appearance() const { return appearance_; }
    void setAppearance(const QString& a);
    QColor window() const { return dark_ ? QColor(30, 30, 32) : QColor(243, 243, 247); }
    QColor panel() const { return dark_ ? QColor(42, 42, 45) : QColor(255, 255, 255); }
    QColor sidebar() const { return dark_ ? QColor(23, 23, 25) : QColor(232, 232, 238); }
    QColor elevated() const { return dark_ ? QColor(50, 50, 54) : QColor(255, 255, 255); }
    QColor segment() const { return dark_ ? QColor(94, 94, 100) : QColor(255, 255, 255); }
    int controlHeight() const;
    int radius() const { return 7; }
    // a soft fill in the text's color (the backgrounds of the controls)
    Q_INVOKABLE QColor fill(double alpha) const { return dark_ ? QColor(255, 255, 255, int(alpha * 255)) : QColor(0, 0, 20, int(alpha * 255)); }
    QColor text() const { return dark_ ? QColor(235, 235, 238) : QColor(29, 29, 31); }
    QColor secondary() const { return dark_ ? QColor(156, 156, 164) : QColor(110, 110, 118); }
    QColor separator() const { return dark_ ? QColor(58, 58, 62) : QColor(214, 214, 220); }
    QColor accent() const { return dark_ ? QColor(10, 132, 255) : QColor(0, 122, 255); }
    QColor imageBackground() const { return dark_ ? QColor(16, 16, 18) : QColor(152, 152, 156); }
    QColor success() const { return dark_ ? QColor(48, 209, 88) : QColor(40, 205, 65); }
    QColor failure() const { return dark_ ? QColor(255, 69, 58) : QColor(255, 59, 48); }
    QColor warning() const { return dark_ ? QColor(255, 159, 10) : QColor(255, 149, 0); }

    // the color of a process (the same as stepColor of the macOS app)
    Q_INVOKABLE QColor stepColor(const QString& componentId) const;

signals:
    void changed();

private:
    Theme() = default;
    bool systemDark() const;
    void apply();

    bool dark_ = false;
    QString appearance_ = QStringLiteral("system");
    bool started_ = false;
    bool startDark_ = false;  // the desktop's palette at start (Linux before Qt 6.5)
};
