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
    // room left around the whole picture (the handles of the crop frame at its edges stay in reach)
    Q_PROPERTY(double fitMargin READ fitMargin WRITE setFitMargin NOTIFY fitMarginChanged)
    Q_PROPERTY(double minZoom READ minZoom NOTIFY viewChanged)    // the range of the zoom
    Q_PROPERTY(double maxZoom READ maxZoom CONSTANT)
    Q_PROPERTY(bool fitting READ fitting NOTIFY viewChanged)      // the whole image is shown
    Q_PROPERTY(bool detailShown READ detailShown NOTIFY viewChanged)
    // comparison: the image before, shown left of the line at `split` (0..1 of the width; < 0: no comparison)
    Q_PROPERTY(ImageHandle* compareImage READ compareImage WRITE setCompareImage NOTIFY compareChanged)
    Q_PROPERTY(double split READ split WRITE setSplit NOTIFY compareChanged)
    // a mask shown in red over the image (1 plane, 0…1; null: none)
    Q_PROPERTY(ImageHandle* overlay READ overlay WRITE setOverlay NOTIFY overlayChanged)
    // changes whenever the view moves or zooms (bindings of overlays drawn in QML)
    Q_PROPERTY(int viewRevision READ viewRevision NOTIFY viewChanged)
    // a tool drawn over the image that gets the pointer first (the crop frame), as on the Mac: an item with
    // toolPress(x, y, finger) → true: it uses the press, toolMove(x, y, shift), toolRelease(), toolCancel() (a second
    // finger came: what the first did is taken back) and toolHover(x, y) → a cursor shape (-1: none)
    Q_PROPERTY(QQuickItem* tool READ tool WRITE setTool NOTIFY toolChanged)
    Q_PROPERTY(int imageWidth READ imageWidth NOTIFY imageChanged)
    Q_PROPERTY(int imageHeight READ imageHeight NOTIFY imageChanged)
public:
    explicit ImageView(QQuickItem* parent = nullptr);
    ~ImageView() override;

    ImageHandle* image() const { return image_; }
    void setImage(ImageHandle* image);
    ImageHandle* compareImage() const { return compare_; }
    void setCompareImage(ImageHandle* image);
    double split() const { return split_; }
    void setSplit(double s);
    double minZoom() const { return std::min(fitScale(), 1.0) * 0.5 / std::max(1.0, dpr()); }
    double maxZoom() const { return 32; }
    double zoom() const { return scale_ / std::max(1.0, dpr()); }
    bool fitting() const { return fitting_; }
    double fitMargin() const { return fitMargin_; }
    void setFitMargin(double m);
    bool detailShown() const { return !detail_.isNull(); }
    ImageHandle* overlay() const { return overlay_; }
    void setOverlay(ImageHandle* mask);
    QQuickItem* tool() const { return tool_; }
    void setTool(QQuickItem* t);
    int viewRevision() const { return viewRevision_; }
    int imageWidth() const { return image_ ? image_->width() : 0; }
    int imageHeight() const { return image_ ? image_->height() : 0; }

    // fractions of the image (0…1 of width / height) to item coordinates and back
    Q_INVOKABLE QPointF fractionToItem(double fx, double fy) const;
    Q_INVOKABLE QPointF itemToFraction(double x, double y) const;
    Q_INVOKABLE double itemScale() const { return scale_ / std::max(1.0, dpr()); }  // item px per image px

    Q_INVOKABLE void fit();
    Q_INVOKABLE void actualSize();               // 1 image pixel = 1 screen pixel
    Q_INVOKABLE void pinch(double x0, double y0, double x1, double y1, double factor);  // two fingers over the view
    Q_INVOKABLE void zoomBy(double factor);       // around the centre

    void paint(QPainter* painter) override;

signals:
    void fitMarginChanged();
    void imageChanged();
    void viewChanged();
    void compareChanged();
    void overlayChanged();
    void toolChanged();
    // image pixel under the pointer (-1, -1: outside)
    void hovered(int x, int y);
    // a click without moving (image pixels)
    void clicked(int x, int y);

protected:
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void hoverMoveEvent(QHoverEvent* e) override;
    void hoverLeaveEvent(QHoverEvent* e) override;
    // phones, tablets, touch screens: one finger moves (a tap: the pixel's values, a double tap: 100% / whole
    // image), two fingers zoom and move
    void touchEvent(QTouchEvent* e) override;
    void mouseUngrabEvent() override;
    void touchUngrabEvent() override;

private:
    double dpr() const;
    double fitScale() const;
    void clampOffset();
    void zoomAround(QPointF itemPoint, double factor);
    QPointF toImage(QPointF itemPoint) const;
    void viewMoved();
    void requestDetail();
    // the pointer (mouse or one finger)
    void pointerPress(QPointF p, bool touch = false);
    void pointerMove(QPointF p, bool shift = false);
    void pointerRelease(QPointF p, bool touch);
    void toggleZoom(QPointF p);  // double click / double tap
    void endPointer();

    bool toolUsed_ = false;   // the tool has the pointer
    bool toolMoved_ = false;
    QPointF toolSlop_;        // how far the finger went before it counted as a drag
    QPointer<QQuickItem> tool_;
    QPointer<ImageHandle> image_, compare_, overlay_;
    QImage overlayImage_;  // the mask as red with alpha
    int viewRevision_ = 0;
    QPointF pressPos_;
    bool moved_ = false;
    double slop_ = 3;          // how far a press moves before it is a drag
    double split_ = -1;
    bool draggingSplit_ = false;
    double scale_ = 1;      // device pixels per image pixel
    QPointF origin_;        // image point at the top left of the item
    bool fitting_ = true;
    double fitMargin_ = 0;
    bool dragging_ = false;
    QPointF dragStart_, originStart_;
    bool pinching_ = false;   // two fingers (until all are lifted)
    QPointF pinchMid_;
    double pinchDistance_ = 0;
    qint64 lastTapTime_ = 0;  // double taps
    QPointF lastTapPos_;
    QImage detail_;
    QRectF detailRect_;     // image rect of detail_
    double detailScale_ = 0;
    std::atomic<int> generation_{0};
    class QTimer* detailTimer_;
};
