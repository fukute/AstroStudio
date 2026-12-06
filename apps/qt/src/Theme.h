// The colors of the app: those of macOS (light and dark, like the macOS version), following the system's
// light / dark setting (Windows: "app mode"; Linux: the desktop's palette) unless chosen in the menu.
// QML singleton "Theme"; it also sets the palette of the controls.
#pragma once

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
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)          // controlAccentColor (blue)
    Q_PROPERTY(QColor imageBackground READ imageBackground NOTIFY changed)  // underPageBackgroundColor
    Q_PROPERTY(QColor success READ success NOTIFY changed)
    Q_PROPERTY(QColor failure READ failure NOTIFY changed)
    Q_PROPERTY(QColor warning READ warning NOTIFY changed)
public:
    static Theme& instance();
    void start();  // the palette of the app (before the window is made)

    bool dark() const { return dark_; }
    QString appearance() const { return appearance_; }
    void setAppearance(const QString& a);
    QColor window() const { return dark_ ? QColor(50, 50, 50) : QColor(236, 236, 236); }
    QColor panel() const { return dark_ ? QColor(30, 30, 30) : QColor(255, 255, 255); }
    QColor sidebar() const { return dark_ ? QColor(40, 40, 40) : QColor(226, 226, 226); }
    QColor text() const { return dark_ ? QColor(223, 223, 223) : QColor(38, 38, 38); }
    QColor secondary() const { return dark_ ? QColor(152, 152, 157) : QColor(128, 128, 128); }
    QColor separator() const { return dark_ ? QColor(70, 70, 70) : QColor(214, 214, 214); }
    QColor accent() const { return dark_ ? QColor(10, 132, 255) : QColor(0, 122, 255); }
    QColor imageBackground() const { return dark_ ? QColor(40, 40, 40) : QColor(152, 152, 152); }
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
