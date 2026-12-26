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

constexpr std::array<double, 3> kSteadinessSigmaWorld = {0.55, 1.15, 2.25};
constexpr std::array<double, 3> kMouseSteadinessSigmaPx = {2.4, 4.8, 8.0};
constexpr double kMouseMinStepPx = 2.2;
// Motor híbrido OpenBoard + Xournal++ (VelocityGaussian en pantalla + Midpoint Quadratic Bézier a escala cuaderno):
constexpr std::array<double, 3> kBezierMouseMinDistPx = {1.8, 2.6, 3.8};
constexpr std::array<double, 3> kBezierStylusMinDistPx = {0.5, 1.6, 2.8};
constexpr std::array<double, 3> kVelocitySigmaMousePxMs = {0.28, 0.52, 0.85};
constexpr std::array<double, 3> kVelocitySigmaStylusPxMs = {0.0, 0.32, 0.65};
constexpr double kBezierMaxSubstepPx = 1.3;

} // namespace

void CanvasWidget::clearIncrementalLayer() {
    if (!m_liveInkLayer.isNull() && !m_incrementalLayerDirty.isEmpty()) {
        QPainter clr(&m_liveInkLayer);
        clr.setCompositionMode(QPainter::CompositionMode_Clear);
        clr.fillRect(m_incrementalLayerDirty, Qt::transparent);
    }
    m_incrementalLayerDirty = {};
    m_lastTempTipDirty = {};
}

QRect CanvasWidget::paintIncrementalSegmentToLayer(const QVector<StrokePoint>& seg) {
    if (seg.isEmpty())
        return {};
    const double dpr = devicePixelRatioF();
    const QSize pixels(int(std::ceil(width() * dpr)), int(std::ceil(height() * dpr)));
    if (pixels.isEmpty())
        return {};
    if (m_liveInkLayer.size() != pixels || m_liveInkLayer.devicePixelRatio() != dpr) {
        m_liveInkLayer = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        m_liveInkLayer.setDevicePixelRatio(dpr);
        m_liveInkLayer.fill(Qt::transparent);
        m_incrementalLayerDirty = {};
    }
    const Viewport& vp = m_doc.viewport();
    {
        QPainter lp(&m_liveInkLayer);
        lp.translate(vp.x, vp.y);
        lp.scale(vp.zoom, vp.zoom);
        drawIncrementalStrokeSegment(lp, m_activeStroke, seg, vp.zoom);
    }
    double l = seg.front().x, r = l, t = seg.front().y, b = t;
    for (qsizetype i = 1; i < seg.size(); ++i) {
        l = std::min(l, seg[i].x);
        r = std::max(r, seg[i].x);
        t = std::min(t, seg[i].y);
        b = std::max(b, seg[i].y);
    }
    const QPointF offset(vp.x, vp.y);
    const double pad = m_activeStroke.size * vp.zoom * 1.4 + 8.0;
    const QRect screenDirty =
        QRectF(QPointF(l, t) * vp.zoom + offset, QPointF(r, b) * vp.zoom + offset)
            .adjusted(-pad, -pad, pad, pad)
            .toAlignedRect()
            .intersected(rect());
    if (!screenDirty.isEmpty()) {
        m_incrementalLayerDirty = m_incrementalLayerDirty.isEmpty()
            ? screenDirty
            : m_incrementalLayerDirty.united(screenDirty);
    }
    return screenDirty;
}

