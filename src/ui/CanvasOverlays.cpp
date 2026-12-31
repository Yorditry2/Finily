#include "ui/CanvasWidget.h"
#include "ui/CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/PageBackdrop.h"
#include "engine/PdfEngine.h"
#include "engine/TextEngine.h"

#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>

#include <algorithm>
#include <cmath>
#include <utility>

namespace finily {

double CanvasWidget::laserScale() const {
    constexpr double kBase = 4.0;
    return m_laserBank.widths[size_t(std::clamp(m_laserBank.activeSlot, 0, 2))] / kBase;
}

// Se ve entero todo el tiempo elegido y se va al final.
double CanvasWidget::laserFade(const LaserLine& line, qint64 now) const {
    if (!line.releasedMs)
        return 1.0;
    const double lasts = m_laserMode == LaserMode::Dot ? 180.0 : m_laserDurationMs, leaving = std::min(400.0, lasts);
    return std::clamp((lasts - double(now - line.releasedMs)) / leaving, 0.0, 1.0);
}

void CanvasWidget::tickLaser() {
    const qint64 now = nowMs();
    bool moving = m_mode == InteractionMode::LaserTrail;
    for (qsizetype i = 0; i < m_laserLines.size(); ++i) {
        LaserLine& line = m_laserLines[i];
        // Si algo cortó el gesto sin soltarlo, también se apaga.
        if (!line.releasedMs && !(m_mode == InteractionMode::LaserTrail && i == m_laserLines.size() - 1))
            line.releasedMs = now;
        moving = moving || laserFade(line, now) < 1.0;
    }
    m_laserLines.removeIf([&](const LaserLine& line) { return laserFade(line, now) <= 0.0; });
    if (m_laserLines.isEmpty())
        m_laserTimer->stop();
    if (moving)
        updateLaserDirtyRect();
}

void CanvasWidget::drawLaser(QPainter& p, double zoom) const {
    const qint64 now = nowMs();
    const double unit = laserScale() / zoom;
    const auto ink = [this](double alpha) {
        QColor c = m_laserColor;
        c.setAlphaF(float(alpha));
        return c;
    };
    const auto core = [this](double alpha) { // casi blanco, con un punto del color
        const auto mix = [](double v) { return float(0.85 + 0.15 * v); };
        return QColor::fromRgbF(mix(m_laserColor.redF()), mix(m_laserColor.greenF()), mix(m_laserColor.blueF()), float(alpha));
    };
    for (const LaserLine& line : m_laserLines) {
        const double fade = laserFade(line, now);
        const QVector<QPointF>& pts = line.points;
        if (fade <= 0.02 || pts.isEmpty())
            continue;
        if (pts.size() > 1) {
            QPainterPath path(pts.first());
            for (qsizetype i = 1; i + 1 < pts.size(); ++i)
                path.quadTo(pts[i], (pts[i] + pts[i + 1]) * 0.5);
            path.lineTo(pts.last());
            for (const auto& [color, width] : {std::pair{ink(fade * 0.22), 14.0}, std::pair{ink(fade * 0.65), 6.2},
                                               std::pair{core(fade * 0.98), 2.2}})
                p.strokePath(path, QPen(color, width * unit, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (line.releasedMs) // la punta brilla solo mientras se señala
                continue;
        }
        p.setPen(Qt::NoPen);
        for (const auto& [color, radius] : {std::pair{ink(fade * 0.10), 12.8}, std::pair{ink(fade * 0.24), 9.4},
                                            std::pair{ink(fade * 0.55), 6.0}, std::pair{core(fade), 2.6}}) {
            p.setBrush(color);
            p.drawEllipse(pts.last(), radius * unit, radius * unit);
        }
    }
}

QRect CanvasWidget::laserTrailScreenRect() const {
    QRectF box;
    for (const LaserLine& line : m_laserLines)
        for (const QPointF& at : line.points)
            box = box.isNull() ? QRectF(at, QSizeF(1e-6, 1e-6))
                               : QRectF(QPointF(std::min(box.left(), at.x()), std::min(box.top(), at.y())),
                                        QPointF(std::max(box.right(), at.x()), std::max(box.bottom(), at.y())));
    if (box.isNull())
        return {};
    const Viewport& vp = m_doc.viewport();
    const double margin = 14.0 * laserScale() + 4.0;
    return QRectF(box.topLeft() * vp.zoom + QPointF(vp.x, vp.y), box.size() * vp.zoom)
        .adjusted(-margin, -margin, margin, margin)
        .toAlignedRect()
        .intersected(rect());
}

void CanvasWidget::updateLaserDirtyRect() {
    const QRect next = laserTrailScreenRect();
    const QRect dirty = m_lastLaserRect.isEmpty()
        ? next
        : (next.isEmpty() ? m_lastLaserRect : m_lastLaserRect.united(next));
    m_lastLaserRect = next;
    if (!dirty.isEmpty())
        update(dirty);
}

void CanvasWidget::clearEraserCursor() {
    if (!m_showEraserCursor)
        return;
    m_showEraserCursor = false;
    if (!m_eraserCursorRect.isEmpty())
        update(m_eraserCursorRect);
    m_eraserCursorRect = {};
}

void CanvasWidget::updateEraserCursor(const QPointF& world, bool visible) {
    if (!visible) {
        clearEraserCursor();
        return;
    }
    const Viewport& vp = m_doc.viewport();
    const QPointF center = world * vp.zoom + QPointF(vp.x, vp.y);
    const double radius = m_eraserSize * vp.zoom / 2.0 + 4.0;
    const QRect dirty = QRectF(center - QPointF(radius, radius), QSizeF(radius * 2.0, radius * 2.0))
                            .toAlignedRect();
    if (m_showEraserCursor && dirty == m_eraserCursorRect
        && pointDistance(world, m_eraserWorldPos) * vp.zoom < 0.5)
        return;
    if (m_showEraserCursor && !m_eraserCursorRect.isEmpty())
        update(m_eraserCursorRect);
    m_eraserWorldPos = world;
    m_showEraserCursor = true;
    m_eraserCursorRect = dirty;
    update(dirty);
}

void CanvasWidget::clearPenCursor() {
    if (!m_showPenCursor)
        return;
    m_showPenCursor = false;
    if (!m_penCursorRect.isEmpty())
        update(m_penCursorRect);
    m_penCursorRect = {};
}

void CanvasWidget::updatePenCursor(const QPointF& world, bool visible) {
    if (!tabletUi() || (!m_tabletPointerVisible && !m_presentationMode)) {
        // En escritorio (o tableta con puntero personalizado desactivado) no repintar en cada hover.
        m_hoverWorldPos = world;
        clearPenCursor();
        Q_UNUSED(visible);
        return;
    }
    if (!visible) {
        clearPenCursor();
        return;
    }
    const Viewport& vp = m_doc.viewport();
    const QPointF tip = world * vp.zoom + QPointF(vp.x, vp.y);
    static constexpr double kScale[3] = {0.75, 1.0, 1.5};
    const double sc = kScale[std::clamp(m_cursorSize, 0, 2)];
    const int pad = int(std::ceil(std::max(36.0 * sc, 16.0 * laserScale()))) + 6;
    const QRect dirty = QRectF(tip.x() - pad, tip.y() - pad, pad * 2.0, pad * 2.0)
        .toAlignedRect()
        .intersected(rect());
    if (m_showPenCursor && dirty == m_penCursorRect && pointDistance(world, m_hoverWorldPos) * vp.zoom < 0.75)
        return;
    const QRect prev = m_showPenCursor ? m_penCursorRect : QRect();
    m_hoverWorldPos = world;
    m_showPenCursor = true;
    m_penCursorRect = dirty;
    if (m_streamMode) {
        const QRect combined = prev.isEmpty() ? dirty : prev.united(dirty);
        if (!combined.isEmpty())
            requestInkUpdate(combined);
    } else {
        if (!prev.isEmpty())
            update(prev);
        if (!dirty.isEmpty())
            update(dirty);
    }
}

QRect CanvasWidget::shapeScreenDirtyRect(const ShapeItem& shape) const {
    const Viewport& vp = m_doc.viewport();
    if (vp.zoom <= 0.0)
        return {};
    const QRectF wb = shape.bounds.isNull() ? computeShapeBounds(shape) : shape.bounds;
    if (wb.isNull())
        return {};
    const int pad = int(std::ceil(shape.size * vp.zoom)) + 48;
    const QPointF offset(vp.x, vp.y);
    return QRectF(wb.topLeft() * vp.zoom + offset, wb.bottomRight() * vp.zoom + offset)
        .toAlignedRect()
        .adjusted(-pad, -pad, pad, pad)
        .intersected(rect());
}

QRect CanvasWidget::shapePulseRect() const {
    const Viewport& vp = m_doc.viewport();
    const auto bounds = computeShapeBounds(m_shapePulseShape);
    const QPointF offset(vp.x, vp.y);
    return QRectF(bounds.topLeft() * vp.zoom + offset, bounds.bottomRight() * vp.zoom + offset)
        .adjusted(-28, -28, 28, 28)
        .toAlignedRect();
}

void CanvasWidget::renderWorldRegion(QPainter& p, const QRectF& worldRect, const QRectF& targetRect,
                                     bool includeActive,
                                     const std::function<bool(QPainter&, const ImageItem&)>& pdfPainter,
                                     const std::function<bool(int step)>& hidden) const {
    if (worldRect.isEmpty() || targetRect.isEmpty() || worldRect.width() <= 1e-3 || worldRect.height() <= 1e-3)
        return;
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const auto& images = m_doc.images();
    const bool hasPdfPage = hasPdfBackground(images);
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    const bool finiteSheet = hasPdfPage || !sheet.isEmpty();
    const QColor deskColor = (m_uiDarkMode || theme.isDark) ? QColor("#0b0b0d") : QColor("#f2f2f6");
    const double sx = targetRect.width() / worldRect.width();
    const double sy = targetRect.height() / worldRect.height();
    const double zoom = std::min(sx, sy);

    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.fillRect(targetRect, finiteSheet ? deskColor : theme.background);
    p.translate(targetRect.left(), targetRect.top());
    p.scale(sx, sy);
    p.translate(-worldRect.left(), -worldRect.top());

    const auto& backdrop = m_doc.currentPage().backdrop;
    const bool hasBackdrop = backdrop && backdrop->isValid();
    const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;

    if (hasPdfPage) {
        // Sin cuadrícula de pizarra detrás del PDF.
    } else if (sheet.isEmpty()) {
        if (hasBackdrop)
            drawPageBackdrop(p, worldRect, *backdrop);
        drawBackgroundTemplate(p, backgroundTemplate(), pageTheme, Viewport{0.0, 0.0, zoom}, worldRect, templateScale());
    } else {
        p.fillRect(sheet, theme.background);
        if (hasBackdrop)
            drawPageBackdrop(p, sheet, *backdrop);
        p.save();
        p.setClipRect(sheet, Qt::IntersectClip);
        drawBackgroundTemplate(p, backgroundTemplate(), pageTheme, Viewport{0.0, 0.0, zoom},
                               sheet.intersected(worldRect), templateScale(), sheet);
        p.restore();
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(theme.isDark ? QColor(255, 255, 255, 38) : QColor(15, 23, 42, 36), 1.2 / std::max(0.05, zoom)));
        p.drawRect(sheet);
        p.setClipRect(sheet, Qt::IntersectClip);
    }

    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const QRectF cull = worldRect.adjusted(-8.0 / std::max(0.05, zoom), -8.0 / std::max(0.05, zoom),
                                           8.0 / std::max(0.05, zoom), 8.0 / std::max(0.05, zoom));
    const double dpr = std::max(1.0, p.device() ? p.device()->devicePixelRatioF() : devicePixelRatioF());
    const Viewport magVp{targetRect.left() - worldRect.left() * zoom,
                         targetRect.top() - worldRect.top() * zoom, zoom};
    for (const auto& image : images) {
        if (!image.isPdfPage || !image.rect.intersects(cull))
            continue;
        p.fillRect(image.rect, Qt::white);
        p.save();
        p.setOpacity(p.opacity() * image.opacity);
        if (!pdfPainter || !pdfPainter(p, image))
            drawPdfPage(p, image, magVp, dpr, cull, !m_zooming);
        p.restore();
    }

    const bool lightHlBg = !pageTheme.isDark || hasPdfPage;
    const QPointF moveDelta = (m_mode == InteractionMode::LassoMove) ? m_lassoPreviewDelta : QPointF();
    const QSet<QString> effectiveShapeIds = !moveDelta.isNull()
        ? effectiveSelectedShapes(m_selectedShapeIds, m_selectedShapeId)
        : QSet<QString>();
    const auto draw = [&](int step, const auto& item) {
        if (!hidden)
            drawByStep(p, step, item);
        else if (!hidden(step))
            item();
    };
    const auto drawMoved = [&](bool moves, const auto& item) {
        if (moves && !moveDelta.isNull()) {
            p.save();
            p.translate(moveDelta);
            item();
            p.restore();
        } else {
            item();
        }
    };
    const auto imageMoves = [&](const ImageItem& img) {
        return !moveDelta.isNull() && !img.locked && !img.isPdfPage
            && (img.id == m_selectedImageId || m_selectedImageIds.contains(img.id));
    };
    const auto strokeMoves = [&](const Stroke& st) {
        return !moveDelta.isNull() && m_selectedStrokeIds.contains(st.id);
    };
    const auto shapeMoves = [&](const ShapeItem& sh) {
        if (moveDelta.isNull() || sh.locked)
            return false;
        return effectiveShapeIds.contains(sh.id)
            || shadeFollows(sh, effectiveShapeIds, m_doc.shapes())
            || isRigidlyAttachedToSelected(sh, effectiveShapeIds);
    };
    const auto textMoves = [&](const TextItem& t) {
        return !moveDelta.isNull() && !t.locked
            && (t.id == m_selectedTextId || m_selectedTextIds.contains(t.id));
    };
    const auto frameFor = [&](const ImageItem& img) -> QImage {
        return !img.animatedBytes.isEmpty() ? animatedFrameFor(img) : img.image;
    };
    const auto worldBoundsFor = [&](const QRectF& b, bool moves) {
        return moves ? b.translated(moveDelta) : b;
    };
    const auto& pageLayers = m_doc.currentPage().layers;
    const bool singlePlainLayer = pageLayers.isEmpty()
        || (pageLayers.size() == 1 && pageLayers.first().visible && pageLayers.first().opacity >= 0.999);
    if (singlePlainLayer) {
        for (const auto& image : images) {
            if (image.isPdfPage)
                continue;
            const QImage frame = frameFor(image);
            const bool mv = imageMoves(image);
            if (!frame.isNull() && worldBoundsFor(image.rect, mv).intersects(cull))
                draw(image.step, [&] { drawMoved(mv, [&] { drawImageItem(p, image, frame); }); });
        }
        for (const auto& shape : m_doc.shapes()) {
            const bool mv = shapeMoves(shape);
            if (shape.kind == ShapeKind::ShadedRegion && worldBoundsFor(shape.bounds, mv).intersects(cull))
                draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
        }
        auto drawHl = [&] {
            for (const auto& stroke : m_doc.strokes()) {
                const bool mv = strokeMoves(stroke);
                if (stroke.tool == ToolType::Highlighter && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                    draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
            }
        };
        auto drawShapesFg = [&] {
            for (const auto& shape : m_doc.shapes()) {
                const bool mv = shapeMoves(shape);
                if (shape.kind != ShapeKind::ShadedRegion && worldBoundsFor(shape.bounds, mv).intersects(cull))
                    draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
            }
        };
        auto drawInk = [&] {
            for (const auto& stroke : m_doc.strokes()) {
                const bool mv = strokeMoves(stroke);
                if (stroke.tool != ToolType::Highlighter && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                    draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
            }
        };
        if (m_hlDrawBehindInk) {
            drawHl();
            drawShapesFg();
            drawInk();
        } else {
            drawShapesFg();
            drawInk();
            drawHl();
        }
        if (includeActive) {
            if (m_hasActiveStroke && !m_activeStroke.points.isEmpty())
                drawStroke(p, m_activeStroke, lightHlBg);
            if (m_hasActiveShape)
                drawShape(p, m_activeShape);
        }
        for (const auto& item : m_doc.texts()) {
            const bool mv = textMoves(item);
            if (item.bounds.isEmpty() || worldBoundsFor(item.bounds, mv).intersects(cull))
                draw(item.step, [&] { drawMoved(mv, [&] { drawRichTextItem(p, item, pageTheme.isDark); }); });
        }
    } else {
        for (const auto& layer : pageLayers) {
            if (!layer.visible)
                continue;
            p.save();
            p.setOpacity(p.opacity() * std::clamp(layer.opacity, 0.05, 1.0));
            for (const auto& image : images) {
                if (image.isPdfPage || itemLayerKey(image.layerId) != layer.id)
                    continue;
                const QImage frame = frameFor(image);
                const bool mv = imageMoves(image);
                if (!frame.isNull() && worldBoundsFor(image.rect, mv).intersects(cull))
                    draw(image.step, [&] { drawMoved(mv, [&] { drawImageItem(p, image, frame); }); });
            }
            for (const auto& shape : m_doc.shapes()) {
                const bool mv = shapeMoves(shape);
                if (shape.kind == ShapeKind::ShadedRegion && itemLayerKey(shape.layerId) == layer.id
                    && worldBoundsFor(shape.bounds, mv).intersects(cull))
                    draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
            }
            auto drawHl = [&] {
                for (const auto& stroke : m_doc.strokes()) {
                    const bool mv = strokeMoves(stroke);
                    if (stroke.tool == ToolType::Highlighter && itemLayerKey(stroke.layerId) == layer.id
                        && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                        draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
                }
            };
            auto drawShapesFg = [&] {
                for (const auto& shape : m_doc.shapes()) {
                    const bool mv = shapeMoves(shape);
                    if (shape.kind != ShapeKind::ShadedRegion && itemLayerKey(shape.layerId) == layer.id
                        && worldBoundsFor(shape.bounds, mv).intersects(cull))
                        draw(shape.step, [&] { drawMoved(mv, [&] { drawShape(p, shape); }); });
                }
            };
            auto drawInk = [&] {
                for (const auto& stroke : m_doc.strokes()) {
                    const bool mv = strokeMoves(stroke);
                    if (stroke.tool != ToolType::Highlighter && itemLayerKey(stroke.layerId) == layer.id
                        && worldBoundsFor(stroke.bounds, mv).intersects(cull))
                        draw(stroke.step, [&] { drawMoved(mv, [&] { drawStroke(p, stroke, lightHlBg); }); });
                }
            };
            if (m_hlDrawBehindInk) {
                drawHl();
                drawShapesFg();
                drawInk();
            } else {
                drawShapesFg();
                drawInk();
                drawHl();
            }
            if (includeActive) {
                if (m_hasActiveStroke && !m_activeStroke.points.isEmpty() && itemLayerKey(m_activeStroke.layerId) == layer.id)
                    drawStroke(p, m_activeStroke, lightHlBg);
                if (m_hasActiveShape && itemLayerKey(m_activeShape.layerId) == layer.id)
                    drawShape(p, m_activeShape);
            }
            for (const auto& item : m_doc.texts()) {
                const bool mv = textMoves(item);
                if (itemLayerKey(item.layerId) == layer.id
                    && (item.bounds.isEmpty() || worldBoundsFor(item.bounds, mv).intersects(cull)))
                    draw(item.step, [&] { drawMoved(mv, [&] { drawRichTextItem(p, item, pageTheme.isDark); }); });
            }
            p.restore();
        }
    }
    p.restore();
}

void CanvasWidget::renderWorldActiveOverlay(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const {
    if ((!m_hasActiveStroke || m_activeStroke.points.isEmpty()) && !m_hasActiveShape)
        return;
    if (worldRect.isEmpty() || targetRect.isEmpty() || worldRect.width() <= 1e-3 || worldRect.height() <= 1e-3)
        return;
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const bool hasPdfPage = hasPdfBackground(m_doc.images());
    const QRectF& pageSheet = m_doc.currentPage().notesSheetRect;
    const QRectF sheet = hasPdfPage ? QRectF()
        : (!pageSheet.isEmpty() ? pageSheet : sheetRectForPageFormat(m_doc.pageFormat()));
    const auto& backdrop = m_doc.currentPage().backdrop;
    const bool hasBackdrop = backdrop && backdrop->isValid();
    const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, backdrop->solidColor) : theme;
    const bool lightHlBg = !pageTheme.isDark || hasPdfPage;
    const double sx = targetRect.width() / worldRect.width();
    const double sy = targetRect.height() / worldRect.height();

    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.translate(targetRect.left(), targetRect.top());
    p.scale(sx, sy);
    p.translate(-worldRect.left(), -worldRect.top());
    if (!sheet.isEmpty())
        p.setClipRect(sheet, Qt::IntersectClip);

    const auto& pageLayers = m_doc.currentPage().layers;
    const auto layerOpacityFor = [&](const QString& layerId) -> double {
        if (pageLayers.isEmpty())
            return 1.0;
        const QString key = itemLayerKey(layerId);
        for (const auto& layer : pageLayers) {
            if (layer.id == key)
                return layer.visible ? std::clamp(layer.opacity, 0.05, 1.0) : 0.0;
        }
        return 1.0;
    };

    if (m_hasActiveShape) {
        const double alpha = layerOpacityFor(m_activeShape.layerId);
        if (alpha > 0.0) {
            p.save();
            if (alpha < 0.999)
                p.setOpacity(p.opacity() * alpha);
            drawShape(p, m_activeShape);
            p.restore();
        }
    }
    if (m_hasActiveStroke && !m_activeStroke.points.isEmpty()) {
        const double alpha = layerOpacityFor(m_activeStroke.layerId);
        if (alpha > 0.0) {
            p.save();
            if (alpha < 0.999)
                p.setOpacity(p.opacity() * alpha);
            drawStroke(p, m_activeStroke, lightHlBg);
            p.restore();
        }
    }
    p.restore();
}

void CanvasWidget::renderWorldLaser(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const {
    if (m_laserLines.isEmpty() || worldRect.isEmpty() || targetRect.isEmpty())
        return;
    const double scale = targetRect.width() / worldRect.width();
    p.save();
    p.setClipRect(targetRect, Qt::IntersectClip);
    p.translate(targetRect.topLeft());
    p.scale(scale, scale);
    p.translate(-worldRect.topLeft());
    drawLaser(p, scale);
    p.restore();
}

void CanvasWidget::stopShapePulse() {
    if (!m_shapePulseAnimation)
        return;
    m_shapePulseAnimation->stop();
    if (m_shapePulseAlpha > 0.0) {
        m_shapePulseAlpha = 0.0;
        update(shapePulseRect());
    }
}

} // namespace finily
