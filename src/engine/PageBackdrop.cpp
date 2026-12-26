#include "engine/PageBackdrop.h"

#include <QLinearGradient>
#include <QPainter>
#include <QtMath>

#include <cmath>

namespace finily {

void drawPageBackdrop(QPainter& painter, const QRectF& rect, const PageBackdrop& backdrop) {
    if (!backdrop.isValid() || rect.isEmpty())
        return;
    const QColor start = backdrop.solidColor;
    const QColor end = backdrop.gradientEndColor.isValid() ? backdrop.gradientEndColor : start;
    if (end == start) {
        painter.fillRect(rect, start);
        return;
    }
    const double angle = std::isfinite(backdrop.gradientAngleDeg)
                       ? backdrop.gradientAngleDeg : 135.0;
    const double radians = qDegreesToRadians(angle);
    const QPointF center = rect.center();
    const double half = 0.5 * std::hypot(rect.width(), rect.height());
    const QPointF direction(std::cos(radians), std::sin(radians));
    QLinearGradient gradient(center - direction * half, center + direction * half);
    gradient.setColorAt(0.0, start);
    gradient.setColorAt(1.0, end);
    painter.fillRect(rect, gradient);
}

} // namespace finily
