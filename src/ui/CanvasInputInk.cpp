#include "CanvasWidget.h"
#include "CanvasInputInternal.h"
#include "CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/LiveStroke.h"
#include "engine/MathOcrEngine.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/SmartGuides.h"
#include "engine/TextEngine.h"
#include "engine/TextOcrEngine.h"

#include <QDateTime>
#include <QDebug>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QLineEdit>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QThreadPool>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace finily {
namespace {

constexpr std::array<double, 3> kSteadinessSigmaWorld = {0.95, 1.85, 2.90};
constexpr std::array<double, 3> kMouseSteadinessSigmaPx = {2.4, 4.8, 8.0};
constexpr double kMouseMinStepPx = 2.2;

void prewarmOcrIfNeeded(bool wantText, bool wantMath) {
    if (isOcrShuttingDown())
        return;
    if (wantText) {
        static std::atomic<bool> s_textWarming{false};
        auto& textOcr = TextOcrEngine::instance();
        if (!textOcr.isModelLoaded() && textOcr.isModelReady() && !s_textWarming.exchange(true)) {
            ocrWorkerPool().start([] {
                if (!isOcrShuttingDown())
                    TextOcrEngine::instance().loadModel();
                s_textWarming.store(false, std::memory_order_release);
            });
        }
    }
    if (wantMath) {
        static std::atomic<bool> s_mathWarming{false};
        auto& mathOcr = MathOcrEngine::instance();
        if (!mathOcr.isModelLoaded() && mathOcr.isModelReady() && !s_mathWarming.exchange(true)) {
            ocrWorkerPool().start([] {
                if (!isOcrShuttingDown())
                    MathOcrEngine::instance().loadModel();
                s_mathWarming.store(false, std::memory_order_release);
            });
        }
    }
}

} // namespace

