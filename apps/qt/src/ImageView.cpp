#include "ImageView.h"

#include <QDateTime>
#include <QLineF>
#include <QPainter>
#include <QQuickWindow>
#include <QTimer>
#include <QtConcurrent/QtConcurrent>
#include <cmath>

ImageView::ImageView(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setAcceptedMouseButtons(Qt::LeftButton);
    setAcceptHoverEvents(true);
    setAcceptTouchEvents(true);
    setAntialiasing(false);
    setFillColor(QColor(24, 24, 26));
    detailTimer_ = new QTimer(this);
    detailTimer_->setSingleShot(true);
    detailTimer_->setInterval(120);
    connect(detailTimer_, &QTimer::timeout, this, &ImageView::requestDetail);
}

ImageView::~ImageView() { ++generation_; }

double ImageView::dpr() const { return window() ? window()->effectiveDevicePixelRatio() : 1.0; }

void ImageView::setImage(ImageHandle* image) {
    if (image_ == image) return;
    const bool sameSize = image_ && image && image_->width() == image->width() && image_->height() == image->height();
    // the same picture at another size (the preview replaced by the full image): the view stays where it is
    const bool scaled = image_ && image && !sameSize && image_->width() > 0 && image_->height() > 0 &&
                        std::abs(double(image->width()) / image_->width() - double(image->height()) / image_->height()) <
                            0.01 * double(image->width()) / image_->width();
    const double ratio = scaled ? double(image->width()) / image_->width() : 1.0;
    image_ = image;
    detail_ = QImage();
    ++generation_;
    if (fitting_ || (!sameSize && !scaled)) {
        fit();  // a new image of the same size keeps the view (another stretch …)
    } else {
        if (scaled) {
            origin_ *= ratio;
            originStart_ *= ratio;  // (the view being moved)
            scale_ /= ratio;
            clampOffset();
        }
        viewMoved();
    }
    emit imageChanged();
}

void ImageView::setOverlay(ImageHandle* mask) {
    if (overlay_ == mask) return;
    overlay_ = mask;
    overlayImage_ = QImage();
    if (mask && !mask->overview().isNull()) {
        // red where the mask is (the macOS app: 赤い部分 = the process applies there)
        const QImage g = mask->overview().convertToFormat(QImage::Format_ARGB32);
        overlayImage_ = QImage(g.size(), QImage::Format_ARGB32_Premultiplied);
        for (int y = 0; y < g.height(); ++y) {
            const QRgb* in = reinterpret_cast<const QRgb*>(g.constScanLine(y));
            QRgb* out = reinterpret_cast<QRgb*>(overlayImage_.scanLine(y));
            for (int x = 0; x < g.width(); ++x) {
                const int a = qGray(in[x]) * 115 / 255;  // at most 45 %
                out[x] = qRgba(255 * a / 255, 30 * a / 255, 30 * a / 255, a);
            }
        }
    }
    update();
    emit overlayChanged();
}

QPointF ImageView::fractionToItem(double fx, double fy) const {
    if (!image_) return QPointF();
    const double d = dpr();
    return QPointF((fx * image_->width() - origin_.x()) * scale_ / d, (fy * image_->height() - origin_.y()) * scale_ / d);
}

QPointF ImageView::itemToFraction(double x, double y) const {
    if (!image_ || image_->width() <= 0 || image_->height() <= 0) return QPointF();
    const QPointF ip = toImage(QPointF(x, y));
    return QPointF(ip.x() / image_->width(), ip.y() / image_->height());
}

void ImageView::setCompareImage(ImageHandle* image) {
    if (compare_ == image) return;
    compare_ = image;
    update();
    emit compareChanged();
}

void ImageView::setTool(QQuickItem* t) {
    if (tool_ == t) return;
    if (toolUsed_) endPointer();
    tool_ = t;
    unsetCursor();
    emit toolChanged();
}

