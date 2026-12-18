// The core (C API) for the Qt app: the catalog of the processes, images.
#pragma once

#include <array>

#include <QImage>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <memory>

#include "AstroCore.h"

// an image of the core (shared: freed when the last holder lets go)
using CoreImage = std::shared_ptr<ASImage>;
CoreImage wrapImage(ASImage* image);
CoreImage loadImage(const QString& path, QString* error);

// the frame roles of the processing flow (AS_ROLE_*) and the input.files parameter of each
struct FrameRoleInfo {
    int role;
    const char* key;     // parameter of input.files
    const char* label;   // Japanese (L())
};
extern const FrameRoleInfo kFrameRoles[5];

// urls / paths of files and folders: the supported image files (folders: their files, sorted by name)
QStringList expandImageFiles(const QVariantList& urls);

// texts about an image (the same as the macOS app)
QString imageSummary(const ASImageInfo& info);
QString statisticsText(const ASImage* image);
QString pixelText(const ASImage* image, int x, int y);

// An image shown in a viewer: the image, its display stretch (the same for the overview and every zoomed
// part) and an overview (rendered once)
class ImageHandle : public QObject {
    Q_OBJECT
    Q_PROPERTY(int width READ width CONSTANT)
    Q_PROPERTY(int height READ height CONSTANT)
public:
    ImageHandle(CoreImage image, int colorMode, int stretchMode, int overviewMax = 2400, QObject* parent = nullptr);
    ImageHandle(CoreImage image, int colorMode, const ASDisplayStretch& stretch, int overviewMax = 2400,
                QObject* parent = nullptr);
    // an 8-bit table after the display stretch (R, G, B × 256: a tone curve only for the eyes, the live stack)
    using ToneTable = std::array<uint8_t, 768>;
    ImageHandle(CoreImage image, int colorMode, const ASDisplayStretch& stretch, std::shared_ptr<const ToneTable> table,
                int overviewMax = 2400, QObject* parent = nullptr);
    int width() const { return width_; }
    int height() const { return height_; }
    const CoreImage& image() const { return image_; }
    const ASDisplayStretch& stretch() const { return stretch_; }
    int colorMode() const { return colorMode_; }
    const QImage& overview() const { return overview_; }
    bool isLinearDisplay() const { return stretch_.linear != 0; }
    // the region (x, y, w, h in image pixels) at outW x outH (thread safe)
    QImage renderRegion(double x, double y, double w, double h, int outW, int outH) const;
    static QImage renderRegion(const CoreImage& image, int colorMode, const ASDisplayStretch& stretch, double x,
                               double y, double w, double h, int outW, int outH);

private:
    void makeOverview(int overviewMax);
    CoreImage image_;
    std::shared_ptr<const ToneTable> table_;
    int colorMode_;
    ASDisplayStretch stretch_{};
    QImage overview_;
    int width_ = 0, height_ = 0;
};

// The processes of the core, for QML (singleton "Catalog")
class Catalog : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool rawSupport READ rawSupport CONSTANT)
    Q_PROPERTY(int physicalMemoryMB READ physicalMemoryMB CONSTANT)
    Q_PROPERTY(int autoMemoryMB READ autoMemoryMB CONSTANT)
    Q_PROPERTY(QStringList extensions READ supportedExtensions CONSTANT)
    // GPU (OpenCL on Windows / Linux): the user setting (saved) and the state (the self test runs in the background)
    Q_PROPERTY(bool gpuEnabled READ gpuEnabled WRITE setGpuEnabled NOTIFY gpuChanged)
    Q_PROPERTY(QString gpuStatus READ gpuStatus NOTIFY gpuChanged)
    Q_PROPERTY(bool gpuInUse READ gpuInUse NOTIFY gpuChanged)
public:
    static Catalog& instance();
    QString version() const;
    bool rawSupport() const;
    int physicalMemoryMB() const;
    int autoMemoryMB() const;
    QStringList supportedExtensions() const;

    // [{category, title, items: [{id, name, description}]}] in the order of the core
    Q_INVOKABLE QVariantList groups() const;
    // the processes offered one by one in the Image Adjustment (WorkspaceCatalog.processGroups of the
    // macOS app): 基本補正 (with the tone curve) and レンズ補正 first; masks and crop have their own tools
    Q_INVOKABLE QVariantList workspaceGroups() const;
    Q_INVOKABLE QVariantList composites() const;  // 複数ファイルの合成 (compose.*)
    Q_INVOKABLE QString componentIcon(const QString& id) const;
    Q_INVOKABLE QString categoryIcon(const QString& category) const;
    // transfer function of a tone process (channel 0 = RGB, 1…3 = R, G, B) without an input image
    Q_INVOKABLE QVariantList transferCurve(const QString& id, const QVariantMap& params, int channel, int n) const;
    // {id, name, category, categoryTitle, description, transform, params: [{key, label, description, type,
    //  defaultValue, min, max, bounded, options: [{value, label}]}]}
    Q_INVOKABLE QVariantMap component(const QString& id) const;
    Q_INVOKABLE QString name(const QString& id) const;
    Q_INVOKABLE QString categoryTitle(const QString& category) const;

    bool gpuEnabled() const { return gpuSetting_; }
    void setGpuEnabled(bool on);
    QString gpuStatus() const { return gpuStatus_; }
    bool gpuInUse() const { return gpuInUse_; }
    void refreshGpu();  // the state again, off the main thread

signals:
    void gpuChanged();

private:
    Catalog();
    QVariantList components_;
    QHash<QString, int> index_;
    QVariantMap layer_;  // レイヤー (layer.group): not a process of the core, only for the settings of a layer
    bool gpuSetting_ = true;
    QString gpuStatus_;
    bool gpuInUse_ = false;
};
