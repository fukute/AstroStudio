// Observing sites (ObservingSites of the macOS app): where the sky is seen from — polar alignment, the FITS
// headers of the live stack, the camera simulator. Kept in the settings and shared by the screens. QML: Sites.
#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

struct ObservingSite {
    QString id;  // a UUID
    QString name;
    double latitude = 0;   // degrees, north +
    double longitude = 0;  // degrees, east +
    double elevation = 0;  // metres
    QString note;

    QString latitudeText() const;
    QString longitudeText() const;
    QString summary() const;
    QVariantMap toMap() const;
    static ObservingSite fromMap(const QVariantMap& m);
};

class Sites : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList sites READ sites NOTIFY changed)
    Q_PROPERTY(int currentIndex READ currentIndex WRITE setCurrentIndex NOTIFY changed)
    Q_PROPERTY(QVariantMap current READ currentMap NOTIFY changed)
public:
    static Sites& instance();
    ObservingSite current() const;
    QVariantList sites() const;
    int currentIndex() const;
    void setCurrentIndex(int i);
    QVariantMap currentMap() const { return current().toMap(); }

    // a new site becomes the current one
    Q_INVOKABLE void add(const QVariantMap& site);
    Q_INVOKABLE void update(int index, const QVariantMap& site);
    Q_INVOKABLE void remove(int index);  // (the last one stays)
    Q_INVOKABLE QString summary(const QVariantMap& site) const { return ObservingSite::fromMap(site).summary(); }
    // "35.6812" / "35°40′52″N" / "N 35 40 52" / "-35.5" -> degrees (NaN when it cannot be read)
    Q_INVOKABLE double parseAngle(const QString& text, bool latitude) const;

signals:
    void changed();

private:
    Sites();
    void save() const;
    QVector<ObservingSite> sites_;
    QString currentId_;
};
