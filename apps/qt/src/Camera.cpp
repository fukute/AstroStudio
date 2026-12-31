#include "Camera.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSettings>
#include <QThread>

#include "I18n.h"
#include "Sites.h"

namespace {
QString takeString(char* p) {
    if (!p) return {};
    QString s = QString::fromUtf8(p);
    as_string_free(p);
    return s;
}
}  // namespace

CameraItem CameraItem::fromJson(const QJsonObject& o) {
    CameraItem c;
    c.id = o.value("id").toString();
    c.name = o.value("name").toString(c.id);
    c.driver = o.value("driver").toString();
    c.width = o.value("width").toInt();
    c.height = o.value("height").toInt();
    c.color = o.value("color").toDouble() != 0 || o.value("color").toBool();
    c.bayer = o.value("bayer").toString();
    c.pixelSize = o.value("pixelSize").toDouble();
    c.bits = o.value("bits").toInt();
    c.cooler = o.value("cooler").toDouble() != 0 || o.value("cooler").toBool();
    c.note = o.value("note").toString();
    return c;
}

QString CameraItem::driverLabel() const {
    if (driver == QLatin1String("zwo")) return QStringLiteral("ZWO");
    if (driver == QLatin1String("indi")) return QStringLiteral("INDI");
    if (driver == QLatin1String("simulator")) return L("シミュレーター");
    return driver;
}

QString CameraItem::description() const {
    if (width <= 0 || height <= 0) return (L("大きさなどは接続するとわかります") + QLatin1Char('\n') + note).trimmed();
    QString t = QStringLiteral("%1×%2  ").arg(width).arg(height) +
                (color ? L("カラー") + (bayer.isEmpty() ? QString() : L("（%@）", bayer)) : L("モノクロ"));
    if (pixelSize > 0) t += QStringLiteral("  %1 µm").arg(pixelSize, 0, 'f', 2);
    if (bits > 0) t += QStringLiteral("  %1 bit").arg(bits);
    if (cooler) t += L("  冷却");
    if (!note.isEmpty()) t += QLatin1Char('\n') + note;
    return t;
}

QVariantMap CameraItem::toMap() const {
    return {{"id", id},       {"name", name},         {"driver", driver},   {"driverLabel", driverLabel()},
            {"width", width}, {"height", height},     {"color", color},     {"bayer", bayer},
            {"bits", bits},   {"pixelSize", pixelSize}, {"cooler", cooler}, {"note", note},
            {"description", description()}, {"label", name + QStringLiteral("  ·  ") + driverLabel()}};
}

QVariantMap CameraControl::toMap() const {
    return {{"id", id},       {"name", name},       {"min", min},           {"max", max},
            {"step", step},   {"value", value},     {"writable", writable}, {"choices", choices},
            {"unit", unit},   {"help", help},       {"isSwitch", isSwitch()}};
}

CameraDevice::~CameraDevice() {
    if (handle_) as_camera_close(handle_);
}

