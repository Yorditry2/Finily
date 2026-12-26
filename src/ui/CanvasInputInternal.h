#pragma once

// Helpers compartidos por los CanvasInput*.cpp (antes en el namespace anónimo de CanvasInput.cpp).

#include "core/Types.h"
#include "engine/TextEngine.h"

#include <QPointF>

#include <cmath>
#include <numbers>

namespace finily {

inline StrokePoint snappedPoint(const StrokePoint& origin, StrokePoint point) {
    const double dx = point.x - origin.x;
    const double dy = point.y - origin.y;
    const double step = std::numbers::pi / 12.0;
    const double angle = std::round(std::atan2(dy, dx) / step) * step;
    const double dist = std::hypot(dx, dy);
    point.x = origin.x + dist * std::cos(angle);
    point.y = origin.y + dist * std::sin(angle);
    return point;
}

// hitTestTextItem del motor ya resuelve posición + rotación en espacio mundo.
inline bool hitTextBody(const TextItem& item, const QPointF& world, double tolerance) {
    return hitTestTextItem(item, world, tolerance);
}

} // namespace finily
