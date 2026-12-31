#include "Icon.h"

#include <QHash>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace {

// ---------------------------------------------------------------- SVG path data (M L H V C S Q A Z)

class PathParser {
public:
    explicit PathParser(const QString& d) : s_(d) {}

    QPainterPath parse() {
        QPainterPath p;
        QChar cmd;
        QPointF cur, start, lastCtrl;
        QChar lastCmd;
        while (true) {
            skip();
            if (i_ >= s_.size()) break;
            if (s_[i_].isLetter()) cmd = s_[i_++];
            else if (cmd.isNull()) break;
            const bool rel = cmd.isLower();
            const QChar c = cmd.toUpper();
            const QPointF o = rel ? cur : QPointF();
            if (c == 'Z') {
                p.closeSubpath();
                cur = start;
                lastCmd = c;
                cmd = QChar();  // no implicit repetition
                continue;
            }
            if (c == 'M') {
                cur = o + pt();
                start = cur;
                p.moveTo(cur);
                cmd = rel ? QChar('l') : QChar('L');  // following pairs are line segments
            } else if (c == 'L') {
                cur = o + pt();
                p.lineTo(cur);
            } else if (c == 'H') {
                cur.setX((rel ? cur.x() : 0) + num());
                p.lineTo(cur);
            } else if (c == 'V') {
                cur.setY((rel ? cur.y() : 0) + num());
                p.lineTo(cur);
            } else if (c == 'C') {
                const QPointF c1 = o + pt(), c2 = o + pt(), e = o + pt();
                p.cubicTo(c1, c2, e);
                lastCtrl = c2;
                cur = e;
            } else if (c == 'S') {
                const QPointF c1 = (lastCmd == 'C' || lastCmd == 'S') ? 2 * cur - lastCtrl : cur;
                const QPointF c2 = o + pt(), e = o + pt();
                p.cubicTo(c1, c2, e);
                lastCtrl = c2;
                cur = e;
            } else if (c == 'Q') {
                const QPointF c1 = o + pt(), e = o + pt();
                p.quadTo(c1, e);
                cur = e;
            } else if (c == 'A') {
                const double rx = num();
                const double ry = num();
                num();  // rotation: not used by these icons
                const bool large = num() != 0;
                const bool sweep = num() != 0;
                const QPointF e = o + pt();
                arc(p, cur, e, rx, ry, large, sweep);
                cur = e;
            } else {
                break;
            }
            lastCmd = c;
        }
        return p;
    }

private:
    // x then y (the order of function arguments is not defined in C++)
    QPointF pt() {
        const double x = num();
        const double y = num();
        return QPointF(x, y);
    }
    void skip() {
        while (i_ < s_.size() && (s_[i_].isSpace() || s_[i_] == ',')) ++i_;
    }
    double num() {
        skip();
        const int b = i_;
        if (i_ < s_.size() && (s_[i_] == '-' || s_[i_] == '+')) ++i_;
        bool dot = false;
        while (i_ < s_.size() && (s_[i_].isDigit() || (s_[i_] == '.' && !dot))) {
            if (s_[i_] == '.') dot = true;
            ++i_;
        }
        return s_.mid(b, i_ - b).toDouble();
    }
    // the arc of an axis-aligned ellipse from a to b (SVG endpoint parameterization)
    static void arc(QPainterPath& p, QPointF a, QPointF b, double rx, double ry, bool large, bool sweep) {
        rx = std::fabs(rx);
        ry = std::fabs(ry);
        if (rx < 1e-9 || ry < 1e-9 || a == b) {
            p.lineTo(b);
            return;
        }
        const double x1 = (a.x() - b.x()) / 2, y1 = (a.y() - b.y()) / 2;
        double l = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (l > 1) {
            rx *= std::sqrt(l);
            ry *= std::sqrt(l);
        }
        const double num = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        const double den = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        double k = std::sqrt(std::max(0.0, num / den));
        if (large == sweep) k = -k;
        const double cx1 = k * rx * y1 / ry, cy1 = -k * ry * x1 / rx;
        const double cx = cx1 + (a.x() + b.x()) / 2, cy = cy1 + (a.y() + b.y()) / 2;
        auto angle = [](double ux, double uy) { return std::atan2(uy, ux); };
        const double t1 = angle((x1 - cx1) / rx, (y1 - cy1) / ry);
        double dt = angle((-x1 - cx1) / rx, (-y1 - cy1) / ry) - t1;
        constexpr double pi = 3.14159265358979323846;
        if (sweep && dt < 0) dt += 2 * pi;
        if (!sweep && dt > 0) dt -= 2 * pi;
        // Qt: counter-clockwise degrees on the screen, SVG: clockwise radians (y down)
        p.arcTo(QRectF(cx - rx, cy - ry, 2 * rx, 2 * ry), -t1 * 180 / pi, -dt * 180 / pi);
    }

