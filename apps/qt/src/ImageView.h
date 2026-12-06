// A zoomable viewer of an image of the core (QML "AstroImageView"). The overview is drawn at once; when
// zoomed in further than the overview has detail, the visible part is rendered from the full image in the
// background and drawn over it. Wheel: zoom around the pointer; drag: move; double-click: whole / 100%.
#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QRectF>
#include <atomic>

#include "CoreBridge.h"

class ImageView : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(ImageHandle* image READ image WRITE setImage NOTIFY imageChanged)
    Q_PROPERTY(double zoom READ zoom NOTIFY viewChanged)          // screen pixels per image pixel
    Q_PROPERTY(bool fitting READ fitting NOTIFY viewChanged)      // the whole image is shown
    Q_PROPERTY(bool detailShown READ detailShown NOTIFY viewChanged)
    // comparison: the image before, shown left of the line at `split` (0..1 of the width; < 0: no comparison)
    Q_PROPERTY(ImageHandle* compareImage READ compareImage WRITE setCompareImage NOTIFY compareChanged)
    Q_PROPERTY(double split READ split WRITE setSplit NOTIFY compareChanged)
public:
    explicit ImageView(QQuickItem* parent = nullptr);
    ~ImageView() override;

    ImageHandle* image() const { return image_; }
    void setImage(ImageHandle* image);
    ImageHandle* compareImage() const { return compare_; }
    void setCompareImage(ImageHandle* image);
    double split() const { return split_; }
    void setSplit(double s);
    double zoom() const { return scale_ / std::max(1.0, dpr()); }
    bool fitting() const { return fitting_; }
    bool detailShown() const { return !detail_.isNull(); }

    Q_INVOKABLE void fit();
    Q_INVOKABLE void actualSize();               // 1 image pixel = 1 screen pixel
    Q_INVOKABLE void zoomBy(double factor);       // around the centre

    void paint(QPainter* painter) override;

signals:
    void imageChanged();
    void viewChanged();
    void compareChanged();
    // image pixel under the pointer (-1, -1: outside)
    void hovered(int x, int y);

protected:
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void hoverMoveEvent(QHoverEvent* e) override;
    void hoverLeaveEvent(QHoverEvent* e) override;

private:
    double dpr() const;
    double fitScale() const;
    void clampOffset();
    void zoomAround(QPointF itemPoint, double factor);
    QPointF toImage(QPointF itemPoint) const;
    void viewMoved();
    void requestDetail();

    QPointer<ImageHandle> image_, compare_;
    double split_ = -1;
    bool draggingSplit_ = false;
    double scale_ = 1;      // device pixels per image pixel
    QPointF origin_;        // image point at the top left of the item
    bool fitting_ = true;
    bool dragging_ = false;
    QPointF dragStart_, originStart_;
    QImage detail_;
    QRectF detailRect_;     // image rect of detail_
    double detailScale_ = 0;
    std::atomic<int> generation_{0};
    class QTimer* detailTimer_;
};
