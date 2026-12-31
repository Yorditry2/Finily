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

void CanvasWidget::moveErase(const QPointF& world, Qt::KeyboardModifiers mods) {
    Q_UNUSED(mods);
    if (m_eraserMode == EraserMode::Area) {
        if (m_lassoPolygon.isEmpty() || pointDistance(world, m_lassoPolygon.last()) * m_doc.viewport().zoom >= 1)
            m_lassoPolygon.append(world);
        updateEraserCursor(world, true);
        update();
        return;
    }
    const QPointF previous = m_eraserWorldPos;
    const int steps = std::min(
        24,
        std::max(1, int(std::ceil(pointDistance(world, previous) / std::max(1.0, m_eraserSize * 0.35)))));
    for (int i = 1; i <= steps; ++i) {
        applyEraseAt(previous + (world - previous) * (double(i) / steps), false);
    }
    trimHighlights(previous, world);
    updateEraserCursor(world, true);
}

void CanvasWidget::eraseMedia(const QPointF& world, bool area) {
    const double radius = m_eraserSize * 0.5;
    auto hit = [&](const QRectF& rect, double angle) {
        if (area)
            return m_lassoPolygon.containsPoint(rect.center(), Qt::OddEvenFill);
        const auto local = QTransform().rotate(-angle).map(world - rect.center()) + rect.center();
        const QPointF nearest(std::clamp(local.x(), rect.left(), rect.right()),
                              std::clamp(local.y(), rect.top(), rect.bottom()));
        return pointDistance(local, nearest) <= radius;
    };
    bool changed = false;
    if (m_eraserTargets.images) {
        QSet<QString> removedImageIds;
        const bool removedImages = m_doc.images().removeIf([&](const ImageItem& i) {
            const bool drop = !i.locked && !i.baseLayer && !i.isPdfPage && isLayerEditable(i.layerId) && hit(i.rect, i.rotationDeg);
            if (drop)
                removedImageIds.insert(i.id);
            return drop;
        }) > 0;
        if (removedImages) {
            const bool hadLasso = hasLassoSelection();
            m_selectedImageIds.subtract(removedImageIds);
            if (removedImageIds.contains(m_selectedImageId))
                m_selectedImageId.clear();
            if (hadLasso)
                m_lassoBounds = hasLassoSelection() ? lassoSelectionBounds() : QRectF();
            changed = true;
        }
    }
    if (m_eraserTargets.ink) {
        if (area) {
            changed |= m_doc.texts().removeIf([&](const TextItem& t) {
                return !t.locked && !t.baseLayer && isLayerEditable(t.layerId)
                    && hit(t.bounds.isEmpty() ? computeTextWorldBounds(t) : t.bounds, 0);
            }) > 0;
        } else {
            const auto& texts = m_doc.texts();
            bool textsChanged = false;
            QVector<TextItem> nextTexts;
            QSet<QString> removedTextIds;
            auto ensureNextTexts = [&](qsizetype upToIndex) {
                if (textsChanged)
                    return;
                textsChanged = true;
                nextTexts.reserve(texts.size());
                for (qsizetype j = 0; j < upToIndex; ++j)
                    nextTexts.append(texts.at(j));
            };
            for (qsizetype i = 0; i < texts.size(); ++i) {
                const TextItem& t = texts.at(i);
                if (t.locked || t.baseLayer || !isLayerEditable(t.layerId)) {
                    if (textsChanged)
                        nextTexts.append(t);
                    continue;
                }
                const QRectF b = t.bounds.isEmpty() ? computeTextWorldBounds(t) : t.bounds;
                if (!b.adjusted(-radius, -radius, radius, radius).contains(world)) {
                    if (textsChanged)
                        nextTexts.append(t);
                    continue;
                }
                if (t.isLatex) {
                    if (hitTestTextItem(t, world, radius)) {
                        ensureNextTexts(i);
                        removedTextIds.insert(t.id);
                    } else if (textsChanged) {
                        nextTexts.append(t);
                    }
                } else if (const auto split = eraseTextWordsAt(t, world, radius)) {
                    ensureNextTexts(i);
                    removedTextIds.insert(t.id);
                    nextTexts += *split;
                } else if (textsChanged) {
                    nextTexts.append(t);
                }
            }
            if (textsChanged) {
                m_doc.texts() = std::move(nextTexts);
                m_selectedTextIds.subtract(removedTextIds);
                if (removedTextIds.contains(m_selectedTextId))
                    m_selectedTextId.clear();
                changed = true;
            }
        }
    }
    if (changed) {
        m_erasedAnything = true;
        invalidateStaticCache();
    }
}

