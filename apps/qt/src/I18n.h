// The language of the app. The texts are written in Japanese (the same texts as the macOS app);
// I18n::t / L() give them in the language in use. English: Localization_en.inc, made by tools/i18n_qt.py
// from tools/i18n/app_en.tsv (shared with the macOS app) and tools/i18n/qt_en.tsv (texts of this app only).
// "%@" in a text: the values, in order ("%1$@" … in another order).
#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

class I18n : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString choice READ choice NOTIFY choiceChanged)       // "system", "ja", "en" (menu)
    Q_PROPERTY(bool english READ english CONSTANT)                      // in use (decided at start)
    Q_PROPERTY(QString code READ code CONSTANT)                         // "ja" / "en"
public:
    static I18n& instance();

    // decides the language at start (setting or the system's) and sets the core's (as_set_language)
    static void start();

    Q_INVOKABLE QString t(const QString& japanese, const QVariantList& args = {}) const;
    QString choice() const;
    bool english() const { return english_; }
    QString code() const { return english_ ? QStringLiteral("en") : QStringLiteral("ja"); }
    // chosen in the menu: takes effect at the next start
    // sentences translated one by one, joined (Japanese: as they are; English: with a space between)
    Q_INVOKABLE QString join(const QStringList& translated) const;
    Q_INVOKABLE void choose(const QString& choice);
    Q_INVOKABLE void restart();

    static QString fill(const QString& text, const QVariantList& args);

signals:
    void choiceChanged();

private:
    I18n() = default;
    bool english_ = false;
};

// a text of the app in the language in use: L("…%@…", value, …)
QString L(const char* japanese);
template <typename... A>
QString L(const char* japanese, const A&... args) {
    return I18n::instance().t(QString::fromUtf8(japanese), QVariantList{QVariant::fromValue(args)...});
}
// a text of the core (categories of the processes …) in the language in use
QString coreText(const QString& s);
