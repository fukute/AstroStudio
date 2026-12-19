#include "MapService.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrlQuery>
#include <atomic>
#include <cmath>

#include "AstroCore.h"
#include "I18n.h"

namespace {

// a request of the app: its User-Agent (tile and search services ask to be told who asks)
class AstroNetworkAccessManager : public QNetworkAccessManager {
public:
    using QNetworkAccessManager::QNetworkAccessManager;

protected:
    QNetworkReply* createRequest(Operation op, const QNetworkRequest& original, QIODevice* data) override {
        QNetworkRequest r(original);
        r.setHeader(QNetworkRequest::UserAgentHeader, astroUserAgent());
        return QNetworkAccessManager::createRequest(op, r, data);
    }
};

const char* const kIchiran = "https://maps.gsi.go.jp/development/ichiran.html";

double distanceKm(double lat1, double lon1, double lat2, double lon2) {
    const double r = 3.14159265358979323846 / 180;
    const double a = std::sin((lat2 - lat1) * r / 2), b = std::sin((lon2 - lon1) * r / 2);
    const double h = a * a + std::cos(lat1 * r) * std::cos(lat2 * r) * b * b;
    return 2 * 6371.0 * std::asin(std::min(1.0, std::sqrt(h)));
}

}  // namespace

QString astroUserAgent() {
    // the number of "AstroStudio core 0.5.0 (processing: tone)"
    static const QString version = QRegularExpression(QStringLiteral("\\d+(\\.\\d+)+")).match(QString::fromUtf8(as_version())).captured(0);
    return QStringLiteral("AstroStudio/%1 (+https://github.com/fukute/AstroStudio)").arg(version);
}

QNetworkAccessManager* AstroNetworkFactory::create(QObject* parent) {
    auto* nam = new AstroNetworkAccessManager(parent);
    // the map tiles are kept on disk (each network of the engine has its own folder: a cache is not shared)
    static std::atomic<int> count{0};
    auto* cache = new QNetworkDiskCache(nam);
    cache->setCacheDirectory(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                             QStringLiteral("/network/%1").arg(count++));
    cache->setMaximumCacheSize(qint64(200) << 20);
    nam->setCache(cache);
    return nam;
}

MapService& MapService::instance() {
    static MapService* s = new MapService();
    return *s;
}

MapService::MapService() {
    net_ = new AstroNetworkAccessManager(this);
    style_ = QSettings().value(QStringLiteral("map/style"), QStringLiteral("std")).toString();
    if (style_ != QLatin1String("pale") && style_ != QLatin1String("photo")) style_ = QStringLiteral("std");
}

QVariantList MapService::styles() const {
    return {QVariantMap{{"id", "std"}, {"name", L("標準地図")}}, QVariantMap{{"id", "pale"}, {"name", L("淡色地図")}},
            QVariantMap{{"id", "photo"}, {"name", L("写真")}}};
}

void MapService::setStyle(const QString& s) {
    if (s == style_ || (s != QLatin1String("std") && s != QLatin1String("pale") && s != QLatin1String("photo"))) return;
    style_ = s;
    QSettings().setValue(QStringLiteral("map/style"), s);
    emit styleChanged();
}

QString MapService::tileUrl() const {
    const QString test = qEnvironmentVariable("ASTRO_MAP_TILES");
    if (!test.isEmpty()) return test;
    if (style_ == QLatin1String("photo")) return QStringLiteral("https://cyberjapandata.gsi.go.jp/xyz/seamlessphoto/{z}/{x}/{y}.jpg");
    return QStringLiteral("https://cyberjapandata.gsi.go.jp/xyz/%1/{z}/{x}/{y}.png").arg(style_);
}

QString MapService::attribution() const {
    return L("出典：") + QStringLiteral("<a href=\"%1\">%2</a>").arg(QString::fromLatin1(kIchiran), L("地理院タイル"));
}

