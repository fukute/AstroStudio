#include "I18n.h"

#include <QCoreApplication>
#include <QHash>
#include <QLocale>
#include <QtCore/qtcore-config.h>
#if QT_CONFIG(process)
#include <QProcess>
#endif
#include <QSettings>

#include "AstroCore.h"

namespace {

struct Entry {
    const char* ja;
    const char* en;
};

const Entry kEnglish[] = {
#include "Localization_en.inc"
    {nullptr, nullptr}};

const QHash<QString, QString>& englishTable() {
    static const QHash<QString, QString> table = [] {
        QHash<QString, QString> t;
        for (const Entry* e = kEnglish; e->ja; ++e) t.insert(QString::fromUtf8(e->ja), QString::fromUtf8(e->en));
        return t;
    }();
    return table;
}

const char* kSettingsKey = "language";

}  // namespace

I18n& I18n::instance() {
    static I18n* i = new I18n();
    return *i;
}

void I18n::start() {
    I18n& i = instance();
    const QString c = i.choice();
    if (c == QLatin1String("ja")) {
        i.english_ = false;
    } else if (c == QLatin1String("en")) {
        i.english_ = true;
    } else {
        const QStringList langs = QLocale::system().uiLanguages();
        i.english_ = langs.isEmpty() || !langs.first().startsWith(QLatin1String("ja"));
    }
    as_set_language(i.english_ ? "en" : "ja");
}

QString I18n::choice() const {
    QSettings s;
    return s.value(kSettingsKey, QStringLiteral("system")).toString();
}

void I18n::choose(const QString& c) {
    QSettings s;
    s.setValue(kSettingsKey, c);
    emit choiceChanged();
}

void I18n::restart() {
#if QT_CONFIG(process)
    QProcess::startDetached(QCoreApplication::applicationFilePath(), QCoreApplication::arguments().mid(1));
#endif
    QCoreApplication::quit();  // (iOS, Android: the user opens the app again)
}

QString I18n::t(const QString& japanese, const QVariantList& args) const {
    QString text = japanese;
    if (english_) {
        const auto& table = englishTable();
        const auto it = table.constFind(japanese);
        if (it != table.constEnd()) text = it.value();
    }
    return args.isEmpty() ? text : fill(text, args);
}

QString I18n::fill(const QString& t, const QVariantList& args) {
    QString out;
    out.reserve(t.size() + 16);
    int next = 0;
    for (int i = 0; i < t.size(); ++i) {
        if (t[i] == QLatin1Char('%') && i + 1 < t.size()) {
            if (t[i + 1] == QLatin1Char('@')) {
                if (next < args.size()) out += args[next].toString();
                ++next;
                ++i;
                continue;
            }
            int j = i + 1, n = 0;
            while (j < t.size() && t[j].isDigit()) n = n * 10 + t[j++].digitValue();
            if (j > i + 1 && j + 1 < t.size() && t[j] == QLatin1Char('$') && t[j + 1] == QLatin1Char('@')) {
                if (n >= 1 && n <= args.size()) out += args[n - 1].toString();
                i = j + 1;
                continue;
            }
        }
        out += t[i];
    }
    return out;
}

QString L(const char* japanese) { return I18n::instance().t(QString::fromUtf8(japanese)); }

QString coreText(const QString& s) {
    const QByteArray u = s.toUtf8();
    return QString::fromUtf8(as_translate(u.constData()));
}

QString I18n::join(const QStringList& translated) const {
    if (!english()) return translated.join(QString());
    QString out;
    for (const QString& part : translated) {
        const QString t = part.trimmed();
        if (t.isEmpty()) continue;
        if (!out.isEmpty() && !part.startsWith(QLatin1Char('\n'))) out += QLatin1Char(' ');
        out += part.startsWith(QLatin1Char('\n')) ? QStringLiteral("\n") + t : t;
    }
    return out;
}
