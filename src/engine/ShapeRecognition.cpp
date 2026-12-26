#include "GeometryEngine.h"
#include "GeometryInternal.h"

#include <QPointF>
#include <QRectF>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace finily {
using namespace geometry_detail;
namespace {

void simplifyRange(const QVector<QPointF>& points,
                   qsizetype first,
                   qsizetype last,
                   double epsilon,
                   QVector<QPointF>& result) {
    double farthest = epsilon;
    qsizetype split = -1;
    for (qsizetype i = first + 1; i < last; ++i) {
        const double d = segmentDistance(points[i], points[first], points[last]);
        if (d > farthest) {
            farthest = d;
            split = i;
        }
    }
    if (split >= 0) {
        simplifyRange(points, first, split, epsilon, result);
        simplifyRange(points, split, last, epsilon, result);
    } else {
        result.append(points[first]);
    }
}

QVector<QPointF> closedCorners(QVector<QPointF> points, double epsilon) {
    if (points.size() < 3)
        return points;
    if (length(points.front() - points.back()) < epsilon)
        points.removeLast();
    qsizetype start = 0, opposite = 0;
    for (qsizetype i = 1; i < points.size(); ++i)
        if (length(points[i] - points[0]) > length(points[start] - points[0]))
            start = i;
    for (qsizetype i = 0; i < points.size(); ++i)
        if (length(points[i] - points[start]) > length(points[opposite] - points[start]))
            opposite = i;
    QVector<QPointF> ring;
    for (qsizetype j = 0; j < points.size(); ++j)
        ring.append(points[(start + j) % points.size()]);
    ring.append(ring[0]);
    const qsizetype mid = (opposite - start + points.size()) % points.size();
    QVector<QPointF> result;
    if (mid == 0)
        return {};
    simplifyRange(ring, 0, mid, epsilon, result);
    simplifyRange(ring, mid, ring.size() - 1, epsilon, result);
    bool removed = true;
    while (removed && result.size() > 3) {
        removed = false;
        for (qsizetype i = 0; i < result.size(); ++i) {
            if (segmentDistance(result[i],
                                result[(i + result.size() - 1) % result.size()],
                                result[(i + 1) % result.size()]) < epsilon) {
                result.removeAt(i);
                removed = true;
                break;
            }
        }
    }
    return result;
}

} // namespace

