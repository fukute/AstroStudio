// Cameras through the core (ZWO ASI SDK, Player One SDK, INDI, the simulator): CameraDevice of the macOS app. Shared by the live
// stack and polar alignment. Open cameras are thread safe in the core; take exposures from one thread at a time.
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <functional>
#include <memory>

#include "CoreBridge.h"

struct CameraItem {
    QString id, name, driver;
    int width = 0, height = 0;
    bool color = false;
    QString bayer;
    double pixelSize = 0;
    int bits = 0;
    bool cooler = false;
    QString note;

    static CameraItem fromJson(const QJsonObject& o);
    QString driverLabel() const;
    QString description() const;  // "4144×2822  カラー（RGGB）  4.63 µm  14 bit  冷却"
    QVariantMap toMap() const;
};

struct CameraListing {
    QVector<CameraItem> cameras;
    QStringList notes;
};

struct CameraControl {
    QString id, name;
    double min = 0, max = 0, step = 0, value = 0;
    bool writable = false;
    QStringList choices;
    QString unit, help;
    bool isSwitch() const { return choices.isEmpty() && min == 0 && max == 1 && step >= 1; }
    QVariantMap toMap() const;
};

class CameraDevice {
public:
    ~CameraDevice();
    // the drivers' settings: the INDI server, the ZWO and Player One SDKs, the site (the simulator, FITS headers)
    static void configure(bool indi, const QString& host, int port, const QStringList& zwoLibraries,
                          const QStringList& playerOneLibraries, double latitude,
                          double longitude);
    static CameraListing list();  // (may take a moment: USB, the INDI server)
    static std::shared_ptr<CameraDevice> open(const CameraItem& item, QString* error);

    const CameraItem& item() const { return item_; }
    QVector<CameraControl> controls() const;
    bool set(const QString& control, double value, QString* error);
    // one exposure, waited for (the calling thread); cancelled() is asked while waiting. A cancelled exposure
    // returns null with *wasCancelled set.
    CoreImage capture(double seconds, bool dark, const std::function<bool()>& cancelled,
                      const std::function<void(double)>& progress, QString* error, bool* wasCancelled);
    void abort();

    // FITS keywords written with a frame (OFFSET, SITELAT …; IMAGETYP / FILTER / INSTRUME set those fields)
    static void setFitsCard(const CoreImage& image, const QString& key, const QString& value);
    static QString secondsText(double s);  // 0.001 / 0.25 / 2.5 / 30

private:
    CameraDevice(ASCamera* h, CameraItem item) : handle_(h), item_(std::move(item)) {}
    ASCamera* handle_;
    CameraItem item_;
};
