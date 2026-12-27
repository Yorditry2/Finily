#include "LassoEngine.h"

#include "GeometryEngine.h"
#include "HandwritingRefiner.h"
#include "InkEngine.h"
#include "TextEngine.h"

#include <QElapsedTimer>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {
namespace {

double length(QPointF p) {
    return std::hypot(p.x(), p.y());
}

void invalidateStrokeCache(Stroke& stroke) {
    stroke.cachedPath = QPainterPath{};
    stroke.cachedShapeHash = 0;
}

QVector<QPointF> handles(QRectF r, double zoom) {
    return {
        r.topLeft(),
        r.topRight(),
        r.bottomRight(),
        r.bottomLeft(),
        r.topLeft() + QPointF(r.width() / 2.0, -24.0 / std::max(0.01, zoom)),
    };
}

template <class Map>
void transform(QVector<Stroke>& strokes,
               QVector<ShapeItem>& shapes,
               const QSet<QString>& strokeIds,
               const QSet<QString>& shapeIds,
               Map map,
               double widthScale = 1.0) {
    // Callers supply a fresh copy of the immutable drag-start document each frame.
    for (auto& s : strokes) {
        if (!strokeIds.contains(s.id)) {
            continue;
        }
        for (auto& p : s.points) {
            const QPointF q = map(QPointF(p.x, p.y));
            p.x = q.x();
            p.y = q.y();
        }
        invalidateStrokeCache(s);
        s.size = std::clamp(s.size * widthScale, 0.1, 200.0);
        s.bounds = computeBounds(s.points, s.size * 0.7);
    }
    for (auto& s : shapes) {
        if (s.locked || !shapeIds.contains(s.id)) {
            continue;
        }
        for (auto& p : s.vertices) {
            p = map(p);
        }
        if (!s.shadeBoundary.isEmpty() || s.kind == ShapeKind::ShadedRegion) {
            s.shadeProbe = map(s.shadeProbe);
        }
        s.size = std::clamp(s.size * widthScale, 0.1, 200.0);
        s.bounds = computeShapeBounds(s);
    }
}

// The shared model has no rotation field for axis-aligned primitives. Preserve
// their actual outline as a closed/open polyline before applying a rotation.
void makeRotatable(ShapeItem& s) {
    if (s.vertices.size() < 2) {
        return;
    }
    if (s.kind == ShapeKind::Rectangle) {
        s.vertices = getShapeHandles(s);
        s.kind = ShapeKind::Polyline;
        s.closed = true;
    } else if (s.kind == ShapeKind::Ellipse) {
        const QRectF r = QRectF(s.vertices[0], s.vertices[1]).normalized();
        s.vertices.clear();
        for (int i = 0; i < 128; ++i) {
            const double a = 2.0 * std::numbers::pi * i / 128.0;
            s.vertices.append(
                r.center() + QPointF(std::cos(a) * r.width() / 2.0, std::sin(a) * r.height() / 2.0));
        }
        s.kind = ShapeKind::Polyline;
        s.closed = true;
    } else if (s.kind == ShapeKind::Radical && s.vertices.size() == 3) {
        const QPointF base = s.vertices[0];
        const QPointF roof = s.vertices[1];
        const double h = std::max(1.0, std::abs(base.y() - roof.y()));
        const double direction = base.y() >= roof.y() ? 1.0 : -1.0;
        const QPointF tick = base + QPointF(-h * 0.23, -direction * h * 0.36);
        s.vertices = {
            tick + QPointF(-h * 0.13, direction * h * 0.08),
            tick,
            base,
            roof,
            QPointF(s.vertices[2].x(), roof.y()),
        };
        s.kind = ShapeKind::Polyline;
        s.closed = false;
    }
}

} // namespace

