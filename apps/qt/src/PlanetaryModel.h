// Moon and planets (QML singleton "Planetary"): lucky imaging of a video (SER, AVI) or a burst of images.
// Every frame is graded, the best are aligned (whole frame, then alignment points) and stacked, then
// finished (RGB shift correction, wavelets). The same core as the macOS app (as_lucky_*).
#pragma once

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <QVariantList>
#include <atomic>

#include "CoreBridge.h"

class PlanetaryModel : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool opened READ opened NOTIFY openedChanged)
    Q_PROPERTY(QString description READ description NOTIFY openedChanged)
    Q_PROPERTY(int frameCount READ frameCount NOTIFY openedChanged)
    Q_PROPERTY(int bayer READ bayer WRITE setBayer NOTIFY openedChanged)  // 0 none, 1 RGGB, 2 BGGR, 3 GRBG, 4 GBRG
    Q_PROPERTY(bool mono READ mono NOTIFY openedChanged)
    Q_PROPERTY(QString target READ target WRITE setTarget NOTIFY settingsChanged)  // planet / surface
    Q_PROPERTY(double keepPercent READ keepPercent WRITE setKeepPercent NOTIFY settingsChanged)
    Q_PROPERTY(int apSize READ apSize WRITE setApSize NOTIFY settingsChanged)
    Q_PROPERTY(double scale READ scale WRITE setScale NOTIFY settingsChanged)
    Q_PROPERTY(bool localSelection READ localSelection WRITE setLocalSelection NOTIFY settingsChanged)
    Q_PROPERTY(bool normalize READ normalize WRITE setNormalize NOTIFY settingsChanged)
    Q_PROPERTY(bool rgbAlign READ rgbAlign WRITE setRgbAlign NOTIFY settingsChanged)
    Q_PROPERTY(bool waveletOn READ waveletOn WRITE setWaveletOn NOTIFY settingsChanged)
    Q_PROPERTY(int revision READ revision NOTIFY settingsChanged)  // the wavelet settings (ParamEditor)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY progressChanged)
    Q_PROPERTY(QString opening READ opening NOTIFY progressChanged)  // "開いています: moon.ser" ("": not opening)
    Q_PROPERTY(bool analyzed READ analyzed NOTIFY analyzedChanged)
    Q_PROPERTY(QVariantList quality READ quality NOTIFY analyzedChanged)  // per frame, 0..1 of the best
    Q_PROPERTY(int damaged READ damaged NOTIFY analyzedChanged)
    Q_PROPERTY(int keepCount READ keepCount NOTIFY settingsChanged)
    Q_PROPERTY(double threshold READ threshold NOTIFY settingsChanged)  // quality of the last kept frame (0..1)
    Q_PROPERTY(int frameIndex READ frameIndex WRITE setFrameIndex NOTIFY frameChanged)
    Q_PROPERTY(QString frameNote READ frameNote NOTIFY frameChanged)
    Q_PROPERTY(bool hasResult READ hasResult NOTIFY resultChanged)
    Q_PROPERTY(QString resultMessage READ resultMessage NOTIFY resultChanged)
    Q_PROPERTY(QString show READ show WRITE setShow NOTIFY displayChanged)  // frame / before / after / compare
    Q_PROPERTY(QString display READ display WRITE setDisplay NOTIFY displayChanged)  // asIs / brighten / stretch
    Q_PROPERTY(ImageHandle* image READ image NOTIFY imagesChanged)
    Q_PROPERTY(ImageHandle* compareImage READ compareImage NOTIFY imagesChanged)
    Q_PROPERTY(QString hoverText READ hoverText NOTIFY hoverTextChanged)