void ImageView::setSplit(double s) {
    if (s == split_) return;
    split_ = s;
    update();
    emit compareChanged();
}

double ImageView::fitScale() const {
    if (!image_ || image_->width() <= 0 || width() <= 0) return 1;
    const double d = dpr();
    const double w = std::max(40.0, width() - 2 * fitMargin_), h = std::max(40.0, height() - 2 * fitMargin_);
    return std::min(w * d / image_->width(), h * d / image_->height());
}

void ImageView::setFitMargin(double m) {
    if (m == fitMargin_) return;
    fitMargin_ = m;
    emit fitMarginChanged();
    if (fitting_) fit();
}

void ImageView::fit() {
    scale_ = fitScale();
    fitting_ = true;
    if (image_) {
        const double d = dpr();
        origin_ = QPointF((image_->width() - width() * d / scale_) / 2, (image_->height() - height() * d / scale_) / 2);
    }
    viewMoved();
}

void ImageView::actualSize() {
    if (!image_) return;
    const QPointF c(width() / 2, height() / 2);
    zoomAround(c, dpr() / scale_);
}

void ImageView::zoomBy(double factor) { zoomAround(QPointF(width() / 2, height() / 2), factor); }

QPointF ImageView::toImage(QPointF p) const {
    const double d = dpr();
    return origin_ + QPointF(p.x() * d / scale_, p.y() * d / scale_);
}

void ImageView::zoomAround(QPointF p, double factor) {
    if (!image_) return;
    const QPointF before = toImage(p);
    const double minScale = std::min(fitScale(), 1.0) * 0.5;
    const double maxScale = 32 * dpr();
    scale_ = std::clamp(scale_ * factor, minScale, maxScale);
    fitting_ = std::abs(scale_ - fitScale()) < 1e-6;
    const double d = dpr();
    origin_ = before - QPointF(p.x() * d / scale_, p.y() * d / scale_);
    clampOffset();
    viewMoved();
}

void ImageView::clampOffset() {
    if (!image_) return;
    const double d = dpr();
    const double vw = width() * d / scale_, vh = height() * d / scale_;
    auto clampAxis = [](double o, double view, double size) {
        if (view >= size) return (size - view) / 2;  // centred
        return std::clamp(o, 0.0, size - view);
    };
    origin_.setX(clampAxis(origin_.x(), vw, image_->width()));
    origin_.setY(clampAxis(origin_.y(), vh, image_->height()));
}

void ImageView::viewMoved() {
    update();
    ++viewRevision_;
    emit viewChanged();
    // more detail than the overview has: render the visible part from the full image
    if (image_ && !image_->overview().isNull()) {
        const double overviewScale = double(image_->overview().width()) / std::max(1, image_->width());
        if (scale_ > overviewScale * 1.05) {
            detailTimer_->start();
            return;
        }
    }
    detail_ = QImage();
}

void ImageView::requestDetail() {
    if (!image_) return;
    const double d = dpr();
    QRectF view(origin_, QSizeF(width() * d / scale_, height() * d / scale_));
    view = view.intersected(QRectF(0, 0, image_->width(), image_->height()));
    if (view.isEmpty()) return;
    // whole pixels around the visible part
    const QRectF r(std::floor(view.left()), std::floor(view.top()),
                   std::ceil(view.right()) - std::floor(view.left()), std::ceil(view.bottom()) - std::floor(view.top()));
    const int outW = std::max(1, int(std::lround(r.width() * scale_)));
    const int outH = std::max(1, int(std::lround(r.height() * scale_)));
    if (outW > 8192 || outH > 8192) return;
    const int gen = ++generation_;
    const double s = scale_;
    // the image, its stretch and color mode by value: the render does not touch the handle
    const CoreImage keep = image_->image();
    const ASDisplayStretch stretch = image_->stretch();
    const int color = image_->colorMode();
    auto future = QtConcurrent::run([keep, stretch, color, r, outW, outH]() -> QImage {
        return ImageHandle::renderRegion(keep, color, stretch, r.x(), r.y(), r.width(), r.height(), outW, outH);
    });
    auto* watcher = new QFutureWatcher<QImage>(this);
    connect(watcher, &QFutureWatcher<QImage>::finished, this, [this, watcher, gen, r, s]() {
        watcher->deleteLater();
        if (gen != generation_) return;
        detail_ = watcher->result();
        detailRect_ = r;
        detailScale_ = s;
        update();
        emit viewChanged();
    });
    watcher->setFuture(future);
}