    QString s_;
    int i_ = 0;
};

// ---------------------------------------------------------------- the icons
// parts separated by "|": "s:" stroke, "f:" fill, "d:" dashed stroke, "c:" cut out (fill), "k:" cut out (stroke)

QString circle(double cx, double cy, double r) {
    return QStringLiteral("M%1 %2a%3 %3 0 1 0 %4 0a%3 %3 0 1 0 %5 0z")
        .arg(cx - r).arg(cy).arg(r).arg(2 * r).arg(-2 * r);
}

const QHash<QString, QString>& table() {
    static const QHash<QString, QString> t = [] {
        QHash<QString, QString> h;
        const QString star = QStringLiteral("M12 2Q13 11 22 12Q13 13 12 22Q11 13 2 12Q11 11 12 2Z");
        h["sparkle"] = "f:" + star;
        h["sparkles"] = QStringLiteral("f:M10 5Q11 12 18 13Q11 14 10 21Q9 14 2 13Q9 12 10 5Z|"
                                       "f:M18.5 2Q19 5.5 22 6Q19 6.5 18.5 10Q18 6.5 15 6Q18 5.5 18.5 2Z");
        h["books"] = QStringLiteral("s:M3.5 4h4v16h-4z|s:M9.5 4h4v16h-4z|s:M15.2 5.3l3.5-.9 3.8 14.6-3.5.9z");
        h["crop"] = QStringLiteral("s:M6 2v16h16|s:M2 6h16v16");
        h["masks"] = "s:" + circle(12, 12, 9) + "|f:M12 3a9 9 0 0 0 0 18z";
        h["halfLeft"] = h["masks"];
        h["halfRight"] = "s:" + circle(12, 12, 9) + "|f:M12 3a9 9 0 0 1 0 18z";
        h["layers"] = QStringLiteral("s:M12 3l9 4.5-9 4.5-9-4.5z|s:M3 12l9 4.5 9-4.5|s:M3 16.5l9 4.5 9-4.5");
        h["stack2"] = QStringLiteral("s:M8 8h12v12H8z|s:M16 8V4H4v12h4");
        h["curve"] = QStringLiteral("s:M3 3v18h18|s:M5.5 18.5C11 18.5 10.5 6 19 5.5|f:") + circle(5.5, 18.5, 1.8)
                     + "|f:" + circle(19, 5.5, 1.8);
        h["slider"] = QStringLiteral("s:M3 6h18M3 12h18M3 18h18|f:") + circle(8, 6, 2.4) + "|f:" + circle(15.5, 12, 2.4)
                      + "|f:" + circle(10, 18, 2.4);
        h["palette"] = QStringLiteral(
                           "s:M12 3a9 9 0 1 0 0 18c1.6 0 2.1-1.1 1.5-2.3-.7-1.4.2-2.9 1.8-2.9H17a4 4 0 0 0 4-4c0-4.9-4-8.8-9-8.8z|f:")
                       + circle(7.5, 11, 1.4) + "|f:" + circle(10, 7, 1.4) + "|f:" + circle(15, 7.5, 1.4);
        h["background"] = QStringLiteral("s:M3 3h18v18H3z|s:M3 9l6-6M3 15L15 3M3 21L21 3M9 21l12-12M15 21l6-6");
        {
            QString n = QStringLiteral("s:M3 3h18v18H3z");
            const double pts[][2] = {{7, 7}, {12, 6.5}, {17, 8}, {8.5, 12}, {14, 11.5}, {17.5, 14}, {6.5, 17}, {11.5, 16.5}, {16, 18}};
            for (auto& q : pts) n += "|f:" + circle(q[0], q[1], 1.15);
            h["noise"] = n;
        }
        h["filters"] = "s:" + circle(12, 8.5, 5.5) + "|s:" + circle(8.2, 15, 5.5) + "|s:" + circle(15.8, 15, 5.5);
        h["bandage"] = QStringLiteral("s:M4.5 15.5l11-11a3.5 3.5 0 0 1 5 5l-11 11a3.5 3.5 0 0 1-5-5z|f:") + circle(10.8, 10.8, .9)
                       + "|f:" + circle(13.2, 13.2, .9) + "|f:" + circle(10.8, 13.2, .9) + "|f:" + circle(13.2, 10.8, .9);
        h["function"] = QStringLiteral("s:M14.5 3.5c-2.2 0-3.3 1.2-3.7 3.4L8.6 18.6c-.4 2.2-1.5 2.9-3.6 2.9|s:M7.5 9.5h7|"
                                       "s:M14 12.5l6 7|s:M20 12.5l-6 7");
        h["lens"] = QStringLiteral("s:M3.5 6h17v12h-17z|f:") + circle(12, 12, 3);
        h["moon"] = QStringLiteral("s:M13.5 3.5a8.6 8.6 0 1 0 7 12.8A7 7 0 0 1 13.5 3.5z|"
                                   "f:M19 2.5Q19.3 4.7 21.5 5Q19.3 5.3 19 7.5Q18.7 5.3 16.5 5Q18.7 4.7 19 2.5Z");
        h["folder"] = QStringLiteral("s:M3 6.5V18a1 1 0 0 0 1 1h16a1 1 0 0 0 1-1V8.5a1 1 0 0 0-1-1h-8.2L9.6 5H4a1 1 0 0 0-1 1.5z");
        h["save"] = QStringLiteral("s:M12 3v11|s:M8 10l4 4 4-4|s:M7.5 8H5v12h14V8h-2.5");
        h["export"] = QStringLiteral("s:M12 15V3|s:M8 7l4-4 4 4|s:M7.5 10H5v11h14V10h-2.5");
        h["chevronLeft"] = QStringLiteral("s:M15 4l-8 8 8 8");
        h["chevronRight"] = QStringLiteral("s:M9 4l8 8-8 8");
        h["closeFill"] = "f:" + circle(12, 12, 9.5) + "|k:M8.5 8.5l7 7M15.5 8.5l-7 7";
        h["close"] = QStringLiteral("s:M6 6l12 12M18 6L6 18");
        h["plus"] = QStringLiteral("s:M12 5v14M5 12h14");
        h["minus"] = QStringLiteral("s:M5 12h14");
        h["plusCircle"] = "s:" + circle(12, 12, 9) + "|s:M12 7.5v9M7.5 12h9";
        h["plusCircleFill"] = "f:" + circle(12, 12, 9.5) + "|k:M12 7.5v9M7.5 12h9";
        h["pencil"] = QStringLiteral("s:M4 20l1-5L16 4l4 4L9 19z|s:M14 6l4 4");
        h["pencilCircleFill"] = "f:" + circle(12, 12, 9.5) + "|k:M8 16l.6-2.8 6-6 2.2 2.2-6 6z";
        h["trash"] = QStringLiteral("s:M4 7h16|s:M9 7V4h6v3|s:M6 7l1 13h10l1-13|s:M10 11v6M14 11v6");
        h["eye"] = QStringLiteral("s:M2 12C5 7 8.5 5 12 5s7 2 10 7c-3 5-6.5 7-10 7S5 17 2 12z|s:") + circle(12, 12, 3);
        h["eyeSlash"] = h["eye"] + "|s:M4 3l16 18";
        h["grip"] = QStringLiteral("s:M5 8h14M5 12h14M5 16h14");
        h["clock"] = QStringLiteral("s:M4.2 13A8 8 0 1 0 6.3 6.4|s:M3.5 3.5V8H8|s:M12 7.5v5l3.2 2");
        h["ellipsis"] = "s:" + circle(12, 12, 9) + "|f:" + circle(7.8, 12, 1.3) + "|f:" + circle(12, 12, 1.3) + "|f:"
                        + circle(16.2, 12, 1.3);
        h["photo"] = QStringLiteral("s:M3 5h18v14H3z|s:M3 16.5l5-5 4 4 3-3 6 6|f:") + circle(16, 9, 1.6);
        h["warningFill"] = QStringLiteral("f:M12 2.5L22.5 20.5H1.5z|c:M11 8.5h2l-.3 6.5h-1.4z|c:") + circle(12, 17.5, 1.1);
        h["wand"] = QStringLiteral("s:M4 20L15.5 8.5|s:M13.5 6.5l4 4|f:M19 2Q19.3 4.2 21.5 4.5Q19.3 4.8 19 7Q18.7 4.8 16.5 4.5Q18.7 4.2 19 2Z|"
                                   "f:M8 3Q8.2 4.8 10 5Q8.2 5.2 8 7Q7.8 5.2 6 5Q7.8 4.8 8 3Z|"
                                   "f:M19.5 14Q19.7 15.8 21.5 16Q19.7 16.2 19.5 18Q19.3 16.2 17.5 16Q19.3 15.8 19.5 14Z");
        h["zoomIn"] = "s:" + circle(10, 10, 6.5) + "|s:M15 15l6 6|s:M10 7v6M7 10h6";
        h["zoomOut"] = "s:" + circle(10, 10, 6.5) + "|s:M15 15l6 6|s:M7 10h6";
        h["fit"] = QStringLiteral("s:M4 9V4h5M15 4h5v5M20 15v5h-5M9 20H4v-5");
        h["sun"] = "s:" + circle(12, 12, 4) + "|s:M12 2v3M12 19v3M2 12h3M19 12h3M4.9 4.9l2.1 2.1M17 17l2.1 2.1M4.9 19.1L7 17M17 7l2.1-2.1";
        h["flame"] = QStringLiteral("s:M12 21.5c-4 0-6.8-2.8-6.8-6.6 0-4.4 4.3-6.4 4.3-11.4 3 1.8 4.6 4.6 4.6 7.3 1-.9 1.7-2.2 1.8-3.6 "
                                    "2 2 3.9 5 3.9 7.8 0 3.9-3.3 6.5-7.8 6.5z");
        h["snowflake"] = QStringLiteral("s:M12 2v20M3.3 7l17.4 10M3.3 17L20.7 7|s:M9.5 3.5L12 6l2.5-2.5M9.5 20.5L12 18l2.5 2.5");
        h["cloud"] = QStringLiteral("s:M6.5 18.5a4 4 0 0 1 0-8a6 6 0 0 1 11.2 1a3.5 3.5 0 0 1 0 7z");
        h["film"] = QStringLiteral("s:M4.5 3h15v18h-15z|s:M8.5 3v18M15.5 3v18|s:M4.5 8h4M4.5 12h4M4.5 16h4M15.5 8h4M15.5 12h4M15.5 16h4");
        h["mountain"] = QStringLiteral("s:M2 19.5l6.5-10 4 5.5 3-4 6.5 8.5z");
        h["sunset"] = QStringLiteral("s:M2.5 18.5h19|s:M6 18.5a6 6 0 0 1 12 0|s:M12 4v4M4.6 9.6l2 2M19.4 9.6l-2 2|s:M6 21.5h12");
        h["circleDashed"] = "d:" + circle(12, 12, 8.5);
        h["circleCircle"] = "s:" + circle(12, 12, 9) + "|s:" + circle(12, 12, 4.5);
        h["rectDashed"] = QStringLiteral("d:M3.5 5.5h17v13h-17z");
        h["squareTopHalf"] = QStringLiteral("s:M3.5 3.5h17v17h-17z|f:M3.5 3.5h17V12h-17z");
        h["brush"] = QStringLiteral("s:M20.5 3.5L11 13|s:M9.8 14.2c-2.3-.3-4.3 1.3-4.3 3.8 0 1.1-.8 2-2 2.2 3.8 1.2 8.3-.4 8.1-4.4z");
        h["cursor"] = QStringLiteral("s:M6 3l12.5 9.5-5.3.9 3.3 6.2-2.4 1.3-3.3-6.2L6.5 18.5z");
        h["thermometer"] = QStringLiteral("s:M10 14V5a2 2 0 0 1 4 0v9a4 4 0 1 1-4 0z|f:") + circle(12, 17, 2) + "|s:M12 15V9";
        h["drop"] = QStringLiteral("s:M12 2.8c4 5 6.3 8.3 6.3 11.4a6.3 6.3 0 0 1-12.6 0c0-3.1 2.3-6.4 6.3-11.4z|"
                                   "f:M5.7 14.2h12.6a6.3 6.3 0 0 1-12.6 0z");
        h["plusminus"] = "s:" + circle(12, 12, 9) + "|s:M7 9.5h5M9.5 7v5|s:M12 15.5h5";
        h["rainbow"] = QStringLiteral("s:M2.5 18a9.5 9.5 0 0 1 19 0|s:M6 18a6 6 0 0 1 12 0|s:M9.5 18a2.5 2.5 0 0 1 5 0");
        h["grid"] = QStringLiteral("s:M3.5 3.5h17v17h-17z|s:M9.2 3.5v17M14.8 3.5v17M3.5 9.2h17M3.5 14.8h17");
        h["dial"] = "s:" + circle(12, 12, 9) + "|s:M12 12l4.5-4.5|f:" + circle(12, 12, 1.6);
        h["leaf"] = QStringLiteral("s:M5 19C5 10 10 5 19.5 4.5 19.5 14 14 19 5 19z|s:M5 19l9.5-9.5");
        h["starCircle"] = "s:" + circle(12, 12, 9) + "|f:M12 6.5Q12.6 11.4 17.5 12Q12.6 12.6 12 17.5Q11.4 12.6 6.5 12Q11.4 11.4 12 6.5Z";
        h["scope"] = "s:" + circle(12, 12, 7.5) + "|s:M12 2v5M12 17v5M2 12h5M17 12h5|f:" + circle(12, 12, 1.3);
        h["waveform"] = QStringLiteral("s:M2 12h3l2.2-6 3.2 12 3.2-14 3.2 12 2-4H22");
        h["triangle"] = QStringLiteral("s:M12 3.5l9 16H3z");
        h["gear"] = "s:" + circle(12, 12, 3.2) +
                    "|s:M12 2.5v3M12 18.5v3M2.5 12h3M18.5 12h3M5.3 5.3l2.1 2.1M16.6 16.6l2.1 2.1M5.3 18.7l2.1-2.1M16.6 7.4l2.1-2.1|s:" +
                    circle(12, 12, 6.5);
        h["crossDots"] = "f:" + circle(12, 5.5, 2.3) + "|f:" + circle(12, 18.5, 2.3) + "|f:" + circle(5.5, 12, 2.3) + "|f:" +
                         circle(18.5, 12, 2.3) + "|s:" + circle(12, 12, 2.3);
        h["aperture"] = "s:" + circle(12, 12, 9) + "|s:M12 3l3 7.5M21 12l-7.5 3M12 21l-3-7.5M3 12l7.5-3";
        // the live stack and polar alignment
        h["play"] = QStringLiteral("f:M7 4.5l12 7.5-12 7.5z");
        h["stop"] = QStringLiteral("f:M6 6h12v12H6z");
        h["pause"] = QStringLiteral("f:M6.5 5h4v14h-4z|f:M13.5 5h4v14h-4z");
        h["record"] = "s:" + circle(12, 12, 9) + "|f:" + circle(12, 12, 5);
        h["reset"] = QStringLiteral("s:M4.5 12.5A7.5 7.5 0 1 0 7 6.4|s:M4 3v5h5");
        h["refresh"] = QStringLiteral("s:M19.5 12.5A7.5 7.5 0 1 1 17 6.4|s:M20 3v5h-5");
        h["plug"] = QStringLiteral("s:M8 3v5M16 3v5|s:M5.5 8h13v3a6.5 6.5 0 0 1-13 0z|s:M12 17.5V21");
        h["unplug"] = QStringLiteral("s:M8 3v5M16 3v5|s:M5.5 8h13v3a6.5 6.5 0 0 1-13 0z|s:M12 17.5V21|s:M3 3l18 18");
        h["stackUp"] = QStringLiteral("s:M12 3l9 4.5-9 4.5-9-4.5z|s:M3 12l9 4.5 9-4.5|s:M3 16.5l9 4.5 9-4.5|s:M12 12v9");
        h["funnel"] = QStringLiteral("s:M3 5h18l-7 8v6l-4 2v-8z");
        h["pin"] = QStringLiteral("s:M12 21s-6.5-6.2-6.5-11a6.5 6.5 0 0 1 13 0c0 4.8-6.5 11-6.5 11z|s:") + circle(12, 10, 2.3);
        h["target"] = "s:" + circle(12, 12, 9) + "|s:" + circle(12, 12, 5) + "|f:" + circle(12, 12, 1.5);
        h["star"] = QStringLiteral("f:M12 2.5l2.8 6.2 6.7.7-5 4.5 1.4 6.6L12 17.2l-5.9 3.3 1.4-6.6-5-4.5 6.7-.7z");
        h["camera"] = QStringLiteral("s:M3 7.5h4l1.6-2.5h6.8L17 7.5h4V19H3z|s:") + circle(12, 13, 3.6);
        h["rotate"] = QStringLiteral("s:M19 12a7 7 0 1 1-2.3-5.2|s:M19.5 3v4.5H15");
        // comparisons: the whole picture finished / as it was, a line across, two pictures
        h["afterFull"] = QStringLiteral("s:M3 5h18v14H3z|f:M7 16l4-5 2.5 3 2-2.5 2.5 4.5zM7.5 7.5h3v3h-3z");
        h["beforeFull"] = QStringLiteral("s:M3 5h18v14H3zM7 16l4-5 2.5 3 2-2.5 2.5 4.5z");
        h["compareSplit"] = QStringLiteral("s:M3 5h18v14H3zM12 2.5v19|f:M12 5h9v14h-9z");
        h["compareSide"] = QStringLiteral("s:M2.5 6h8.5v12H2.5z|f:M13 6h8.5v12H13z");
        h["histogram"] = QStringLiteral("s:M3 20.5h18|f:M4 20V15h2.5v5zM7.5 20V9h2.5v11zM11 20V5h2.5v15zM14.5 20v-8H17v8zM18 20v-4h2.5v4z");
        h["arrowUp"] = QStringLiteral("s:M12 20V5M6 11l6-6 6 6");
        h["arrowDown"] = QStringLiteral("s:M12 4v15M6 13l6 6 6-6");
        h["check"] = QStringLiteral("s:M4.5 12.5l5 5 10-11");
        h["moonStars"] = h["moon"];
        h["planet"] = "s:" + circle(12, 12, 6) + "|s:M3.5 16.5c-2-3 13-10.5 17-8.2";
        return h;
    }();
    return t;
}

