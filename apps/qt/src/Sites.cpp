#include "Sites.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>
#include <QUuid>
#include <cmath>
#include <limits>

#include "I18n.h"

QString ObservingSite::latitudeText() const {
    return QStringLiteral("%1 %2°").arg(latitude >= 0 ? L("北緯") : L("南緯")).arg(std::fabs(latitude), 0, 'f', 4);
}

QString ObservingSite::longitudeText() const {
    return QStringLiteral("%1 %2°").arg(longitude >= 0 ? L("東経") : L("西経")).arg(std::fabs(longitude), 0, 'f', 4);
}

QString ObservingSite::summary() const {
    QString s = latitudeText() + QStringLiteral("  ") + longitudeText();
    if (elevation != 0) s += L("  標高 %@ m", QString::number(elevation, 'f', 0));
    return s;
}

QVariantMap ObservingSite::toMap() const {
    return {{"id", id},
            {"name", name},
            {"latitude", latitude},
            {"longitude", longitude},
            {"elevation", elevation},
            {"note", note},
            {"latitudeText", latitudeText()},
            {"longitudeText", longitudeText()},
            {"summary", summary()}};
}

ObservingSite ObservingSite::fromMap(const QVariantMap& m) {
    ObservingSite s;
    s.id = m.value("id").toString();
    s.name = m.value("name").toString();
    s.latitude = m.value("latitude").toDouble();
    s.longitude = m.value("longitude").toDouble();
    s.elevation = m.value("elevation").toDouble();
    s.note = m.value("note").toString();
    return s;
}

namespace {
ObservingSite defaultSite() {
    ObservingSite s;
    s.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper();
    s.name = L("東京");
    s.latitude = 35.6812;
    s.longitude = 139.7671;
    s.elevation = 40;
    return s;
}
}  // namespace

Sites& Sites::instance() {
    static Sites* s = new Sites();
    return *s;
}

Sites::Sites() {
    QSettings st;
    const QJsonArray a = QJsonDocument::fromJson(st.value(QStringLiteral("sites/list")).toByteArray()).array();
    for (const QJsonValue& v : a) {
        ObservingSite s = ObservingSite::fromMap(v.toObject().toVariantMap());
        if (s.id.isEmpty()) s.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper();
        sites_.push_back(s);
    }
    if (sites_.isEmpty()) sites_.push_back(defaultSite());
    currentId_ = st.value(QStringLiteral("sites/current")).toString();
    if (currentIndex() < 0) currentId_ = sites_.first().id;
}

void Sites::save() const {
    QJsonArray a;
    for (const ObservingSite& s : sites_) {
        a.append(QJsonObject{{"id", s.id},
                             {"name", s.name},
                             {"latitude", s.latitude},
                             {"longitude", s.longitude},
                             {"elevation", s.elevation},
                             {"note", s.note}});
    }
    QSettings st;
    st.setValue(QStringLiteral("sites/list"), QJsonDocument(a).toJson(QJsonDocument::Compact));
    st.setValue(QStringLiteral("sites/current"), currentId_);
}

ObservingSite Sites::current() const {
    const int i = currentIndex();
    return i >= 0 ? sites_[i] : sites_.first();
}

QVariantList Sites::sites() const {
    QVariantList out;
    for (const ObservingSite& s : sites_) out << s.toMap();
    return out;
}

int Sites::currentIndex() const {
    for (int i = 0; i < sites_.size(); ++i)
        if (sites_[i].id == currentId_) return i;
    return -1;
}

void Sites::setCurrentIndex(int i) {
    if (i < 0 || i >= sites_.size() || sites_[i].id == currentId_) return;
    currentId_ = sites_[i].id;
    save();
    emit changed();
}

void Sites::add(const QVariantMap& site) {
    ObservingSite s = ObservingSite::fromMap(site);
    s.id = QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper();
    if (s.name.trimmed().isEmpty()) s.name = L("新しい場所");
    // a name not used yet
    QString name = s.name;
    for (int k = 2;; ++k) {
        bool used = false;
        for (const ObservingSite& o : sites_) used = used || o.name == name;
        if (!used) break;
        name = s.name + QStringLiteral(" %1").arg(k);
    }
    s.name = name;
    sites_.push_back(s);
    currentId_ = s.id;
    save();
    emit changed();
}

void Sites::update(int index, const QVariantMap& site) {
    if (index < 0 || index >= sites_.size()) return;
    ObservingSite s = ObservingSite::fromMap(site);
    s.id = sites_[index].id;
    if (s.name.trimmed().isEmpty()) s.name = L("名前のない場所");
    s.latitude = std::max(-90.0, std::min(90.0, s.latitude));
    while (s.longitude > 180) s.longitude -= 360;
    while (s.longitude < -180) s.longitude += 360;
    sites_[index] = s;
    save();
    emit changed();
}

void Sites::remove(int index) {
    if (sites_.size() <= 1 || index < 0 || index >= sites_.size()) return;
    const bool wasCurrent = sites_[index].id == currentId_;
    sites_.removeAt(index);
    if (wasCurrent) currentId_ = sites_.first().id;
    save();
    emit changed();
}

double Sites::parseAngle(const QString& text, bool latitude) const {
    QString t = text.toUpper().trimmed();
    double sign = 1;
    const std::pair<const char*, double> marks[] = {{"S", -1.0}, {"W", -1.0}, {"南", -1.0}, {"西", -1.0},  // i18n: key
                                                    {"N", 1.0},  {"E", 1.0},  {"北", 1.0},  {"東", 1.0}};  // i18n: key
    for (const auto& m : marks) {
        const QString k = QString::fromUtf8(m.first);
        if (t.contains(k)) {
            sign = m.second;
            t.replace(k, QStringLiteral(" "));
        }
    }
    for (const char* c : {"緯", "経", "度", "°", "′", "'", "″", "\"", ":", "分", "秒", ","})  // i18n: key
        t.replace(QString::fromUtf8(c), QStringLiteral(" "));
    t = t.trimmed();
    if (t.startsWith(QLatin1Char('-')) || t.startsWith(QChar(0x2212))) {
        sign = -sign;
        t.remove(0, 1);
    }
    const QStringList parts = t.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    const double nan = std::numeric_limits<double>::quiet_NaN();
    if (parts.isEmpty() || parts.size() > 3) return nan;
    double v = 0, unit = 1;
    for (const QString& p : parts) {
        bool ok = false;
        const double x = p.toDouble(&ok);
        if (!ok) return nan;
        v += x / unit;
        unit *= 60;
    }
    v *= sign;
    if (std::fabs(v) > (latitude ? 90 : 180)) return nan;
    return v;
}