void CanvasWidget::beginFreehandStroke(const QPointF& world,
                                       double pressure,
                                       double tiltX,
                                       double tiltY,
                                       bool hardware,
                                       Qt::KeyboardModifiers mods) {
    Q_UNUSED(mods);
    // Sin selección que quitar la caché sigue valiendo: redibujar todo aquí era el tirón
    // que se notaba en el primer punto de cada trazo.
    if (staticCacheCurrent() && !hasSelection() && m_lassoPolygon.isEmpty()) {
        resetSelectionState();
        emit stateChanged();
    } else {
        clearSelection();
    }
    m_mode = InteractionMode::Draw;
    m_lastLiveDirtyRect = {};
    m_inkPendingDirty = {};
    m_holdSnappedToShape = false;
    m_stabilizerFilter->reset();
    m_stabilizerFilter->setStrength(m_stabilizer > 0.0 ? VelocityGaussianStabilizer::kNoiseOnlyStrength : 0.0);
    m_liveInk.reset(m_liveInkLayer);
    clearIncrementalLayer();
    m_bezierBuilder.reset();
    m_lastLiveDirtyRect = {};
    const double zoom = m_doc.viewport().zoom;
    const int presetIdx = stabilizerPresetIndex(m_stabilizer);
    m_useIncrementalBezier = false;
    if (!m_useIncrementalBezier) {
        const double sigmaScreen = hardware
            ? kSteadinessSigmaWorld[size_t(presetIdx)]
            : kMouseSteadinessSigmaPx[size_t(presetIdx)];
        const double minStepPx = hardware ? InkSmoother::kMinStepPx : kMouseMinStepPx;
        const int radius = hardware
            ? std::min(InkSmoother::kMaxRadius, 2 + qRound(3.0 * m_stabilizer))
            : std::min(InkSmoother::kMaxRadius, 4 + qRound(4.0 * m_stabilizer));
        m_inkSmoother.reset(sigmaScreen / zoom, radius, minStepPx / zoom);
    }
    m_activeStroke = {};
    m_activeStroke.id = freshId();
    m_activeStroke.tool = m_tool;
    m_activeStroke.color = m_color;
    m_activeStroke.size = m_size;
    m_activeStroke.linePattern = LinePattern::Solid;
    m_activeStroke.pressureProfile = m_pressureProfile;
    m_activeStroke.pressureCurve = m_pressureCurve;
    m_activeStroke.pressureSensitivity = m_pressureSensitivity;
    m_activeStroke.hasHardwarePressure = hardware;
    m_activeStroke.downstrokeContrast = m_downstrokeContrast;
    m_activeStroke.tipStyle = (m_tool == ToolType::Highlighter) ? m_highlighterTip : m_penTip;
    if (m_tool == ToolType::Highlighter) {
        m_activeStroke.opacity = m_highlighterOpacity;
    }
    m_activePdfHighlightRects.clear();
    m_pdfHighlightLatched = false;
    m_lastPdfHlQueryMs = 0;
    m_eventClockValid = false;
    m_lastPointTimeMs = 0;
    m_rawStartPoint = makeInputPoint(world, pressure, tiltX, tiltY);
    const StrokePoint filteredStart = m_stabilizerFilter->filter(m_rawStartPoint);
    if (m_useIncrementalBezier) {
        const double safeZoom = std::max(zoom, 1e-4);
        const double minDistPx = hardware
            ? (0.5 + m_stabilizer * 2.3)
            : kBezierMouseMinDistPx[size_t(presetIdx)];
        const double velSigma = hardware
            ? (m_stabilizer * 0.65)
            : kVelocitySigmaMousePxMs[size_t(presetIdx)];
        m_bezierBuilder.begin(m_activeStroke, filteredStart,
                              minDistPx / safeZoom,
                              kBezierMaxSubstepPx / safeZoom,
                              safeZoom, velSigma);
        paintIncrementalSegmentToLayer({filteredStart});
    } else {
        m_activeStroke.points.append(filteredStart);
        m_inkSmoother.push(m_activeStroke);
    }
    m_liveStrokeBounds =
        QRectF(m_activeStroke.points.front().x, m_activeStroke.points.front().y, 0.0, 0.0);
    m_liveInkPending = false;
    m_hasActiveStroke = true;
    m_showEraserCursor = false;
    // Con lápiz en contacto la propia tinta marca la punta: sin cursor de sistema (iría con retraso).
    updateCursorShape();
    if (m_inkTraceEnabled) {
        inkTraceBegin();
        inkTraceEvent(m_activeStroke.points.front().timestampMs);
    }
    m_holdAnchorWorld = world;
    m_holdLastWorld = world;
    if (m_holdToShapeEnabled
        && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
            || m_tool == ToolType::Highlighter)) {
        m_holdTimer->start();
    }
    if (m_activeStroke.tool == ToolType::Highlighter) {
        invalidateStaticCache();
    } else if (!m_staticCacheDirty) {
        const QPointF ptScreen = QPointF(m_activeStroke.points.front().x, m_activeStroke.points.front().y) * zoom
            + QPointF(m_doc.viewport().x, m_doc.viewport().y);
        const double pad = m_activeStroke.size * zoom + 16.0;
        const QRect dirty = QRectF(ptScreen.x() - pad, ptScreen.y() - pad, pad * 2.0, pad * 2.0)
                                .toAlignedRect()
                                .intersected(rect());
        m_lastLiveDirtyRect = dirty;
        if (!dirty.isEmpty())
            requestInkUpdate(dirty);
    } else {
        update();
    }
}