// the credits the tile list asks for besides 国土地理院 (the small scales and the world; as written there)
QString MapService::credits() const {
    QStringList c;
    if (style_ == QLatin1String("photo")) {
        c << QStringLiteral("Images on 世界衛星モザイク画像 obtained from site https://lpdaac.usgs.gov/data_access maintained by the "  // i18n: key
                            "NASA Land Processes Distributed Active Archive Center (LP DAAC), USGS/Earth Resources Observation "
                            "and Science (EROS) Center, Sioux Falls, South Dakota, (Year). Source of image data product.")
          << QStringLiteral("データソース：Landsat8画像（GSI,TSIC,GEO Grid/AIST）, Landsat8画像（courtesy of the U.S. Geological "  // i18n: key
                            "Survey）, 海底地形（GEBCO）")  // i18n: key
          << QStringLiteral("GRUS画像（© Axelspace）");  // i18n: key
    } else {
        c << QStringLiteral("Shoreline data is derived from: United States. National Imagery and Mapping Agency. \"Vector Map "
                            "Level 0 (VMAP0).\" Bethesda, MD: Denver, CO: The Agency; USGS Information Services, 1997.");
        if (style_ == QLatin1String("std"))
            c << QStringLiteral("The bathymetric contours are derived from those contained within the GEBCO Digital Atlas, "
                                "published by the BODC on behalf of IOC and IHO (2003) (https://www.gebco.net)")
              << QStringLiteral("海上保安庁許可第292502号（水路業務法第25条に基づく類似刊行物）");  // i18n: key
    }
    return c.join(QLatin1Char('\n'));
}

QString MapService::searchSource() const { return L("検索：国土地理院（日本の地名・住所）"); }

void MapService::clearResults() {
    if (results_.isEmpty() && message_.isEmpty()) return;
    results_.clear();
    message_.clear();
    emit searchChanged();
}

void MapService::search(const QString& text, double nearLat, double nearLon) {
    const QString q = text.simplified();
    if (q.isEmpty() || busy_) return;
    results_.clear();
    message_.clear();
    // coordinates: "35.36, 138.73" (north / east +)
    static const QRegularExpression coords(QStringLiteral("^([-+]?\\d+(?:\\.\\d+)?)\\s*[,、\\s]\\s*([-+]?\\d+(?:\\.\\d+)?)$"));  // i18n: key
    const auto m = coords.match(q);
    if (m.hasMatch()) {
        const double lat = m.captured(1).toDouble(), lon = m.captured(2).toDouble();
        if (std::fabs(lat) <= 90 && std::fabs(lon) <= 180) {
            results_ << QVariantMap{{"name", L("緯度・経度")},
                                    {"detail", QStringLiteral("%1, %2").arg(lat, 0, 'f', 6).arg(lon, 0, 'f', 6)},
                                    {"latitude", lat},
                                    {"longitude", lon}};
            emit searchChanged();
            return;
        }
    }
    QString base = qEnvironmentVariable("ASTRO_MAP_SEARCH");  // (tests: another server)
    if (base.isEmpty()) base = QStringLiteral("https://msearch.gsi.go.jp/address-search/AddressSearch");
    QUrl url(base);
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("q"), q);
    url.setQuery(query);
    QNetworkRequest req(url);
    req.setTransferTimeout(15000);
    // not faster than one a second (a service given for free)
    const int wait = last_.isValid() ? int(std::max<qint64>(0, 1000 - last_.elapsed())) : 0;
    busy_ = true;
    auto start = [this, req, nearLat, nearLon]() {
        last_.start();
        reply_ = net_->get(req);
        emit searchChanged();
        connect(reply_, &QNetworkReply::finished, this, [this, r = reply_.data(), nearLat, nearLon]() {
            r->deleteLater();
            reply_ = nullptr;
            busy_ = false;
            message_.clear();
            if (r->error() != QNetworkReply::NoError) {
                message_ = L("検索できませんでした（%@）。緯度・経度を直接入力するか、地図をクリックしてください", r->errorString());
                emit searchChanged();
                return;
            }
            const QJsonArray a = QJsonDocument::fromJson(r->readAll()).array();
            for (const QJsonValue& v : a) {
                const QJsonObject o = v.toObject();
                const QJsonArray c = o.value("geometry").toObject().value("coordinates").toArray();
                if (c.size() < 2) continue;
                const double lon = c.at(0).toDouble(), lat = c.at(1).toDouble();
                const QString title = o.value("properties").toObject().value("title").toString();
                if (title.isEmpty()) continue;
                const double km = distanceKm(nearLat, nearLon, lat, lon);
                results_ << QVariantMap{{"name", title},
                                        {"detail", QStringLiteral("%1, %2  ·  %3")
                                                       .arg(lat, 0, 'f', 4)
                                                       .arg(lon, 0, 'f', 4)
                                                       .arg(km < 10 ? L("%@ km", QString::number(km, 'f', 1))
                                                                    : L("%@ km", QString::number(km, 'f', 0)))},
                                        {"latitude", lat},
                                        {"longitude", lon}};
                if (results_.size() >= 30) break;
            }
            if (results_.isEmpty()) message_ = L("見つかりませんでした（日本の地名・住所を探します）");
            emit searchChanged();
        });
    };
    emit searchChanged();
    if (wait > 0) QTimer::singleShot(wait, this, start);
    else start();
}