void CameraDevice::configure() {
    const QSettings st;
    const auto files = [&st](const char* key) {
        const QString f = st.value(QLatin1String(key)).toString();
        return f.isEmpty() ? QJsonArray() : QJsonArray{f};
    };
    const ObservingSite site = Sites::instance().current();
    const QJsonObject o{{"indi", st.value(QStringLiteral("indi/enabled"), false).toBool() ? 1 : 0},
                        {"indiHost", st.value(QStringLiteral("indi/host"), QStringLiteral("localhost")).toString()},
                        {"indiPort", st.value(QStringLiteral("indi/port"), 7624).toInt()},
                        {"alpaca", st.value(QStringLiteral("alpaca/enabled"), false).toBool() ? 1 : 0},
                        {"alpacaHost", st.value(QStringLiteral("alpaca/host")).toString().trimmed()},
                        {"alpacaPort", st.value(QStringLiteral("alpaca/port"), 11111).toInt()},
                        {"zwoLibraries", files("zwo/library")},
                        {"playerOneLibraries", files("playerone/library")},
                        {"sdkFolders", files("sdk/folder")},
                        {"latitude", site.latitude},
                        {"longitude", site.longitude}};
    as_camera_configure(QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
}

bool CameraDevice::setup(const QString& id, QString* error) {
    char err[512] = {0};
    if (as_camera_setup(id.toUtf8().constData(), err, sizeof err) == 1) return true;
    if (error) *error = QString::fromUtf8(err);
    return false;
}

CameraListing CameraDevice::list() {
    CameraListing out;
    const QJsonObject o = QJsonDocument::fromJson(takeString(as_camera_list()).toUtf8()).object();
    for (const QJsonValue& v : o.value("cameras").toArray()) {
        CameraItem c = CameraItem::fromJson(v.toObject());
        if (!c.id.isEmpty()) out.cameras.push_back(c);
    }
    for (const QJsonValue& v : o.value("notes").toArray()) out.notes << v.toString();
    return out;
}

std::shared_ptr<CameraDevice> CameraDevice::open(const CameraItem& item, QString* error) {
    char err[512] = {0};
    ASCamera* h = as_camera_open(item.id.toUtf8().constData(), err, sizeof err);
    if (!h) {
        if (error) *error = err[0] ? QString::fromUtf8(err) : L("カメラを開けません");
        return nullptr;
    }
    // the size etc. as the camera reports it once open
    CameraItem it = item;
    const QJsonObject info = QJsonDocument::fromJson(takeString(as_camera_info(h)).toUtf8()).object();
    if (!info.value("id").toString().isEmpty()) it = CameraItem::fromJson(info);
    return std::shared_ptr<CameraDevice>(new CameraDevice(h, it));
}

QVector<CameraControl> CameraDevice::controls() const {
    QVector<CameraControl> out;
    const QJsonArray a = QJsonDocument::fromJson(takeString(as_camera_controls(handle_)).toUtf8()).array();
    for (const QJsonValue& v : a) {
        const QJsonObject c = v.toObject();
        CameraControl k;
        k.id = c.value("id").toString();
        if (k.id.isEmpty()) continue;
        k.name = c.value("name").toString(k.id);
        k.min = c.value("min").toDouble();
        k.max = c.value("max").toDouble();
        k.step = c.value("step").toDouble();
        k.value = c.value("value").toDouble();
        k.writable = c.value("writable").toDouble() != 0 || c.value("writable").toBool();
        for (const QJsonValue& x : c.value("choices").toArray()) k.choices << x.toString();
        k.unit = c.value("unit").toString();
        k.help = c.value("help").toString();
        out.push_back(k);
    }
    return out;
}

bool CameraDevice::set(const QString& control, double value, QString* error) {
    char err[512] = {0};
    if (as_camera_set(handle_, control.toUtf8().constData(), value, err, sizeof err) == 1) return true;
    if (error) *error = QString::fromUtf8(err);
    return false;
}

void CameraDevice::abort() { as_camera_abort(handle_); }

CoreImage CameraDevice::capture(double seconds, bool dark, const std::function<bool()>& cancelled,
                                const std::function<void(double)>& progress, QString* error, bool* wasCancelled) {
    if (wasCancelled) *wasCancelled = false;
    char err[512] = {0};
    if (as_camera_start(handle_, seconds, dark ? 1 : 0, err, sizeof err) != 1) {
        if (error) *error = QString::fromUtf8(err);
        return nullptr;
    }
    QElapsedTimer started;
    started.start();
    for (;;) {
        if (cancelled && cancelled()) {
            abort();
            if (wasCancelled) *wasCancelled = true;
            return nullptr;
        }
        double p = 0;
        err[0] = 0;
        const int state = as_camera_state(handle_, &p, err, sizeof err);
        if (state == 3) {  // ready
            err[0] = 0;
            CoreImage img = wrapImage(as_camera_download(handle_, err, sizeof err));
            if (!img && error) *error = err[0] ? QString::fromUtf8(err) : L("画像を受け取れません");
            return img;
        }
        if (state == 4 || state == 0) {  // failed / idle
            if (error) *error = err[0] ? QString::fromUtf8(err) : L("撮影できませんでした");
            return nullptr;
        }
        if (progress) progress(p);
        if (started.elapsed() > qint64((seconds + 120) * 1000)) {
            abort();
            if (error) *error = L("カメラが応答しません（露出の後 2 分）");
            return nullptr;
        }
        QThread::msleep(seconds < 0.5 ? 10 : 50);
    }
}

void CameraDevice::setFitsCard(const CoreImage& image, const QString& key, const QString& value) {
    if (image) as_image_set_fits_card(image.get(), key.toUtf8().constData(), value.toUtf8().constData());
}

QString CameraDevice::secondsText(double v) {
    return v >= 10 ? QString::number(v, 'f', 0)
           : v >= 1 ? QString::number(v, 'f', 1)
           : v >= 0.01 ? QString::number(v, 'f', 2)
                       : QString::number(v, 'f', 4);
}