void CanvasWidget::updatePdfHighlightSnap(const QPointF& world, bool force) {
    if (!m_highlighterSnapToText || m_activeStroke.tool != ToolType::Highlighter
        || m_holdSnappedToShape || m_activeStroke.points.isEmpty()) {
        m_activePdfHighlightRects.clear();
        m_pdfHighlightLatched = false;
        return;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!force && (nowMs - m_lastPdfHlQueryMs) < 28)
        return;
    m_lastPdfHlQueryMs = nowMs;

    const QPointF startWorld(m_rawStartPoint.x, m_rawStartPoint.y);
    const double chord = std::hypot(world.x() - startWorld.x(), world.y() - startWorld.y());
    if (chord * m_doc.viewport().zoom < 4.0) {
        m_activePdfHighlightRects.clear();
        return;
    }

    const auto& images = m_doc.images();
    const ImageItem* pdfImg = nullptr;
    for (const auto& img : images) {
        if (img.isPdfPage && img.pdfPageIndex >= 0 && !img.pdfSourcePath.isEmpty()
            && img.rect.width() > 1.0 && img.rect.height() > 1.0
            && img.rect.contains(startWorld)) {
            pdfImg = &img;
            break;
        }
    }
    if (!pdfImg) {
        m_activePdfHighlightRects.clear();
        return;
    }

    const QPointF startNorm(
        std::clamp((startWorld.x() - pdfImg->rect.left()) / pdfImg->rect.width(), 0.0, 1.0),
        std::clamp((startWorld.y() - pdfImg->rect.top()) / pdfImg->rect.height(), 0.0, 1.0));
    const QPointF endNorm(
        std::clamp((world.x() - pdfImg->rect.left()) / pdfImg->rect.width(), 0.0, 1.0),
        std::clamp((world.y() - pdfImg->rect.top()) / pdfImg->rect.height(), 0.0, 1.0));

    const QVector<QRectF> normRects =
        PdfPageCache::textSelectionRects(pdfImg->pdfSourcePath, pdfImg->pdfPageIndex, startNorm, endNorm);
    if (!normRects.isEmpty()) {
        m_pdfHighlightLatched = true;
        m_holdTimer->stop();
        m_activePdfHighlightRects.clear();
        m_activePdfHighlightRects.reserve(normRects.size());
        for (const QRectF& nr : normRects) {
            m_activePdfHighlightRects.append(QRectF(
                pdfImg->rect.left() + nr.left() * pdfImg->rect.width(),
                pdfImg->rect.top() + nr.top() * pdfImg->rect.height(),
                nr.width() * pdfImg->rect.width(),
                nr.height() * pdfImg->rect.height()));
        }
    } else if (!m_pdfHighlightLatched) {
        m_activePdfHighlightRects.clear();
    }
}