public:
    explicit PlanetaryModel(QObject* parent = nullptr);
    ~PlanetaryModel() override;

    bool opened() const { return lucky_ != nullptr; }
    QString description() const { return description_; }
    int frameCount() const { return frameCount_; }
    int bayer() const;
    void setBayer(int b);
    bool mono() const { return mono_; }
    QString target() const { return target_; }
    void setTarget(const QString& t);
    double keepPercent() const { return keepPercent_; }
    void setKeepPercent(double v);
    int apSize() const { return apSize_; }
    void setApSize(int v);
    double scale() const { return scale_; }
    void setScale(double v);
    bool localSelection() const { return localSelection_; }
    void setLocalSelection(bool v);
    bool normalize() const { return normalize_; }
    void setNormalize(bool v);
    bool rgbAlign() const { return rgbAlign_; }
    void setRgbAlign(bool v);
    bool waveletOn() const { return waveletOn_; }
    void setWaveletOn(bool v);
    int revision() const { return revision_; }
    bool running() const { return running_; }
    double progress() const { return progress_; }
    QString statusText() const { return status_; }
    QString opening() const { return opening_; }
    bool analyzed() const { return !quality_.isEmpty(); }
    QVariantList quality() const { return quality_; }
    int damaged() const { return damaged_; }
    int keepCount() const;
    double threshold() const;
    int frameIndex() const { return frameIndex_; }
    void setFrameIndex(int i);
    QString frameNote() const { return frameNote_; }
    bool hasResult() const { return bool(stacked_); }
    QString resultMessage() const { return resultMessage_; }
    QString show() const { return show_; }
    void setShow(const QString& s);
    QString display() const { return display_; }
    void setDisplay(const QString& d);
    ImageHandle* image() const { return image_; }
    ImageHandle* compareImage() const { return compare_; }
    QString hoverText() const { return hoverText_; }

    Q_INVOKABLE void open(const QVariantList& urls);
    Q_INVOKABLE void analyze();
    Q_INVOKABLE void stack();
    Q_INVOKABLE void cancel();
    Q_INVOKABLE QString suggestedName(const QString& ext) const {
        return (sourceTitle_.isEmpty() ? QStringLiteral("stack") : sourceTitle_.section(QLatin1Char(' '), 0, 0) + QStringLiteral("_stack")) + QLatin1Char('.') + ext;
    }
    Q_INVOKABLE bool save(const QUrl& url);
    Q_INVOKABLE ImageHandle* finishedImage() const;  // for "画像の調整で開く" (looked at as it is: display-referred)
    Q_INVOKABLE QString adjustTitle() const;         // its title there ("jupiter（1147 枚を重ねた結果）")
    Q_INVOKABLE void hover(int x, int y);

    // the wavelet settings (ParamEditor: step is ignored)
    Q_INVOKABLE QString value(int step, const QString& key) const { Q_UNUSED(step); return wavelet_.value(key); }
    Q_INVOKABLE void setValue(int step, const QString& key, const QString& value);

signals:
    void openedChanged();
    void settingsChanged();
    void runningChanged();
    void progressChanged();
    void analyzedChanged();
    void frameChanged();
    void resultChanged();
    void displayChanged();
    void imagesChanged();
    void hoverTextChanged();

private:
    void close();
    void setRunning(bool r);
    void report(double fraction, const QString& message);
    void loadFrame();
    void finish();      // RGB shift and wavelets on the stacked image (in the background)
    void refreshShown();
    ASDisplayStretch stretchFor(const CoreImage& img) const;
    static int progressCallback(void* user, double fraction, const char* message);

    ASLucky* lucky_ = nullptr;
    QString description_;
    QString sourceTitle_;    // the video, or the first image ("… ほか 9 枚"), without the extension
    int stackedFrames_ = 0;  // frames in the result
    int frameCount_ = 0;
    bool mono_ = false;
    QString target_ = QStringLiteral("planet");
    double keepPercent_ = 25;
    int apSize_ = 64;
    double scale_ = 1;
    bool localSelection_ = true;
    bool normalize_ = true;
    bool rgbAlign_ = true;
    bool waveletOn_ = true;
    QHash<QString, QString> wavelet_;
    int revision_ = 0;
    bool running_ = false;
    double progress_ = 0;
    QString status_;
    QString opening_;
    int openRequest_ = 0;
    void opened(ASLucky* l, const QStringList& paths);
    void openFailed(const QString& why);
    std::atomic<bool> cancel_{false};
    QVariantList quality_;
    std::vector<double> rawQuality_;
    int damaged_ = 0;
    int frameIndex_ = 0;
    QString frameNote_;
    CoreImage frame_, stacked_, finished_;
    QString resultMessage_;
    QString show_ = QStringLiteral("frame");
    QString display_ = QStringLiteral("asIs");
    QPointer<ImageHandle> image_, compare_;
    QString hoverText_;
    int frameGeneration_ = 0, finishGeneration_ = 0, shownGeneration_ = 0;
};
