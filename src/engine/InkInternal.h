#pragma once

#include "core/Types.h"

#include <QBrush>
#include <QPainter>
#include <QPainterPath>
#include <QPointF>
#include <QTransform>
#include <QVector>

#include <algorithm>
#include <cmath>

namespace finily::ink_detail {

struct InkSample {
    StrokePoint point;
    double speed = 0.0; // World pixels per millisecond, independent of subdivision.
    qsizetype seg = 0;  // Index of the source point this sample starts from.
};

struct LiquidShape {
    QVector<InkSample> samples;
    QVector<double> distances;
    QVector<double> radii;
    QVector<QPointF> axisU; // solo Caligrafía: semiejes de la plumilla por muestra
    QVector<QPointF> axisV;
};

inline constexpr int kTiltBins = 256; // histograma de |tilt| en [0, 90) grados
inline constexpr double kChalkDustAlpha = 0.30;

inline QPointF pos(const StrokePoint& p) {
    return {p.x, p.y};
}

inline double length(QPointF p) {
    return std::hypot(p.x(), p.y());
}

inline double painterScale(const QPainter& painter) {
    const QTransform& t = painter.worldTransform();
    return std::hypot(t.m11(), t.m21());
}

inline int tiltBin(double tiltDeg) {
    return std::clamp(int(tiltDeg / 90.0 * kTiltBins), 0, kTiltBins - 1);
}

inline double screenMinRadius(double zoom) {
    return zoom > 1e-6 ? 0.25 / zoom : 0.0005;
}

QPainterPath curveRange(const QVector<StrokePoint>& points, qsizetype fromIdx, qsizetype toIdx);
double calibratedPressure(double raw);
LiquidShape liquidShapeRange(const Stroke& stroke, qsizetype startPoint,
                             double prefixDistance, double minRadius,
                             const QVector<StrokePoint>* extra = nullptr,
                             double pixelScale = 1.0);
QPainterPath liquidRibbon(const LiquidShape& shape, double pixelScale);
LiquidShape calligraphyShapeRange(const Stroke& stroke, double pixelScale, qsizetype startPoint = 0,
                                  double prefixDistance = 0.0,
                                  const QVector<StrokePoint>* extra = nullptr);
QPainterPath calligraphyPath(const LiquidShape& shape, qsizetype first = 0, qsizetype last = -1);
QPainterPath chalkDustPath(const Stroke& stroke, const LiquidShape& shape, qsizetype first,
                           qsizetype last);
double pencilMedianPressure(const Stroke& stroke, const double* medOverride = nullptr);
QBrush texturedStrokeBrush(const Stroke& stroke, const double* medOverride = nullptr,
                           const double* tiltOverride = nullptr);
double strokeBaseOpacity(const Stroke& stroke, const double* medOverride = nullptr,
                         const double* tiltOverride = nullptr);
bool isUniformMouseInk(const Stroke& s);
QPen uniformMousePen(const Stroke& stroke, double zoom);

} // namespace finily::ink_detail
