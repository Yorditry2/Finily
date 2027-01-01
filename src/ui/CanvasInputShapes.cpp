#include "CanvasWidget.h"
#include "CanvasInputInternal.h"
#include "CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/LiveStroke.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/SmartCalc.h"
#include "engine/SmartGuides.h"
#include "engine/TextEngine.h"

#include <QDateTime>
#include <QDebug>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QLineEdit>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace finily {
namespace {

// Polígono regular inscrito: centro en `center`, radio hasta `end`; el primer vértice apunta al arrastre.
QVector<QPointF> regularPolygon(QPointF center, QPointF end, int sides) {
    const QPointF d = end - center;
    const double radius = std::hypot(d.x(), d.y());
    const double start = radius < 1e-6 ? -std::numbers::pi / 2.0 : std::atan2(d.y(), d.x());
    QVector<QPointF> out;
    out.reserve(sides);
    for (int i = 0; i < sides; ++i) {
        const double a = start + 2.0 * std::numbers::pi * i / sides;
        out.append(center + QPointF(std::cos(a), std::sin(a)) * radius);
    }
    return out;
}

void createShapeVertices(ShapeItem& shape,
                         QPointF origin,
                         QPointF end,
                         int polygonSides = 6,
                         int quadVariant = 0) {
    const QRectF r = QRectF(origin, end).normalized();
    switch (shape.kind) {
    case ShapeKind::Polyline:
        if (quadVariant > 0) {
            shape.vertices = {r.topLeft(), r.bottomRight()};
            morphShapeToVariant(shape, ShapeFamily::Quad, quadVariant);
        } else if (polygonSides == CanvasWidget::kStarSides) {
            shape.vertices.clear();
            const QPointF c = r.center();
            for (int i = 0; i < 10; ++i) { // cinco puntas
                const double k = i % 2 ? 0.40 : 1.0, a = -std::numbers::pi / 2.0 + i * std::numbers::pi / 5.0;
                shape.vertices.append(c + QPointF(std::cos(a) * r.width() * 0.5, std::sin(a) * r.height() * 0.5) * k);
            }
        } else {
            shape.vertices = regularPolygon(origin, end, polygonSides);
        }
        break;
    case ShapeKind::Line:
    case ShapeKind::Circle:
    case ShapeKind::Brace:
        shape.vertices = {origin, end};
        break;
    case ShapeKind::Ellipse:
    case ShapeKind::Rectangle:
    case ShapeKind::Axes:
    case ShapeKind::Solid3D:
        shape.vertices = {r.topLeft(), r.bottomRight()};
        break;
    case ShapeKind::Triangle:
        shape.vertices = {{r.center().x(), r.top()}, r.bottomRight(), r.bottomLeft()};
        break;
    case ShapeKind::Radical:
        shape.vertices = {
            {r.left() + r.width() * 0.22, r.bottom()},
            {r.left() + r.width() * 0.42, r.top()},
            r.topRight(),
        };
        break;
    case ShapeKind::RightAngle:
        shape.vertices = {{end.x(), origin.y()}, origin, {origin.x(), end.y()}};
        break;
    case ShapeKind::Curve: {
        const double lift = std::max(24.0, pointDistance(origin, end) * 0.25);
        shape.vertices = {origin, (origin + end) * 0.5 + QPointF(0.0, -lift), end};
        break;
    }
    case ShapeKind::Arc:
    case ShapeKind::Sector:
    case ShapeKind::AngleMarker: {
        const QPointF ray = end - origin;
        const double angle =
            (shape.kind == ShapeKind::AngleMarker) ? (std::numbers::pi / 4.0) : (std::numbers::pi / 2.0);
        const QPointF second(ray.x() * std::cos(angle) + ray.y() * std::sin(angle),
                             ray.y() * std::cos(angle) - ray.x() * std::sin(angle));
        shape.vertices = {origin, end, origin + second};
        break;
    }
    case ShapeKind::ShadedRegion:
        break;
    }
    shape.closed = shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Ellipse
        || shape.kind == ShapeKind::Rectangle || shape.kind == ShapeKind::Triangle
        || shape.kind == ShapeKind::Polyline || shape.kind == ShapeKind::Sector;
    shape.bounds = computeShapeBounds(shape);
}

bool drawsFromEndpoints(ShapeKind kind) {
    return kind == ShapeKind::Line || kind == ShapeKind::Curve || kind == ShapeKind::Brace;
}

std::optional<QPointF> handleAnchor(const ShapeItem& shape, int index) {
    const auto handles = getShapeHandles(shape);
    if (handles.size() == 4 && index >= 0 && index < 4
        && (shape.kind == ShapeKind::Rectangle || shape.kind == ShapeKind::Ellipse
            || shape.kind == ShapeKind::Axes || shape.kind == ShapeKind::Solid3D)) {
        return handles[(index + 2) % 4];
    }
    if (shape.kind == ShapeKind::Circle && index == 1 && !shape.vertices.isEmpty()) {
        return shape.vertices[0];
    }
    if (shape.kind == ShapeKind::Line && index >= 0 && index < 2 && shape.vertices.size() >= 2) {
        return shape.vertices[1 - index];
    }
    if (shape.kind == ShapeKind::Polyline && index > 0 && index < shape.vertices.size()) {
        return shape.vertices[index - 1];
    }
    if (shape.kind == ShapeKind::Radical && index == 2 && shape.vertices.size() >= 2) {
        return shape.vertices[1];
    }
    return std::nullopt;
}

bool sameHighlightGeometry(const ShapeItem& a, const ShapeItem& b) {
    if (a.kind != b.kind || a.vertices.size() != b.vertices.size()) {
        return false;
    }
    auto closePts = [](const QPointF& p, const QPointF& q) {
        return pointDistance(p, q) <= 0.5;
    };
    bool forwardMatch = true;
    for (qsizetype i = 0; i < a.vertices.size(); ++i) {
        if (!closePts(a.vertices.at(i), b.vertices.at(i))) {
            forwardMatch = false;
            break;
        }
    }
    if (forwardMatch) {
        return true;
    }
    if (a.kind == ShapeKind::Line && a.vertices.size() == 2) {
        return closePts(a.vertices.at(0), b.vertices.at(1))
            && closePts(a.vertices.at(1), b.vertices.at(0));
    }
    return false;
}

} // namespace