void selectByLasso(const QPolygonF& poly,
                   const QVector<Stroke>& strokes,
                   const QVector<ShapeItem>& shapes,
                   QSet<QString>& strokeIds,
                   QSet<QString>& shapeIds,
                   const LassoTargetFilter& filter) {
    strokeIds.clear();
    shapeIds.clear();
    if (poly.size() < 3) {
        return;
    }
    if (filter.ink || filter.highlighter) {
        const QRectF polyRect = poly.boundingRect();
        const bool isRectPoly = (poly.size() == 4);
        auto segmentIntersectsRect = [](const QPointF& a, const QPointF& b, const QRectF& r) -> bool {
            if (r.contains(a) || r.contains(b))
                return true;
            if (std::max(a.x(), b.x()) < r.left() || std::min(a.x(), b.x()) > r.right()
                || std::max(a.y(), b.y()) < r.top() || std::min(a.y(), b.y()) > r.bottom())
                return false;
            const QLineF seg(a, b);
            const QPointF tl = r.topLeft(), tr = r.topRight(), br = r.bottomRight(), bl = r.bottomLeft();
            QPointF hit;
            return seg.intersects(QLineF(tl, tr), &hit) == QLineF::BoundedIntersection
                || seg.intersects(QLineF(tr, br), &hit) == QLineF::BoundedIntersection
                || seg.intersects(QLineF(br, bl), &hit) == QLineF::BoundedIntersection
                || seg.intersects(QLineF(bl, tl), &hit) == QLineF::BoundedIntersection;
        };
        for (const auto& s : strokes) {
            if (s.points.isEmpty()) {
                continue;
            }
            if (s.tool == ToolType::Highlighter ? !filter.highlighter : !filter.ink) {
                continue;
            }
            qsizetype inside = 0;
            bool crossesRect = false;
            QPointF center;
            for (qsizetype i = 0; i < s.points.size(); ++i) {
                const QPointF q(s.points[i].x, s.points[i].y);
                center += q;
                if (poly.containsPoint(q, Qt::OddEvenFill)) {
                    ++inside;
                }
                if (isRectPoly && !crossesRect && i + 1 < s.points.size()) {
                    const QPointF next(s.points[i + 1].x, s.points[i + 1].y);
                    if (segmentIntersectsRect(q, next, polyRect))
                        crossesRect = true;
                }
            }
            center /= double(s.points.size());
            if ((isRectPoly && (inside > 0 || crossesRect))
                || double(inside) / double(s.points.size()) >= 0.35
                || poly.containsPoint(center, Qt::OddEvenFill)) {
                strokeIds.insert(s.id);
            }
        }
    }
    if (filter.shapes) {
        for (const auto& s : shapes) {
            if (s.vertices.isEmpty() || !s.shadeVisible) {
                continue;
            }
            bool selected = poly.containsPoint(computeShapeBounds(s).center(), Qt::OddEvenFill);
            for (const QPointF p : getShapeHandles(s)) {
                selected = selected || poly.containsPoint(p, Qt::OddEvenFill);
            }
            if (selected) {
                shapeIds.insert(s.id);
            }
        }
    }
}

QRectF computeSelectionBounds(const QVector<Stroke>& strokes,
                              const QVector<ShapeItem>& shapes,
                              const QSet<QString>& strokeIds,
                              const QSet<QString>& shapeIds) {
    QRectF bounds;
    bool first = true;
    auto add = [&](const QRectF& r) {
        if (first) {
            bounds = r;
            first = false;
        } else {
            bounds = bounds.united(r);
        }
    };
    for (const auto& s : strokes) {
        if (strokeIds.contains(s.id) && !s.points.isEmpty()) {
            add(computeBounds(s.points, s.size * 0.7));
        }
    }
    for (const auto& s : shapes) {
        if (shapeIds.contains(s.id) && !s.vertices.isEmpty() && s.shadeVisible) {
            add(computeShapeBounds(s));
        }
    }
    return bounds;
}

void translateSelection(QVector<Stroke>& strokes,
                        QVector<ShapeItem>& shapes,
                        const QSet<QString>& strokeIds,
                        const QSet<QString>& shapeIds,
                        const QPointF& delta) {
    transform(strokes, shapes, strokeIds, shapeIds, [&](QPointF p) { return p + delta; });
}

void scaleSelection(QVector<Stroke>& strokes,
                    QVector<ShapeItem>& shapes,
                    const QSet<QString>& strokeIds,
                    const QSet<QString>& shapeIds,
                    const QPointF& anchor,
                    double sx,
                    double sy,
                    QVector<TextItem>* texts,
                    const QSet<QString>* textIds) {
    if (!std::isfinite(sx) || !std::isfinite(sy) || sx <= 0.0 || sy <= 0.0) {
        return;
    }
    const double widthScale = std::sqrt(sx * sy);
    transform(
        strokes,
        shapes,
        strokeIds,
        {},
        [&](QPointF p) {
            return anchor + QPointF((p.x() - anchor.x()) * sx, (p.y() - anchor.y()) * sy);
        },
        widthScale);
    for (auto& s : shapes) {
        if (s.locked || !shapeIds.contains(s.id)) {
            continue;
        }
        s.size = std::clamp(s.size * widthScale, 0.1, 200.0);
        scaleShape(s, anchor, sx, sy);
        if (!s.shadeBoundary.isEmpty() || s.kind == ShapeKind::ShadedRegion) {
            s.shadeProbe = anchor
                         + QPointF((s.shadeProbe.x() - anchor.x()) * sx,
                                   (s.shadeProbe.y() - anchor.y()) * sy);
        }
    }
    if (texts && textIds) {
        const double uniform = std::sqrt(sx * sy);
        for (auto& item : *texts) {
            if (item.locked || !textIds->contains(item.id))
                continue;
            item.pos = anchor + QPointF((item.pos.x() - anchor.x()) * sx,
                                        (item.pos.y() - anchor.y()) * sy);
            item.fontSize = std::clamp(item.fontSize * uniform, 1.0, 1000.0);
            if (item.wrapWidth > 0.0)
                item.wrapWidth = std::clamp(item.wrapWidth * uniform, 1.0, 40000.0);
            item.bounds = computeTextWorldBounds(item);
        }
    }
}

