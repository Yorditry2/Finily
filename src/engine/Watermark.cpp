#include "engine/Watermark.h"

#include "core/Utils.h"

#include <QFontMetricsF>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <optional>

namespace finily {

namespace {
QMutex s_lock;
std::optional<Watermark> s_mark;
} // namespace

Watermark watermark() {
    const QMutexLocker lock(&s_lock);
    if (!s_mark) {
        const auto s = appSettings();
        s_mark = Watermark{s->value(QStringLiteral("watermark/on"), false).toBool(),
                           s->value(QStringLiteral("watermark/text")).toString(),
                           std::clamp(s->value(QStringLiteral("watermark/place"), 0).toInt(), 0, 1),
                           std::clamp(s->value(QStringLiteral("watermark/strength"), 1).toInt(), 0, 2)};
    }
    return *s_mark;
}

void setWatermark(const Watermark& mark) {
    const QMutexLocker lock(&s_lock);
    s_mark = mark;
    const auto s = appSettings();
    s->setValue(QStringLiteral("watermark/on"), mark.on);
    s->setValue(QStringLiteral("watermark/text"), mark.text);
    s->setValue(QStringLiteral("watermark/place"), mark.place);
    s->setValue(QStringLiteral("watermark/strength"), mark.strength);
}

void drawWatermark(QPainter& p, const QRectF& area, bool darkPaper, const Watermark& mark) {
    if (!mark.isVisible() || area.isEmpty())
        return;
    const bool corner = mark.place == Watermark::Corner;
    constexpr double kCorner[3] = {0.28, 0.45, 0.75}, kRepeated[3] = {0.05, 0.085, 0.16};
    QColor ink = darkPaper ? QColor(Qt::white) : QColor(20, 20, 24);
    // Lo claro sobre oscuro se nota menos: con la misma fuerza se perdería.
    const double lift = darkPaper && !corner ? 1.5 : 1.0;
    ink.setAlphaF(float((corner ? kCorner : kRepeated)[std::clamp(mark.strength, 0, 2)] * lift));

    // A tamaño fijo y luego a escala: en un PDF, las letras de menos de un punto saldrían deformes.
    constexpr double kSize = 40.0;
    const QString text = mark.text.trimmed();
    QFont font = textFont(kSize);
    font.setWeight(QFont::DemiBold);
    const double wide = std::max(1.0, QFontMetricsF(font).horizontalAdvance(text));
    QPainterPath path;
    path.setFillRule(Qt::WindingFill); // la letra tiene trazos que se pisan: si no, quedan huecos
    path.addText(0.0, 0.0, font, text);
    const double side = std::sqrt(area.width() * area.height());
    const double scale = std::min(side * (corner ? 0.026 : 0.030) / kSize, area.width() * 0.6 / wide);

    p.save();
    p.setClipRect(area, Qt::IntersectClip);
    p.setRenderHint(QPainter::Antialiasing);
    if (corner) {
        const double gap = side * 0.022;
        p.translate(area.right() - gap - wide * scale, area.bottom() - gap);
        p.scale(scale, scale);
        p.fillPath(path, ink);
    } else {
        const double stepX = wide * scale + side * 0.16, stepY = side * 0.16;
        const double reach = std::hypot(area.width(), area.height()) / 2.0;
        p.translate(area.center());
        p.rotate(-28.0);
        const int rows = int(std::ceil(reach / stepY)), columns = int(std::ceil(reach / stepX)) + 1;
        for (int row = -rows; row <= rows; ++row) {
            for (int column = -columns; column <= columns; ++column) {
                p.save();
                p.translate((column + (row % 2 ? 0.5 : 0.0)) * stepX - wide * scale / 2.0, row * stepY);
                p.scale(scale, scale);
                p.fillPath(path, ink);
                p.restore();
            }
        }
    }
    p.restore();
}

} // namespace finily
