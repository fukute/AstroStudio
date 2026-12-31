// Time-lapse (QML singleton "Timelapse"), the counterpart of the macOS app's TimelapseModel: a folder of
// photos, the recipe with keyframes, the brightness measurement and corrections, the photo preview with
// the framing of the video, the small video preview and the export. Frames are rendered by the core
// (as_tl_render) on several threads; the results are used in order.
#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QQuickImageProvider>
#include <QTimer>
#include <QUrl>
#include <QVariantList>
#include <atomic>
#include <memory>

#include "CoreBridge.h"
#include "FileAccess.h"
#include "TimelapseCore.h"

class TimelapseModel;

// the rows of the frame table
class TLFrameList : public QAbstractListModel {
    Q_OBJECT
public:
    explicit TLFrameList(TimelapseModel* model) : model_(model) {}
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    void reset();
    void refresh();
    // only the keyframes: the rows are those photos
    bool keyframesOnly() const { return keyframesOnly_; }
    void setKeyframesOnly(bool on);
    int frameAt(int row) const { return row >= 0 && row < rows_.size() ? rows_[row] : -1; }
    int rowOf(int frame) const { return int(rows_.indexOf(frame)); }

private:
    QVector<int> wanted() const;
    TimelapseModel* model_;
    QVector<int> rows_;
    bool keyframesOnly_ = false;
};

// the pictures of the video preview (JPEG in memory): image://tlvideo/<photo>/<a|b>/<generation>
class TLVideoImages : public QQuickImageProvider {
public:
    TLVideoImages() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString& id, QSize* size, const QSize& requested) override;
    void clear();
    void put(int photo, const QByteArray& after, const QByteArray& before);
    bool has(int photo) const;
    int count() const;

private:
    mutable QMutex lock_;
    QHash<int, QPair<QByteArray, QByteArray>> store_;
};

class TimelapseModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasFrames READ hasFrames NOTIFY framesChanged)
    Q_PROPERTY(int frameCount READ frameCount NOTIFY framesChanged)
    Q_PROPERTY(QString longestName READ longestName NOTIFY framesChanged)  // (the width of its column)
    Q_PROPERTY(QString folder READ folder NOTIFY framesChanged)
    Q_PROPERTY(QString projectPath READ projectPath NOTIFY projectPathChanged)
    Q_PROPERTY(QObject* frames READ frameList CONSTANT)
    Q_PROPERTY(bool keyframesOnly READ keyframesOnly WRITE setKeyframesOnly NOTIFY keyframesOnlyChanged)  // the table
    Q_PROPERTY(int selection READ selection WRITE setSelection NOTIFY selectionChanged)
    Q_PROPERTY(QString selectionText READ selectionText NOTIFY selectionChanged)
    // state of the jobs
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool analyzing READ analyzing NOTIFY busyChanged)
    Q_PROPERTY(bool rendering READ rendering NOTIFY busyChanged)
    Q_PROPERTY(bool measuringAdaptive READ measuringAdaptive NOTIFY busyChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    Q_PROPERTY(QString lastExportReport READ lastExportReport NOTIFY statusChanged)
    Q_PROPERTY(QString logPath READ logPath CONSTANT)
    // the project (settings, recipe, keyframes): `revision` changes with every change
    Q_PROPERTY(int revision READ revision NOTIFY projectChanged)
    Q_PROPERTY(QVariantList steps READ steps NOTIFY stepsChanged)  // (only when steps are added, removed, moved)
    Q_PROPERTY(QVariantList keyframes READ keyframes NOTIFY projectChanged)
    Q_PROPERTY(bool editingKeyframe READ editingKeyframe NOTIFY selectionChanged)
    Q_PROPERTY(QVariantList addableGroups READ addableGroups CONSTANT)
    // brightness
    Q_PROPERTY(QVariantMap graph READ graph NOTIFY brightnessChanged)
    Q_PROPERTY(bool transitionDirty READ transitionDirty NOTIFY brightnessChanged)
    Q_PROPERTY(bool deflickerDirty READ deflickerDirty NOTIFY brightnessChanged)
    Q_PROPERTY(QVariantMap counts READ counts NOTIFY brightnessChanged)
    Q_PROPERTY(QStringList notes READ notes NOTIFY brightnessChanged)
    Q_PROPERTY(QVariantMap correction READ correction NOTIFY brightnessChanged)  // of the selected photo
    Q_PROPERTY(QVariantMap adaptiveSummary READ adaptiveSummary NOTIFY adaptiveSummaryChanged)
    // the photo preview
    Q_PROPERTY(ImageHandle* afterImage READ afterImage NOTIFY previewChanged)
    Q_PROPERTY(ImageHandle* beforeImage READ beforeImage NOTIFY previewChanged)
    Q_PROPERTY(QVariantList afterHistogram READ afterHistogram NOTIFY previewChanged)
    Q_PROPERTY(QVariantList beforeHistogram READ beforeHistogram NOTIFY previewChanged)
    // of the input of each tone curve, by the id of its step (behind the curve: it stays while the curve is changed)
    Q_PROPERTY(QVariantMap inputHistograms READ inputHistograms NOTIFY inputHistogramsChanged)
    Q_PROPERTY(bool previewBusy READ previewBusy NOTIFY previewBusyChanged)
    Q_PROPERTY(QString previewMessage READ previewMessage NOTIFY previewChanged)
    Q_PROPERTY(bool framing READ framing WRITE setFraming NOTIFY framingChanged)
    // tracing the ridge (地上マスク): the whole photo with the ground tool; ground: the ridge (points, fractions of
    // the photo)
    Q_PROPERTY(bool groundEditing READ groundEditing WRITE setGroundEditing NOTIFY groundEditingChanged)
    Q_PROPERTY(QVariantList ground READ ground NOTIFY groundChanged)
    Q_PROPERTY(QString compare READ compare WRITE setCompare NOTIFY compareChanged)  // after / split / before
    // the video
    Q_PROPERTY(QVariantMap video READ video NOTIFY videoInfoChanged)  // width, height, frames, seconds …
    Q_PROPERTY(QVariantList formats READ formats CONSTANT)
    Q_PROPERTY(QVariantList resolutions READ resolutions CONSTANT)
    Q_PROPERTY(QVariantList aspects READ aspects CONSTANT)
    Q_PROPERTY(QVariantList frameRates READ frameRates CONSTANT)
    // the video preview
    Q_PROPERTY(bool previewBuilding READ previewBuilding NOTIFY playerChanged)
    Q_PROPERTY(int playerCount READ playerCount NOTIFY playerChanged)
    Q_PROPERTY(bool playerStale READ playerStale NOTIFY playerChanged)
    Q_PROPERTY(int playerGeneration READ playerGeneration NOTIFY playerChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY positionChanged)
    Q_PROPERTY(int position READ position WRITE setPosition NOTIFY positionChanged)
    Q_PROPERTY(bool loop READ loop WRITE setLoop NOTIFY positionChanged)
    Q_PROPERTY(int maxSide READ maxSide WRITE setMaxSide NOTIFY playerChanged)
    Q_PROPERTY(QVariantMap shownFrame READ shownFrame NOTIFY positionChanged)  // a, b, t, has

public:
    explicit TimelapseModel(QObject* parent = nullptr);
    ~TimelapseModel() override;

    TLVideoImages* imageProvider() const { return images_; }  // owned by the QML engine once added

    void showProblem(const QString& what);  // an error nobody took care of

    // for the frame table
    const QVector<TLFrame>& frameData() const { return frames_; }
    const TLBrightness& brightness() const { return brightness_; }
    const TLProject& project() const { return project_; }

    bool hasFrames() const { return !frames_.isEmpty(); }
    int frameCount() const { return frames_.size(); }
    QString longestName() const {
        QString n;
        for (const TLFrame& f : frames_)
            if (f.name.size() > n.size()) n = f.name;
        return n;
    }
    QString folder() const { return project_.folder; }
    QString projectPath() const { return projectPath_; }
    QObject* frameList() { return list_; }
    int selection() const { return selection_; }
    void setSelection(int i);
    QString selectionText() const;
    bool busy() const { return analyzing_ || rendering_ || previewBuilding_ || measuringAdaptive_; }
    bool analyzing() const { return analyzing_; }
    bool rendering() const { return rendering_; }
    bool measuringAdaptive() const { return measuringAdaptive_; }
    double progress() const { return progress_; }
    QString status() const { return status_; }
    QString lastExportReport() const { return lastExportReport_; }
    QString logPath() const;                     // the reports of the exports (logs/timelapse.log)
    Q_INVOKABLE void copyReport() const;         // the last report (with the computer) to the clipboard
    Q_INVOKABLE void openLogFolder() const;
    int revision() const { return revision_; }
    QVariantList steps() const;
    QVariantList keyframes() const;
    bool editingKeyframe() const { return project_.keyframeIndex(selection_) >= 0; }
    QVariantList addableGroups() const;
    QVariantMap graph() const;
    bool transitionDirty() const { return transitionDirty_; }
    bool deflickerDirty() const { return deflickerDirty_; }
    QVariantMap counts() const;
    QStringList notes() const { return brightness_.notes; }
    QVariantMap correction() const;
    QVariantMap adaptiveSummary() const { return adaptiveSummary_; }
    ImageHandle* afterImage() const { return after_; }
    ImageHandle* beforeImage() const { return before_; }
    QVariantList afterHistogram() const { return afterHistogram_; }
    QVariantList beforeHistogram() const { return beforeHistogram_; }
    QVariantMap inputHistograms() const { return inputHistograms_; }
    bool keyframesOnly() const { return list_->keyframesOnly(); }
    void setKeyframesOnly(bool on);
    Q_INVOKABLE int rowOf(int frame) const { return list_->rowOf(frame); }
    Q_INVOKABLE void selectNeighbour(int delta);  // the row above / below in the table
    bool previewBusy() const { return previewBusy_; }
    QString previewMessage() const { return previewMessage_; }
    bool framing() const { return framing_; }
    bool groundEditing() const { return groundEditing_; }
    void setGroundEditing(bool on);
    QVariantList ground() const;
    void setFraming(bool on);
    QString compare() const { return compare_; }
    void setCompare(const QString& c);
    QVariantMap video() const;
    QVariantList formats() const;
    QVariantList resolutions() const;
    QVariantList aspects() const;
    QVariantList frameRates() const;
    bool previewBuilding() const { return previewBuilding_; }
    int playerCount() const { return images_->count(); }
    bool playerStale() const { return playerStale_; }
    int playerGeneration() const { return playerGeneration_; }
    bool playing() const { return timer_->isActive(); }
    int position() const { return position_; }
    void setPosition(int p);
    bool loop() const { return loop_; }
    void setLoop(bool on);
    int maxSide() const { return maxSide_; }
    void setMaxSide(int s);
    QVariantMap shownFrame() const;

    // folder and project
    Q_INVOKABLE void openFolder(const QUrl& url);
    Q_INVOKABLE void openProject(const QUrl& url);
    Q_INVOKABLE void saveProject(const QUrl& url);  // empty: the current file
    Q_INVOKABLE QString suggestedName(const QString& extension) const;

    // settings by name ("deflicker.window", "output.format", "develop.debayer", "trails.mode", "interpolation")
    Q_INVOKABLE QVariant setting(const QString& name) const;
    Q_INVOKABLE void setSetting(const QString& name, const QVariant& value);

    // the recipe: step = index in `steps` (ParamEditor); step -1 = the framing of the video (crop)
    Q_INVOKABLE QString value(int step, const QString& key) const;
    Q_INVOKABLE void setValue(int step, const QString& key, const QString& value);
    Q_INVOKABLE QStringList files(int, const QString&) const { return {}; }
    Q_INVOKABLE void addFiles(int, const QString&, const QVariantList&) {}
    Q_INVOKABLE void removeFiles(int, const QString&, const QStringList&) {}
    Q_INVOKABLE void clearFiles(int, const QString&) {}
    Q_INVOKABLE void addStep(const QString& componentId);
    Q_INVOKABLE void removeStep(int step);
    Q_INVOKABLE void moveStep(int step, int delta);
    Q_INVOKABLE void resetStep(int step);
    Q_INVOKABLE void setStepEnabled(int step, bool on);
    Q_INVOKABLE bool stepMeasures(int step) const;  // measures the whole photo (調整のちらつき防止)
    Q_INVOKABLE bool stepUnsmoothable(int step) const;

    // keyframes
    Q_INVOKABLE void toggleKeyframe(int frame);
    Q_INVOKABLE void selectKeyframe(bool next);
    Q_INVOKABLE void makeKeyframes(int count, bool byBrightness);
    Q_INVOKABLE void removeAllKeyframes();
    Q_INVOKABLE QVariantList copySources() const;  // the selected frame and the keyframes
    Q_INVOKABLE QVariantList copyItems(int frame) const;  // [{step, name, enabled, params: [{item, label, value}]}]
    Q_INVOKABLE QVariantList copyTargets(int frame) const;
    Q_INVOKABLE void copyAdjustments(int frame, const QStringList& items, const QVariantList& targets);
    Q_INVOKABLE QStringList stepItems(int step) const;  // "id/key" of every parameter of a step
    Q_INVOKABLE void copyStepToAllKeyframes(int step);

    // brightness
    Q_INVOKABLE void analyze(bool all);
    Q_INVOKABLE void measureAdaptive(bool all);
    Q_INVOKABLE void applyTransition();
    Q_INVOKABLE void clearTransition();
    Q_INVOKABLE void applyDeflicker();
    Q_INVOKABLE void clearDeflicker();
    Q_INVOKABLE void cancel();

    // the ground (地上マスク): the ridge as points (fractions of the photo)
    Q_INVOKABLE void setGroundPoints(const QVariantList& points);
    Q_INVOKABLE void clearGround();

    // framing (crop)
    Q_INVOKABLE void resetCrop();
    // the mask of the light trails (mask.shape settings as JSON) over the preview of the selected photo (red)
    Q_INVOKABLE ImageHandle* trailsMaskPreview(const QString& json);
    Q_INVOKABLE void cropRotate90(bool clockwise);

    // video preview
    Q_INVOKABLE void buildVideoPreview();
    Q_INVOKABLE void cancelVideoPreview();
    Q_INVOKABLE void togglePlay();
    Q_INVOKABLE void step(int delta);
    Q_INVOKABLE QVariantList videoHistogram(int photo, bool before) const;

    // export
    Q_INVOKABLE QString exportName() const;
    Q_INVOKABLE QString formatUnavailable(const QString& format) const;
    Q_INVOKABLE void exportTo(const QUrl& url);

signals:
    void framesChanged();
    void projectPathChanged();
    void selectionChanged();
    void busyChanged();
    void progressChanged();
    void statusChanged();
    void projectChanged();
    void stepsChanged();
    void brightnessChanged();
    void adaptiveSummaryChanged();
    void previewChanged();
    void inputHistogramsChanged();
    void keyframesOnlyChanged();
    void previewBusyChanged();
    void framingChanged();
    void groundEditingChanged();
    void groundChanged();
    void compareChanged();
    void videoInfoChanged();
    void playerChanged();
    void positionChanged();

public:
    // what is needed to render frames on other threads (a snapshot)
    struct Plan {
        TLProject project;
        QVector<TLFrame> frames;
        TLBrightness brightness;
        TLParams crop;
        QSize videoSize;
        QVector<std::optional<QJsonObject>> measures;  // smoothed whole-photo measurements by photo
        double offset(int i) const { return i < brightness.offset.size() ? brightness.offset[i] : 0; }
        QString options(int i, int width, int height, bool corrected = true, bool measure = false,
                        const QJsonObject& extra = {}) const;
        QJsonObject developDict() const;
    };

private:
    QString folderName() const;
    enum Change { Settings = 1, Recipe = 2, Brightness = 4, Crop = 8, Develop = 16, Output = 32 };
    void changed(int what);
    void setStatus(const QString& s);
    void setProgress(double p);
    void setBusyFlags(bool* flag, bool on);
    void updateBrightness();
    void refreshAdaptiveSummary();
    void loadFrames(const QString& folder, bool keepProject);
    void framesListed(const QString& folder, bool keepProject, const QVector<FileAccess::Listed>& listed, std::shared_ptr<std::atomic<bool>> cancel);
    void loadBase(int i);
    void dropFrames();
    void schedulePreview(int delayMs);
    void renderPreview();
    Plan plan() const;
    QSize photoSize() const;
    QString outputAspectKey() const;
    QSize videoSize() const;
    TLParams cropParams() const;
    QString cropValue(const QString& key) const;
    void setCropAspect(const QString& aspect);
    int addKeyframe(int frame);
    QString lookSignature() const;
    void tick();

    QVector<TLFrame> frames_;
    TLProject project_;
    QString projectPath_;
    QString copiedFolder_;                           // the folder whose photos are copied (Android)
    std::shared_ptr<std::atomic<bool>> loadCancel_;  // the folder being copied / read (Android)
    TLFrameList* list_;
    TLVideoImages* images_;
    int selection_ = -1;
    TLBrightness brightness_, pending_;
    bool transitionDirty_ = false, deflickerDirty_ = false;
    QVariantMap adaptiveSummary_;
    int revision_ = 0;
    QString stepsSignature_;
    // jobs
    bool analyzing_ = false, rendering_ = false, previewBuilding_ = false, measuringAdaptive_ = false;
    double progress_ = 0;
    void writeLog(const QString& text) const;
    QString status_, lastExportReport_, lastExportLog_;
    std::shared_ptr<std::atomic<bool>> cancel_, previewCancel_;
    // the photo preview
    CoreImage base_;
    int baseIndex_ = -1, baseLoading_ = -1;
    std::shared_ptr<std::atomic<int>> latestBase_;
    QPointer<ImageHandle> after_, before_, trailsMask_;
    QString beforeKey_;
    QVariantList afterHistogram_, beforeHistogram_;
    QVariantMap inputHistograms_;
    QHash<QString, QString> inputKeys_;  // what each of them was made of
    int loadGeneration_ = 0;             // changes with the photos (pictures of the ones before arrive late)
    bool previewBusy_ = false;
    QString previewMessage_;
    bool framing_ = false;
    bool groundEditing_ = false;
    QString compare_ = QStringLiteral("after");
    int previewGeneration_ = 0;
    QTimer* previewTimer_;
    QTimer* summaryTimer_;
    // the video preview
    QHash<int, QPair<QVariantList, QVariantList>> videoHistograms_;
    QString playerSignature_;
    bool playerStale_ = false;
    int playerGeneration_ = 0;
    int position_ = 0;
    bool loop_ = true;
    int maxSide_ = 640;
    QTimer* timer_;
};