void rotateSelection(QVector<Stroke>& strokes,
                     QVector<ShapeItem>& shapes,
                     const QSet<QString>& strokeIds,
                     const QSet<QString>& shapeIds,
                     const QPointF& center,
                     double angle,
                     QVector<TextItem>* texts,
                     const QSet<QString>* textIds) {
    if (!std::isfinite(angle) || std::abs(angle) < 1e-12) {
        return;
    }
    for (auto& s : shapes) {
        if (!s.locked && shapeIds.contains(s.id)) {
            makeRotatable(s);
        }
    }
    const double cosA = std::cos(angle);
    const double sinA = std::sin(angle);
    transform(strokes, shapes, strokeIds, shapeIds, [&](QPointF p) {
        const QPointF d = p - center;
        return center + QPointF(d.x() * cosA - d.y() * sinA, d.x() * sinA + d.y() * cosA);
    });
    for (auto& stroke : strokes) {
        if (!strokeIds.contains(stroke.id)) {
            continue;
        }
        for (auto& p : stroke.points) {
            const double tx = p.tiltX;
            const double ty = p.tiltY;
            p.tiltX = tx * cosA - ty * sinA;
            p.tiltY = tx * sinA + ty * cosA;
        }
    }
    if (texts && textIds) {
        const double degrees = angle * 180.0 / std::numbers::pi;
        for (auto& item : *texts) {
            if (item.locked || !textIds->contains(item.id))
                continue;
            const QPointF d = item.pos - center;
            item.pos = center + QPointF(d.x() * cosA - d.y() * sinA,
                                        d.x() * sinA + d.y() * cosA);
            double total = std::fmod(item.rotationDeg + degrees, 360.0);
            if (total > 180.0) total -= 360.0;
            if (total < -180.0) total += 360.0;
            item.rotationDeg = total;
            item.bounds = computeTextWorldBounds(item);
        }
    }
}

void flipSelection(QVector<Stroke>& strokes,
                   QVector<ShapeItem>& shapes,
                   const QSet<QString>& strokeIds,
                   const QSet<QString>& shapeIds,
                   const QRectF& bounds,
                   bool horizontal) {
    if (bounds.isEmpty()) {
        return;
    }
    const QPointF c = bounds.center();
    auto reflect = [&](const QPointF& p) -> QPointF {
        return horizontal ? QPointF(2.0 * c.x() - p.x(), p.y())
                          : QPointF(p.x(), 2.0 * c.y() - p.y());
    };
    for (auto& s : strokes) {
        if (!strokeIds.contains(s.id)) {
            continue;
        }
        for (auto& p : s.points) {
            const QPointF q = reflect(QPointF(p.x, p.y));
            p.x = q.x();
            p.y = q.y();
            if (horizontal) {
                p.tiltX = -p.tiltX;
            } else {
                p.tiltY = -p.tiltY;
            }
        }
        invalidateStrokeCache(s);
        s.bounds = computeBounds(s.points, s.size * 0.7);
    }
    for (auto& s : shapes) {
        if (s.locked || !shapeIds.contains(s.id)) {
            continue;
        }
        if (s.kind == ShapeKind::Radical && horizontal) {
            makeRotatable(s);
        }
        for (auto& p : s.vertices) {
            p = reflect(p);
        }
        if (!s.shadeBoundary.isEmpty() || s.kind == ShapeKind::ShadedRegion) {
            s.shadeProbe = reflect(s.shadeProbe);
        }
        if ((s.kind == ShapeKind::Rectangle || s.kind == ShapeKind::Ellipse
             || s.kind == ShapeKind::Axes || s.kind == ShapeKind::Solid3D)
            && s.vertices.size() == 2) {
            const QRectF nr = QRectF(s.vertices[0], s.vertices[1]).normalized();
            s.vertices = {nr.topLeft(), nr.bottomRight()};
        } else if ((s.kind == ShapeKind::Arc || s.kind == ShapeKind::Sector
                    || s.kind == ShapeKind::AngleMarker)
                   && s.vertices.size() >= 3) {
            std::swap(s.vertices[1], s.vertices[2]);
        }
        s.bounds = computeShapeBounds(s);
    }
}

