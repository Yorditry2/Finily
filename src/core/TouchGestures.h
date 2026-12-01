#pragma once

#include "core/Types.h"

#include <QPointF>

#include <algorithm>
#include <cmath>

namespace finily {

inline Viewport touchPinchViewport(const Viewport& start, const QPointF& startCenter,
                                   double startDistance, const QPointF& center, double distance) {
    if (!std::isfinite(start.x) || !std::isfinite(start.y) || !std::isfinite(start.zoom) || start.zoom <= 0.0
        || !std::isfinite(startCenter.x()) || !std::isfinite(startCenter.y())
        || !std::isfinite(center.x()) || !std::isfinite(center.y())
        || !std::isfinite(startDistance) || !std::isfinite(distance)
        || startDistance <= 0.0 || distance <= 0.0) {
        return start;
    }
    const double zoom = std::clamp(start.zoom * distance / startDistance, 0.2, 20.0);
    const QPointF world((startCenter.x() - start.x) / start.zoom,
                        (startCenter.y() - start.y) / start.zoom);
    return {center.x() - world.x() * zoom, center.y() - world.y() * zoom, zoom};
}

} // namespace finily
