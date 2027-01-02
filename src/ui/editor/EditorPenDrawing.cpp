#include "ui/editor/EditorPenDrawing.h"

#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/WidthScale.h"
#include "ui/editor/EditorTheme.h"

#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>

namespace finily {

qreal widthDotRadius(int step) {
    return 1.5 + 0.85 * step;
}

void paintWidthSteps(QPainter& p, const QRectF& track, int step, int factory, qreal knob, const QColor& ink, const QColor& rest) {
    const qreal gap = track.width() / (widthscale::kSteps - 1), y = track.center().y();
    const auto at = [&](int n) { return QPointF(track.left() + (n - 1) * gap, y); };
    p.save();
    p.setPen(Qt::NoPen);
    for (int n = 1; n <= widthscale::kSteps; ++n) {
        const qreal radius = widthDotRadius(n) * std::min(1.0, gap / 27.0);
        p.setBrush(n < step ? ink : rest);
        p.drawEllipse(at(n), radius, radius);
    }
    if (factory > 0) {
        p.setBrush(ink);
        p.drawEllipse(at(factory) + QPointF(0.0, knob + 4.5), 1.8, 1.8);
    }
    paintEditorKnob(p, at(step), knob);
    p.setFont(editorFont(knob * 1.1, QFont::DemiBold));
    p.setPen(QColor(QStringLiteral("#1c1c1e")));
    p.drawText(QRectF(at(step) - QPointF(knob, knob), QSizeF(knob * 2.0, knob * 2.0)), Qt::AlignCenter, QString::number(step));
    p.restore();
}

namespace {
QPainterPath outline(QPointF from, std::initializer_list<std::array<QPointF, 3>> curves) {
    QPainterPath path(from);
    for (const auto& c : curves)
        path.cubicTo(c[0], c[1], c[2]);
    path.closeSubpath();
    return path;
}

// Metal mate con facetas, cuello oscuro y el color solo en la punta, la ranura y un aro. En 44 de ancho.
void paintSlimPen(QPainter& p, const InkPreset& preset, const QColor& ink) {
    p.setPen(Qt::NoPen);
    p.translate(2.0, 0.0);
    p.scale(26.0 / 44.0, 26.0 / 44.0);
    const auto across = [](std::initializer_list<QColor> colors) {
        QLinearGradient g(5.0, 0.0, 39.0, 0.0);
        int i = 0;
        for (const QColor& c : colors)
            g.setColorAt(qreal(i++) / qreal(colors.size() - 1), c);
        return g;
    };
    const QBrush metal = across({QColor("#8D8E93"), QColor("#C9CACE"), QColor("#A9AAAF"), QColor("#77787D")});
    const QBrush barrel = across({QColor("#55565B"), QColor("#7B7C81"), QColor("#66676C"), QColor("#46474B")});
    const QBrush neck = across({QColor("#2B2C2F"), QColor("#4B4C50"), QColor("#2F3033")});
    const QColor facet(255, 255, 255, 46);
    const auto poly = [&p](std::initializer_list<QPointF> points, const QBrush& fill) {
        p.setBrush(fill);
        p.drawPolygon(QPolygonF(QVector<QPointF>(points)));
    };
    qreal top = 48.0; // donde empieza el cuerpo
    if (preset.marker) {
        const qreal slant = preset.straight ? 0.0 : 1.0; // recto: la punta plana
        poly({{13, 8 + 5 * slant}, {31, 8 - 5 * slant}, {31, 24}, {13, 24}}, ink);
        poly({{13, 8 + 5 * slant}, {18, 8 + 2.2 * slant}, {18, 24}, {13, 24}}, QColor(255, 255, 255, 64));
        p.fillRect(QRectF(11, 23, 22, 9), neck);
        p.fillPath(outline({11, 31}, {{QPointF(18, 31), QPointF(26, 31), QPointF(33, 31)}, {QPointF(33, 37), QPointF(39, 38), QPointF(39, 45)},
                                      {QPointF(28, 45), QPointF(16, 45), QPointF(5, 45)}, {QPointF(5, 38), QPointF(11, 37), QPointF(11, 31)}}), barrel);
        top = 43.0;
    } else if (preset.tip == int(PenTip::Ballpoint)) {
        p.setBrush(ink);
        p.drawRoundedRect(QRectF(20, 2, 4, 12), 2.0, 2.0);
        poly({{18.5, 10}, {25.5, 10}, {28, 18}, {16, 18}}, neck);
        p.fillPath(outline({16, 17}, {{QPointF(20, 17), QPointF(24, 17), QPointF(28, 17)}, {QPointF(32, 26), QPointF(38, 34), QPointF(39, 44)},
                                      {QPointF(28, 44), QPointF(16, 44), QPointF(5, 44)}, {QPointF(6, 34), QPointF(12, 26), QPointF(16, 17)}}), barrel);
        poly({{16, 17}, {20, 17}, {13, 44}, {5, 44}}, QColor(255, 255, 255, 30));
        top = 41.0;
    } else if (preset.tip == int(PenTip::Calligraphy)) {
        const auto nib = [](QPointF tip, QPointF heel) {
            return outline({16.5, 1}, {{QPointF(17, 1), tip, tip}, {tip, tip, tip}, {QPointF(tip.x(), 12), QPointF(31.5, 16), QPointF(37, 22.5)},
                                       {QPointF(38.5, 25), QPointF(33, 36), heel}, {heel, QPointF(12.5, 45), QPointF(12.5, 45)},
                                       {QPointF(11, 36), QPointF(5.5, 25), QPointF(7, 22.5)}, {QPointF(12.5, 16), QPointF(16.5, 12), QPointF(16.5, 1)}});
        };
        p.fillPath(nib({27.5, 1}, {31.5, 45}), metal);
        poly({{16.5, 1}, {19, 1}, {13, 24}, {17, 45}, {12.5, 45}, {7, 23}, {15.5, 11}}, facet);
        p.fillRect(QRectF(16.5, 1, 11, 4), ink);
        p.fillRect(QRectF(21.2, 5, 1.6, 16), ink);
        p.fillRect(QRectF(20, 19, 4, 9), ink);
        poly({{12, 44}, {32, 44}, {33, 49}, {11, 49}}, neck);
    } else {
        p.fillPath(outline({22, 1}, {{QPointF(23.5, 12), QPointF(38, 21), QPointF(37, 32)}, {QPointF(36.4, 37), QPointF(32, 40), QPointF(30.5, 45)},
                                     {QPointF(25, 45), QPointF(19, 45), QPointF(13.5, 45)}, {QPointF(12, 40), QPointF(7.6, 37), QPointF(7, 32)},
                                     {QPointF(6, 21), QPointF(20.5, 12), QPointF(22, 1)}}), metal);
        p.fillPath(outline({22, 1}, {{QPointF(20.5, 12), QPointF(6, 21), QPointF(7, 32)}, {QPointF(7.6, 37), QPointF(12, 40), QPointF(13.5, 45)},
                                     {QPointF(15, 45), QPointF(16, 45), QPointF(17.5, 45)}, {QPointF(15, 38), QPointF(13, 33), QPointF(14, 28)},
                                     {QPointF(15.5, 20), QPointF(21, 12), QPointF(22, 1)}}), facet);
        p.fillRect(QRectF(21.2, 7, 1.6, 16), ink);
        p.setBrush(ink);
        p.drawEllipse(QPointF(22, 24), 3.4, 3.4);
        poly({{12.5, 44}, {31.5, 44}, {33, 49}, {11, 49}}, neck);
    }
    p.setBrush(barrel);
    p.drawRoundedRect(QRectF(5, top, 34, 110), 3.0, 3.0);
    p.fillRect(QRectF(5, top + 7.0, 34, 9.0), ink);
    p.fillRect(QRectF(5, top + 7.0, 10, 9.0), QColor(255, 255, 255, 40));
}
} // namespace

void paintInkPreset(QPainter& p, const InkPreset& preset, const QColor& ink, bool dark) {
    if (tabletUi()) {
        p.save();
        paintSlimPen(p, preset, ink);
        p.restore();
        return;
    }
    const QColor body = dark ? QColor("#D9D9DE") : QColor("#F7F7F9"), line = dark ? QColor("#8B8B94") : QColor("#A9A9B2");
    const auto shape = [&p](std::initializer_list<QPointF> points, const QBrush& fill, const QPen& pen = Qt::NoPen) {
        p.setBrush(fill);
        p.setPen(pen);
        p.drawPolygon(QPolygonF(QVector<QPointF>(points)));
    };
    const QPen edge(line, 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const qreal x = preset.marker ? 4.0 : 7.0, w = 30.0 - 2.0 * x;
    if (preset.marker) {
        if (preset.straight) // recto: la punta plana
            shape({{9.5, 9}, {20.5, 9}, {20.5, 21}, {9.5, 21}}, ink);
        else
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
    const int step = widthscale::stepOf(preset.marker ? widthscale::Family::Highlighter : widthscale::Family::Pen,
                                        preset.widths[size_t(std::clamp(preset.slot, 0, 2))]);
    const double thick = double(step - 1) / (widthscale::kSteps - 1);
    p.drawEllipse(QPointF(15.0, 51.5), 1.4 + thick * 4.6, 1.4 + thick * 4.6);
    // Brillo a la izquierda y canto a la derecha: que se vea redondo.
    p.fillRect(QRectF(x, 31.0, w * 0.28, 59.0), QColor(255, 255, 255, 72));
    p.fillRect(QRectF(x + w * 0.78, 31.0, w * 0.22, 59.0), QColor(0, 0, 0, 20));
}

} // namespace finily
