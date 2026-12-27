#include "GeometryEngine.h"
#include "GeometryInternal.h"

#include <QPointF>
#include <QRectF>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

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

// Camino con puntos a la misma distancia: ni las pausas ni la prisa de la mano pesan más en un lado.
QVector<QPointF> evenlySpaced(const QVector<QPointF>& path, bool closed, int count) {
    QVector<QPointF> ring = path;
    if (closed)
        ring.append(path.front());
    double total = 0.0;
    for (qsizetype i = 1; i < ring.size(); ++i)
        total += length(ring[i] - ring[i - 1]);
    QVector<QPointF> out;
    out.reserve(count);
    const double step = total / count;
    double next = 0.0, walked = 0.0;
    for (qsizetype i = 1; i < ring.size() && out.size() < count; ++i) {
        const double seg = length(ring[i] - ring[i - 1]);
        while (seg > 1e-9 && next <= walked + seg && out.size() < count) {
            out.append(ring[i - 1] + (ring[i] - ring[i - 1]) * ((next - walked) / seg));
            next += step;
        }
        walked += seg;
    }
    return out;
}

// Al cerrar a mano casi siempre sobra una colita: se corta por donde el principio y el final más se acercan.
QVector<QPointF> withoutOvershoot(const QVector<QPointF>& path) {
    const QVector<QPointF> even = evenlySpaced(path, false, 96);
    if (even.size() < 96)
        return path;
    const double step = length(even[1] - even[0]);
    qsizetype first = 0, last = even.size() - 1;
    double best = length(even[last] - even[first]);
    for (qsizetype i = 0; i < 18; ++i) {
        for (qsizetype j = even.size() - 18; j < even.size(); ++j) {
            const double cost = length(even[j] - even[i]) + 0.25 * step * double(i + even.size() - 1 - j);
            if (cost < best) {
                best = cost;
                first = i;
                last = j;
            }
        }
    }
    return even.mid(first, last - first + 1);
}

struct OvalFit {
    QPointF center;
    double major = 0.0, minor = 0.0; // semiejes
    double tilt = 0.0;               // giro del eje mayor
    double error = 1.0;              // desvío medio respecto del radio
};

// El óvalo con la misma área e inercia que el trazo cerrado: no depende de los picos del borde.
OvalFit fitOval(const QVector<QPointF>& ring) {
    OvalFit fit;
    const qsizetype n = ring.size();
    if (n < 8)
        return fit;
    const QPointF o = ring.front();
    double area = 0, cx = 0, cy = 0, xx = 0, yy = 0, xy = 0;
    for (qsizetype i = 0; i < n; ++i) {
        const QPointF a = ring[i] - o, b = ring[(i + 1) % n] - o;
        const double w = a.x() * b.y() - a.y() * b.x();
        area += w / 2.0;
        cx += w * (a.x() + b.x()) / 6.0;
        cy += w * (a.y() + b.y()) / 6.0;
        xx += w * (a.x() * a.x() + a.x() * b.x() + b.x() * b.x()) / 12.0;
        yy += w * (a.y() * a.y() + a.y() * b.y() + b.y() * b.y()) / 12.0;
        xy += w * (a.x() * b.y() + 2.0 * a.x() * a.y() + 2.0 * b.x() * b.y() + b.x() * a.y()) / 24.0;
    }
    if (std::abs(area) < 1.0)
        return fit;
    cx /= area;
    cy /= area;
    xx = xx / area - cx * cx;
    yy = yy / area - cy * cy;
    xy = xy / area - cx * cy;
    const double half = std::hypot((xx - yy) / 2.0, xy), mid = (xx + yy) / 2.0;
    if (mid - half <= 1e-6)
        return fit;
    fit.center = o + QPointF(cx, cy);
    fit.major = 2.0 * std::sqrt(mid + half);
    fit.minor = 2.0 * std::sqrt(mid - half);
    fit.tilt = 0.5 * std::atan2(2.0 * xy, xx - yy);
    const QPointF axis(std::cos(fit.tilt), std::sin(fit.tilt)), across(-axis.y(), axis.x());
    double sum = 0.0;
    for (const QPointF& p : ring) {
        const QPointF d = p - fit.center;
        const double e = std::hypot(dot(d, axis) / fit.major, dot(d, across) / fit.minor) - 1.0;
        sum += e * e;
    }
    fit.error = std::sqrt(sum / double(n));
    return fit;
}