void CanvasWidget::eraseArea() {
    if (m_lassoPolygon.size() < 3)
        return;
    // Cerrar el contorno evita que el lazo interprete cuatro puntos libres como un rectángulo.
    if (!m_lassoPolygon.isClosed())
        m_lassoPolygon.append(m_lassoPolygon.first());
    QSet<QString> strokes, shapes;
    // Recoge trazos de ambos tipos; el borrado decide después cuál se quita.
    const bool anyStroke = m_eraserTargets.ink || m_eraserTargets.highlighter;
    selectByLasso(m_lassoPolygon, m_doc.strokes(), m_doc.shapes(), strokes, shapes,
                  LassoTargetFilter{.ink = anyStroke, .highlighter = anyStroke,
                                    .shapes = m_eraserTargets.shapes, .images = false});
    eraseMedia({}, true);
    QSet<QString> removedStrokeIds;
    m_erasedAnything |= m_doc.strokes().removeIf([&](const Stroke& s) {
        if (isLayerEditable(s.layerId) && strokes.contains(s.id) && (s.tool == ToolType::Highlighter
                ? m_eraserTargets.highlighter : m_eraserTargets.ink)) {
            removedStrokeIds.insert(s.id);
            return true;
        }
        return false;
    }) > 0;
    if (removeCalcResultsForStrokes(removedStrokeIds))
        m_erasedAnything = true;
    QVector<ShapeItem> removedShapes;
    for (const ShapeItem& s : std::as_const(m_doc.shapes())) {
        if (!s.locked && !s.baseLayer && isLayerEditable(s.layerId) && shapes.contains(s.id))
            removedShapes.append(s);
    }
    if (!removedShapes.isEmpty()) {
        m_doc.shapes().removeIf([&](const ShapeItem& s) {
            return !s.locked && !s.baseLayer && isLayerEditable(s.layerId) && shapes.contains(s.id);
        });
        removeOrphanAngles(m_doc.shapes(), removedShapes, m_doc.viewport().zoom);
        updateShapeLinks(m_doc.shapes(), m_snapshotBeforeErase.shapes, {});
        m_erasedAnything = true;
    }
    if (m_erasedAnything) {
        clearSelection();
        invalidateStaticCache();
    }
}

bool CanvasWidget::removeCalcResultsForStrokes(const QSet<QString>& removedStrokeIds,
                                               QRectF* erasedArea) {
    if (removedStrokeIds.isEmpty())
        return false;
    QSet<QString> removedTextIds;
    for (const TextItem& t : m_doc.texts()) {
        if (!t.isCalcResult || t.locked || t.baseLayer)
            continue;
        bool hit = false;
        for (const QString& sid : t.calcSourceStrokeIds) {
            if (removedStrokeIds.contains(sid)) {
                hit = true;
                break;
            }
        }
        if (hit) {
            removedTextIds.insert(t.id);
            if (erasedArea) {
                const QRectF b = t.bounds.isEmpty() ? textBounds(t) : t.bounds;
                *erasedArea |= b.adjusted(-16.0, -16.0, 16.0, 16.0);
            }
        }
    }
    if (removedTextIds.isEmpty())
        return false;
    m_doc.texts().removeIf([&](const TextItem& t) {
        return removedTextIds.contains(t.id);
    });
    m_selectedTextIds.subtract(removedTextIds);
    if (removedTextIds.contains(m_selectedTextId))
        m_selectedTextId.clear();
    return true;
}

// Un ángulo está pegado a sus rectas: el borrador las tocaba a la vez y se llevaba la figura entera.
// Si el gesto empieza en un ángulo, borra ángulos hasta alejarse de él.
bool CanvasWidget::eraseAngleAt(const QPointF& worldPos, bool starting) {
    if (!m_eraserTargets.shapes)
        return false;
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    if (!starting && !m_eraseAngleFrom)
        return false;
    if (m_eraseAngleFrom && pointDistance(worldPos, *m_eraseAngleFrom) > m_eraserSize / 2.0 + 30.0 / zoom) {
        m_eraseAngleFrom.reset();
        return false;
    }
    // Al empezar vale el borde del borrador; luego solo su centro, para no llevarse el ángulo de al lado.
    double nearest = starting ? m_eraserSize / 2.0 : 0.0;
    qsizetype hit = -1;
    auto& shapes = m_doc.shapes();
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        const ShapeItem& s = std::as_const(shapes)[i];
        if (s.locked || s.baseLayer || !isLayerEditable(s.layerId))
            continue;
        if (const double d = autoAngleDistance(s, worldPos); d <= nearest) {
            nearest = d;
            hit = i;
        }
    }
    if (hit >= 0) {
        const QVector<ShapeItem> before = shapes;
        if (m_selectedShapeId == before[hit].id || m_selectedShapeIds.contains(before[hit].id))
            clearSelection();
        shapes.removeAt(hit);
        updateShapeLinks(shapes, before, {});
        m_eraseAngleFrom = worldPos;
        m_erasedAnything = true;
        invalidateStaticCache();
    }
    return m_eraseAngleFrom.has_value();
}