void ImageView::paint(QPainter* p) {
    if (!image_ || image_->overview().isNull()) return;
    const double d = dpr();
    p->save();
    p->scale(1 / d, 1 / d);  // device pixels
    auto target = [&](const QRectF& img) {
        return QRectF((img.x() - origin_.x()) * scale_, (img.y() - origin_.y()) * scale_, img.width() * scale_,
                      img.height() * scale_);
    };
    const QImage& ov = image_->overview();
    const QRectF whole(0, 0, image_->width(), image_->height());
    const double ovScale = double(ov.width()) / image_->width();
    p->setRenderHint(QPainter::SmoothPixmapTransform, scale_ < ovScale);
    p->drawImage(target(whole), ov, QRectF(0, 0, ov.width(), ov.height()));
    if (!detail_.isNull()) {
        p->setRenderHint(QPainter::SmoothPixmapTransform, false);
        p->drawImage(target(detailRect_), detail_, QRectF(0, 0, detail_.width(), detail_.height()));
    }
    // comparison: the image before on the left of the line (scaled to the same place)
    if (compare_ && !compare_->overview().isNull() && split_ >= 0) {
        const double lineX = split_ * width() * d;
        p->save();
        p->setClipRect(QRectF(0, 0, lineX, height() * d));
        const QImage& cv = compare_->overview();
        p->setRenderHint(QPainter::SmoothPixmapTransform, scale_ < double(cv.width()) / std::max(1, image_->width()));
        p->drawImage(target(whole), cv, QRectF(0, 0, cv.width(), cv.height()));
        p->restore();
        p->setRenderHint(QPainter::Antialiasing, true);
        p->setPen(QPen(QColor(255, 255, 255, 230), 2 * d));
        p->drawLine(QPointF(lineX, 0), QPointF(lineX, height() * d));
        p->setBrush(QColor(255, 255, 255, 230));
        p->drawEllipse(QPointF(lineX, height() * d / 2), 7 * d, 7 * d);
    }
    if (!overlayImage_.isNull()) {
        p->setRenderHint(QPainter::SmoothPixmapTransform, true);
        p->drawImage(target(whole), overlayImage_, QRectF(0, 0, overlayImage_.width(), overlayImage_.height()));
    }
    p->restore();
}

void ImageView::geometryChange(const QRectF& n, const QRectF& o) {
    QQuickPaintedItem::geometryChange(n, o);
    if (fitting_) fit();
    else {
        clampOffset();
        viewMoved();
    }
}

void ImageView::wheelEvent(QWheelEvent* e) {
    if (!image_) return;
    const double steps = e->angleDelta().y() / 120.0;
    if (steps == 0 && e->pixelDelta().y() != 0) {
        zoomAround(e->position(), std::pow(1.0025, e->pixelDelta().y()));
    } else {
        zoomAround(e->position(), std::pow(1.25, steps));
    }
    e->accept();
}

void ImageView::mousePressEvent(QMouseEvent* e) {
    pointerPress(e->position());
    e->accept();
}

void ImageView::mouseMoveEvent(QMouseEvent* e) { pointerMove(e->position(), e->modifiers() & Qt::ShiftModifier); }

void ImageView::mouseReleaseEvent(QMouseEvent* e) { pointerRelease(e->position(), false); }

