// Image adjustment (QML singleton "Adjust"): one image, a history of processes applied in order (each can be
// turned off, changed, moved, removed), shown before / after / compared. The same processes as the macOS
// app's Image Adjustment (as_component_apply); a selection mask ("選択マスク", "範囲マスク") limits the
// processes after it until "マスク解除".
//
// The preview is computed on a reduced copy (1600 px) at once; the full image is computed after it in the
// background (the intermediate results are kept within a memory budget, so changing a late process does
// not compute the early ones again) and replaces the preview, so zooming in shows real pixels.
#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <atomic>
#include <memory>
#include <vector>

#include "CoreBridge.h"

class AdjustModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool hasImage READ hasImage NOTIFY imageChanged)
    Q_PROPERTY(QString title READ title NOTIFY imageChanged)
    Q_PROPERTY(QString imageInfo READ imageInfo NOTIFY imageChanged)
    Q_PROPERTY(QVariantList steps READ steps NOTIFY stepsChanged)
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY selectedChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    Q_PROPERTY(QString view READ view WRITE setView NOTIFY displayChanged)  // after / before / compare
    Q_PROPERTY(int stretchMode READ stretchMode WRITE setStretchMode NOTIFY displayChanged)
    Q_PROPERTY(ImageHandle* afterImage READ afterImage NOTIFY resultChanged)
    Q_PROPERTY(ImageHandle* beforeImage READ beforeImage NOTIFY resultChanged)
    Q_PROPERTY(bool fullResolution READ fullResolution NOTIFY resultChanged)  // the shown result is the full image
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString messages READ messages NOTIFY resultChanged)  // notes and errors of the processes
    Q_PROPERTY(QVariantList histogram READ histogram NOTIFY resultChanged)  // [R[], G[], B[], L[]] 0..1
    Q_PROPERTY(QString hoverText READ hoverText NOTIFY hoverTextChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)

public:
    explicit AdjustModel(QObject* parent = nullptr);
    ~AdjustModel() override;

    bool hasImage() const { return bool(original_); }
    QString title() const { return title_; }
    QString imageInfo() const { return imageInfo_; }
    QVariantList steps() const;
    int selected() const { return selected_; }
    void setSelected(int i);
    int revision() const { return revision_; }
    QString view() const { return view_; }
    void setView(const QString& v);
    int stretchMode() const { return stretchMode_; }
    void setStretchMode(int m);
    ImageHandle* afterImage() const { return after_; }
    ImageHandle* beforeImage() const { return before_; }
    bool fullResolution() const { return afterIsFull_; }
    bool busy() const { return busy_; }
    QString messages() const { return messages_; }
    QVariantList histogram() const { return histogram_; }
    QString hoverText() const { return hoverText_; }
    QString statusText() const { return status_; }

    // the image
    Q_INVOKABLE void openFile(const QUrl& url);
    Q_INVOKABLE void openImage(ImageHandle* image, const QString& title);  // e.g. the result of the processing
    Q_INVOKABLE bool exportImage(const QUrl& url, const QString& format, bool asShown);
    Q_INVOKABLE QVariantList enabledSteps() const;  // [{componentId, params: {key: value}}] for the sequence

    // the history
    Q_INVOKABLE void addStep(const QString& componentId);  // after the selected one
    Q_INVOKABLE void removeStep(int index);
    Q_INVOKABLE void removeAll();
    Q_INVOKABLE void moveStep(int from, int to);
    Q_INVOKABLE void setEnabled(int index, bool on);
    Q_INVOKABLE QString componentId(int index) const;

    // settings (the same functions as Studio for ParamEditor / FileListEditor)
    Q_INVOKABLE QString value(int step, const QString& key) const;
    Q_INVOKABLE void setValue(int step, const QString& key, const QString& value);
    Q_INVOKABLE void resetParams(int step);
    Q_INVOKABLE QStringList files(int step, const QString& key) const;
    Q_INVOKABLE void addFiles(int step, const QString& key, const QVariantList& urls);
    Q_INVOKABLE void removeFiles(int step, const QString& key, const QStringList& paths);
    Q_INVOKABLE void clearFiles(int step, const QString& key);

    Q_INVOKABLE void hover(int x, int y);

signals:
    void imageChanged();
    void stepsChanged();
    void selectedChanged();
    void revisionChanged();
    void displayChanged();
    void resultChanged();
    void busyChanged();
    void hoverTextChanged();
    void statusTextChanged();

private:
    struct Step {
        QString id;
        QHash<QString, QString> params;
        bool enabled = true;
    };
    // a computed chain: the image after each step (null: dropped for memory) and the mask in force after it
    struct Stage {
        QString signature;
        CoreImage image;
        CoreImage mask;
    };
    struct Chain {
        std::vector<Stage> stages;
    };

    void start(CoreImage image, const QString& title);
    void changed();         // a step or a setting changed: compute again
    void schedule();
    void compute();
    void setBusy(bool b);
    void setStatus(const QString& s);
    QString signature(size_t upTo) const;
    QString summary(const Step& s) const;
    static QString json(const QHash<QString, QString>& params);
    // runs the steps on `source`, reusing the stages of `chain` whose signatures still match; generation:
    // stops when a newer computation started. Returns the result (null when stopped) and the notes.
    static CoreImage run(const std::vector<Step>& steps, const CoreImage& source, Chain& chain, size_t budgetBytes,
                         const std::atomic<int>& generation, int myGeneration, QStringList& notes);
    // what is shown, prepared off the main thread (stretch, overview, histogram)
    struct Shown {
        CoreImage after;
        bool full = false;
        QStringList notes;
        ImageHandle* afterHandle = nullptr;
        ImageHandle* beforeHandle = nullptr;
        QVariantList histogram;  // empty: keep the one shown
    };
    static Shown prepare(CoreImage after, CoreImage before, bool full, int stretch, const QStringList& notes);
    void publish(const Shown& s);
    void redisplay();  // the same result with another display stretch

    CoreImage original_, originalPreview_;
    QString title_, imageInfo_;
    std::vector<Step> steps_;
    int selected_ = -1;
    int revision_ = 0;
    QString view_ = QStringLiteral("after");
    int stretchMode_ = AS_STRETCH_AUTOMATIC;
    QPointer<ImageHandle> after_, before_;
    CoreImage afterImage_;  // the image of after_ (preview or full)
    bool afterIsFull_ = false;
    bool busy_ = false;
    QString messages_, hoverText_, status_;
    QVariantList histogram_;

    std::shared_ptr<Chain> previewChain_, fullChain_;
    std::atomic<int> generation_{0};
    class QTimer* timer_;
};