// Desvío medio del trazo respecto de los lados rectos, en la misma medida que OvalFit::error.
double cornersError(const QVector<QPointF>& ring, const QVector<QPointF>& corners, double radius) {
    double sum = 0.0;
    for (const QPointF& p : ring) {
        double d = std::numeric_limits<double>::max();
        for (qsizetype i = 0; i < corners.size(); ++i)
            d = std::min(d, segmentDistance(p, corners[i], corners[(i + 1) % corners.size()]));
        sum += d * d;
    }
    return std::sqrt(sum / double(ring.size())) / radius;
}

QVector<QPointF> withoutShallowCorners(QVector<QPointF> poly) {
    bool changed = true;
    while (changed && poly.size() > 3) {
        changed = false;
        for (qsizetype i = 0; i < poly.size(); ++i) {
            const QPointF u = poly[i] - poly[(i + poly.size() - 1) % poly.size()];
            const QPointF v = poly[(i + 1) % poly.size()] - poly[i];
            const double lu = length(u), lv = length(v);
            if (lu < 1e-4 || lv < 1e-4 || dot(u, v) / (lu * lv) > 0.88) { // giro < ~28 grados
                poly.removeAt(i);
                changed = true;
                break;
            }
        }
    }
    return poly;
}

constexpr double kCornerSweep[] = {0.055, 0.075, 0.095, 0.12, 0.145};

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

    // 3. Closed Shapes: Circle/Ellipse, Triangle, Rectangle/Quad
    // Require chord to be small relative to both diagonal and perimeter so small open
    // strokes (e.g. a tiny right-angle "L"/"┐" with chord <= 18) are never misclassified
    // as closed mini-triangles.
    const bool isClosed = chord <= std::max(18.0, diagonal * 0.36)
        && chord <= diagonal * 0.48
        && chord <= pathLength * 0.28;
    if (isClosed && diagonal > 14.0) {
        // Redondo o con esquinas: gana lo que menos se aparta del trazo, el mejor óvalo o los mejores 3-4 lados.
        const QVector<QPointF> loop = withoutOvershoot(p);
        const QVector<QPointF> ring = evenlySpaced(loop, true, 96);
        const OvalFit oval = fitOval(ring);
        double straightError = 1.0;
        if (oval.minor > 0.0) {
            for (const double eps : kCornerSweep) {
                const auto corners = withoutShallowCorners(closedCorners(loop, std::max(2.5, diagonal * eps)));
                if (corners.size() == 3 || corners.size() == 4)
                    straightError = std::min(straightError, cornersError(ring, corners, std::sqrt(oval.major * oval.minor)));
            }
        }
        if (oval.error < 0.17 && oval.error < straightError) {
            if (!opts.circle || oval.minor < 3.0)
                return std::nullopt;
            if (oval.major <= oval.minor * 1.32) {
                const double radius = std::sqrt(oval.major * oval.minor);
                return finish(ShapeKind::Circle, {oval.center, oval.center + QPointF(radius, 0)}, true);
            }
            // Un óvalo echado o de pie se ajusta; uno inclinado se queda como lo dibujaron.
            const double lean = std::abs(std::sin(2.0 * oval.tilt));
            if (lean > 0.6)
                return std::nullopt;
            const bool lying = std::abs(std::cos(oval.tilt)) > std::abs(std::sin(oval.tilt));
            const QPointF half = lying ? QPointF(oval.major, oval.minor) : QPointF(oval.minor, oval.major);
            return finish(ShapeKind::Ellipse, {oval.center - half, oval.center + half}, true);
        }

        // Triángulos (3 esquinas) y cuadriláteros (4 esquinas)
        if (opts.triangle || opts.rectangle || opts.quadrilateral) {
            for (const double epsFactor : kCornerSweep) {
                const auto corners = withoutShallowCorners(closedCorners(loop, std::max(2.5, diagonal * epsFactor)));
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
            }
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