QHash<QString, QPainterPath>& cache() {
    static QHash<QString, QPainterPath> c;
    return c;
}

QPainterPath pathOf(const QString& d) {
    auto it = cache().constFind(d);
    if (it != cache().constEnd()) return *it;
    QPainterPath p = PathParser(d).parse();
    cache().insert(d, p);
    return p;
}

}  // namespace

Icon::Icon(QQuickItem* parent) : QQuickPaintedItem(parent) {
    setAntialiasing(true);
    setImplicitSize(18, 18);
}

void Icon::setName(const QString& n) {
    if (n == name_) return;
    name_ = n;
    emit changed();
    update();
}

void Icon::setColor(const QColor& c) {
    if (c == color_) return;
    color_ = c;
    emit changed();
    update();
}

void Icon::setLineWidth(double w) {
    if (w == lineWidth_) return;
    lineWidth_ = w;
    emit changed();
    update();
}

void Icon::paint(QPainter* p) {
    const QString def = table().value(name_, table().value(QStringLiteral("gear")));
    const double side = std::min(width(), height());
    if (side <= 0) return;
    p->setRenderHint(QPainter::Antialiasing, true);
    p->translate((width() - side) / 2, (height() - side) / 2);
    p->scale(side / 24.0, side / 24.0);
    for (const QString& part : def.split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
        if (part.size() < 3) continue;
        const QChar kind = part[0];
        const QPainterPath path = pathOf(part.mid(2));
        QPen pen(color_, lineWidth_, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        if (kind == 's' || kind == 'd' || kind == 'k') {
            if (kind == 'd') pen.setDashPattern({2.2, 1.6});
            if (kind == 'k') {
                p->setCompositionMode(QPainter::CompositionMode_Clear);
                pen.setColor(Qt::black);
                pen.setWidthF(lineWidth_ * 1.1);
            }
            p->setPen(pen);
            p->setBrush(Qt::NoBrush);
            p->drawPath(path);
        } else {
            if (kind == 'c') p->setCompositionMode(QPainter::CompositionMode_Clear);
            p->setPen(Qt::NoPen);
            p->setBrush(color_);
            p->drawPath(path);
        }
        p->setCompositionMode(QPainter::CompositionMode_SourceOver);
    }
}

QString Icon::componentIcon(const QString& id) {
    static const QHash<QString, QString> m = {
        {"input.files", "folder"},           {"input.image", "photo"},
        {"register.stars", "scope"},         {"stack.integrate", "layers"},
        {"color.debayer", "crossDots"},      {"color.white_balance", "thermometer"},
        {"color.camera_matrix", "aperture"}, {"color.bg_neutral", "halfLeft"},
        {"color.star_calibration", "starCircle"}, {"color.scnr", "leaf"},
        {"color.hue", "dial"},               {"color.lab", "palette"},
        {"color.matrix", "grid"},            {"color.blue_halo", "circleDashed"},
        {"color.rgb_align", "layers"},       {"tone.levels", "slider"},
        {"tone.curves", "curve"},            {"tone.pinpoint", "scope"},
        {"tone.ddp", "aperture"},            {"tone.autostretch", "wand"},
        {"tone.arcsinh", "function"},        {"tone.masked_stretch", "masks"},
        {"tone.lhe", "grid"},                {"tone.hdr", "sun"},
        {"background.gradient", "background"}, {"filter.noise", "noise"},
        {"background.selfflat", "aperture"}, {"adjust.noise", "noise"},
        {"filter.sharpen", "triangle"},      {"filter.wavelet_sharpen", "waveform"},
        {"filter.star_sharpen", "sparkle"},  {"filter.star_enhance", "sparkles"},
        {"filter.deconvolution", "scope"},   {"mask.create", "masks"},
        {"mask.clear", "masks"},             {"mask.shape", "circleDashed"},
        {"geometry.crop", "crop"},           {"snapshot.take", "camera"},
        {"blend.image", "stack2"},           {"layer.group", "layers"},
        {"math.pixel", "function"},          {"repair.heal", "bandage"},
        {"repair.pixelmap", "grid"},         {"input.channels", "palette"},
        {"adjust.white_balance", "thermometer"}, {"adjust.vibrance", "drop"},
        {"adjust.dehaze", "cloud"},          {"adjust.clarity", "halfRight"},
        {"adjust.exposure", "plusminus"},    {"adjust.tone", "sun"},
        {"adjust.lens", "lens"},             {"adjust.chromatic", "rainbow"},
        {"compose.blend", "stack2"},         {"compose.remove_moving", "layers"},
        {"compose.motion", "layers"},        {"compose.focus", "scope"},
        {"compose.superres", "zoomIn"},      {"planetary.wavelet", "waveform"},
    };
    auto it = m.constFind(id);
    if (it != m.constEnd()) return *it;
    if (id.startsWith(QLatin1String("output."))) return QStringLiteral("save");
    if (id.startsWith(QLatin1String("master."))) return QStringLiteral("layers");
    if (id.startsWith(QLatin1String("calib."))) return QStringLiteral("wand");
    return QStringLiteral("gear");
}

QString Icon::categoryIcon(const QString& category) {
    // the category keys are the Japanese names of the core (as in the macOS app)
    static const QHash<QString, QString> m = {
        {QStringLiteral("階調"), "curve"},          {QStringLiteral("カラー"), "palette"},  // i18n: key
        {QStringLiteral("背景"), "background"},     {QStringLiteral("ノイズ・フィルタ"), "noise"},  // i18n: key
        {QStringLiteral("シャープ・星"), "sparkle"}, {QStringLiteral("マスク"), "masks"},  // i18n: key
        {QStringLiteral("合成"), "layers"},          {QStringLiteral("基本補正"), "filters"},  // i18n: key
        {QStringLiteral("変形"), "crop"},            {QStringLiteral("補修"), "bandage"},  // i18n: key
        {QStringLiteral("演算・ブレンド"), "function"}, {QStringLiteral("レンズ補正"), "lens"},  // i18n: key
        {QStringLiteral("月・惑星"), "moon"},  // i18n: key
    };
    return m.value(category, QStringLiteral("slider"));
}