// En modo parcial el resaltado se recorta con la franja completa que barre el borrador: el borde queda
// liso, sin los festones de borrar círculo a círculo.
void CanvasWidget::trimHighlights(const QPointF& from, const QPointF& to) {
    if (m_eraserMode != EraserMode::Partial || !m_eraserTargets.highlighter || m_eraseAngleFrom)
        return;
    const double radius = m_eraserSize / 2.0;
    QVector<Stroke> next;
    QSet<QString> removed;
    double maxStrokeSize = 0.0;
    const auto& strokes = std::as_const(m_doc).strokes();
    for (qsizetype i = 0; i < strokes.size(); ++i) {
        const Stroke& stroke = strokes[i];
        const auto pieces = isLayerEditable(stroke.layerId) ? trimHighlight(stroke, from, to, radius) : std::nullopt;
        if (pieces) {
            if (removed.isEmpty())
                next = strokes.mid(0, i);
            removed.insert(stroke.id);
            maxStrokeSize = std::max(maxStrokeSize, stroke.size);
            next += *pieces;
        } else if (!removed.isEmpty()) {
            next.append(stroke);
        }
    }
    if (removed.isEmpty())
        return;
    if (m_selectedStrokeIds.intersects(removed))
        clearSelection();
    m_doc.strokes() = std::move(next);
    m_erasedAnything = true;
    const double margin = radius + std::max(radius, maxStrokeSize) + 2.0 / std::max(0.05, m_doc.viewport().zoom);
    invalidateStaticRegion(QRectF(from, to).normalized().adjusted(-margin, -margin, margin, margin));
}