// Resaltador «Recto» fuera del texto de un PDF (ahí manda el propio texto).
bool CanvasWidget::straightHighlight() const {
    return m_hlStraightenOnRelease && m_activeStroke.tool == ToolType::Highlighter && !m_holdSnappedToShape
        && !m_pdfHighlightLatched && m_activePdfHighlightRects.isEmpty();
}

// Casi horizontal se vuelve horizontal: así queda parejo sobre un renglón.
StrokePoint CanvasWidget::straightHighlightEnd(StrokePoint end) const {
    if (std::abs(end.y - m_rawStartPoint.y) < 0.3 * std::abs(end.x - m_rawStartPoint.x))
        end.y = m_rawStartPoint.y;
    return end;
}

void CanvasWidget::moveFreehandStroke(const QPointF& world,
                                      double pressure,
                                      double tiltX,
                                      double tiltY,
                                      Qt::KeyboardModifiers mods) {
    if (!m_hasActiveStroke) {
        return;
    }
    const Viewport& vp = m_doc.viewport();
    m_holdLastWorld = world;
    if (m_holdToShapeEnabled && !m_holdSnappedToShape
        && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint
            || (m_activeStroke.tool == ToolType::Highlighter && m_activeStroke.tipStyle != 2))
        && pointDistance(world, m_holdAnchorWorld) * vp.zoom > 2.0) {
        m_holdAnchorWorld = world;
        m_holdTimer->start();
    }
    Q_UNUSED(mods);
    StrokePoint point = m_stabilizerFilter->filter(makeInputPoint(world, pressure, tiltX, tiltY));
    if (m_holdSnappedToShape) {
        if (m_useIncrementalBezier) {
            m_useIncrementalBezier = false;
            m_bezierBuilder.reset();
            clearIncrementalLayer();
        }
        m_liveInk.reset(m_liveInkLayer);
        m_liveInkPending = false;
        point = snappedPoint(m_rawStartPoint, point);
        m_activeStroke.points = {m_rawStartPoint, point};
    } else if (m_useIncrementalBezier) {
        QVector<StrokePoint> newSeg;
        const bool emitted = m_bezierBuilder.move(m_activeStroke, point, &newSeg);
        m_liveStrokeBounds.setCoords(std::min(m_liveStrokeBounds.left(), point.x),
                                     std::min(m_liveStrokeBounds.top(), point.y),
                                     std::max(m_liveStrokeBounds.right(), point.x),
                                     std::max(m_liveStrokeBounds.bottom(), point.y));
        QRect nextDirty;
        if (emitted && !newSeg.isEmpty())
            nextDirty = paintIncrementalSegmentToLayer(newSeg);

        const StrokePoint& a = m_bezierBuilder.lastCommittedPoint();
        const StrokePoint& b = m_bezierBuilder.liveTip();
        const QPointF offset(vp.x, vp.y);
        const double pad = m_activeStroke.size * vp.zoom * 1.4 + 8.0;
        const QRect tempTipDirty =
            QRectF(QPointF(std::min(a.x, b.x), std::min(a.y, b.y)) * vp.zoom + offset,
                   QPointF(std::max(a.x, b.x), std::max(a.y, b.y)) * vp.zoom + offset)
                .adjusted(-pad, -pad, pad, pad)
                .toAlignedRect()
                .intersected(rect());
        QRect dirty = nextDirty.isEmpty() ? tempTipDirty : nextDirty.united(tempTipDirty);
        if (!m_lastTempTipDirty.isEmpty())
            dirty = dirty.isEmpty() ? m_lastTempTipDirty : dirty.united(m_lastTempTipDirty);
        m_lastTempTipDirty = tempTipDirty;
        if (m_inkTrace)
            inkTraceEvent(point.timestampMs);
        if (!dirty.isEmpty())
            requestInkUpdate(dirty);
        return;
    } else if (!m_activeStroke.points.isEmpty()) {
        const auto& last = m_activeStroke.points.back();
        if (pointDistance({point.x, point.y}, {last.x, last.y}) <= 0.001
            && std::abs(point.pressure - last.pressure) <= 0.001
            && std::abs(point.tiltX - last.tiltX) <= 0.01
            && std::abs(point.tiltY - last.tiltY) <= 0.01) {
            return;
        }
        if (straightHighlight()) {
            m_liveInk.reset(m_liveInkLayer);
            m_liveInkPending = false;
            m_activeStroke.points = {m_rawStartPoint, straightHighlightEnd(point)};
        } else {
            m_inkSmoother.add(m_activeStroke, point);
            // Qt agrupa los update(): prepara la capa de tinta una vez al pintar.
            m_liveInkPending = true;
        }
    }
    m_liveStrokeBounds.setCoords(std::min(m_liveStrokeBounds.left(), point.x),
                                std::min(m_liveStrokeBounds.top(), point.y),
                                std::max(m_liveStrokeBounds.right(), point.x),
                                std::max(m_liveStrokeBounds.bottom(), point.y));
    if (m_activeStroke.tool == ToolType::Highlighter && m_highlighterSnapToText && !m_holdSnappedToShape) {
        updatePdfHighlightSnap(world, false);
        for (const QRectF& hr : m_activePdfHighlightRects)
            m_liveStrokeBounds = m_liveStrokeBounds.united(hr);
    }

    const double dpr = devicePixelRatioF();
    const QSize pixels(int(std::ceil(width() * dpr)), int(std::ceil(height() * dpr)));
    const double zoom = vp.zoom;
    const QPointF offset(vp.x, vp.y);
    QRect nextDirty;
    if (m_activeStroke.tool == ToolType::Highlighter || m_holdSnappedToShape) {
        // Highlighter y forma automatica: comportamiento anterior (rect amplio).
        QRectF tailWorld = m_liveStrokeBounds;
        if (m_liveInk.usable(vp, pixels, dpr) && LiveInkRenderer::eligible(m_activeStroke)
            && !m_holdSnappedToShape && !m_pdfHighlightLatched && m_activePdfHighlightRects.isEmpty()) {
            const qsizetype fromPt = std::max<qsizetype>(0, m_liveInk.frozenPointIndex() - 2);
            const auto& pts = m_activeStroke.points;
            double l = pts[fromPt].x, r = l, t = pts[fromPt].y, b = t;
            for (qsizetype k = fromPt + 1; k < pts.size(); ++k) {
                l = std::min(l, pts[k].x);
                r = std::max(r, pts[k].x);
                t = std::min(t, pts[k].y);
                b = std::max(b, pts[k].y);
            }
            tailWorld.setCoords(l, t, r, b);
        }
        const QRectF screenBounds(tailWorld.topLeft() * zoom + offset,
                                  tailWorld.bottomRight() * zoom + offset);
        const double pad = m_activeStroke.size * zoom + 24.0;
        const double padX = screenBounds.width() / 6.0 + pad + 24.0;
        const double padY = screenBounds.height() / 6.0 + pad + 24.0;
        nextDirty = screenBounds.adjusted(-padX, -padY, padX, padY).toAlignedRect().intersected(rect());
    } else {
        // Solo cambia la cola del trazo + punta predicha; el fondo es la cache estatica opaca.
        const QRectF tailWorld = liveDirtyRect(m_activeStroke, zoom);
        const QRectF screenBounds(tailWorld.topLeft() * zoom + offset,
                                  tailWorld.bottomRight() * zoom + offset);
        const double pad = m_activeStroke.size * zoom + 6.0;
        nextDirty = screenBounds.adjusted(-pad, -pad, pad, pad).toAlignedRect().intersected(rect());
    }
    const QRect dirty = m_lastLiveDirtyRect.isEmpty() ? nextDirty : m_lastLiveDirtyRect.united(nextDirty);
    m_lastLiveDirtyRect = nextDirty;
    if (m_inkTrace)
        inkTraceEvent(point.timestampMs);
    if (!dirty.isEmpty())
        requestInkUpdate(dirty);
}

} // namespace finily