std::optional<ShapeItem> recognizeFreehandShape(const Stroke& stroke, const AutoShapeOptions& opts) {
    if (stroke.points.size() < 2)
        return std::nullopt;
    QVector<QPointF> p;
    double pathLength = 0;
    for (const auto& sample : stroke.points) {
        const QPointF point(sample.x, sample.y);
        if (p.isEmpty() || length(point - p.back()) > .1) {
            if (!p.isEmpty())
                pathLength += length(point - p.back());
            p.append(point);
        }
    }
    if (p.size() < 2 || pathLength < 12)
        return std::nullopt;
    ShapeItem shape;
    shape.id = freshId();
    shape.color = stroke.color;
    shape.size = stroke.size;
    shape.opacity = stroke.opacity;
    shape.linePattern = stroke.linePattern;
    auto finish = [&](ShapeKind kind, QVector<QPointF> vertices, bool closed = false) -> std::optional<ShapeItem> {
        shape.kind = kind;
        shape.vertices = vertices;
        shape.closed = closed;
        shape.bounds = computeShapeBounds(shape);
        return shape;
    };

    // 1. Straight Line
    const double chord = length(p.back() - p.front());
    double deviation = 0;
    for (auto point : p)
        deviation = std::max(deviation, segmentDistance(point, p.front(), p.back()));
    if (opts.line && chord / pathLength > .91 && deviation < std::max(3.5, chord * .065))
        return finish(ShapeKind::Line, {p.front(), p.back()});

    const QRectF bounds = vertexBounds(p);
    const double diagonal = std::hypot(bounds.width(), bounds.height());

    // 2. Square Root / Radical (down-up hook + horizontal roof)
    if (opts.radical && bounds.height() > 8 && bounds.width() > 15) {
        for (qsizetype roof = 2; roof + 1 < p.size(); ++roof) {
            if (p.back().x() - p[roof].x() < bounds.width() * .30)
                continue;
            double roofError = 0;
            for (qsizetype j = roof; j < p.size(); ++j)
                roofError = std::max(roofError, std::abs(p[j].y() - p[roof].y()));
            if (roofError > std::max(4.0, bounds.height() * .16))
                continue;
            qsizetype valley = 0;
            for (qsizetype j = 1; j < roof; ++j)
                if (p[j].y() > p[valley].y())
                    valley = j;
            if (valley == 0 || p[valley].y() - p.front().y() < bounds.height() * .15
                || p[valley].y() - p[roof].y() < bounds.height() * .60)
                continue;
            if (p[valley].x() <= p.front().x() || p[roof].x() - p[valley].x() < bounds.height() * .08)
                continue;
            return finish(ShapeKind::Radical, {p[valley], p[roof], QPointF(p.back().x(), p[roof].y())});
        }
    }

    // 3. Closed Shapes: Triangle, Rectangle/Quad, Circle
    // Require chord to be small relative to both diagonal and perimeter so small open
    // strokes (e.g. a tiny right-angle "L"/"┐" with chord <= 18) are never misclassified
    // as closed mini-triangles.
    const bool isClosed = chord <= std::max(18.0, diagonal * 0.36)
        && chord <= diagonal * 0.48
        && chord <= pathLength * 0.28;
    if (isClosed && diagonal > 14.0) {
        // Compute circularity metrics first so we can distinguish a true circle from a rounded triangle/rect
        const QPointF center = bounds.center();
        double mean = 0;
        for (auto point : p)
            mean += length(point - center);
        mean /= double(p.size());
        double variance = 0, maxError = 0;
        for (auto point : p) {
            const double error = length(point - center) - mean;
            variance += error * error;
            maxError = std::max(maxError, std::abs(error));
        }
        const double rmsCircle = mean > 1e-4 ? std::sqrt(variance / double(p.size())) / mean : 1.0;
        const double aspect = bounds.height() > 1e-4 ? bounds.width() / bounds.height() : 10.0;
        const bool isVeryRound = (mean > 4 && aspect >= 0.78 && aspect <= 1.28 && rmsCircle < 0.105 && maxError / mean < 0.20);
        if (isVeryRound && !opts.circle)
            return std::nullopt;

        // Adaptive RDP sweep for Triangles (3 corners) and Rectangles/Quads (4 corners)
        if (!isVeryRound && (opts.triangle || opts.rectangle || opts.quadrilateral || opts.polygon)) {
            auto pruneShallowCorners = [](QVector<QPointF> poly) {
                bool changed = true;
                while (changed && poly.size() > 3) {
                    changed = false;
                    for (qsizetype i = 0; i < poly.size(); ++i) {
                        const QPointF prev = poly[(i + poly.size() - 1) % poly.size()];
                        const QPointF curr = poly[i];
                        const QPointF next = poly[(i + 1) % poly.size()];
                        const QPointF u = curr - prev, v = next - curr;
                        const double lu = length(u), lv = length(v);
                        if (lu < 1e-4 || lv < 1e-4 || dot(u, v) / (lu * lv) > 0.88) { // turning < ~28 deg
                            poly.removeAt(i);
                            changed = true;
                            break;
                        }
                    }
                }
                return poly;
            };

            for (double epsFactor : {0.055, 0.075, 0.095, 0.12, 0.145}) {
                auto corners = pruneShallowCorners(closedCorners(p, std::max(2.5, diagonal * epsFactor)));
                if (opts.triangle && corners.size() == 3) {
                    const auto a = corners[1] - corners[0], b = corners[2] - corners[0];
                    if (std::abs(a.x() * b.y() - a.y() * b.x()) > bounds.width() * bounds.height() * 0.12) {
                        // 1. Si una esquina está cerca de 90° (~78°..102°), la deja exacta: triángulo rectángulo limpio.
                        for (int i = 0; i < 3; ++i) {
                            const QPointF c = corners[i], pa = corners[(i + 1) % 3], pb = corners[(i + 2) % 3];
                            const QPointF u = pa - c, v = pb - c;
                            const double lu = length(u), lv = length(v);
                            if (lu < 1e-3 || lv < 1e-3 || std::abs(dot(u, v) / (lu * lv)) > 0.21)
                                continue;
                            QPointF eu = u / lu;
                            // Si un cateto está cerca de horizontal/vertical (< 6°), nivelarlo exacto
                            if (std::abs(eu.y()) < 0.105) eu = QPointF(eu.x() >= 0 ? 1.0 : -1.0, 0.0);
                            else if (std::abs(eu.x()) < 0.105) eu = QPointF(0.0, eu.y() >= 0 ? 1.0 : -1.0);
                            const QPointF perp = QPointF(-eu.y(), eu.x());
                            QVector<QPointF> snapped = corners;
                            snapped[(i + 1) % 3] = c + eu * lu;
                            snapped[(i + 2) % 3] = c + (dot(perp, v) >= 0 ? perp : -perp) * lv;
                            return finish(ShapeKind::Triangle, snapped, true);
                        }
                        // 2. Si dos lados son casi iguales (< 13%), centrar el ápice: triángulo isósceles limpio.
                        for (int apex = 0; apex < 3; ++apex) {
                            const QPointF pApex = corners[apex];
                            const QPointF b0 = corners[(apex + 1) % 3];
                            const QPointF b1 = corners[(apex + 2) % 3];
                            const double l0 = length(pApex - b0), l1 = length(pApex - b1);
                            const double baseLen = length(b1 - b0);
                            if (baseLen < 1e-3 || std::max(l0, l1) < 1e-3) continue;
                            if (std::abs(l0 - l1) / std::max(l0, l1) <= 0.13) {
                                QPointF baseDir = (b1 - b0) / baseLen;
                                if (std::abs(baseDir.y()) < 0.105) baseDir = QPointF(baseDir.x() >= 0 ? 1.0 : -1.0, 0.0);
                                const QPointF mid = (b0 + b1) * 0.5;
                                const QPointF nb0 = mid - baseDir * (baseLen * 0.5);
                                const QPointF nb1 = mid + baseDir * (baseLen * 0.5);
                                const QPointF perp(-baseDir.y(), baseDir.x());
                                const double h = dot(pApex - mid, perp);
                                QVector<QPointF> snapped = corners;
                                snapped[apex] = mid + perp * h;
                                snapped[(apex + 1) % 3] = nb0;
                                snapped[(apex + 2) % 3] = nb1;
                                return finish(ShapeKind::Triangle, snapped, true);
                            }
                        }
                        return finish(ShapeKind::Triangle, corners, true);
                    }
                }
                if (corners.size() == 4 && (opts.rectangle || opts.quadrilateral)) {
                    bool rightAngles = true;
                    for (int i = 0; i < 4; ++i) {
                        const auto a = corners[(i + 3) % 4] - corners[i];
                        const auto b = corners[(i + 1) % 4] - corners[i];
                        if (length(a) * length(b) < 1 || std::abs(dot(a, b) / (length(a) * length(b))) > 0.42)
                            rightAngles = false;
                    }
                    bool aligned = true;
                    for (int i = 0; i < 4; ++i) {
                        const auto d = corners[(i + 1) % 4] - corners[i];
                        if (std::min(std::abs(d.x()), std::abs(d.y())) > length(d) * 0.30)
                            aligned = false;
                    }
                    if (rightAngles && aligned) {
                        if (opts.rectangle) {
                            // Casi cuadrado (±10%) -> cuadrado exacto.
                            const double ratio = bounds.height() > 1e-4 ? bounds.width() / bounds.height() : 0.0;
                            if (ratio > 0.90 && ratio < 1.10) {
                                const double side = (bounds.width() + bounds.height()) * 0.5;
                                const QPointF tl = bounds.center() - QPointF(side, side) * 0.5;
                                return finish(ShapeKind::Rectangle, {tl, tl + QPointF(side, side)}, true);
                            }
                            return finish(ShapeKind::Rectangle, {bounds.topLeft(), bounds.bottomRight()}, true);
                        }
                    } else if (opts.quadrilateral) {
                        // Tilted quad / trapezoid / diamond -> clean closed 4-vertex editable polygon!
                        return finish(ShapeKind::Polyline, corners, true);
                    }
                }
                // 5-8 esquinas casi iguales (lados y giros parejos) -> polígono regular exacto.
                if (opts.polygon && corners.size() >= 5 && corners.size() <= 8) {
                    const int n = int(corners.size());
                    QPointF centroid;
                    for (const QPointF& c : corners) centroid += c;
                    centroid /= double(n);
                    double meanR = 0, meanSide = 0;
                    for (int i = 0; i < n; ++i) {
                        meanR += length(corners[i] - centroid);
                        meanSide += length(corners[(i + 1) % n] - corners[i]);
                    }
                    meanR /= n;
                    meanSide /= n;
                    bool regular = meanR > 6.0;
                    for (int i = 0; regular && i < n; ++i) {
                        if (std::abs(length(corners[i] - centroid) - meanR) > meanR * 0.22
                            || std::abs(length(corners[(i + 1) % n] - corners[i]) - meanSide) > meanSide * 0.28)
                            regular = false;
                    }
                    if (regular) {
                        const QPointF d0 = corners[0] - centroid;
                        const double a0 = std::atan2(d0.y(), d0.x());
                        QVector<QPointF> poly;
                        for (int i = 0; i < n; ++i) {
                            const double a = a0 + 2.0 * std::numbers::pi * i / n;
                            poly.append(centroid + QPointF(std::cos(a), std::sin(a)) * meanR);
                        }
                        return finish(ShapeKind::Polyline, poly, true);
                    }
                }
            }
        }

        // Circle fallback
        if (opts.circle && mean > 3 && aspect >= 0.70 && aspect <= 1.42 && rmsCircle < 0.16 && maxError / mean < 0.30) {
            return finish(ShapeKind::Circle, {center, center + QPointF(mean, 0)}, true);
        }
    }

    // 4. Ángulo recto abierto (trazo en "L" a ~90° antes del fallback de curva)
    if (opts.rightAngleL && !isClosed && pathLength > 14.0 && chord > 8.0) {
        qsizetype cornerIdx = -1;
        double maxCornerDist = 0.0;
        for (qsizetype i = 1; i + 1 < p.size(); ++i) {
            const double d = segmentDistance(p[i], p.front(), p.back());
            if (d > maxCornerDist) {
                maxCornerDist = d;
                cornerIdx = i;
            }
        }
        if (cornerIdx > 0 && maxCornerDist >= std::max(4.5, chord * 0.22)) {
            const QPointF p0 = p.front(), c = p[cornerIdx], p2 = p.back();
            const double l1 = length(c - p0), l2 = length(p2 - c);
            if (l1 > 6.0 && l2 > 6.0 && (l1 + l2) / pathLength > 0.86) {
                double maxSegErr = 0.0;
                for (qsizetype i = 1; i < cornerIdx; ++i)
                    maxSegErr = std::max(maxSegErr, segmentDistance(p[i], p0, c));
                for (qsizetype i = cornerIdx + 1; i + 1 < p.size(); ++i)
                    maxSegErr = std::max(maxSegErr, segmentDistance(p[i], c, p2));
                const QPointF u1 = (c - p0) / l1;
                const QPointF u2 = (p2 - c) / l2;
                const double cosAng = std::abs(dot(u1, u2)); // 0 => 90° exacto
                if (maxSegErr <= std::max(1.8, std::min(l1, l2) * 0.15) && cosAng <= 0.31) {
                    const QPointF n1(-u1.y(), u1.x());
                    const double signedL2 = dot(p2 - c, n1);
                    const QPointF p2Ortho = c + n1 * (signedL2 >= 0 ? l2 : -l2);
                    return finish(ShapeKind::Polyline, {p0, c, p2Ortho}, false);
                }
            }
        }
    }

    // 5. Smooth Open Curve / Arc (e.g. curved arrows, angle arcs, smooth curved lines!)
    if (opts.curve && !isClosed && chord > 14.0 && deviation >= std::max(6.0, chord * 0.06)) {
        // Pick the point at 50% arc length as the on-curve midpoint handle
        double halfLen = pathLength * 0.5, acc = 0.0;
        QPointF midPt = p[p.size() / 2];
        for (qsizetype i = 1; i < p.size(); ++i) {
            const double seg = length(p[i] - p[i - 1]);
            if (acc + seg >= halfLen && seg > 1e-6) {
                const double t = (halfLen - acc) / seg;
                midPt = p[i - 1] + (p[i] - p[i - 1]) * t;
                break;
            }
            acc += seg;
        }
        const QPointF p0 = p.front(), p2 = p.back();
        const QPointF ctrl = 2.0 * midPt - 0.5 * (p0 + p2);
        // Sample the fitted quadratic curve and verify the freehand stroke stays close to it
        QVector<QPointF> fitted;
        constexpr int kSamples = 24;
        fitted.reserve(kSamples + 1);
        for (int i = 0; i <= kSamples; ++i) {
            const double t = double(i) / kSamples, u = 1.0 - t;
            fitted.append(u * u * p0 + 2.0 * u * t * ctrl + t * t * p2);
        }
        double maxCurveErr = 0.0;
        for (const auto& pt : p) {
            double minD = std::numeric_limits<double>::max();
            for (int i = 0; i < kSamples; ++i)
                minD = std::min(minD, segmentDistance(pt, fitted[i], fitted[i + 1]));
            maxCurveErr = std::max(maxCurveErr, minD);
        }
        if (maxCurveErr <= std::max(10.0, pathLength * 0.11)) {
            return finish(ShapeKind::Curve, {p0, midPt, p2}, false);
        }
    }

    return std::nullopt;
}

} // namespace finily
