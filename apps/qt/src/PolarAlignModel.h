// 極軸合わせ (PolarAlignModel of the macOS app): the polar camera's frames are plate solved near the pole; the RA
// axis is found by turning the mount (or taken from the last time) and the error is shown live while the bolts are
// turned. Also the pole star's place for a polar scope reticle, and the drift method with the main telescope's
// camera. QML: Polar (the picture: image://polar/<serial>).
#pragma once

#include <QImage>
#include <QJsonObject>
#include <QMutex>
#include <QObject>
#include <QPointF>
#include <QQuickImageProvider>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <memory>
#include <optional>

#include "Camera.h"
#include "CoreBridge.h"

class PolarImages : public QQuickImageProvider {
public:
    PolarImages() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requested) override;
    void set(const QImage& img);

private:
    QMutex lock_;
    QImage image_;
};

class PolarAlignModel : public QObject {
    Q_OBJECT
    // the camera
    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY camerasChanged)
    Q_PROPERTY(QStringList cameraNotes READ cameraNotes NOTIFY camerasChanged)
    Q_PROPERTY(bool listing READ listing NOTIFY camerasChanged)
    Q_PROPERTY(QString cameraId READ cameraId WRITE setCameraId NOTIFY camerasChanged)
    Q_PROPERTY(QVariantMap selectedCamera READ selectedCamera NOTIFY camerasChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY cameraChanged)
    Q_PROPERTY(bool connecting READ connecting NOTIFY cameraChanged)
    Q_PROPERTY(QVariantMap camera READ cameraInfo NOTIFY cameraChanged)
    Q_PROPERTY(bool isSimulator READ isSimulator NOTIFY cameraChanged)
    Q_PROPERTY(QVariantList cameraControls READ cameraControls NOTIFY controlsChanged)
    Q_PROPERTY(QVariantList simulatorControls READ simulatorControls NOTIFY controlsChanged)
    Q_PROPERTY(double exposure READ exposure WRITE setExposure NOTIFY cameraChanged)
    Q_PROPERTY(bool looping READ looping NOTIFY cameraChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    // the method: rotate / reticle / drift
    Q_PROPERTY(QString method READ method WRITE setMethod NOTIFY methodChanged)
    // the picture
    Q_PROPERTY(int pictureSerial READ pictureSerial NOTIFY pictureChanged)
    Q_PROPERTY(int pictureWidth READ pictureWidth NOTIFY pictureChanged)
    Q_PROPERTY(int pictureHeight READ pictureHeight NOTIFY pictureChanged)
    Q_PROPERTY(int frames READ frames NOTIFY pictureChanged)
    Q_PROPERTY(double zoom READ zoom WRITE setZoom NOTIFY viewChanged)
    Q_PROPERTY(bool showStars READ showStars WRITE setShowStars NOTIFY viewChanged)
    // plate solving
    Q_PROPERTY(double fov READ fov WRITE setFov NOTIFY settingsChanged)  // degrees across (0: automatic)
    Q_PROPERTY(bool refraction READ refraction WRITE setRefraction NOTIFY settingsChanged)
    Q_PROPERTY(QVariantMap solution READ solution NOTIFY solutionChanged)
    Q_PROPERTY(bool solved READ solved NOTIFY solutionChanged)
    Q_PROPERTY(bool solving READ solving NOTIFY solutionChanged)
    // the rotation method
    Q_PROPERTY(int step READ step NOTIFY rotateChanged)  // 0 first, 1 second, 2 adjust
    Q_PROPERTY(QVariant turned READ turned NOTIFY rotateChanged)      // degrees (null)
    Q_PROPERTY(QVariant turnedAxis READ turnedAxis NOTIFY rotateChanged)  // {x, y} (null)
    Q_PROPERTY(QVariant axis READ axis NOTIFY rotateChanged)          // {x, y} (null)
    Q_PROPERTY(bool axisFromSaved READ axisFromSaved NOTIFY rotateChanged)
    Q_PROPERTY(QVariantMap savedAxis READ savedAxis NOTIFY rotateChanged)  // {x, y, date} or empty
    Q_PROPERTY(bool turnEnough READ turnEnough NOTIFY rotateChanged)
    Q_PROPERTY(QVariantMap error READ error NOTIFY rotateChanged)  // as_polar_error, or empty
    Q_PROPERTY(QVariantList history READ history NOTIFY rotateChanged)  // the total error of each frame
    Q_PROPERTY(QVariantMap errorQuality READ errorQuality NOTIFY rotateChanged)  // {text, color}
    // the reticle
    Q_PROPERTY(QVariantMap poleStar READ poleStar NOTIFY clockChanged)  // + clock (the face), position {x, y}
    Q_PROPERTY(bool reticleInverted READ reticleInverted WRITE setReticleInverted NOTIFY clockChanged)
    Q_PROPERTY(QString timeText READ timeText NOTIFY clockChanged)
    Q_PROPERTY(bool south READ south NOTIFY clockChanged)
    // the drift method
    Q_PROPERTY(int driftStep READ driftStep NOTIFY driftChanged)  // 0 star, 1 calibrate, 2 measure
    Q_PROPERTY(QVariantList stars READ stars NOTIFY driftChanged)  // detected [{x, y}]
    Q_PROPERTY(QVariant driftStar READ driftStar NOTIFY driftChanged)  // {x, y} (null)
    Q_PROPERTY(bool lost READ lost NOTIFY driftChanged)
    Q_PROPERTY(double driftHA READ driftHA WRITE setDriftHA NOTIFY driftChanged)
    Q_PROPERTY(double driftDec READ driftDec WRITE setDriftDec NOTIFY driftChanged)
    Q_PROPERTY(bool mirrored READ mirrored WRITE setMirrored NOTIFY driftChanged)
    Q_PROPERTY(double manualScale READ manualScale WRITE setManualScale NOTIFY driftChanged)
    Q_PROPERTY(QVariant west READ west NOTIFY driftChanged)  // {x, y} (null)
    Q_PROPERTY(QVariant measuredScale READ measuredScale NOTIFY driftChanged)
    Q_PROPERTY(bool measuring READ measuring NOTIFY driftChanged)
    Q_PROPERTY(QVariantList track READ track NOTIFY driftChanged)  // [{minutes, dec, ra}]
    Q_PROPERTY(QVariant rate READ rate NOTIFY driftChanged)  // ″/min (null)
    Q_PROPERTY(QVariantMap driftEstimate READ driftEstimate NOTIFY driftChanged)  // {alt, az} (absent: unknown)
    Q_PROPERTY(double driftRefraction READ driftRefraction NOTIFY driftChanged)
    Q_PROPERTY(QVariantList measurements READ measurements NOTIFY driftChanged)
    Q_PROPERTY(QVariantMap recordedEstimate READ recordedEstimate NOTIFY driftChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
public:
    explicit PolarAlignModel(QObject* parent = nullptr);
    ~PolarAlignModel() override;
    QQuickImageProvider* imageProvider() const { return images_; }

    QVariantList cameras() const;
    QStringList cameraNotes() const { return listing_.notes; }
    bool listing() const { return listingBusy_; }
    QString cameraId() const { return cameraId_; }
    void setCameraId(const QString& id);
    QVariantMap selectedCamera() const;
    bool connected() const { return bool(camera_); }
    bool connecting() const { return connecting_; }
    QVariantMap cameraInfo() const { return camera_ ? camera_->item().toMap() : QVariantMap(); }
    bool isSimulator() const;
    QVariantList cameraControls() const;
    QVariantList simulatorControls() const;
    double exposure() const { return exposure_; }
    void setExposure(double s);
    bool looping() const { return looping_; }
    double progress() const { return progress_; }
    QString method() const { return method_; }
    void setMethod(const QString& m);
    int pictureSerial() const { return pictureSerial_; }
    int pictureWidth() const { return pictureW_; }
    int pictureHeight() const { return pictureH_; }
    int frames() const { return frames_; }
    double zoom() const { return zoom_; }
    void setZoom(double z);
    bool showStars() const { return showStars_; }
    void setShowStars(bool v);
    double fov() const { return fov_; }
    void setFov(double v);
    bool refraction() const { return refraction_; }
    void setRefraction(bool v);
    QVariantMap solution() const { return solution_.toVariantMap(); }
    bool solved() const { return isSolved(solution_); }
    bool solving() const { return solving_; }
    int step() const { return step_; }
    QVariant turned() const { return turned_ ? QVariant(*turned_) : QVariant(); }
    QVariant turnedAxis() const { return point(turnedAxis_); }
    QVariant axis() const { return point(axis_); }
    bool axisFromSaved() const { return axisFromSaved_; }
    QVariantMap savedAxis() const;
    bool turnEnough() const { return turned_ && std::fabs(*turned_) >= 25; }
    QVariantMap error() const { return error_.toVariantMap(); }
    QVariantList history() const { return history_; }
    QVariantMap errorQuality() const;
    QVariantMap poleStar() const { return poleStar_; }
    bool reticleInverted() const { return reticleInverted_; }
    void setReticleInverted(bool v);
    QString timeText() const;
    bool south() const;
    int driftStep() const { return driftStep_; }
    QVariantList stars() const;
    QVariant driftStar() const { return point(driftStar_); }
    bool lost() const { return lost_; }
    double driftHA() const { return driftHA_; }
    void setDriftHA(double v);
    double driftDec() const { return driftDec_; }
    void setDriftDec(double v);
    bool mirrored() const { return mirrored_; }
    void setMirrored(bool v);
    double manualScale() const { return manualScale_; }
    void setManualScale(double v);
    QVariant west() const { return point(west_); }
    QVariant measuredScale() const { return measuredScale_ ? QVariant(*measuredScale_) : QVariant(); }
    bool measuring() const { return trackStart_.has_value() && driftStep_ == 2; }
    QVariantList track() const;
    QVariant rate() const { return rate_ ? QVariant(*rate_) : QVariant(); }
    QVariantMap driftEstimate() const;
    double driftRefraction() const;
    QVariantList measurements() const;
    QVariantMap recordedEstimate() const;
    QString status() const { return status_.isEmpty() ? linkStatus_ : status_; }

    // the camera
    Q_INVOKABLE void refreshCameras();
    Q_INVOKABLE void connectAndStart();
    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void disconnectCamera();
    Q_INVOKABLE void setControl(const QString& id, double value);
    Q_INVOKABLE QString secondsText(double s) const { return CameraDevice::secondsText(s); }
    // the rotation method
    Q_INVOKABLE void recordFirst();
    Q_INVOKABLE void computeAxis();
    Q_INVOKABLE void restart();
    Q_INVOKABLE void useSavedAxis();
    Q_INVOKABLE void simulatorTurn(double degrees);
    // the drift method
    Q_INVOKABLE void pickStar(double x, double y);
    Q_INVOKABLE void startCalibration();
    Q_INVOKABLE void finishCalibration();
    Q_INVOKABLE void startMeasuring();
    Q_INVOKABLE void recordMeasurement();
    Q_INVOKABLE void clearMeasurements();
    Q_INVOKABLE void resetDrift();
    Q_INVOKABLE void simulatorField(double hourAngle);
    Q_INVOKABLE void simulatorPole();
    // angle texts: 12′34″ / 1°05′ (arcminutes), 3h 12m 05s (degrees)
    Q_INVOKABLE QString arcmin(double minutes, bool sign = true) const;
    Q_INVOKABLE QString hours(double degrees) const;
    Q_INVOKABLE QVariantMap reticlePosition(double hourAngle) const;  // {x, y} on the face (x right, y down)

signals:
    void camerasChanged();
    void cameraChanged();
    void controlsChanged();
    void progressChanged();
    void methodChanged();
    void pictureChanged();
    void viewChanged();
    void settingsChanged();
    void solutionChanged();
    void rotateChanged();
    void clockChanged();
    void driftChanged();
    void statusChanged();

private:
    struct DriftSample {
        double minutes, dec, ra;
    };
    struct DriftMeasurement {
        double hourAngle, dec, rate, minutes;
    };
    struct Star {
        double x, y, peak, fwhm;
    };
    struct Estimate {
        std::optional<double> alt, az;
    };
    template <typename F>
    void onMain(F&& f) {
        QMetaObject::invokeMethod(this, std::forward<F>(f), Qt::QueuedConnection);
    }
    static QVariant point(const std::optional<QPointF>& p) {
        return p ? QVariant(QVariantMap{{"x", p->x()}, {"y", p->y()}}) : QVariant();
    }
    static bool isSolved(const QJsonObject& s) { return s.value("ok").toDouble() != 0 && s.value("wcs").isObject(); }
    void setStatus(const QString& s);
    void configureDrivers();
    void refreshControls();
    double controlValue(const QString& id, double fallback) const;
    void tick();
    void handle(const CoreImage& img, double time);
    void show(const CoreImage& img);
    void solve(const CoreImage& img, double time);
    void solvedFrame(const QJsonObject& r, double time);
    void recomputeError();
    QString axisKey() const;
    void detect(const CoreImage& img, double time);
    void tracked(const QVector<Star>& s, double time);
    QPointF northVector(const QPointF& w) const;
    double scale() const { return manualScale_ > 0 ? manualScale_ : measuredScale_.value_or(1); }
    static std::optional<double> slope(const QVector<DriftSample>& t);
    static Estimate estimate(const QVector<DriftMeasurement>& m, double latitude);

    PolarImages* images_;
    // the camera
    CameraListing listing_;
    bool listingBusy_ = false;
    QString cameraId_;
    std::shared_ptr<CameraDevice> camera_;
    bool connecting_ = false;
    QVector<CameraControl> controls_;
    double exposure_ = 1;
    bool looping_ = false;
    double progress_ = 0;
    QString linkStatus_, status_;
    std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<double>> seconds_ = std::make_shared<std::atomic<double>>(1.0);
    QThreadPool cameraPool_, analysisPool_, renderPool_;
    QTimer controlTimer_, clock_;
    QString method_;
    // the picture
    int pictureSerial_ = 0, pictureW_ = 0, pictureH_ = 0, frames_ = 0;
    bool rendering_ = false;
    CoreImage nextRender_;
    double zoom_ = 1;
    bool showStars_ = true;
    // plate solving
    double fov_ = 0;
    bool refraction_ = true;
    QJsonObject solution_;
    double solutionTime_ = 0;
    bool solving_ = false;
    int solvedCount_ = 0, failedInARow_ = 0;
    std::optional<double> learnedFov_;
    CoreImage pendingImage_;
    double pendingTime_ = 0;
    // the rotation method
    int step_ = 0;
    QJsonObject first_;
    std::optional<double> turned_;
    std::optional<QPointF> turnedAxis_, axis_;
    bool axisFromSaved_ = false;
    QJsonObject error_;
    QVariantList history_;
    // the reticle
    QVariantMap poleStar_;
    bool reticleInverted_ = true;
    // the drift method
    int driftStep_ = 0;
    QVector<Star> stars_;
    std::optional<QPointF> driftStar_, west_;
    bool lost_ = false;
    double driftHA_ = 0, driftDec_ = 0;
    bool mirrored_ = false;
    double manualScale_ = 0;
    std::optional<double> measuredScale_, rate_;
    bool calibrating_ = false;
    std::optional<std::pair<QPointF, double>> calStart_, trackStart_;
    QVector<DriftSample> track_;
    QVector<DriftMeasurement> measurements_;
    bool detecting_ = false;
};
