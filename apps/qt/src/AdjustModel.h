// Image adjustment (QML singleton "Adjust"), the counterpart of the macOS app's Image Adjustment
// (WorkspaceModel): one image and a history of applied processes. A process is chosen from the tool
// rail, set up while its result is shown (before / after / compared) and then applied ("適用") or
// cancelled; a history item can be set up again ("再調整"), switched off, moved or deleted. Masks are
// history items that hold the processes applied inside them (the mask is made from the image at its
// place in the history). Layers are history items too: an image of their own (a copy of the image below
// or an image file) with the processes inside them, blended onto the image below with a blend mode, an
// opacity and a layer mask (WorkspaceLayers.swift). Documents (.astrostudio) are the same files as on the
// Mac (the images of file layers inside them).
//
// The preview is computed on a reduced copy (1600 px) at once; the full image follows in the background
// when the settings rest (the intermediate results are kept within a memory budget, so changing a late
// process does not compute the early ones again) and replaces the preview, so zooming in shows real
// pixels.
#pragma once

#include <QHash>
#include <QObject>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QSize>
#include <QStringList>
#include <QUrl>
#include <QUuid>
#include <QVariantList>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include "CoreBridge.h"

class AdjustModel : public QObject {
    Q_OBJECT
    // the image
    Q_PROPERTY(bool hasImage READ hasImage NOTIFY imageChanged)
    Q_PROPERTY(QString title READ title NOTIFY imageChanged)
    Q_PROPERTY(QString imageInfo READ imageInfo NOTIFY imageChanged)
    Q_PROPERTY(QString documentPath READ documentPath NOTIFY imageChanged)  // .astrostudio ("": not saved)
    // "保存" writes the document read or saved (not: iPhone / iPad copies of the picker — saved as a new file)
    Q_PROPERTY(bool canSaveInPlace READ canSaveInPlace NOTIFY imageChanged)
    // the history: rows for the list (the processes of a mask follow it with depth 1)
    Q_PROPERTY(QVariantList rows READ rows NOTIFY itemsChanged)
    Q_PROPERTY(bool hasItems READ hasItems NOTIFY itemsChanged)
    Q_PROPERTY(QString selection READ selection WRITE setSelection NOTIFY selectionChanged)
    Q_PROPERTY(QString target READ target NOTIFY itemsChanged)            // mask or layer that new processes go into
    Q_PROPERTY(QString targetTitle READ targetTitle NOTIFY itemsChanged)
    Q_PROPERTY(bool targetIsLayer READ targetIsLayer NOTIFY itemsChanged)
    // the layers (for the layer list: uid, title, summary, enabled, mask, maskOn, maskName, maskIcon)
    Q_PROPERTY(QVariantList layers READ layers NOTIFY itemsChanged)
    // the mask of this layer is being drawn ("": no)
    Q_PROPERTY(QString editingLayerMask READ editingLayerMask NOTIFY activeChanged)
    // the layer the active process works in ("": none; the preview shows the layer blended onto the image below)
    Q_PROPERTY(QString activeLayerTitle READ activeLayerTitle NOTIFY activeChanged)
    // the process being set up (a new one or 再調整 of a history item)
    Q_PROPERTY(QString activeId READ activeId NOTIFY activeChanged)       // component id, "": none
    Q_PROPERTY(bool editing READ editing NOTIFY activeChanged)
    Q_PROPERTY(QString editingId READ editingId NOTIFY activeChanged)
    Q_PROPERTY(bool activeInMask READ activeInMask NOTIFY activeChanged)  // limited to a mask (red)
    Q_PROPERTY(QString activeTitle READ activeTitle NOTIFY revisionChanged)
    Q_PROPERTY(QString maskTool READ maskTool WRITE setMaskTool NOTIFY maskToolChanged)  // shape / paint / erase
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    // what is shown
    Q_PROPERTY(QString compare READ compare WRITE setCompare NOTIFY displayChanged)  // split / after / before
    Q_PROPERTY(QString display READ display WRITE setDisplay NOTIFY displayChanged)  // automatic / stretch / asIs
    Q_PROPERTY(bool cameraColors READ cameraColors WRITE setCameraColors NOTIFY displayChanged)
    Q_PROPERTY(bool showMask READ showMask WRITE setShowMask NOTIFY displayChanged)
    // スマート補修: the painted places are drawn over the image
    Q_PROPERTY(bool showRepairStrokes READ showRepairStrokes WRITE setShowRepairStrokes NOTIFY displayChanged)
    Q_PROPERTY(ImageHandle* afterImage READ afterImage NOTIFY resultChanged)
    Q_PROPERTY(ImageHandle* beforeImage READ beforeImage NOTIFY resultChanged)
    Q_PROPERTY(ImageHandle* maskImage READ maskImage NOTIFY resultChanged)   // the mask of the active process
    Q_PROPERTY(bool fullResolution READ fullResolution NOTIFY resultChanged)
    Q_PROPERTY(QVariantList histogram READ histogram NOTIFY resultChanged)          // [R, G, B, L] 0…1
    Q_PROPERTY(QVariantList inputHistogram READ inputHistogram NOTIFY resultChanged) // of the active process' input
    Q_PROPERTY(QVariantList curves READ curves NOTIFY resultChanged)  // transfer curves [RGB, R, G, B] ([]: none)
    Q_PROPERTY(QString displayNote READ displayNote NOTIFY resultChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    // the process being computed at full size, and for how long ("原寸で計算中：スターエンハンス（12 秒）")
    Q_PROPERTY(QString working READ working NOTIFY workingChanged)
    Q_PROPERTY(QString message READ message NOTIFY messageChanged)  // notes and errors (orange)
    Q_PROPERTY(QString hoverText READ hoverText NOTIFY hoverTextChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    // 効果, ライブラリ, masks
    Q_PROPERTY(QVariantList effects READ effects CONSTANT)
    Q_PROPERTY(QVariantList maskKinds READ maskKinds CONSTANT)
    Q_PROPERTY(QVariantList library READ library NOTIFY libraryChanged)

public:
    explicit AdjustModel(QObject* parent = nullptr);
    ~AdjustModel() override;

    bool hasImage() const { return bool(original_); }
    QString title() const { return title_; }
    QString imageInfo() const { return imageInfo_; }
    QString documentPath() const { return documentPath_; }
    bool canSaveInPlace() const;
    QVariantList rows() const;
    bool hasItems() const { return !items_.empty(); }
    QString selection() const { return selection_; }
    void setSelection(const QString& uid);
    QString target() const { return target_; }
    QString targetTitle() const;
    bool targetIsLayer() const;
    QVariantList layers() const;
    QString editingLayerMask() const { return editingLayerMask_; }
    QString activeLayerTitle() const;
    QString activeId() const { return activeId_; }
    bool editing() const { return !editingId_.isEmpty(); }
    QString editingId() const { return editingId_; }
    bool activeInMask() const;
    QString activeTitle() const;
    QString maskTool() const { return maskTool_; }
    void setMaskTool(const QString& t);
    int revision() const { return revision_; }
    QString compare() const { return compare_; }
    void setCompare(const QString& c);
    QString display() const { return display_; }
    void setDisplay(const QString& d);
    bool cameraColors() const { return cameraColors_; }
    void setCameraColors(bool on);
    bool showMask() const { return showMask_; }
    bool showRepairStrokes() const { return showRepairStrokes_; }
    void setShowRepairStrokes(bool on) {
        if (on == showRepairStrokes_) return;
        showRepairStrokes_ = on;
        emit displayChanged();
    }
    void setShowMask(bool on);
    ImageHandle* afterImage() const { return after_; }
    ImageHandle* beforeImage() const { return before_; }
    ImageHandle* maskImage() const { return mask_; }
    bool fullResolution() const { return afterIsFull_; }
    QVariantList histogram() const { return histogram_; }
    QVariantList inputHistogram() const { return inputHistogram_; }
    QVariantList curves() const { return curves_; }
    QString displayNote() const { return displayNote_; }
    bool busy() const { return busy_; }
    QString message() const { return message_; }
    QString hoverText() const { return hoverText_; }
    QString statusText() const { return status_; }
    QVariantList effects() const;
    QVariantList maskKinds() const;
    QVariantList library() const;

    // the image and documents
    Q_INVOKABLE void openFile(const QUrl& url);  // an image or an AstroStudio document
    Q_INVOKABLE void openImage(ImageHandle* image, const QString& title);  // e.g. the result of the processing
    Q_INVOKABLE void saveDocument(const QUrl& url);  // empty: the current document file
    // depth: bits per value (FITS: BITPIX); quality: JPEG 1…100; longSide > 0: made smaller to that many pixels
    Q_INVOKABLE bool exportImage(const QUrl& url, const QString& format, int depth, bool asShown, int quality = 95,
                                 int longSide = 0);
    Q_INVOKABLE QVariantList enabledSteps() const;  // [{componentId, params}] for the sequence
    Q_INVOKABLE QString suggestedName(const QString& extension) const;

    // choosing and setting up a process
    Q_INVOKABLE void select(const QString& componentId);  // from a list (masks and crop have their own tools)
    Q_INVOKABLE void selectMask(const QString& kindId);
    Q_INVOKABLE void selectCrop();
    Q_INVOKABLE void edit(const QString& uid);            // 再調整
    Q_INVOKABLE void apply();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void leaveActive();  // another tool chosen: changed settings are applied, unchanged ones dropped
    Q_INVOKABLE void autoLevels(bool linked);
    Q_INVOKABLE void pick(int x, int y, int shownWidth, int shownHeight);  // a click on the image
    Q_INVOKABLE void addStroke(const QString& stroke);    // brush of a mask ("+r,feather,flow:x y;…")
    Q_INVOKABLE void undoStroke();

    // the history
    Q_INVOKABLE void toggle(const QString& uid);
    Q_INVOKABLE void remove(const QString& uid);
    Q_INVOKABLE void removeAll();
    Q_INVOKABLE void moveRow(int from, int to);  // rows: to = the row it is put before (rows.length: the end)
    Q_INVOKABLE void setTarget(const QString& uid);  // "": the whole image

    // layers
    Q_INVOKABLE void newLayer(const QUrl& file);  // empty: a copy of the image; the settings open first
    // draws the mask of a layer (kindId: a new mask of this kind, "": the layer's mask as it is)
    Q_INVOKABLE void editLayerMask(const QString& layerUid, const QString& kindId = QString());
    Q_INVOKABLE void setLayerMaskOn(const QString& layerUid, int state);  // 1: on, 0: off, -1: removed

    // 効果 and ライブラリ
    Q_INVOKABLE void applyEffect(int index);
    Q_INVOKABLE void applyLibrary(int index);
    Q_INVOKABLE bool saveToLibrary(const QString& name, const QString& note, bool onlySelected);
    Q_INVOKABLE void deleteFromLibrary(int index);
    Q_INVOKABLE bool exportLibrary(int index, const QUrl& url);
    Q_INVOKABLE bool importLibrary(const QUrl& url);

    // multi-file composites and channel combination (a new image)
    Q_INVOKABLE void composite(const QStringList& files, const QString& componentId, const QVariantMap& params);
    Q_INVOKABLE void cancelComposite();

    // settings of the active process (the same functions as Studio for ParamEditor / FileListEditor;
    // the step argument is not used)
    Q_INVOKABLE QString value(int step, const QString& key) const;
    Q_INVOKABLE void setValue(int step, const QString& key, const QString& value);
    Q_INVOKABLE void resetParams(int step = -1);
    Q_INVOKABLE QStringList files(int step, const QString& key) const;
    Q_INVOKABLE void addFiles(int step, const QString& key, const QVariantList& urls);
    Q_INVOKABLE void removeFiles(int step, const QString& key, const QStringList& paths);
    Q_INVOKABLE void clearFiles(int step, const QString& key);

    Q_INVOKABLE void hover(int x, int y);

signals:
    void workingChanged();
    void imageChanged();
    void itemsChanged();
    void selectionChanged();
    void activeChanged();
    void maskToolChanged();
    void revisionChanged();
    void displayChanged();
    void resultChanged();
    void busyChanged();
    void messageChanged();
    void hoverTextChanged();
    void statusTextChanged();
    void libraryChanged();

public:
    struct LayerStore;  // the images of the file layers (AdjustModel.cpp)
    // a history entry (the same fields as HistoryItem of the macOS app)
    struct Item {
        QString uid;
        QString componentId, title;
        QHash<QString, QString> params;
        bool enabled = true;
        bool failed = false;
        std::vector<Item> children;  // a mask or a layer: the processes inside it
    };
    // one operation of the computed chain: a process (or a mask), or the start / end of a layer (its image;
    // its blend onto the image below)
    struct Step {
        enum Kind { Process, LayerBegin, LayerEnd };
        Step(QString id_ = {}, QHash<QString, QString> params_ = {}, bool enabled_ = true, Kind kind_ = Process,
             QString uid_ = {}, std::vector<Step> geometry_ = {})
            : id(std::move(id_)), params(std::move(params_)), enabled(enabled_), kind(kind_), uid(std::move(uid_)),
              geometry(std::move(geometry_)) {}
        QString id;
        QHash<QString, QString> params;
        bool enabled = true;
        Kind kind = Process;
        QString uid;                // a layer: the history item (its image)
        std::vector<Step> geometry;  // the start of a file layer: crop / rotate before it (they apply to the file too)
    };
    // what is shown of the computed chain
    struct View {
        int active = -1;           // the step being set up (-1: none, the result)
        int before = -1;           // the stage shown as "before" (-1: the image itself)
        bool blendLayer = false;   // a process inside a layer: shown blended onto the image below
        QHash<QString, QString> layer;  // that layer's settings (blend mode, opacity, mask)
        bool layerMask = false;    // the mask shown is the layer's mask (being drawn)
    };

private:
    struct Stage {
        QString signature;
        CoreImage image;
        CoreImage mask;
        // inside a layer: the image below it and the layer's image as it came in (its star / brightness
        // mask is made from it; a RAW file layer after its カラー現像)
        CoreImage below, source;
        CoreImage layerMask;  // the end of a layer: the mask it was blended with
        bool inLayer = false, dead = false;  // dead: the layer's image could not be made (its processes skipped)
    };
    struct RunContext {
        QSize original;  // the size of the original image (a file layer of that size gets the crops before it)
        QSize source;    // the image the chain starts from (smaller: the preview)
        std::shared_ptr<LayerStore> layers;
        std::function<void(const QString&)> onStep;  // a process starts (its name; the full chain)
    };
    struct Chain {
        std::vector<Stage> stages;
        QString layerMaskKey;  // the mask of the layer a process works in (shown blended), kept
        CoreImage layerMask;
    };
    struct Shown {
        CoreImage after, before, mask;
        CoreImage input;  // the input of the active process (a layer's image as it is, not blended)
        bool full = false;
        QStringList notes;
        ImageHandle* afterHandle = nullptr;
        ImageHandle* beforeHandle = nullptr;
        ImageHandle* maskHandle = nullptr;
        QVariantList histogram, inputHistogram, curves;  // empty: keep the ones shown
        QString note;
    };
    enum class Mode { Result, Process, Mask, Geometry };

    // document: the .astrostudio read (shown); target: where "保存" writes (default: that file)
    void start(CoreImage image, const QString& title, std::vector<Item> items, const QString& document,
               const QUrl& target = QUrl());
    void begin(const QString& componentId, const QHash<QString, QString>& preset, const QString& title);
    void endActive();
    void changed();  // the settings of the active process changed
    void historyChanged();
    void schedule();
    void compute();
    void setBusy(bool b);
    QString working() const;
    void setWorking(const QString& step);
    void setStatus(const QString& s);
    void setMessage(const QString& s);
    Mode mode() const;
    std::vector<Step> buildChain(View* view) const;
    static CoreImage layerSource(const Step& s, const CoreImage& below, const RunContext& ctx, QString* error);
    static CoreImage layerMaskOf(const QHash<QString, QString>& layer, const CoreImage& image, QString* error);
    static CoreImage blendLayer(const CoreImage& below, const CoreImage& above, const QHash<QString, QString>& layer,
                                const CoreImage& mask, QString* error);
    QString layerSummary(const Item& layer) const;
    void addLayer(QHash<QString, QString> p, const QString& editing);  // apply() of the layer settings
    bool developFirst(const QString& componentId);  // a RAW: カラー現像 added before a process that needs colours
    Item* find(const QString& uid, Item** parent = nullptr);
    const Item* find(const QString& uid) const;
    QHash<QString, QString> defaults(const QString& componentId) const;
    QString summary(const Item& it) const;
    void addItems(std::vector<Item> list);
    void loadLibrary();
    void saveLibrary();
    static QString json(const QHash<QString, QString>& params);
    static CoreImage run(const std::vector<Step>& steps, const CoreImage& source, Chain& chain, size_t budgetBytes,
                         const std::atomic<int>& generation, int myGeneration, QStringList& notes, const RunContext& ctx);
    static Shown prepare(Chain& chain, const CoreImage& source, const View& view, Mode mode, bool full,
                         const QString& display, const QString& activeId, const QHash<QString, QString>& params,
                         const QStringList& notes);
    void publish(const Shown& s);
    void redisplay();

    CoreImage original_, originalPreview_;
    QString title_, imageInfo_, source_, documentPath_;
    QUrl documentTarget_;  // where "保存" writes (Android: the document of the picker)
    std::vector<Item> items_;
    QString selection_, target_;
    QString editingLayerMask_;  // the mask of this layer is being drawn
    QString workingStep_;        // the process being computed at full size
    QElapsedTimer workingSince_;
    QTimer* workingTimer_ = nullptr;  // (the seconds of working)
    std::shared_ptr<LayerStore> layers_;
    // the active process
    QString activeId_, editingId_, activeTitle_;
    QHash<QString, QString> params_;
    QString maskTool_ = QStringLiteral("shape");
    int revision_ = 0;
    // display
    QString compare_ = QStringLiteral("split");
    QString display_ = QStringLiteral("automatic");
    bool cameraColors_ = true;
    bool showMask_ = true;
    bool showRepairStrokes_ = true;
    QPointer<ImageHandle> after_, before_, mask_;
    CoreImage afterImage_, beforeImage_, maskData_;
    CoreImage inputPreview_;  // input of the active process (preview size): 自動 of the levels
    CoreImage inputImage_;    // input of the active process (as shown: preview or full; not blended in a layer)
    bool afterIsFull_ = false;
    QVariantList histogram_, inputHistogram_, curves_;
    QString displayNote_;
    bool busy_ = false;
    QString message_, hoverText_, status_;
    // ライブラリ (ProcessLibrary.json, the same format as the macOS app)
    QVariantList library_;

    std::shared_ptr<Chain> previewChain_, fullChain_;
    std::shared_ptr<std::atomic<bool>> compositeCancel_;
    std::atomic<int> generation_{0};
    class QTimer* timer_;
};