void ImageView::mouseDoubleClickEvent(QMouseEvent* e) {
    if (!tool_ || !tool_->isVisible()) toggleZoom(e->position());  // (two quick drags of the frame are no double click)
}

void ImageView::mouseUngrabEvent() {
    if (toolUsed_ && tool_) QMetaObject::invokeMethod(tool_, "toolCancel");
    endPointer();
}

void ImageView::touchUngrabEvent() {
    if (toolUsed_ && tool_) QMetaObject::invokeMethod(tool_, "toolCancel");
    endPointer();
    pinching_ = false;
}

void ImageView::endPointer() {
    draggingSplit_ = false;
    dragging_ = false;
    toolUsed_ = false;
    unsetCursor();
    setKeepTouchGrab(false);
    setKeepMouseGrab(false);
}

void ImageView::pointerPress(QPointF p, bool touch) {
    slop_ = touch ? 12 : 3;  // (a finger is never still: a tap stays a tap)
    if (tool_ && tool_->isVisible() && image_) {
        QVariant used;
        QMetaObject::invokeMethod(tool_, "toolPress", Q_RETURN_ARG(QVariant, used), Q_ARG(QVariant, p.x()),
                                  Q_ARG(QVariant, p.y()), Q_ARG(QVariant, touch));
        if (used.toBool()) {
            toolUsed_ = true;
            toolMoved_ = false;
            toolSlop_ = QPointF();
            pressPos_ = p;
            if (touch) slop_ = 5;  // (a frame is put in place finely)
            setKeepTouchGrab(true);  // (nothing around the image scrolls meanwhile)
            setKeepMouseGrab(true);
            return;
        }
    }
    // the comparison line can be grabbed ±12 px around it; in the whole view (nothing to move) anywhere
    if (compare_ && split_ >= 0 && (std::abs(p.x() - split_ * width()) <= 12 || fitting_)) {
        draggingSplit_ = true;
        setSplit(std::clamp(p.x() / std::max(1.0, width()), 0.0, 1.0));
        return;
    }
    dragging_ = true;
    moved_ = false;
    pressPos_ = p;
    dragStart_ = p;
    originStart_ = origin_;
    setCursor(Qt::ClosedHandCursor);
}

void ImageView::pointerMove(QPointF p, bool shift) {
    if (toolUsed_) {
        if (!toolMoved_ && (p - pressPos_).manhattanLength() > slop_) {
            toolMoved_ = true;
            if (slop_ > 3) toolSlop_ = p - pressPos_;  // (no jump)
        }
        if (toolMoved_ && tool_)
            QMetaObject::invokeMethod(tool_, "toolMove", Q_ARG(QVariant, p.x() - toolSlop_.x()),
                                      Q_ARG(QVariant, p.y() - toolSlop_.y()), Q_ARG(QVariant, shift));
        return;
    }
    if (draggingSplit_) {
        setSplit(std::clamp(p.x() / std::max(1.0, width()), 0.0, 1.0));
        return;
    }
    if (!dragging_ || !image_) return;
    if ((p - pressPos_).manhattanLength() > slop_ && !moved_) {
        moved_ = true;
        dragStart_ = p;  // (no jump)
    }
    if (!moved_) return;
    const double d = dpr();
    const QPointF delta = p - dragStart_;
    origin_ = originStart_ - QPointF(delta.x() * d / scale_, delta.y() * d / scale_);
    fitting_ = false;
    clampOffset();
    viewMoved();
}

void ImageView::pointerRelease(QPointF p, bool touch) {
    const bool click = dragging_ && !moved_;
    if (toolUsed_ && tool_) QMetaObject::invokeMethod(tool_, "toolRelease");
    endPointer();
    if (click && image_) {
        const QPointF ip = toImage(p);
        const int x = int(std::floor(ip.x())), y = int(std::floor(ip.y()));
        if (x >= 0 && y >= 0 && x < image_->width() && y < image_->height()) {
            if (touch) emit hovered(x, y);  // (no pointer to hover with: the values of the pixel tapped)
            emit clicked(x, y);
        }
    }
}

