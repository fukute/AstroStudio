// Small line icons drawn from vector paths (24 × 24), tinted with any colour: the tool rail, the lists
// and the history of the Image Adjustment (the counterparts of the SF Symbols of the macOS app; own
// drawings, no image files and no extra Qt modules).
#pragma once

#include <QColor>
#include <QQuickPaintedItem>
#include <QString>

class Icon : public QQuickPaintedItem {
    Q_OBJECT
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY changed)
    Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY changed)
    Q_PROPERTY(double lineWidth READ lineWidth WRITE setLineWidth NOTIFY changed)  // in 24-unit icon space

public:
    explicit Icon(QQuickItem* parent = nullptr);

    QString name() const { return name_; }
    void setName(const QString& n);
    QColor color() const { return color_; }
    void setColor(const QColor& c);
    double lineWidth() const { return lineWidth_; }
    void setLineWidth(double w);

    void paint(QPainter* painter) override;

    // the icon of a process (the same choices as componentIcon of the macOS app) and of a category
    static QString componentIcon(const QString& componentId);
    static QString categoryIcon(const QString& category);

signals:
    void changed();

private:
    QString name_;
    QColor color_ = Qt::black;
    double lineWidth_ = 1.7;
};