void CanvasWidget::applyEraseAt(const QPointF& worldPos, bool trimToIntersections) {
    const double radius = m_eraserSize / 2.0;
    if (eraseAngleAt(worldPos, false))
        return;

    eraseMedia(worldPos, false);
    bool anyStrokeNear = false;
    if (m_eraserTargets.ink || m_eraserTargets.highlighter) {
        for (const auto& stroke : m_doc.strokes()) {
            const bool isHighlight = (stroke.tool == ToolType::Highlighter);
            if (!isLayerEditable(stroke.layerId)
                || !(isHighlight ? m_eraserTargets.highlighter : m_eraserTargets.ink))
                continue;
            const double pad = radius + stroke.size + 4.0;
            if (stroke.bounds.adjusted(-pad, -pad, pad, pad).contains(worldPos)) {
                anyStrokeNear = true;
                break;
            }
        }
    }
    bool anyShapeNear = false;
    if (m_eraserTargets.shapes) {
        for (const auto& shape : m_doc.shapes()) {
            if (shape.locked || shape.baseLayer || !isLayerEditable(shape.layerId))
                continue;
            const double pad = radius + shape.size + 6.0;
            if (shape.bounds.adjusted(-pad, -pad, pad, pad).contains(worldPos)) {
                anyShapeNear = true;
                break;
            }
        }
    }
    if (!anyStrokeNear && !anyShapeNear)
        return;

    QVector<Stroke> nextStrokes;
    QSet<QString> removedStrokeIds;
    bool changed = false;
    bool strokesChanged = false;
    QRectF erasedArea;
    const auto addErased = [&](const Stroke& stroke) {
        const double margin = std::max(16.0, stroke.size * 5.0); // el mismo de paintStaticCacheRegion
        erasedArea |= stroke.bounds.adjusted(-margin, -margin, margin, margin);
    };

    if (anyStrokeNear) {
        const auto& strokes = m_doc.strokes();
        auto ensureNextStrokes = [&](qsizetype upToIndex) {
            if (strokesChanged)
                return;
            strokesChanged = true;
            changed = true;
            nextStrokes.reserve(strokes.size());
            for (qsizetype j = 0; j < upToIndex; ++j)
                nextStrokes.append(strokes.at(j));
        };
        for (qsizetype i = 0; i < strokes.size(); ++i) {
            const auto& stroke = strokes.at(i);
            const bool isHighlight = (stroke.tool == ToolType::Highlighter);
            const bool canEraseStroke = isLayerEditable(stroke.layerId)
                && !(m_eraserMode == EraserMode::Partial && canTrimHighlight(stroke)) // lo hace trimHighlights
                && (isHighlight ? m_eraserTargets.highlighter : m_eraserTargets.ink);
            if (!canEraseStroke) {
                if (strokesChanged)
                    nextStrokes.append(stroke);
                continue;
            }
            if (m_eraserMode == EraserMode::Stroke) {
                if (hitTestStroke(stroke, worldPos, radius)) {
                    ensureNextStrokes(i);
                    addErased(stroke);
                    removedStrokeIds.insert(stroke.id);
                } else if (strokesChanged) {
                    nextStrokes.append(stroke);
                }
            } else {
                if (const auto split = eraseStrokePartially(stroke, worldPos, radius)) {
                    ensureNextStrokes(i);
                    addErased(stroke);
                    removedStrokeIds.insert(stroke.id);
                    nextStrokes += *split;
                } else if (strokesChanged) {
                    nextStrokes.append(stroke);
                }
            }
        }
    }

    auto pruneSelections = [&](const QSet<QString>& goneStrokes,
                               const QSet<QString>& goneShapes) {
        const bool hadLasso = hasLassoSelection();
        m_selectedStrokeIds.subtract(goneStrokes);
        m_selectedShapeIds.subtract(goneShapes);
        if (goneShapes.contains(m_selectedShapeId)) {
            m_selectedShapeId.clear();
        }
        if (hadLasso) {
            m_lassoBounds = hasLassoSelection() ? lassoSelectionBounds() : QRectF();
        }
    };

    QVector<ShapeItem> shapes;
    QSet<QString> removedShapeIds;
    bool shapesChanged = false;
    auto eraseShapes = [&](bool shading) {
        if (!m_eraserTargets.shapes || !anyShapeNear) {
            return;
        }
        if (shapes.isEmpty())
            shapes = m_doc.shapes();
        if (!shading && (m_eraserMode == EraserMode::Partial || trimToIntersections)) {
            QVector<ShapeItem> nextShapes;
            nextShapes.reserve(shapes.size());
            for (const auto& shape : shapes) {
                // La capa base y las capas ocultas/bloqueadas jamás se borran al dictar.
                if (shape.locked || shape.baseLayer || !isLayerEditable(shape.layerId)
                    || shape.kind == ShapeKind::ShadedRegion) {
                    nextShapes.append(shape);
                    continue;
                }
                const bool partialSupported = shape.kind == ShapeKind::Line
                    || shape.kind == ShapeKind::Polyline || shape.kind == ShapeKind::Triangle
                    || shape.kind == ShapeKind::Rectangle || shape.kind == ShapeKind::Circle
                    || shape.kind == ShapeKind::Ellipse || shape.kind == ShapeKind::Curve
                    || shape.kind == ShapeKind::Arc;
                if (partialSupported) {
                    if (const auto split =
                            eraseShapePartially(shape, shapes, worldPos, radius, trimToIntersections)) {
                        changed = true;
                        shapesChanged = true;
                        removedShapeIds.insert(shape.id);
                        nextShapes += *split;
                    } else {
                        nextShapes.append(shape);
                    }
                } else if (hitTestShape(shape, worldPos, radius)) {
                    changed = true;
                    shapesChanged = true;
                    removedShapeIds.insert(shape.id);
                } else {
                    nextShapes.append(shape);
                }
            }
            shapes = std::move(nextShapes);
            return;
        }
        QVector<ShapeItem> keptShapes;
        keptShapes.reserve(shapes.size());
        for (const auto& shape : shapes) {
            if (!shape.locked && !shape.baseLayer && isLayerEditable(shape.layerId)
                && (shape.kind == ShapeKind::ShadedRegion) == shading
                && hitTestShape(shape, worldPos, radius)) {
                changed = true;
                shapesChanged = true;
                removedShapeIds.insert(shape.id);
            } else {
                keptShapes.append(shape);
            }
        }
        shapes = std::move(keptShapes);
    };

    eraseShapes(false);

    if (!changed) {
        eraseShapes(true);
    }

    const bool hadSelection = hasSelection();
    if (changed) {
        if (!removedShapeIds.isEmpty()) {
            QVector<ShapeItem> removed;
            for (const ShapeItem& s : std::as_const(m_doc.shapes()))
                if (removedShapeIds.contains(s.id))
                    removed.append(s);
            removeOrphanAngles(shapes, removed, m_doc.viewport().zoom);
        }
        if (shapesChanged && (shapes.size() != m_doc.shapes().size() || !removedShapeIds.isEmpty())) {
            updateShapeLinks(shapes, m_doc.shapes(), {});
        }
        if (strokesChanged)
            m_doc.strokes() = std::move(nextStrokes);
        const bool calcResultsRemoved = removeCalcResultsForStrokes(removedStrokeIds, &erasedArea);
        if (shapesChanged)
            m_doc.shapes() = std::move(shapes);
        pruneSelections(removedStrokeIds, removedShapeIds);
        m_erasedAnything = true;
        // Las figuras arrastran enlaces, ángulos y sombreados de otras zonas: ahí se redibuja todo.
        if (hadSelection || shapesChanged || calcResultsRemoved || !removedShapeIds.isEmpty())
            invalidateStaticCache();
        else
            invalidateStaticRegion(erasedArea);
    }
}

} // namespace finily