void ImageView::pinch(double x0, double y0, double x1, double y1, double factor) {
    if (!image_) return;
    if (factor > 0) zoomAround(QPointF(x1, y1), factor);
    const double d = dpr();
    origin_ -= QPointF((x1 - x0) * d / scale_, (y1 - y0) * d / scale_);
    fitting_ = false;
    clampOffset();
    viewMoved();
}

void ImageView::toggleZoom(QPointF p) {
    if (fitting_) zoomAround(p, dpr() / scale_);
    else fit();
}

void ImageView::touchEvent(QTouchEvent* e) {
    const QList<QEventPoint>& points = e->points();
    int down = 0;
    for (const QEventPoint& pt : points)
        if (pt.state() != QEventPoint::State::Released) ++down;
    if (e->type() == QEvent::TouchCancel) {
        if (toolUsed_ && tool_) QMetaObject::invokeMethod(tool_, "toolCancel");
        endPointer();
        pinching_ = false;
        e->accept();
        return;
    }
    if (points.size() >= 2 && down >= 2) {
        // two fingers: zoom around their middle, move with it
        const QPointF a = points[0].position(), b = points[1].position();
        const QPointF mid = (a + b) / 2;
        const double distance = QLineF(a, b).length();
        if (!pinching_) {
            if (toolUsed_ && tool_) QMetaObject::invokeMethod(tool_, "toolCancel");
            endPointer();  // (the move of one finger before)
            pinching_ = true;
        } else if (image_) {
            if (pinchDistance_ > 8 && distance > 8) zoomAround(mid, distance / pinchDistance_);
            const double d = dpr();
            const QPointF delta = mid - pinchMid_;
            origin_ -= QPointF(delta.x() * d / scale_, delta.y() * d / scale_);
            fitting_ = false;
            clampOffset();
            viewMoved();
        }
        pinchMid_ = mid;
        pinchDistance_ = distance;
        e->accept();
        return;
    }
    if (pinching_) {  // the fingers of a zoom are lifted one by one: nothing moves until all are
        if (e->type() == QEvent::TouchEnd || down == 0) pinching_ = false;
        e->accept();
        return;
    }
    if (points.isEmpty()) return;
    const QPointF p = points[0].position();
    switch (e->type()) {
    case QEvent::TouchBegin:
        pointerPress(p, true);
        break;
    case QEvent::TouchUpdate:
        pointerMove(p);
        break;
    case QEvent::TouchEnd: {
        const bool tap = (dragging_ && !moved_) || (toolUsed_ && !toolMoved_);
        pointerRelease(p, true);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if (tap && now - lastTapTime_ < 350 && QLineF(p, lastTapPos_).length() < 40) {
            toggleZoom(p);
            lastTapTime_ = 0;
        } else if (tap) {
            lastTapTime_ = now;
            lastTapPos_ = p;
        }
        break;
    }
    default:
        break;
    }
    e->accept();
}

void ImageView::hoverMoveEvent(QHoverEvent* e) {
    if (!image_) return;
    const QPointF ip = toImage(e->position());
    const int x = int(std::floor(ip.x())), y = int(std::floor(ip.y()));
    if (x < 0 || y < 0 || x >= image_->width() || y >= image_->height()) emit hovered(-1, -1);
    else emit hovered(x, y);
    if (tool_ && tool_->isVisible() && !toolUsed_) {
        QVariant shape;
        QMetaObject::invokeMethod(tool_, "toolHover", Q_RETURN_ARG(QVariant, shape), Q_ARG(QVariant, e->position().x()),
                                  Q_ARG(QVariant, e->position().y()));
        const int k = shape.toInt();
        if (k < 0) unsetCursor();
        else setCursor(Qt::CursorShape(k));
    }
}

void ImageView::hoverLeaveEvent(QHoverEvent*) { emit hovered(-1, -1); }
