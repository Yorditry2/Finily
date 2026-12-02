#pragma once

#include "core/Types.h"

#include <QPointF>
#include <QRectF>
#include <QVector>

#include <optional>

namespace finily {

struct BoxSnapContext {
    QVector<QRectF> otherBoxes;
    std::optional<QRectF> sheetRect; // Hoja o diapositiva finita (A4, Slide16x9, etc.)
    double zoom = 1.0;
    SmartGuideOptions options;
    bool bypassSnap = false;         // Alt mantenido = desactiva imantado temporalmente
};

struct BoxSnapResult {
    QPointF delta;
    QVector<SmartGuide> guides;
    bool snappedX = false;
    bool snappedY = false;
};

struct ResizeSnapResult {
    QRectF rect;
    QVector<SmartGuide> guides;
    bool snappedX = false;
    bool snappedY = false;
};

BoxSnapResult snapMovingBoxWithGuides(const QRectF& proposedBox, const BoxSnapContext& ctx);
ResizeSnapResult snapResizedBoxWithGuides(const QRectF& proposedRect,
                                          bool moveLeft, bool moveRight,
                                          bool moveTop, bool moveBottom,
                                          const BoxSnapContext& ctx,
                                          bool allowSquareRatio = false);

} // namespace finily
