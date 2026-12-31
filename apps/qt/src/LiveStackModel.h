// ライブスタック (LiveStackModel of the macOS app): frames from a camera (ZWO, INDI, the simulator) or saved into a
// folder by a capture program are calibrated, aligned on the stars of the first one and added to the stack,
// shown as it grows. QML: Live.
#pragma once

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <memory>

#include "Camera.h"
#include "CoreBridge.h"

class LiveStacker;

class LiveStackModel : public QObject {
    Q_OBJECT
    // camera / folder
    Q_PROPERTY(QString source READ source WRITE setSource NOTIFY stateChanged)
    // the cameras found, the chosen one, the open one
    Q_PROPERTY(QVariantList cameras READ cameras NOTIFY camerasChanged)
    Q_PROPERTY(QStringList cameraNotes READ cameraNotes NOTIFY camerasChanged)
    Q_PROPERTY(bool listing READ listing NOTIFY camerasChanged)
    Q_PROPERTY(QString cameraId READ cameraId WRITE setCameraId NOTIFY camerasChanged)
    Q_PROPERTY(QVariantMap selectedCamera READ selectedCamera NOTIFY camerasChanged)
    Q_PROPERTY(bool connected READ connected NOTIFY stateChanged)
    Q_PROPERTY(bool connecting READ connecting NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap camera READ cameraInfo NOTIFY stateChanged)
    // the camera's settings (the exposure has its own field; the simulator's are listed apart)
    Q_PROPERTY(QVariantList cameraControls READ cameraControls NOTIFY controlsChanged)
    Q_PROPERTY(QVariantList simulatorControls READ simulatorControls NOTIFY controlsChanged)
    Q_PROPERTY(double exposureMin READ exposureMin NOTIFY controlsChanged)
    Q_PROPERTY(double exposureMax READ exposureMax NOTIFY controlsChanged)
    // the settings of taking frames, the folder and the drivers: exposureSeconds, frameLimit, saveFrames, objectName,
    // captureFolder, indiEnabled, indiHost, indiPort, zwoLibrary, masterCount, flatExposure, flatAuto, folder,
    // includeExisting, includeSubfolders, autoSave
    Q_PROPERTY(QVariantMap settings READ settings NOTIFY settingsChanged)
    // the processing (applied by 始める / リセット): align, rotation, sigmaClip, kappa, filterFwhm, maxFwhmRatio,
    // filterStars, minStarsRatio, matchBackground, hotPixels, dark, flat, bias (paths)
    Q_PROPERTY(QVariantMap options READ options NOTIFY optionsChanged)
    Q_PROPERTY(bool optionsPending READ optionsPending NOTIFY optionsChanged)
    // running
    Q_PROPERTY(bool capturing READ capturing NOTIFY stateChanged)
    Q_PROPERTY(QString makingMaster READ makingMaster NOTIFY stateChanged)  // "" / dark / flat / bias
    Q_PROPERTY(bool cameraBusy READ cameraBusy NOTIFY stateChanged)
    Q_PROPERTY(bool watching READ watching NOTIFY stateChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY stateChanged)
    Q_PROPERTY(bool working READ working NOTIFY stateChanged)
    Q_PROPERTY(double exposureProgress READ exposureProgress NOTIFY progressChanged)
    Q_PROPERTY(QString captureNote READ captureNote NOTIFY progressChanged)
    Q_PROPERTY(QString sessionFolder READ sessionFolder NOTIFY stateChanged)
    // the view
    Q_PROPERTY(QString viewMode READ viewMode WRITE setViewMode NOTIFY displayChanged)  // stack / frame
    Q_PROPERTY(int stretchMode READ stretchMode WRITE setStretchMode NOTIFY displayChanged)
    // auto, black, mid, white, r / g / b {black, mid, white}, curves {curve, curveR …}
    Q_PROPERTY(QVariantMap display READ display NOTIFY displayChanged)
    Q_PROPERTY(int revision READ revision NOTIFY displayChanged)  // (the tone curve editor)
    Q_PROPERTY(ImageHandle* image READ image NOTIFY imageChanged)
    Q_PROPERTY(QVariantList histogram READ histogram NOTIFY imageChanged)
    Q_PROPERTY(QVariantList displayHistogram READ displayHistogram NOTIFY imageChanged)
    // results
    Q_PROPERTY(QVariantList entries READ entries NOTIFY entriesChanged)
    Q_PROPERTY(int stacked READ stacked NOTIFY entriesChanged)
    Q_PROPERTY(int rejected READ rejected NOTIFY entriesChanged)
    Q_PROPERTY(QString exposureText READ exposureText NOTIFY entriesChanged)
    Q_PROPERTY(int queued READ queued NOTIFY entriesChanged)
    Q_PROPERTY(bool hasStack READ hasStack NOTIFY imageChanged)
    Q_PROPERTY(double startedAt READ startedAt NOTIFY stateChanged)  // ms since 1970, 0 = not started
    Q_PROPERTY(int selection READ selection WRITE setSelection NOTIFY entriesChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
public:
    explicit LiveStackModel(QObject* parent = nullptr);
    ~LiveStackModel() override;

    QString source() const { return source_; }
    void setSource(const QString& s);
    QVariantList cameras() const;
    QStringList cameraNotes() const { return listingResult_.notes; }
    bool listing() const { return listing_; }
    QString cameraId() const { return cameraId_; }
    void setCameraId(const QString& id);
    QVariantMap selectedCamera() const;
    bool connected() const { return bool(camera_); }
    bool connecting() const { return connecting_; }
    QVariantMap cameraInfo() const { return camera_ ? camera_->item().toMap() : QVariantMap(); }
    QVariantList cameraControls() const;
    QVariantList simulatorControls() const;
    double exposureMin() const;
    double exposureMax() const;
    QVariantMap settings() const { return settings_; }
    QVariantMap options() const { return options_; }
    bool optionsPending() const { return optionsPending_; }
    bool capturing() const { return capturing_; }
    QString makingMaster() const { return makingMaster_; }
    bool cameraBusy() const { return capturing_ || !makingMaster_.isEmpty(); }
    bool watching() const { return watching_; }
    bool paused() const { return paused_; }
    void setPaused(bool p);
    bool working() const { return working_; }
    double exposureProgress() const { return exposureProgress_; }
    QString captureNote() const { return captureNote_; }
    QString sessionFolder() const { return sessionFolder_; }
    QString viewMode() const { return viewMode_; }
    void setViewMode(const QString& m);
    int stretchMode() const { return stretchMode_; }
    void setStretchMode(int m);
    QVariantMap display() const { return display_; }
    int revision() const { return revision_; }
    ImageHandle* image() const { return image_; }
    QVariantList histogram() const { return histogram_; }
    QVariantList displayHistogram() const { return displayHistogram_; }
    QVariantList entries() const;
    int stacked() const { return stacked_; }
    int rejected() const { return rejected_; }
    QString exposureText() const;
    int queued() const { return int(waiting_.size()); }
    bool hasStack() const { return bool(stackImage_); }
    double startedAt() const { return startedAt_.isValid() ? double(startedAt_.toMSecsSinceEpoch()) : 0; }
    int selection() const { return selection_; }
    void setSelection(int id);
    QString status() const { return status_; }

    Q_INVOKABLE void setSetting(const QString& key, const QVariant& value);
    Q_INVOKABLE void setOption(const QString& key, const QVariant& value);
    // the masters: dark / flat / bias (a file URL, or empty to clear)
    Q_INVOKABLE void setMaster(const QString& kind, const QUrl& url);

    // the folder
    Q_INVOKABLE void setFolder(const QUrl& url);
    Q_INVOKABLE void start();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void reset();
    Q_INVOKABLE void addFiles(const QVariantList& urls);  // dropped onto the window: stacked in this order

    // the camera
    Q_INVOKABLE void refreshCameras();
    Q_INVOKABLE void setupCamera();  // the window of the ASCOM driver
    Q_INVOKABLE void connectCamera();
    Q_INVOKABLE void disconnectCamera();
    Q_INVOKABLE void setControl(const QString& id, double value);
    Q_INVOKABLE void startCapture();
    Q_INVOKABLE void stopCapture();
    Q_INVOKABLE void captureMaster(const QString& kind);
    Q_INVOKABLE void cancelMaster();
    Q_INVOKABLE QString secondsText(double s) const { return CameraDevice::secondsText(s); }

    // the view
    Q_INVOKABLE void showFrame(int entryId);
    Q_INVOKABLE void setDisplayAuto(bool on);
    Q_INVOKABLE void setLevel(const QString& key, double value);  // black / mid / white (the automatic levels stop)
    Q_INVOKABLE void setChannel(int channel, const QString& key, double value);  // 0 R, 1 G, 2 B
    Q_INVOKABLE void resetDisplay();
    Q_INVOKABLE void resetChannels();
    // the tone curve editor: value / setValue of "curve", "curveR" …
    Q_INVOKABLE QString value(int step, const QString& key) const;
    Q_INVOKABLE void setValue(int step, const QString& key, const QString& value);

    // saving
    // the folder in words (Android: a folder of another app has a URL)
    Q_INVOKABLE static QString folderTitle(const QString& folder);
    Q_INVOKABLE QString suggestedName(const QString& ext) const;
    Q_INVOKABLE bool save(const QUrl& url);
    Q_INVOKABLE ImageHandle* stackForAdjust();  // 画像の調整で開く
    Q_INVOKABLE QString adjustTitle() const;

signals:
    void stateChanged();
    void camerasChanged();
    void controlsChanged();
    void settingsChanged();
    void optionsChanged();
    void progressChanged();
    void displayChanged();
    void imageChanged();
    void entriesChanged();
    void statusChanged();
    // frames are to be saved but no folder is set: QML asks for one, then calls setSetting("captureFolder", …) and
    // `then` again ("capture" / "master:dark" …)
    void captureFolderNeeded(const QString& then);

private:
    struct Report {
        bool accepted = false;
        QString reason, name;
        int stars = 0;
        double fwhm = 0, dx = 0, dy = 0, rotation = 0, background = 0, seconds = 0, exposure = 0;
    };
    struct Entry {
        int id = 0;
        QString path;  // (a camera frame not saved: only its name)
        QString name;
        bool saved = true;
        int state = 0;  // 0 waiting, 1 working, 2 done
        bool hasReport = false;
        Report report;
    };
    struct Listed {
        QString path, name;
        qint64 size = 0;
        QDateTime date;
    };
    struct Pending {
        qint64 size;
        QDateTime date, since;
    };

    friend class LiveStacker;
    static Report reportFrom(char* json, const QString& name);
    void setStatus(const QString& s);
    void optionChanged();
    QString optionsJson() const;
    bool makeStacker();
    void enqueue(const QString& path, const QString& name = QString());
    void pump();
    void poll();
    static QVector<Listed> listFiles(const QString& folder, bool subfolders);
    void scheduleRefresh();
    void refreshContent();
    void autoSaveStack();
    bool write(const CoreImage& img, const QString& path, QString* error);
    QString baseName() const;
    void refreshControls();
    void stackCameraFrame(CoreImage img, const QString& name, const QString& path);
    void saveDisplay() const;
    std::shared_ptr<const ImageHandle::ToneTable> toneTable() const;
    static ASDisplayStretch stretchFor(const CoreImage& img, int mode, const QVariantMap& display, QVariantMap* shown);
    QString kindLabel(const QString& kind) const;
    template <typename F>
    void onMain(F&& f) {
        QMetaObject::invokeMethod(this, std::forward<F>(f), Qt::QueuedConnection);
    }

    QString source_;
    CameraListing listingResult_;
    bool listing_ = false;
    QString cameraId_;
    std::shared_ptr<CameraDevice> camera_;
    bool connecting_ = false;
    QVector<CameraControl> controls_;
    QVariantMap settings_, options_;
    bool optionsPending_ = false;
    bool capturing_ = false;
    QString makingMaster_;
    bool watching_ = false, paused_ = false, working_ = false;
    double exposureProgress_ = 0;
    QString captureNote_;
    QString sessionFolder_;
    QString viewMode_ = QStringLiteral("stack");
    int stretchMode_ = AS_STRETCH_AUTOMATIC;
    QVariantMap display_;
    int revision_ = 0;
    QPointer<ImageHandle> image_;
    QVariantList histogram_, displayHistogram_;
    QVector<Entry> entries_;
    QVector<int> waiting_;
    QHash<int, CoreImage> pendingImages_;  // camera frames waiting to be stacked (entry id)
    int stacked_ = 0, rejected_ = 0;
    double exposure_ = 0;
    QDateTime startedAt_;
    int selection_ = -1;
    QString status_;

    std::shared_ptr<LiveStacker> stacker_;
    CoreImage stackImage_, frameImage_;
    int frameNumber_ = 0;
    int nextId_ = 0;
    int generation_ = 0;  // + 1 by リセット: a frame finishing afterwards is not shown
    int contentSerial_ = 0;
    bool scanning_ = false;
    bool autoSavePending_ = false;  // saved once the frames still waiting are stacked
    void autoSaveWhenDone();
    QHash<QString, Pending> sizes_;  // files not yet stable
    QSet<QString> seen_;
    QTimer pollTimer_, controlTimer_, refreshTimer_;
    QThreadPool cameraPool_, workPool_, renderPool_;  // (one thread each: in order)
    std::shared_ptr<std::atomic<bool>> cancel_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> pause_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<int>> backlog_ = std::make_shared<std::atomic<int>>(0);
};
