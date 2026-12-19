// The map of the observing sites (SiteMapView / MKLocalSearch of the macOS app): the tiles of 地理院タイル
// (国土地理院: real-time use in software needs only the credit) and the place / address search of 国土地理院
// (Japan). QML: Maps. The network of the QML engine gets the app's User-Agent and a disk cache for the tiles.
#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QQmlNetworkAccessManagerFactory>
#include <QString>
#include <QVariantList>

class QNetworkAccessManager;
class QNetworkReply;

// "AstroStudio/0.5.0 (+https://github.com/fukute/AstroStudio)"
QString astroUserAgent();

// the network of the QML engine (map tiles): the User-Agent of the app, a disk cache
class AstroNetworkFactory : public QQmlNetworkAccessManagerFactory {
public:
    QNetworkAccessManager* create(QObject* parent) override;
};

class MapService : public QObject {
    Q_OBJECT
    // the kinds of map: id, name (地理院タイル: 標準地図, 淡色地図, 写真)
    Q_PROPERTY(QVariantList styles READ styles CONSTANT)
    Q_PROPERTY(QString style READ style WRITE setStyle NOTIFY styleChanged)
    // https://…/{z}/{x}/{y}.png (ASTRO_MAP_TILES: another server, for tests)
    Q_PROPERTY(QString tileUrl READ tileUrl NOTIFY styleChanged)
    Q_PROPERTY(int minZoom READ minZoom CONSTANT)
    Q_PROPERTY(int maxZoom READ maxZoom NOTIFY styleChanged)
    Q_PROPERTY(QString attribution READ attribution NOTIFY styleChanged)  // rich text with the link
    Q_PROPERTY(QString credits READ credits NOTIFY styleChanged)          // the other sources of the tiles
    // the search
    Q_PROPERTY(bool searching READ searching NOTIFY searchChanged)
    Q_PROPERTY(QVariantList results READ results NOTIFY searchChanged)  // name, detail, latitude, longitude
    Q_PROPERTY(QString searchMessage READ searchMessage NOTIFY searchChanged)
    Q_PROPERTY(QString searchSource READ searchSource CONSTANT)
public:
    static MapService& instance();

    QVariantList styles() const;
    QString style() const { return style_; }
    void setStyle(const QString& s);
    QString tileUrl() const;
    int minZoom() const { return 2; }
    int maxZoom() const { return 18; }
    QString attribution() const;
    QString credits() const;

    bool searching() const { return busy_; }
    QVariantList results() const { return results_; }
    QString searchMessage() const { return message_; }
    QString searchSource() const;

    // a place name or an address ("富士山 五合目", "長野県南佐久郡南牧村"), or coordinates ("35.36, 138.73");
    // each result with its distance from (nearLat, nearLon)
    Q_INVOKABLE void search(const QString& text, double nearLat, double nearLon);
    Q_INVOKABLE void clearResults();

signals:
    void styleChanged();
    void searchChanged();

private:
    MapService();
    QString style_;
    QNetworkAccessManager* net_ = nullptr;
    QPointer<QNetworkReply> reply_;
    bool busy_ = false;
    QVariantList results_;
    QString message_;
    QElapsedTimer last_;  // (one search at a time, not faster than one a second)
};
