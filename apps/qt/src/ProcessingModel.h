// The processing flow window (QML singleton "Studio"): the sequence of processes, their settings, the run
// and the preview of the results. The same behaviour as the macOS app's StudioModel.
#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <atomic>

#include "CoreBridge.h"

class ProcessingModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantList steps READ steps NOTIFY stepsChanged)
    Q_PROPERTY(int selected READ selected WRITE setSelected NOTIFY selectedChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)  // bumped when a setting changes
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QVariantList log READ log NOTIFY logChanged)
    Q_PROPERTY(QString outputDirectory READ outputDirectory WRITE setOutputDirectory NOTIFY revisionChanged)
    Q_PROPERTY(QString outputMode READ outputMode WRITE setOutputMode NOTIFY revisionChanged)
    Q_PROPERTY(int memoryBudgetMB READ memoryBudgetMB WRITE setMemoryBudgetMB NOTIFY revisionChanged)
    Q_PROPERTY(QVariantList presets READ presets CONSTANT)
    Q_PROPERTY(QVariantList outputModes READ outputModes CONSTANT)
    Q_PROPERTY(QVariantList stretchModes READ stretchModes CONSTANT)
    Q_PROPERTY(bool hasResults READ hasResults NOTIFY resultsChanged)
    Q_PROPERTY(QVariantList previewSources READ previewSources NOTIFY resultsChanged)
    Q_PROPERTY(int processedLightCount READ processedLightCount NOTIFY resultsChanged)
    Q_PROPERTY(QString previewKey READ previewKey NOTIFY previewChanged)
    Q_PROPERTY(QString previewTitle READ previewTitle NOTIFY previewChanged)
    Q_PROPERTY(ImageHandle* previewImage READ previewImage NOTIFY previewChanged)
    Q_PROPERTY(QString previewInfo READ previewInfo NOTIFY previewChanged)
    Q_PROPERTY(QString previewStats READ previewStats NOTIFY previewChanged)
    Q_PROPERTY(QString previewNote READ previewNote NOTIFY previewChanged)
    Q_PROPERTY(bool previewLoading READ previewLoading NOTIFY previewLoadingChanged)
    Q_PROPERTY(bool colorPreview READ colorPreview WRITE setColorPreview NOTIFY displayChanged)
    Q_PROPERTY(int stretchMode READ stretchMode WRITE setStretchMode NOTIFY displayChanged)
    Q_PROPERTY(QString hoverText READ hoverText NOTIFY hoverTextChanged)

public:
    explicit ProcessingModel(QObject* parent = nullptr);
    ~ProcessingModel() override;

    QVariantList steps() const { return steps_; }
    int selected() const { return selected_; }
    void setSelected(int i);
    int revision() const { return revision_; }
    bool running() const { return running_; }
    double progress() const { return progress_; }
    QString statusText() const { return status_; }
    QVariantList log() const { return log_; }
    QString outputDirectory() const;
    void setOutputDirectory(const QString& dir);
    QString outputMode() const;
    void setOutputMode(const QString& mode);
    int memoryBudgetMB() const;
    void setMemoryBudgetMB(int mb);
    QVariantList presets() const;
    QVariantList outputModes() const;
    QVariantList stretchModes() const;
    bool hasResults() const { return hasResults_; }
    QVariantList previewSources() const;
    int processedLightCount() const;
    QString previewKey() const { return previewKey_; }
    QString previewTitle() const;
    ImageHandle* previewImage() const { return previewImage_; }
    QString previewInfo() const { return previewInfo_; }
    QString previewStats() const { return previewStats_; }
    QString previewNote() const { return previewNote_; }
    bool previewLoading() const { return previewLoading_; }
    bool colorPreview() const { return colorPreview_; }
    void setColorPreview(bool on);
    int stretchMode() const { return stretchMode_; }
    void setStretchMode(int m);
    QString hoverText() const { return hoverText_; }

    // steps
    Q_INVOKABLE void addStep(const QString& componentId);  // after the selected one
    Q_INVOKABLE void insertStep(const QString& componentId, int position);
    Q_INVOKABLE void removeStep(int index);
    Q_INVOKABLE void moveStep(int from, int to);
    Q_INVOKABLE void setEnabled(int index, bool on);
    Q_INVOKABLE void loadPreset(const QString& name);
    Q_INVOKABLE QString componentId(int index) const;

    // settings
    Q_INVOKABLE QString value(int step, const QString& key) const;
    Q_INVOKABLE void setValue(int step, const QString& key, const QString& value);
    Q_INVOKABLE void resetParams(int step);
    Q_INVOKABLE QStringList files(int step, const QString& key) const;
    Q_INVOKABLE void addFiles(int step, const QString& key, const QVariantList& urls);
    Q_INVOKABLE void removeFiles(int step, const QString& key, const QStringList& paths);
    Q_INVOKABLE void clearFiles(int step, const QString& key);
    Q_INVOKABLE QString header(const QString& path) const;  // summary of a file (or why it cannot be read)
    Q_INVOKABLE QString fileName(const QString& path) const;
    Q_INVOKABLE QString urlToPath(const QUrl& url) const;
    Q_INVOKABLE QUrl pathToUrl(const QString& path) const;

    // run
    Q_INVOKABLE void run();
    Q_INVOKABLE void runWithNaming(const QString& naming);  // after the overwrite question: "number" / "overwrite"
    Q_INVOKABLE void cancel();

    // flow files
    Q_INVOKABLE bool saveFlow(const QUrl& url);
    Q_INVOKABLE bool openFlow(const QUrl& url);

    // preview
    Q_INVOKABLE void show(const QString& key);  // "result", "master:<role>", "light:<index>", "file:<path>"
    Q_INVOKABLE void hover(int x, int y);
    Q_INVOKABLE void refreshPreview();
    // another screen is shown: the frames the last run kept in memory are let go when memory is short (they hold
    // gigabytes; Image Adjustment of the result ran out of memory on an 8 GB computer)
    Q_INVOKABLE void pageLeft();

signals:
    void stepsChanged();
    void selectedChanged();
    void revisionChanged();
    void runningChanged();
    void progressChanged();
    void statusTextChanged();
    void logChanged();
    void resultsChanged();
    void previewChanged();
    void previewLoadingChanged();
    void displayChanged();
    void hoverTextChanged();
    void headersChanged();
    // no output folder yet: the app asks for one, then calls run() again
    void outputDirectoryNeeded();
    // outputs exist and the mode is "ask": the app asks, then calls runWithNaming()
    void overwriteQuestion(const QStringList& existing, const QString& number);

private:
    void reloadSteps();
    void changed();
    QString summary(int index) const;
    void setStatus(const QString& s);
    void startRun();
    void applyStatuses();
    int firstInputStep() const;
    void loadHeaders(const QStringList& paths);

    ASPipeline* core_;
    QVariantList steps_;
    QVector<int> stepStatus_;
    int selected_ = -1;
    int revision_ = 0;
    bool running_ = false;
    bool releaseWanted_ = false;  // pageLeft while an image was being read: when it is done
    double progress_ = 0;
    QString status_;
    QVariantList log_;
    bool hasResults_ = false;
    std::atomic<bool> cancel_{false};
    QString partialRunBefore_;

    QString previewKey_;
    QPointer<ImageHandle> previewImage_;
    QString previewInfo_, previewStats_, previewNote_;
    bool previewLoading_ = false;
    bool colorPreview_ = true;
    int stretchMode_ = AS_STRETCH_AUTOMATIC;
    int previewGeneration_ = 0;
    QString hoverText_;

    QHash<QString, QString> headers_;  // path -> summary or "!" + error
};