bool shiftContentVertically(QVector<Stroke>& strokes,
                            QVector<ShapeItem>& shapes,
                            QVector<ImageItem>& images,
                            QVector<TextItem>& texts,
                            double yThreshold,
                            double deltaY) {
    if (!std::isfinite(yThreshold) || !std::isfinite(deltaY) || std::abs(deltaY) < 0.5) {
        return false;
    }
    bool moved = false;
    for (auto& s : strokes) {
        if (s.points.isEmpty()) {
            continue;
        }
        const QRectF b = s.bounds.isEmpty() ? computeBounds(s.points, s.size * 0.7) : s.bounds;
        if (b.top() >= yThreshold) {
            for (auto& p : s.points) {
                p.y += deltaY;
            }
            invalidateStrokeCache(s);
            s.bounds = b.translated(0.0, deltaY);
            moved = true;
        }
    }
    const QVector<ShapeItem> originalShapes = shapes;
    QSet<QString> movedShapes;
    for (auto& s : shapes) {
        if (s.locked || s.vertices.isEmpty()) {
            continue;
        }
        const QRectF b = s.bounds.isEmpty() ? computeShapeBounds(s) : s.bounds;
        if (b.top() >= yThreshold) {
            for (auto& v : s.vertices) {
                v.ry() += deltaY;
            }
            if (!s.shadeBoundary.isEmpty() || s.kind == ShapeKind::ShadedRegion) {
                s.shadeProbe.ry() += deltaY;
            }
            s.bounds = b.translated(0.0, deltaY);
            movedShapes.insert(s.id);
            moved = true;
        }
    }
    if (!movedShapes.isEmpty()) {
        updateShapeLinks(shapes, originalShapes, movedShapes);
    }
    for (auto& img : images) {
        if (!img.isPdfPage && !img.locked && img.rect.top() >= yThreshold) {
            img.rect.translate(0.0, deltaY);
            moved = true;
        }
    }
    for (auto& txt : texts) {
        if (!txt.locked && txt.bounds.top() >= yThreshold) {
            txt.pos.ry() += deltaY;
            txt.bounds.translate(0.0, deltaY);
            moved = true;
        }
    }
    return moved;
}

bool straightenSelectedStrokes(QVector<Stroke>& strokes, const QSet<QString>& ids) {
    HandwritingRefinerOptions opts;
    opts.preserveNaturalSlant = false;
    opts.snapToPaperLines = false;
    opts.skipDrawings = false;
    return refineHandwritingStrokes(strokes, ids, opts);
}

void drawLassoPath(QPainter& p, const QPolygonF& poly, double zoom) {
    if (poly.isEmpty()) {
        return;
    }
    zoom = std::max(0.01, zoom);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    static const QElapsedTimer timer = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    QPen pen(kMarkBlue, 1.4 / zoom, Qt::DashLine);
    pen.setDashOffset(double(timer.elapsed() % 1200) / 120.0);
    p.setPen(pen);
    QColor fill = kMarkBlue;
    fill.setAlpha(25);
    p.setBrush(fill);
    p.drawPolygon(poly);
    p.restore();
}

void drawLassoSelectionBox(QPainter& p, const QRectF& bounds, double zoom, bool showHandles) {
    if (bounds.isEmpty())
        return;
    zoom = std::max(0.01, zoom);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    drawSelectionFrame(p, bounds, zoom);
    if (showHandles) {
        const auto points = handles(bounds, zoom);
        for (int i = 0; i < points.size(); ++i)
            drawSelectionHandle(p, points[i], zoom, i == 4 ? SelectionHandle::Turn : SelectionHandle::Resize);
    }
    p.restore();
}

int hitTestLassoHandle(const QRectF& bounds, const QPointF& point, double zoom) {
    if (bounds.isEmpty()) {
        return -1;
    }
    const auto points = handles(bounds, zoom);
    const double clampedZoom = std::max(0.01, zoom);
    for (int i = 4; i >= 0; --i) {
        if (length(point - points[i]) * clampedZoom <= 10.0) {
            return i;
        }
    }
    return -1;
}

} // namespace finily
