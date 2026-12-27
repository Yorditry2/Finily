#include "ui/editor/EditorPenDrawing.h"

#include "ui/CanvasWidget.h"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {
constexpr double thinnest(bool broad) { return broad ? 1.0 : 0.25; }
constexpr double widest(bool broad) { return broad ? 100.0 : 30.0; }
} // namespace

double widthToSlider(double width, bool broad) {
    const double lo = thinnest(broad);
    const double hi = widest(broad);
    return std::clamp(std::log(std::clamp(width, lo, hi) / lo) / std::log(hi / lo), 0.0, 1.0);
}

double sliderToWidth(double position, bool broad) {
    const double lo = thinnest(broad);
    const double hi = widest(broad);
    const double width = lo * std::pow(hi / lo, std::clamp(position, 0.0, 1.0));
    return std::round(width * 100.0) / 100.0;
}

void paintWidthTrack(QPainter& p, const QRectF& track, double position, const QColor& ink, const QColor& rest) {
    constexpr qreal kThin = 1.5, kThick = 7.0; // media altura en cada punta
    QPainterPath wedge(QPointF(track.left(), track.center().y() - kThin));
    wedge.lineTo(track.right(), track.center().y() - kThick);
    wedge.lineTo(track.right(), track.center().y() + kThick);
    wedge.lineTo(track.left(), track.center().y() + kThin);
    wedge.closeSubpath();
    p.fillPath(wedge, rest);
    p.save();
    p.setClipRect(QRectF(track.left(), track.top(), track.width() * position, track.height()), Qt::IntersectClip);
    p.fillPath(wedge, ink);
    p.restore();
}

void paintInkPreset(QPainter& p, const InkPreset& preset, const QColor& ink, bool dark) {
    const QColor body = dark ? QColor("#D9D9DE") : QColor("#F7F7F9"), line = dark ? QColor("#8B8B94") : QColor("#A9A9B2");
    const auto shape = [&p](std::initializer_list<QPointF> points, const QBrush& fill, const QPen& pen = Qt::NoPen) {
        p.setBrush(fill);
        p.setPen(pen);
        p.drawPolygon(QPolygonF(QVector<QPointF>(points)));
    };
    const QPen edge(line, 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const qreal x = preset.marker ? 4.0 : 7.0, w = 30.0 - 2.0 * x;
    if (preset.marker) {
        shape({{9.5, 6}, {20.5, 11}, {20.5, 21}, {9.5, 21}}, ink);
        shape({{7, 21}, {23, 21}, {23, 31}, {7, 31}}, body, edge);
    } else if (preset.tip == int(PenTip::Ballpoint)) {
        shape({{15, 3}, {20.5, 24}, {20.5, 31}, {9.5, 31}, {9.5, 24}}, body, edge);
        shape({{15, 2.5}, {16.9, 9.5}, {13.1, 9.5}}, ink);
    } else if (preset.tip == int(PenTip::Calligraphy)) {
        shape({{12, 12}, {18, 12}, {20.8, 24}, {20.8, 31}, {9.2, 31}, {9.2, 24}}, body, edge);
        shape({{12.2, 2.5}, {17.8, 5.5}, {17.8, 12}, {12.2, 12}}, ink);
    } else {
        QPainterPath nib(QPointF(15, 2));
        nib.lineTo(20.8, 17);
        nib.quadTo(21.5, 20, 19.5, 24);
        nib.lineTo(10.5, 24);
        nib.quadTo(8.5, 20, 9.2, 17);
        nib.closeSubpath();
        p.setBrush(body);
        p.setPen(edge);
        p.drawPath(nib);
        shape({{15, 2}, {18, 9.8}, {12, 9.8}}, ink);
        p.setPen(QPen(QColor("#777C88"), 1.0));
        p.drawLine(QPointF(15, 10), QPointF(15, 18));
        shape({{10.5, 24}, {19.5, 24}, {21.5, 31}, {8.5, 31}}, line);
    }
    p.setPen(edge);
    p.setBrush(body);
    p.drawRect(QRectF(x, 31.0, w, 59.0));
    p.fillRect(QRectF(x, 36.0, w, 7.0), ink);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    const double thick = widthToSlider(preset.widths[size_t(std::clamp(preset.slot, 0, 2))], preset.marker);
    p.drawEllipse(QPointF(15.0, 51.5), 1.4 + thick * 4.6, 1.4 + thick * 4.6);
    // Brillo a la izquierda y canto a la derecha: que se vea redondo.
    p.fillRect(QRectF(x, 31.0, w * 0.28, 59.0), QColor(255, 255, 255, 72));
    p.fillRect(QRectF(x + w * 0.78, 31.0, w * 0.22, 59.0), QColor(0, 0, 0, 20));
}

} // namespace finily
