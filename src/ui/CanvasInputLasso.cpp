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
namespace {

QPointF unrotateLassoImagePoint(const ImageItem& img, const QPointF& world) {
    if (std::abs(img.rotationDeg) <= 1e-3)
        return world;
    const QPointF c = img.rect.center();
    const double rad = qDegreesToRadians(-img.rotationDeg);
    const QPointF d = world - c;
    return QPointF(c.x() + d.x() * std::cos(rad) - d.y() * std::sin(rad),
                   c.y() + d.x() * std::sin(rad) + d.y() * std::cos(rad));
}

int hitTestLassoImageHandle(const ImageItem& img, const QPointF& world, double zoom) {
    const QPointF local = unrotateLassoImagePoint(img, world);
    const int h = hitTestLassoHandle(img.rect, local, zoom);
    if (h >= 0 && h < 4)
        return h;
    if (!img.locked) {
        const double turnTol = (tabletUi() ? 18.0 : 12.0) / std::max(0.05, zoom);
        const QPointF rotPt(img.rect.center().x(), img.rect.top() - 28.0 / std::max(0.05, zoom));
        if (pointDistance(local, rotPt) <= turnTol)
            return 4;
    }
    return -1;
}

} // namespace

bool CanvasWidget::tryBeginLassoTool(const QPointF& world) {
    if (m_tool != ToolType::Lasso) {
        return false;
    }
    const double zoom = m_doc.viewport().zoom;
    const double handleTol = (tabletUi() ? 14.0 : 8.0) / zoom;
    const double turnTolPx = tabletUi() ? 18.0 : 12.0;
    const double textTol = (tabletUi() ? 12.0 : 8.0) / zoom;
    if (hasLassoSelection()) {
        const int handle = hitTestLassoHandle(m_lassoBounds, world, zoom);
        if (handle >= 0) {
            startSelectionTransform(handle, world);
            return true;
        }
        // Si ya hay una selección múltiple/lazo (p. ej. fórmula LaTeX + figura) y se
        // arrastra desde dentro de su marco, mover todo junto sin deshacer la selección.
        if (m_lassoBounds.contains(world)) {
            startSelectionTransform(-1, world);
            return true;
        }
    }
    if (m_lassoFilter.shapes && !m_selectedShapeId.isEmpty()) {
        if (const auto* selected = std::as_const(*this).findShapeById(m_selectedShapeId);
            selected && !selected->baseLayer && isLayerEditable(selected->layerId)) {
            const int vertex = hitTestHandle(*selected, world, handleTol);
            if (vertex >= 0) {
                m_shapeDragStartWorld = world;
                startShapeEdit(*selected, InteractionMode::ShapeDragHandle, vertex);
                return true;
            }
            const int side = hitTestResizeHandle(*selected, world, zoom);
            if (side >= 0) {
                m_shapeDragStartWorld = world;
                startShapeEdit(*selected, InteractionMode::ShapeScale, side);
                return true;
            }
            if (canTurnShape(*selected)
                && pointDistance(world, shapeTurnHandle(*selected, zoom, activeFiniteSheetRect())) * zoom <= turnTolPx) {
                m_shapeDragStartWorld = world;
                startShapeEdit(*selected, InteractionMode::ShapeTurn, -1);
                return true;
            }
            if (hitTestShape(*selected, world, handleTol) || containsShapeInterior(*selected, world)) {
                m_shapeDragStartWorld = world;
                startShapeEdit(*selected, InteractionMode::ShapeMove);
                return true;
            }
        }
    }
    if (m_lassoFilter.ink) {
        const auto& texts = m_doc.texts();
        for (qsizetype i = texts.size(); i-- > 0;) {
            const auto& t = texts.at(i);
            // La capa base y las capas ocultas/bloqueadas nunca son arrastradas por el lazo.
            if (t.baseLayer || !isLayerEditable(t.layerId))
                continue;
            if (t.id == m_selectedTextId && !t.locked && hitTestTextHandle(t, world) >= 0)
                return false;
            if (hitTextBody(t, world, textTol))
                return false;
        }
    }
    if (m_lassoFilter.images) {
        for (const auto& image : m_doc.images()) {
            if (image.id == m_selectedImageId && !image.isPdfPage && isLayerEditable(image.layerId)) {
                const int handle = hitTestLassoImageHandle(image, world, zoom);
                if (handle >= 0 || image.rect.contains(unrotateLassoImagePoint(image, world))) {
                    m_imageDragStartWorld = world;
                    startImageEdit(image, handle);
                    return true;
                }
            }
        }
    }
    clearSelection();
    m_mode = InteractionMode::LassoDraw;
    m_lassoRectOrigin = world;
    m_lassoPolygon.append(world);
    m_lastLassoDirtyRect = {};
    update();
    return true;
}