void CanvasWidget::cancelActivePolyline() {
    m_polylineActive = false;
    m_lastPolylineTapMs = -1;
    m_polylineVertices.clear();
    m_polylineSnapClose = false;
    m_hasActiveShape = false;
    m_activeGuides.clear();
    m_selectedShapeId.clear();
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::finishActivePolyline(bool closeShape) {
    if (!m_polylineActive) {
        return;
    }
    if (m_polylineVertices.size() < (closeShape ? 3 : 2)) {
        cancelActivePolyline();
        return;
    }
    ShapeItem shape = m_activeShape;
    shape.vertices = m_polylineVertices;
    shape.closed = closeShape;
    if (shape.vertices.size() > 2
        && pointDistance(shape.vertices.front(), shape.vertices.back()) < 0.001) {
        shape.vertices.removeLast();
    }
    shape.bounds = computeShapeBounds(shape);
    pushUndoSnapshot(currentSnapshot());
    m_doc.shapes().append(shape);
    attachNewShape(m_doc.shapes());
    m_polylineActive = false;
    m_lastPolylineTapMs = -1;
    m_polylineVertices.clear();
    m_polylineSnapClose = false;
    m_hasActiveShape = false;
    m_activeGuides.clear();
    m_selectedShapeId = shape.id;
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::updateLinkedPreview(const QVector<ShapeItem>& original, const QSet<QString>& edited) {
    const bool linked = updateShapeLinks(m_doc.shapes(), original, edited);
    if (linked || m_linkedPreview) {
        invalidateStaticCache();
    }
    m_linkedPreview = linked;
}

void CanvasWidget::beginFillAt(const QPointF& world) {
    QVector<ShapeItem> visibleShapes;
    visibleShapes.reserve(m_doc.shapes().size());
    for (const auto& shape : m_doc.shapes()) {
        if (isLayerVisible(shape.layerId))
            visibleShapes.append(shape);
    }
    auto region = shadedRegionAt(world, visibleShapes, m_color, m_shadePattern);
    if (!region) {
        emit toastRequested(tr("No hay una región cerrada en ese punto"));
        return;
    }
    region->layerId = activeLayerId();
    auto& shapes = m_doc.shapes();
    int sameRegionCount = 0;
    qsizetype lastSameRegionIdx = -1;
    qsizetype exactMatchIdx = -1;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        const auto& shape = shapes.at(i);
        if (shape.kind == ShapeKind::ShadedRegion && shape.vertices == region->vertices
            && shape.shadeContourStarts == region->shadeContourStarts) {
            ++sameRegionCount;
            lastSameRegionIdx = i;
            if (shape.color == region->color && shape.shadePattern == m_shadePattern) {
                exactMatchIdx = i;
            }
        }
    }
    pushUndoSnapshot(currentSnapshot());
    m_lastFillId.clear();
    if (exactMatchIdx >= 0) {
        // Tocar de nuevo con el mismo color y trama quita esa capa (toggle) y renumera las restantes.
        shapes.removeAt(exactMatchIdx);
        int nextLayer = 0;
        for (auto& shape : shapes) {
            if (shape.kind == ShapeKind::ShadedRegion && shape.vertices == region->vertices
                && shape.shadeContourStarts == region->shadeContourStarts) {
                shape.shadeLayer = nextLayer++;
            }
        }
    } else if (sameRegionCount >= 3 && lastSameRegionIdx >= 0) {
        // Máximo 3 capas superpuestas en una misma región.
        shapes[lastSameRegionIdx].color = region->color;
        shapes[lastSameRegionIdx].shadePattern = m_shadePattern;
        shapes[lastSameRegionIdx].opacity = m_shadeOpacity;
        m_lastFillId = shapes[lastSameRegionIdx].id;
    } else {
        // Añadir nueva capa encima desplazada/alternada para distinguir ambos colores.
        region->id = freshId();
        region->shadeLayer = sameRegionCount;
        region->opacity = m_shadeOpacity;
        m_lastFillId = region->id;
        shapes.append(*region);
    }
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::beginPolylineTap(const QPointF& screen, const QPointF& world) {
    const double zoom = m_doc.viewport().zoom;
    const qint64 tapMs = nowMs();
    if (m_polylineActive && m_polylineVertices.size() >= 3
        && pointDistance(world, m_polylineVertices.front()) * zoom <= 14.0) {
        finishActivePolyline(true);
        return;
    }
    if (m_polylineActive && m_polylineVertices.size() >= 2 && m_lastPolylineTapMs >= 0
        && tapMs - m_lastPolylineTapMs <= 340
        && pointDistance(screen, m_lastPolylineTapScreen) <= 12.0
        && pointDistance(world, m_polylineVertices.back()) * zoom <= 12.0) {
        // Native accepted tablet events never produce mouseDoubleClickEvent.
        finishActivePolyline(false);
        return;
    }
    const auto anchor = m_polylineVertices.isEmpty()
        ? std::nullopt
        : std::optional<QPointF>(m_polylineVertices.back());
    const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
    SmartGuideOptions opts = m_smartGuideOptions;
    if (mods.testFlag(Qt::AltModifier))
        opts.enabled = false;
    const auto snap = snapPointWithGuides(world, anchor, m_doc.shapes(), {}, zoom, opts,
                                          mods.testFlag(Qt::ShiftModifier));
    if (!m_polylineActive) {
        clearSelection();
        m_polylineActive = true;
        m_polylineVertices.clear();
        m_activeShape = {};
        m_activeShape.id = freshId();
        m_activeShape.layerId = activeLayerId();
        m_activeShape.kind = ShapeKind::Polyline;
        m_activeShape.color = m_color;
        m_activeShape.size = m_size;
        m_activeShape.linePattern = m_linePattern;
        m_activeShape.lineEnding = m_lineEnding;
    }
    if (m_polylineVertices.isEmpty() || pointDistance(snap.point, m_polylineVertices.back()) > 0.1 / zoom) {
        m_polylineVertices.append(snap.point);
    }
    m_lastPolylineTapMs = tapMs;
    m_lastPolylineTapScreen = screen;
    m_polylineHoverWorld = snap.point;
    m_activeGuides = snap.guides;
    m_polylineSnapClose = false;
    m_activeShape.vertices = m_polylineVertices;
    m_activeShape.closed = false;
    m_activeShape.bounds = computeShapeBounds(m_activeShape);
    m_hasActiveShape = true;
    update();
    emit stateChanged();
}

void CanvasWidget::beginShapeInput(const QPointF& world) {
    const bool spring = isPhysicsSpringSpec(m_congruenceMarkSpec);
    if (!m_congruenceMarkSpec.isEmpty() && !spring) {
        auto candidate = m_doc.shapes();
        QString markId;
        if (stampOrCycleCongruenceMark(candidate, world, m_congruenceMarkSpec, m_color, m_size,
                                       m_doc.viewport().zoom, &markId)) {
            pushUndoSnapshot(currentSnapshot());
            m_doc.shapes() = std::move(candidate);
            clearSelection();
            if (!markId.isEmpty()) {
                if (auto* placed = findShapeById(markId)) {
                    placed->layerId = activeLayerId();
                    m_shapePulseAnimation->stop();
                    m_shapePulseShape = *placed;
                    m_shapePulseAlpha = 1.0;
                    m_shapePulseAnimation->start();
                }
            }
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            update();
        } else {
            emit toastRequested(QStringLiteral("Toca sobre el lado de una figura para imantar la marca"));
        }
        return;
    }

    clearSelection();
    m_snapshotBeforeShapeEdit = currentSnapshot();
    m_mode = InteractionMode::ShapeCreate;
    updateCursorShape();
    m_holdSnappedToShape = false;
    const ShapeKind activeKind = spring ? ShapeKind::Line : m_shapeKind;
    // Solo las líneas imantan su punto inicial a vértices cercanos; las figuras cerradas empiezan en el clic.
    const bool snapOrigin = (activeKind == ShapeKind::Line);
    const auto snap = snapOrigin
        ? snapPointWithGuides(world, std::nullopt, m_doc.shapes(), {}, m_doc.viewport().zoom,
                              QGuiApplication::keyboardModifiers().testFlag(Qt::AltModifier)
                                  ? SmartGuideOptions{false, false, false, false}
                                  : m_smartGuideOptions)
        : SnapResult{world, {}, false};
    m_shapeDragStartWorld = world;
    m_shapeCreateOrigin = snap.point;
    m_activeGuides = snap.guides;
    m_activeShape = {};
    m_activeShape.id = freshId();
    m_activeShape.layerId = activeLayerId();
    m_activeShape.kind = activeKind;
    m_activeShape.color = m_color;
    m_activeShape.size = m_size;
    m_activeShape.linePattern = spring ? LinePattern::Solid : m_linePattern;
    m_activeShape.lineEnding = spring ? LineEnding::None : m_lineEnding;
    m_activeShape.solidKind = m_solidKind;
    if (!spring && activeKind == ShapeKind::Rectangle) {
        m_activeShape.fromShapeTool = true;
    }
    if (spring) {
        m_activeShape.label = physicsSpringLabel();
    }
    createShapeVertices(m_activeShape, snap.point, snap.point, m_polygonSides, m_quadVariant);
    m_hasActiveShape = true;
    m_selectedShapeId = m_activeShape.id;
    m_lastShapeDirtyRect = shapeScreenDirtyRect(m_activeShape);
    update();
}

std::optional<ShapeRest> CanvasWidget::restWhenMoved(const ShapeItem& shape, const QPointF& delta) const {
    ShapeItem moved = shape;
    translateShape(moved, delta);
    return restOnShapes(moved, m_doc.shapes(), m_doc.viewport().zoom, m_smartGuideOptions.restStrength);
}

void CanvasWidget::moveShapeEdit(const QPointF& world, Qt::KeyboardModifiers mods) {
    const bool hadGuides = !m_activeGuides.isEmpty();
    const bool hadLinked = m_linkedPreview;
    const double zoom = m_doc.viewport().zoom;
    const bool bypass = mods.testFlag(Qt::AltModifier);
    const bool fineAngle = mods.testFlag(Qt::ShiftModifier);
    SmartGuideOptions opts = m_smartGuideOptions;
    if (bypass)
        opts.enabled = false;
    auto& shapes = m_doc.shapes();
    shapes = m_snapshotBeforeShapeEdit.shapes;
    if (const auto* angle = findShapeById(m_selectedShapeId);
        angle && isAutoVertexAngle(*angle) && angle->attachments.size() >= 3) {
        m_activeGuides.clear();
        if (std::hypot(world.x() - m_shapeDragStartWorld.x(), world.y() - m_shapeDragStartWorld.y()) * zoom > 0.5)
            resizeAutoAngles(ShapeItem(*angle), world);
        invalidateStaticCache();
        return;
    }
    if (auto* shape = findShapeById(m_selectedShapeId)) {
        shape->vertices = m_shapeDragOriginalVertices;
        shape->kind = m_shapeDragOriginalKind;
        shape->dimensionGap = m_shapeDragOriginalDimensionGap;
        const QPointF delta = world - m_shapeDragStartWorld;
        if (m_tool == ToolType::Select && std::hypot(delta.x(), delta.y()) * zoom <= 0.5) {
            m_activeGuides.clear();
            shape->bounds = computeShapeBounds(*shape);
        } else if (m_mode == InteractionMode::ShapeScale) {
            const QRectF box = shapeGeometryBounds(*shape);
            const bool horizontal = m_activeHandleIndex < 2;
            const bool towardStart = (m_activeHandleIndex % 2) == 0;
            const QPointF anchor = horizontal
                ? QPointF(towardStart ? box.right() : box.left(), box.center().y())
                : QPointF(box.center().x(), towardStart ? box.bottom() : box.top());
            const double oldSize = horizontal ? box.width() : box.height();
            if (oldSize < 1e-6) {
                return;
            }
            const double change = (towardStart ? -1.0 : 1.0) * (horizontal ? delta.x() : delta.y());
            double scale = std::clamp(1.0 + change / oldSize, 0.05, 20.0);
            const bool even = scalesOnlyEvenly(*shape, horizontal);
            const auto stretch = [&] { scaleShape(*shape, anchor, horizontal || even ? scale : 1.0, horizontal && !even ? 1.0 : scale); };
            stretch();
            const QRectF next = shapeGeometryBounds(*shape);
            const auto rSnap = snapResizedBoxWithGuides(
                next,
                horizontal && towardStart,
                horizontal && !towardStart,
                !horizontal && towardStart,
                !horizontal && !towardStart,
                buildBoxSnapContext({shape->id}, {}, {}, bypass),
                false);
            if (rSnap.snappedX || rSnap.snappedY) {
                shape->vertices = m_shapeDragOriginalVertices;
                const double targetSize = horizontal ? rSnap.rect.width() : rSnap.rect.height();
                scale = std::clamp(targetSize / oldSize, 0.05, 20.0);
                stretch();
                m_activeGuides = rSnap.guides;
            } else {
                const double guideMargin = 12.0 / zoom;
                if (horizontal) {
                    const double x = towardStart ? next.left() : next.right();
                    m_activeGuides = {{
                        QPointF(x, next.top() - guideMargin),
                        QPointF(x, next.bottom() + guideMargin),
                        {},
                        false,
                        SmartGuideKind::Align,
                    }};
                } else {
                    const double y = towardStart ? next.top() : next.bottom();
                    m_activeGuides = {{
                        QPointF(next.left() - guideMargin, y),
                        QPointF(next.right() + guideMargin, y),
                        {},
                        false,
                        SmartGuideKind::Align,
                    }};
                }
            }
        } else if (m_mode == InteractionMode::ShapeTurn) {
            const QPointF center = shapeGeometryBounds(*shape).center();
            const QPointF from = m_shapeDragStartWorld - center, to = world - center;
            double angle = std::atan2(to.y(), to.x()) - std::atan2(from.y(), from.x());
            m_activeGuides.clear();
            if (m_smartGuidesEnabled && m_smartGuideOptions.orthoPerpGuides && !bypass)
                angle = steadyTurn(*shape, angle, std::numbers::pi / 12.0, qDegreesToRadians(2.5));
            QVector<Stroke> none;
            rotateSelection(none, shapes, {}, {shape->id}, center, angle);
        } else if (m_mode == InteractionMode::ShapeDragHandle) {
            const auto handles = getShapeHandles(*shape);
            const QPointF raw = (m_tool == ToolType::Select && m_activeHandleIndex >= 0
                                 && m_activeHandleIndex < handles.size())
                ? (handles.at(m_activeHandleIndex) + delta)
                : world;
            if (isCongruenceMarkShape(*shape)
                && constrainCongruenceMarkToEdge(*shape, shapes, m_activeHandleIndex, raw, delta)) {
                m_activeGuides.clear();
            } else {
                const auto anchor = handleAnchor(*shape, m_activeHandleIndex);
                const auto external =
                    snapPointWithGuides(raw, anchor, shapes, shape->id, zoom, opts, fineAngle);
                const auto result = snapShapeVertex(*shape, m_activeHandleIndex, external, raw, zoom, opts);
                m_activeGuides = result.guides;
                applyHandleDrag(*shape, m_activeHandleIndex, result.point);
                // Una guía que la forma de la figura no deja tocar solo estorba.
                const auto now = getShapeHandles(*shape);
                if (std::none_of(now.cbegin(), now.cend(), [&](const QPointF& h) { return pointDistance(h, result.point) * zoom < 0.5; }))
                    m_activeGuides.clear();
            }
        } else {
            if (isCongruenceMarkShape(*shape)
                && constrainCongruenceMarkToEdge(*shape, shapes, -1, world, delta)) {
                m_activeGuides.clear();
            } else if (const auto rest = opts.restOnShapes && !bypass ? restWhenMoved(*shape, delta) : std::nullopt) {
                translateShape(*shape, delta);
                const QPointF center = shapeGeometryBounds(*shape).center();
                if (std::abs(rest->angle) > 1e-6) {
                    QVector<Stroke> none;
                    rotateSelection(none, shapes, {}, {shape->id}, center, rest->angle);
                }
                translateShape(*shape, rest->delta);
                m_activeGuides = {{rest->a, rest->b, {}, false, SmartGuideKind::ReferenceEdge}};
            } else if (!m_shapeDragOriginalVertices.isEmpty()) {
                const QPointF origin = m_shapeDragOriginalVertices.front();
                const auto contactSnap =
                    snapPointWithGuides(origin + delta, std::nullopt, shapes, shape->id, zoom, false, opts);
                if (contactSnap.contact) {
                    m_activeGuides = contactSnap.guides;
                    translateShape(*shape, contactSnap.point - origin);
                } else {
                    const QRectF proposedBox = shapeGeometryBounds(*shape).translated(delta);
                    const auto boxSnap = snapMovingBoxWithGuides(
                        proposedBox, buildBoxSnapContext({shape->id}, {}, {}, bypass));
                    m_activeGuides = boxSnap.guides;
                    translateShape(*shape, delta + boxSnap.delta);
                }
            }
        }
    }
    updateLinkedPreview(m_snapshotBeforeShapeEdit.shapes, {m_selectedShapeId});
    const bool hasGuides = !m_activeGuides.isEmpty();
    const ShapeItem* active = findShapeById(m_selectedShapeId);
    const QRect nextRect = active ? shapeScreenDirtyRect(*active) : QRect();
    if (hadGuides || hasGuides || hadLinked || m_linkedPreview || nextRect.isEmpty()) {
        m_lastShapeDirtyRect = nextRect;
        update();
    } else {
        const QRect dirty = m_lastShapeDirtyRect.isEmpty() ? nextRect : m_lastShapeDirtyRect.united(nextRect);
        m_lastShapeDirtyRect = nextRect;
        requestInkUpdate(dirty);
    }
}

void CanvasWidget::moveShapeCreate(const QPointF& world, Qt::KeyboardModifiers mods) {
    if (!m_hasActiveShape) {
        return;
    }
    const bool hadGuides = !m_activeGuides.isEmpty();
    const double zoom = m_doc.viewport().zoom;
    const bool bypass = mods.testFlag(Qt::AltModifier);
    const bool fineAngle = mods.testFlag(Qt::ShiftModifier);
    SmartGuideOptions opts = m_smartGuideOptions;
    if (bypass)
        opts.enabled = false;
    const auto& shapes = m_doc.shapes();
    if (m_holdSnappedToShape) {
        if (pointDistance(world, m_shapeDragStartWorld) * zoom <= 1.0) {
            m_activeShape.vertices = m_shapeDragOriginalVertices;
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
            const QRect nextRect = shapeScreenDirtyRect(m_activeShape);
            if (hadGuides || !m_activeGuides.isEmpty() || nextRect.isEmpty()) {
                m_lastShapeDirtyRect = nextRect;
                update();
            } else {
                const QRect dirty = m_lastShapeDirtyRect.isEmpty() ? nextRect : m_lastShapeDirtyRect.united(nextRect);
                m_lastShapeDirtyRect = nextRect;
                requestInkUpdate(dirty);
            }
            return;
        }
        m_activeShape.vertices = m_shapeDragOriginalVertices;
        const auto anchor = handleAnchor(m_activeShape, m_activeHandleIndex);
        const auto external =
            snapPointWithGuides(world, anchor, shapes, m_activeShape.id, zoom, opts, fineAngle);
        const auto result = opts.enabled
            ? snapShapeVertex(m_activeShape, m_activeHandleIndex, external, world, zoom, opts)
            : external;
        m_activeGuides = result.guides;
        applyHandleDrag(m_activeShape, m_activeHandleIndex, result.point);
        const QRect nextRect = shapeScreenDirtyRect(m_activeShape);
        if (hadGuides || !m_activeGuides.isEmpty() || nextRect.isEmpty()) {
            m_lastShapeDirtyRect = nextRect;
            update();
        } else {
            const QRect dirty = m_lastShapeDirtyRect.isEmpty() ? nextRect : m_lastShapeDirtyRect.united(nextRect);
            m_lastShapeDirtyRect = nextRect;
            requestInkUpdate(dirty);
        }
        return;
    }

    // Only snap angles for Line shapes (not Rectangles, Circles, Ellipses, Triangles!).
    const bool allowAngleSnap = (m_activeShape.kind == ShapeKind::Line);
    const auto anchor = allowAngleSnap ? std::optional<QPointF>(m_shapeCreateOrigin) : std::nullopt;
    const auto snapResult =
        snapPointWithGuides(world, anchor, shapes, m_activeShape.id, zoom, opts, fineAngle);
    m_activeGuides = snapResult.guides;
    QPointF end = snapResult.point;
    QPointF start = m_shapeCreateOrigin;
    if (drawsFromEndpoints(m_activeShape.kind)
        && pointDistance(world, m_shapeDragStartWorld) * zoom > 3.0) {
        const auto reverse =
            snapPointWithGuides(m_shapeDragStartWorld, end, shapes, m_activeShape.id, zoom, false, opts);
        if (reverse.contact) {
            start = reverse.point;
        }
    }
    // Al crear rectángulos o elipses: imantar bordes/tamaño y proporción 1:1 (cuadrado/círculo perfecto).
    if ((m_activeShape.kind == ShapeKind::Rectangle || m_activeShape.kind == ShapeKind::Ellipse)
        && !snapResult.contact && opts.enabled && opts.alignXY
        && pointDistance(start, end) * zoom > 10.0) {
        const QRectF proposed = QRectF(start, end).normalized();
        const bool moveLeft = end.x() < start.x();
        const bool moveRight = !moveLeft;
        const bool moveTop = end.y() < start.y();
        const bool moveBottom = !moveTop;
        const auto boxSnap = snapResizedBoxWithGuides(
            proposed, moveLeft, moveRight, moveTop, moveBottom,
            buildBoxSnapContext({m_activeShape.id}, {}, {}, bypass), true);
        if (boxSnap.snappedX || boxSnap.snappedY) {
            end.setX(moveLeft ? boxSnap.rect.left() : boxSnap.rect.right());
            end.setY(moveTop ? boxSnap.rect.top() : boxSnap.rect.bottom());
            m_activeGuides = boxSnap.guides;
        }
    }
    const QPointF finalEnd = end;
    createShapeVertices(m_activeShape, start, finalEnd, m_polygonSides, m_quadVariant);
    if (m_activeShape.kind == ShapeKind::Triangle) {
        const QRectF r = QRectF(start, finalEnd).normalized();
        const int variant = m_triangleVariant;
        m_activeShape.shapeVariant = variant;
        if (variant == 0) {
            m_activeShape.vertices = {{r.left() + r.width() * 0.35, r.top()}, r.bottomRight(), r.bottomLeft()};
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
        } else if (variant == 2) {
            m_activeShape.vertices = {r.topLeft(), r.bottomRight(), r.bottomLeft()};
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
        } else if (variant == 3) {
            const double h = r.width() * std::sqrt(3.0) / 2.0;
            m_activeShape.vertices = {{r.center().x(), r.bottom() - h}, r.bottomRight(), r.bottomLeft()};
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
        }
    }
    const QRect nextRect = shapeScreenDirtyRect(m_activeShape);
    if (hadGuides || !m_activeGuides.isEmpty() || nextRect.isEmpty()) {
        m_lastShapeDirtyRect = nextRect;
        update();
    } else {
        const QRect dirty = m_lastShapeDirtyRect.isEmpty() ? nextRect : m_lastShapeDirtyRect.united(nextRect);
        m_lastShapeDirtyRect = nextRect;
        requestInkUpdate(dirty);
    }
}

void CanvasWidget::finishAutoGeometry(const ShapeItem& pulseShape) {
    m_hasActiveStroke = false;
    m_pdfHighlightLatched = false;
    m_activePdfHighlightRects.clear();
    m_liveInk.reset(m_liveInkLayer);
    m_lastLiveDirtyRect = {};
    m_lastShapeDirtyRect = {};
    m_holdTimer->stop();
    m_shapePulseAnimation->stop();
    m_shapePulseShape = pulseShape;
    m_shapePulseAlpha = 1.0;
    m_shapePulseAnimation->start();
    invalidateStaticCache();
    m_mode = InteractionMode::None;
    m_linkedPreview = false;
    m_activeGuides.clear();
    m_activeHandleIndex = -1;
    updateCursorShape();
    saveAutosave();
    emit stateChanged();
    update();
}

bool CanvasWidget::tryCommitFreehandGeometry(Qt::KeyboardModifiers mods) {
    Q_UNUSED(mods);
    return false;
}

void CanvasWidget::stampCongruenceMarkAt(const QPointF& worldPos, const QString& markSpec) {
    if (markSpec.trimmed().isEmpty()) {
        return;
    }
    auto candidate = m_doc.shapes();
    QString markId;
    if (!stampOrCycleCongruenceMark(candidate, worldPos, markSpec, m_color, m_size,
                                    m_doc.viewport().zoom, &markId)) {
        return;
    }
    pushUndoSnapshot(currentSnapshot());
    m_doc.shapes() = std::move(candidate);
    clearSelection();
    if (!markId.isEmpty()) {
        if (auto* placed = findShapeById(markId)) {
            placed->layerId = activeLayerId();
            m_shapePulseAnimation->stop();
            m_shapePulseShape = *placed;
            m_shapePulseAlpha = 1.0;
            m_shapePulseAnimation->start();
            emit toastRequested(edgeMarkToast(parseEdgeMark(placed->label)));
        }
    }
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
}

void CanvasWidget::highlightSegmentAt(const QPointF& worldPos, const QColor& color, int style) {
    const QColor resolvedColor = color.isValid() ? color : m_color;
    const auto hl = createHighlightedSegment(m_doc.shapes(), worldPos, resolvedColor, m_size,
                                             m_doc.viewport().zoom, style);
    if (!hl) {
        return;
    }

    auto& shapes = m_doc.shapes();
    qsizetype existingIdx = -1;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        const auto& existing = shapes.at(i);
        if (isHighlightOverlay(existing) && sameHighlightGeometry(existing, *hl)) {
            existingIdx = i;
            break;
        }
    }

    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    if (existingIdx >= 0) {
        const auto& existing = shapes.at(existingIdx);
        if (existing.color == hl->color && existing.label == hl->label
            && existing.linePattern == hl->linePattern) {
            shapes.removeAt(existingIdx);
            emit toastRequested(QStringLiteral("Resaltado quitado"));
        } else {
            ShapeItem updated = *hl;
            updated.id = existing.id;
            updated.layerId = activeLayerId();
            shapes[existingIdx] = updated;
            m_shapePulseAnimation->stop();
            m_shapePulseShape = updated;
            m_shapePulseAlpha = 1.0;
            m_shapePulseAnimation->start();
            emit toastRequested(QStringLiteral("Tramo resaltado ✓"));
        }
    } else {
        ShapeItem added = *hl;
        added.layerId = activeLayerId();
        shapes.append(added);
        m_shapePulseAnimation->stop();
        m_shapePulseShape = added;
        m_shapePulseAlpha = 1.0;
        m_shapePulseAnimation->start();
        emit toastRequested(QStringLiteral("Tramo resaltado ✓"));
    }
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
}

void CanvasWidget::triggerHoldToShape() {
    if (!m_holdToShapeEnabled || m_mode != InteractionMode::Draw || !m_hasActiveStroke) {
        return;
    }
    const bool isHighlighter =
        (m_activeStroke.tool == ToolType::Highlighter && m_activeStroke.tipStyle != 2);
    if (!isHighlighter && m_activeStroke.tool != ToolType::Pen
        && m_activeStroke.tool != ToolType::Ballpoint) {
        return;
    }
    double total = 0.0;
    for (qsizetype i = 1; i < m_activeStroke.points.size(); ++i) {
        total += pointDistance({m_activeStroke.points[i - 1].x, m_activeStroke.points[i - 1].y},
                               {m_activeStroke.points[i].x, m_activeStroke.points[i].y});
    }
    const Viewport& vp = m_doc.viewport();

    if (isHighlighter) {
        if (total * vp.zoom < 16.0 || m_activeStroke.points.isEmpty()) {
            return;
        }
        m_holdSnappedToShape = true;
        m_liveInk.reset(m_liveInkLayer);
        m_lastLiveDirtyRect = {};
        m_activeStroke.points = {
            m_rawStartPoint,
            snappedPoint(m_rawStartPoint, m_activeStroke.points.back()),
        };
        m_holdTimer->stop();
        update();
        return;
    }

    if (total * vp.zoom < 14.0) {
        return;
    }

    if (m_gestureOptions.angleArc || m_gestureOptions.rightAngle) {
        if (auto autoAngle = trySnapAngleArcAtVertex(m_activeStroke, m_doc.shapes(), vp.zoom,
                                                     m_gestureOptions.angleArc,
                                                     m_gestureOptions.rightAngle)) {
            if (m_showAutoMeasurements && isAutoVertexAngle(*autoAngle)) {
                autoAngle->label.clear();
                autoAngle->bounds = computeShapeBounds(*autoAngle);
            }
            pushUndoSnapshot(currentSnapshot());
            autoAngle->layerId = activeLayerId();
            m_doc.shapes().append(*autoAngle);
            attachNewShape(m_doc.shapes());
            finishAutoGeometry(*autoAngle);
            return;
        }
    }

    if (total * vp.zoom < 30.0) {
        return;
    }

    const auto recognized = recognizeFreehandShape(m_activeStroke, m_autoShapeOptions);
    if (!recognized) {
        return;
    }
    if (m_smartCalcEnabled && recognized->kind == ShapeKind::Line && !m_doc.strokes().isEmpty()) {
        // Si el trazo actual completa un signo "=" con el trazo anterior, no lo
        // convertimos en recta geométrica para que la calculadora pueda evaluarlo.
        const QVector<Stroke> pair = {m_doc.strokes().last(), m_activeStroke};
        const double worldPerPx = 1.0 / std::max(0.05, vp.zoom);
        if (detectEqualsSign(pair, worldPerPx).found) {
            return;
        }
    }
    // Nunca convertir trazos cortos sobre una arista en una Curva accidental.
    if (recognized->kind == ShapeKind::Curve) {
        const QRectF sb = computeBounds(m_activeStroke.points, 0.0);
        const double dim = std::max(sb.width(), sb.height());
        if (dim * vp.zoom < 150.0
            && isPointNearGeometryEdge(sb.center(), m_doc.shapes(), vp.zoom, 30.0)) {
            return;
        }
    }

    m_liveInk.reset(m_liveInkLayer);
    m_lastLiveDirtyRect = {};
    m_activeShape = *recognized;
    m_activeShape.layerId = activeLayerId();
    m_hasActiveShape = true;
    m_hasActiveStroke = false;
    m_holdSnappedToShape = true;
    m_selectedShapeId = m_activeShape.id;
    if (drawsFromEndpoints(m_activeShape.kind) && m_activeShape.vertices.size() >= 2) {
        auto& points = m_activeShape.vertices;
        const QPointF oldStart = points.front();
        const QPointF oldEnd = points.back();
        const QPointF rawStart(m_rawStartPoint.x, m_rawStartPoint.y);
        const auto start =
            snapPointWithGuides(rawStart, std::nullopt, m_doc.shapes(), m_activeShape.id, vp.zoom,
                                false, m_smartGuideOptions);
        const auto end = snapPointWithGuides(m_holdLastWorld, start.point, m_doc.shapes(),
                                             m_activeShape.id, vp.zoom, false, m_smartGuideOptions);
        if (end.contact) {
            points.back() = end.point;
        }
        const auto reverse =
            snapPointWithGuides(rawStart, points.back(), m_doc.shapes(), m_activeShape.id, vp.zoom,
                                false, m_smartGuideOptions);
        if (reverse.contact) {
            points.front() = reverse.point;
        }
        if (m_activeShape.kind == ShapeKind::Curve && points.size() >= 3) {
            points[1] += (points.front() - oldStart + points.back() - oldEnd) * 0.5;
        }
        m_activeShape.bounds = computeShapeBounds(m_activeShape);
    }
    m_snapshotBeforeShapeEdit = currentSnapshot();
    m_shapeDragOriginalVertices = m_activeShape.vertices;
    m_shapeDragStartWorld = m_holdLastWorld;
    m_activeHandleIndex = hitTestHandle(m_activeShape, m_holdLastWorld, 1e12);
    if (m_activeShape.kind == ShapeKind::Circle) {
        m_activeHandleIndex = 1;
    }
    m_mode = InteractionMode::ShapeCreate;
    m_holdTimer->stop();
    m_shapePulseAnimation->stop();
    m_shapePulseShape = m_activeShape;
    m_shapePulseAlpha = 1.0;
    m_shapePulseAnimation->start();
    invalidateStaticCache();
    emit stateChanged();
}

} // namespace finily