void CanvasWidget::beginFreehandStroke(const QPointF& world,
                                       double pressure,
                                       double tiltX,
                                       double tiltY,
                                       bool hardware,
                                       Qt::KeyboardModifiers mods) {
    Q_UNUSED(mods);
    if (m_hwAutoTimer)
        m_hwAutoTimer->stop();
    if (m_formulaAutoTimer)
        m_formulaAutoTimer->stop();
    const bool wantText = m_hwConfig.autoEnabled && m_hwConfig.mode == HandwritingMode::Font;
    const bool wantMath = m_formulaAutoEnabled || m_smartCalcEnabled;
    if (wantText || wantMath) {
        // SmartCalc puede precargar el modelo aunque nunca se escriba un «=».
        // En ese caso no habrá un reconocimiento que programe su descarga.
        touchOcrIdleTimer();
        prewarmOcrIfNeeded(wantText, wantMath);
    }
    const double worldPerPx = 1.0 / std::max(0.2, m_doc.viewport().zoom);
    if (m_hwConfig.autoEnabled && !m_hwPendingStrokeIds.isEmpty()
        && m_hwPendingEpoch == m_doc.sessionEpoch()
        && m_hwPendingPage == m_doc.currentPageIndex()) {
        const double dy = std::max({0.0, m_hwPendingBounds.top() - world.y(), world.y() - m_hwPendingBounds.bottom()});
        const double dx = std::max({0.0, m_hwPendingBounds.left() - world.x(), world.x() - m_hwPendingBounds.right()});
        if (dy > std::max(140.0 * worldPerPx, m_hwPendingBounds.height() * 1.8)
            || dx > std::max(260.0 * worldPerPx, m_hwPendingBounds.width() * 1.5)) {
            flushPendingHandwritingParagraph();
        }
    }
    if (m_formulaAutoEnabled && !m_formulaPendingStrokeIds.isEmpty()
        && m_formulaPendingEpoch == m_doc.sessionEpoch()
        && m_formulaPendingPage == m_doc.currentPageIndex()) {
        const double dy = std::max({0.0, m_formulaPendingBounds.top() - world.y(), world.y() - m_formulaPendingBounds.bottom()});
        const double dx = std::max({0.0, m_formulaPendingBounds.left() - world.x(), world.x() - m_formulaPendingBounds.right()});
        if (dy > std::max(150.0 * worldPerPx, m_formulaPendingBounds.height() * 1.9)
            || dx > std::max(280.0 * worldPerPx, m_formulaPendingBounds.width() * 1.6)) {
            flushPendingFormula();
        }
    }
    const auto hlCacheReady = [&]() {
        const double dpr = devicePixelRatioF();
        const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
        const Viewport& vp = m_doc.viewport();
        return !m_staticCacheDirty && !m_zooming && !hasSelection() && !m_staticCache.isNull()
            && !m_hlBackground.isNull() && !m_hlInk.isNull()
            && m_staticCache.size() == pixels && m_hlBackground.size() == pixels && m_hlInk.size() == pixels
            && m_staticCache.devicePixelRatio() == dpr && m_hlBackground.devicePixelRatio() == dpr
            && m_hlInk.devicePixelRatio() == dpr
            && m_cacheViewport.x == vp.x && m_cacheViewport.y == vp.y && m_cacheViewport.zoom == vp.zoom;
    };
    const bool reusableHlCache = (m_tool == ToolType::Highlighter && m_hlDrawBehindInk && hlCacheReady());
    // Sin selección que quitar la caché sigue valiendo: redibujar todo aquí era el tirón
    // que se notaba en el primer punto de cada trazo.
    if ((staticCacheCurrent() || reusableHlCache) && !hasSelection() && m_lassoPolygon.isEmpty()) {
        resetSelectionState();
    } else {
        clearSelection();
    }
    m_mode = InteractionMode::Draw;
    m_lastLiveDirtyRect = {};
    m_inkPendingDirty = {};
    m_holdSnappedToShape = false;
    m_stabilizerFilter->reset();
    const int presetIdx = stabilizerPresetIndex(m_stabilizer);
    const bool useOneEuro = m_stabilizer > 0.0 && (!hardware || presetIdx > 0);
    m_stabilizerFilter->setStrength(useOneEuro ? VelocityGaussianStabilizer::kNoiseOnlyStrength : 0.0);
    m_liveInk.reset(m_liveInkLayer);
    const double zoom = m_doc.viewport().zoom;
    const double sigmaScreen = hardware
        ? kSteadinessSigmaWorld[size_t(presetIdx)]
        : kMouseSteadinessSigmaPx[size_t(presetIdx)];
    const double minStepPx = hardware ? InkSmoother::kMinStepPx : kMouseMinStepPx;
    const int radius = hardware
        ? std::min(InkSmoother::kMaxRadius, 3 + qRound(3.0 * m_stabilizer))
        : std::min(InkSmoother::kMaxRadius, 4 + qRound(4.0 * m_stabilizer));
    m_inkSmoother.reset(sigmaScreen / zoom, radius, minStepPx / zoom);
    m_activeStroke = {};
    m_activeStroke.id = freshId();
    m_activeStroke.layerId = activeLayerId();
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
    m_activeStroke.fluid = hardware && m_tool == ToolType::Pen && m_penTip == int(PenTip::Fountain);
    if (m_activeStroke.fluid) {
        m_fluidPen.reset(FluidPen::kSpacingPx * (1.0 + 0.5 * presetIdx) / zoom);
        m_fluidPen.add(m_activeStroke, filteredStart);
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
    if (m_activeStroke.tool == ToolType::Highlighter && m_hlDrawBehindInk && !reusableHlCache) {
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
        m_liveInk.reset(m_liveInkLayer);
        m_liveInkPending = false;
        point = snappedPoint(m_rawStartPoint, point);
        m_activeStroke.points = {m_rawStartPoint, point};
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
            if (m_activeStroke.fluid)
                m_fluidPen.add(m_activeStroke, point);
            else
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