void CanvasWidget::moveLassoDraw(const QPointF& world) {
    if (m_tool == ToolType::Select || m_touchSelectionActive || m_lassoRectMode) {
        const QRectF r = QRectF(m_lassoRectOrigin, world).normalized();
        m_lassoPolygon = QPolygonF{r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    } else if (m_lassoPolygon.isEmpty()
               || pointDistance(world, m_lassoPolygon.back()) * m_doc.viewport().zoom > 1.0) {
        m_lassoPolygon.append(world);
    }
    const Viewport& vp = m_doc.viewport();
    const QRectF wb = m_lassoPolygon.boundingRect();
    const QPointF offset(vp.x, vp.y);
    const QRect next = wb.isNull()
        ? QRect()
        : QRectF(wb.topLeft() * vp.zoom + offset, wb.bottomRight() * vp.zoom + offset)
              .toAlignedRect()
              .adjusted(-14, -14, 14, 14)
              .intersected(rect());
    const QRect dirty = m_lastLassoDirtyRect.isEmpty() ? next : m_lastLassoDirtyRect.united(next);
    m_lastLassoDirtyRect = next;
    if (dirty.isEmpty())
        update();
    else
        requestInkUpdate(dirty);
}

void CanvasWidget::moveLassoTransform(const QPointF& world, bool committing) {
    if (!committing && m_lassoTransformClock.isValid() && m_lassoTransformClock.elapsed() < 14
        && (m_selectedStrokeIds.size() > 6 || !m_selectedTextIds.isEmpty()))
        return;
    m_lassoTransformClock.restart();
    auto& strokes = m_doc.strokes();
    auto& shapes = m_doc.shapes();
    auto& texts = m_doc.texts();
    auto& images = m_doc.images();
    strokes = m_snapshotBeforeLassoTransform.strokes;
    shapes = m_snapshotBeforeLassoTransform.shapes;

    if (m_mode == InteractionMode::LassoRotate) {
        const double angle = std::atan2(world.y() - m_lassoTransformCenter.y(),
                                        world.x() - m_lassoTransformCenter.x())
            - m_lassoStartAngle;
        rotateSelection(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds,
                        m_lassoTransformCenter, angle);
        if (!m_selectedTextIds.isEmpty() || !m_selectedImageIds.isEmpty()) {
            texts = m_snapshotBeforeLassoTransform.texts;
            images = m_snapshotBeforeLassoTransform.images;
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            auto rotatePt = [&](const QPointF& pt) {
                const QPointF d = pt - m_lassoTransformCenter;
                return m_lassoTransformCenter + QPointF(d.x() * c - d.y() * s, d.x() * s + d.y() * c);
            };
            const double angleDeg = qRadiansToDegrees(angle);
            auto normDeg = [](double d) {
                while (d > 180.0) d -= 360.0;
                while (d < -180.0) d += 360.0;
                return d;
            };
            for (qsizetype ti = 0; ti < texts.size(); ++ti) {
                auto& text = texts[ti];
                if (!text.locked && m_selectedTextIds.contains(text.id)) {
                    const QPointF oldCenter = text.bounds.center();
                    const QPointF delta = rotatePt(oldCenter) - oldCenter;
                    text.pos += delta;
                    text.rotationDeg = normDeg(m_snapshotBeforeLassoTransform.texts.at(ti).rotationDeg + angleDeg);
                    text.bounds = computeTextWorldBounds(text);
                }
            }
            for (qsizetype ii = 0; ii < images.size(); ++ii) {
                auto& image = images[ii];
                if (!image.locked && m_selectedImageIds.contains(image.id)) {
                    const QPointF oldCenter = image.rect.center();
                    image.rect.translate(rotatePt(oldCenter) - oldCenter);
                    image.rotationDeg = normDeg(m_snapshotBeforeLassoTransform.images.at(ii).rotationDeg + angleDeg);
                }
            }
        }
    } else if (m_lassoHandleIndex >= 0 && m_lassoHandleIndex < 4) {
        QRectF bounds = computeSelectionBounds(m_snapshotBeforeLassoTransform.strokes,
                                               m_snapshotBeforeLassoTransform.shapes,
                                               m_selectedStrokeIds,
                                               m_selectedShapeIds);
        auto addRect = [&](const QRectF& r) {
            bounds = bounds.isNull() ? r : bounds.united(r);
        };
        for (const auto& text : m_snapshotBeforeLassoTransform.texts) {
            if (m_selectedTextIds.contains(text.id)) {
                addRect(text.bounds);
            }
        }
        for (const auto& image : m_snapshotBeforeLassoTransform.images) {
            if (m_selectedImageIds.contains(image.id)) {
                addRect(image.rect);
            }
        }
        const QVector<QPointF> corners{
            bounds.topLeft(),
            bounds.topRight(),
            bounds.bottomRight(),
            bounds.bottomLeft(),
        };
        const QPointF diagonal = corners.at(m_lassoHandleIndex) - m_lassoTransformCenter;
        const QPointF target = diagonal + world - m_lassoDragStartWorld;
        const double denominator = diagonal.x() * diagonal.x() + diagonal.y() * diagonal.y();
        const double scale = std::clamp(
            denominator > 1e-10
                ? (diagonal.x() * target.x() + diagonal.y() * target.y()) / denominator
                : 1.0,
            0.15,
            12.0);
        scaleSelection(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds,
                       m_lassoTransformCenter, scale, scale);
        if (!m_selectedTextIds.isEmpty() || !m_selectedImageIds.isEmpty()) {
            texts = m_snapshotBeforeLassoTransform.texts;
            images = m_snapshotBeforeLassoTransform.images;
            for (auto& text : texts) {
                if (!text.locked && m_selectedTextIds.contains(text.id)) {
                    const QPointF oldCenter = text.bounds.center();
                    const QPointF newCenter =
                        m_lassoTransformCenter + (oldCenter - m_lassoTransformCenter) * scale;
                    const double origFontSize = text.fontSize;
                    const double rawFs = std::clamp(text.fontSize * scale, 6.0, 240.0);
                    text.fontSize = committing ? rawFs : std::clamp(std::round(rawFs * 2.0) * 0.5, 6.0, 240.0);
                    const double appliedScale = origFontSize > 1e-6 ? text.fontSize / origFontSize : scale;
                    if (text.wrapWidth > 0.0)
                        text.wrapWidth = std::clamp(text.wrapWidth * appliedScale, 40.0, 20000.0);
                    text.pos = m_lassoTransformCenter + (text.pos - m_lassoTransformCenter) * appliedScale;
                    text.bounds = textBounds(text);
                    const QPointF drift = newCenter - text.bounds.center();
                    text.pos += drift;
                    text.bounds.translate(drift);
                }
            }
            for (auto& image : images) {
                if (!image.locked && m_selectedImageIds.contains(image.id)) {
                    const QPointF tl =
                        m_lassoTransformCenter + (image.rect.topLeft() - m_lassoTransformCenter) * scale;
                    const QPointF br =
                        m_lassoTransformCenter + (image.rect.bottomRight() - m_lassoTransformCenter) * scale;
                    image.rect = QRectF(tl, br).normalized();
                }
            }
        }
    }

    if (!m_selectedShapeIds.isEmpty()) {
        updateLinkedPreview(m_snapshotBeforeLassoTransform.shapes, m_selectedShapeIds);
    }
    m_lassoBounds = lassoSelectionBounds();
    update();
}

} // namespace finily
