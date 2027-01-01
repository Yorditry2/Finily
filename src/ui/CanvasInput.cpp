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
#include <QInputMethod>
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

StrokePoint inputPoint(QPointF p, double pressure, double tiltX, double tiltY, qint64 timestampMs) {
    return {
        p.x(),
        p.y(),
        std::clamp(pressure, 0.0, 1.0),
        timestampMs,
        std::clamp(tiltX, -60.0, 60.0),
        std::clamp(tiltY, -60.0, 60.0),
    };
}

} // namespace

StrokePoint CanvasWidget::makeInputPoint(const QPointF& p, double pressure, double tiltX, double tiltY) {
    const qint64 now = nowMs();
    qint64 t = now;
    const quint64 ts = m_inputEventTs;
    if (ts != 0) {
        const bool jumped = m_eventClockValid
            && (ts < m_prevEventTs || ts - m_prevEventTs > 1000);
        if (!m_eventClockValid || jumped) {
            // Reancla el reloj del hardware a la base nowMs().
            m_eventClockOffset = now - qint64(ts);
            m_eventClockValid = true;
        } else {
            t = qint64(ts) + m_eventClockOffset;
        }
        m_prevEventTs = ts;
    }
    t = std::max(t, m_lastPointTimeMs);
    m_lastPointTimeMs = t;
    return inputPoint(p, pressure, tiltX, tiltY, t);
}

ShapeItem* CanvasWidget::findShapeById(const QString& id) {
    if (id.isEmpty()) {
        return nullptr;
    }
    if (m_hasActiveShape && m_activeShape.id == id) {
        return &m_activeShape;
    }
    for (auto& shape : m_doc.shapes()) {
        if (shape.id == id) {
            return &shape;
        }
    }
    return nullptr;
}

const ShapeItem* CanvasWidget::findShapeById(const QString& id) const {
    if (id.isEmpty()) {
        return nullptr;
    }
    if (m_hasActiveShape && m_activeShape.id == id) {
        return &m_activeShape;
    }
    for (const auto& shape : m_doc.shapes()) {
        if (shape.id == id) {
            return &shape;
        }
    }
    return nullptr;
}

// Solo sirven durante el gesto; guardadas de más retienen entero el documento anterior al abrir otro.
void CanvasWidget::dropInteractionSnapshots() {
    m_snapshotBeforeShapeEdit = {};
    m_snapshotBeforeImageEdit = {};
    m_snapshotBeforeTextEdit = {};
    m_snapshotBeforeLassoTransform = {};
    m_snapshotBeforeErase = {};
    m_styleBefore.reset();
}

void CanvasWidget::cancelInteraction() {
    if (isCroppingImage()) { // Esc deja la imagen como estaba, y elegida
        m_mode = InteractionMode::None;
        finishImageCrop(false);
        return;
    }
    cancelPendingInkPacing();
    if (m_polylineActive) {
        cancelActivePolyline();
        return;
    }
    finishTextEditor(false);
    const DocumentSnapshot* snapshot = nullptr;
    switch (m_mode) {
    case InteractionMode::Erase:
        snapshot = &m_snapshotBeforeErase;
        break;
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeScale:
    case InteractionMode::ShapeTurn:
        snapshot = &m_snapshotBeforeShapeEdit;
        break;
    case InteractionMode::LassoMove:
    case InteractionMode::LassoScale:
    case InteractionMode::LassoRotate:
        snapshot = &m_snapshotBeforeLassoTransform;
        break;
    case InteractionMode::TextMove:
        snapshot = &m_snapshotBeforeTextEdit;
        break;
    case InteractionMode::ImageMove:
    case InteractionMode::ImageResize:
        snapshot = &m_snapshotBeforeImageEdit;
        break;
    case InteractionMode::ZoomDrag:
        if (const int scene = focusedScene(); scene >= 0)
            m_doc.currentPage().scenes[scene] = m_zoomBefore;
        break;
    default:
        break;
    }
    if (snapshot) {
        m_doc.restoreSnapshot(*snapshot);
    }
    m_holdTimer->stop();
    if (m_tabletTipDown || m_tabletActive)
        m_tabletLatch = TabletLatch::UntilRelease;
    m_tabletTipDown = false;
    m_tabletActive = false;
    m_tabletLiftRun = 0;
    m_tabletLiftSamples.clear();
    m_tabletResumeFrom.reset();
    m_tabletPendingPress = false;
    m_tabletPendingSamples.clear();
    m_holdEraseUpper = false;
    m_holdEraseLower = false;
    clearEraserCursor();
    m_liveInk.reset(m_liveInkLayer);
    m_lastLiveDirtyRect = {};
    m_lastShapeDirtyRect = {};
    m_lastLassoDirtyRect = {};
    m_hasActiveStroke = false;
    m_hasActiveShape = false;
    m_holdSnappedToShape = false;
    m_pdfHighlightLatched = false;
    m_activePdfHighlightRects.clear();
    m_lassoPreviewDelta = QPointF();
    m_lassoCommittedDelta = QPointF();
    m_lassoHasPartialLinks = false;
    m_mode = InteractionMode::None;
    dropInteractionSnapshots();
    m_erasedAnything = false;
    m_activeHandleIndex = -1;
    m_rightClickPending = false;
    m_activeGuides.clear();
    clearSelection();
    updateCursorShape();
}

void CanvasWidget::beginInput(const QPointF& screenPos,
                              double pressure,
                              double tiltX,
                              double tiltY,
                              bool isHardwarePen,
                              bool isEraserTip,
                              Qt::MouseButton button,
                              Qt::KeyboardModifiers mods) {
    if (m_mode != InteractionMode::None) {
        return;
    }
    if (m_heldTool)
        m_heldTool->used = true;
    if (m_pullBack && m_pullBack->state() == QAbstractAnimation::Running)
        m_pullBack->setCurrentTime(m_pullBack->duration()); // la hoja no se mueve bajo el lápiz
    if (m_zoomAnimation->state() == QAbstractAnimation::Running) {
        m_zoomAnimation->stop();
        if (m_travel)
            showTravel(1.0); // escribir antes de llegar no deja la vista a medio camino
        invalidateStaticCache();
    }
    const QPointF world = screenToWorld(screenPos);
    const bool showPenOnDown = tabletUi() && (m_tabletPointerVisible || m_presentationMode)
        && isHardwarePen && !isEraserTip && !m_spaceHeld
        && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
            || m_tool == ToolType::Highlighter || m_tool == ToolType::Laser
            || m_tool == ToolType::Shape || m_tool == ToolType::Polyline
            || m_tool == ToolType::Text || m_presentationMode);
    if (showPenOnDown)
        updatePenCursor(world, true);
    else
        clearPenCursor();
    clearEraserCursor();
    const bool hadTextEditorOpen = (m_textEditor != nullptr)
        || (m_textEditorClosedMs > 0 && (nowMs() - m_textEditorClosedMs) < 180);
    const bool mayOpenTextEditor = !hadTextEditorOpen && !isEraserTip && !m_spaceHeld
        && button == Qt::LeftButton && m_tool == ToolType::Text;
    const double textHitTol = (tabletUi() ? 12.0 : 8.0) / std::max(0.05, m_doc.viewport().zoom);
    const QString activeEditorId = m_textEditor ? m_textEditor->editingId : QString();
    const bool hitExistingText = hadTextEditorOpen && m_tool == ToolType::Text
        && button == Qt::LeftButton
        && std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(),
                       [&](const TextItem& item) { return hitTextBody(item, world, textHitTol); });
    const bool hitOtherExistingText = hadTextEditorOpen && m_tool == ToolType::Text
        && button == Qt::LeftButton
        && std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(), [&](const TextItem& item) {
               return item.id != activeEditorId && hitTextBody(item, world, textHitTol);
           });
    if (m_textEditor)
        m_textEditor->finish(true, /*hideIme=*/!hitOtherExistingText);
    if (!mayOpenTextEditor && !hasFocus())
        setFocus(Qt::MouseFocusReason);
    m_rightClickPending = false;
    m_rightClickAnchorId.clear();
    if (m_polylineActive && button == Qt::RightButton) {
        finishActivePolyline();
        return;
    }
    if (hadTextEditorOpen && m_tool == ToolType::Text && button == Qt::LeftButton) {
        if (!hitExistingText) {
            if (!hasFocus())
                setFocus(Qt::MouseFocusReason);
            if (auto* im = QGuiApplication::inputMethod(); im && im->isVisible())
                im->hide();
            clearSelection();
            emit stateChanged();
            update();
            return;
        }
    }
    if (m_markingZoom && button == Qt::LeftButton && !m_spaceHeld) {
        m_mode = InteractionMode::ZoomMark;
        m_pickFrom = m_pickTo = world;
        return;
    }
    if (button == Qt::LeftButton && !m_spaceHeld && (m_zoomGrip = zoomGripAt(screenPos)) != ZoomGrip::None) {
        m_mode = InteractionMode::ZoomDrag;
        m_zoomGripFrom = world;
        m_zoomBefore = gripFrame();
        updateCursorShape();
        return;
    }
    if (m_touchSelectionActive && !isHardwarePen && !isEraserTip && !m_spaceHeld && button == Qt::LeftButton) {
        m_activeGuides.clear();
        if (isCroppingImage()) {
            beginCropDrag(world);
            return;
        }
        tryBeginSelectTool(world);
        return;
    }
    if ((isEraserTip || m_tool == ToolType::Eraser) && button == Qt::LeftButton) {
        if (m_hwAutoTimer)
            m_hwAutoTimer->stop();
        if (m_formulaAutoTimer)
            m_formulaAutoTimer->stop();
        if (m_polylineActive) {
            cancelActivePolyline();
        }
        m_activeGuides.clear();
        m_mode = InteractionMode::Erase;
        updateCursorShape();
        m_snapshotBeforeErase = currentSnapshot();
        m_erasedAnything = false;
        m_eraserWorldPos = world;
        if (m_eraserMode == EraserMode::Area)
            m_lassoPolygon = QPolygonF{world};
        else if (m_eraseAngleFrom.reset(); !eraseAngleAt(world, true)) {
            applyEraseAt(world, false);
            trimHighlights(world, world);
        }
        updateEraserCursor(world, true);
        updateCursorShape();
        return;
    }
    if (button == Qt::RightButton && !m_spaceHeld) {
        if (const int naIdx = noteAnchorIndexAtWorld(world); naIdx >= 0)
            m_rightClickAnchorId = m_doc.noteAnchors().at(naIdx).id;
    }
    m_rightClickPending = button == Qt::RightButton && !m_spaceHeld;
    if (button == Qt::LeftButton && (mods & Qt::ControlModifier)) {
        if (const int naIdx = noteAnchorIndexAtWorld(world); naIdx >= 0) {
            activateNoteAnchor(m_doc.noteAnchors().at(naIdx));
            return;
        }
        if (const auto link = pdfLinkAtWorld(world); link.valid()) {
            activatePdfLink(link);
            return;
        }
    }
    if (button == Qt::MiddleButton || button == Qt::RightButton || m_spaceHeld
        || m_tool == ToolType::Hand) {
        m_mode = InteractionMode::Pan;
        m_panStartScreen = screenPos;
        m_panStartViewport = {m_doc.viewport().x, m_doc.viewport().y};
        updateCursorShape();
        return;
    }
    if (button != Qt::LeftButton) {
        return;
    }
    if (m_tool == ToolType::Show) {
        showStep(pendingStepAt(world));
        return;
    }
    if (isPickingScenes() && (m_tool == ToolType::Select || m_tool == ToolType::Lasso)) {
        m_mode = InteractionMode::ZoomMark;
        m_pickFrom = m_pickTo = world;
        return;
    }
    if (isPickingSteps() && (m_tool == ToolType::Select || m_tool == ToolType::Lasso)) {
        m_mode = InteractionMode::StepPick;
        m_pickFrom = m_pickTo = world;
        return;
    }

    m_activeGuides.clear();
    if (isCroppingImage()) {
        beginCropDrag(world);
        return;
    }
    if (m_tool == ToolType::Laser) {
        m_mode = InteractionMode::LaserTrail;
        if (m_laserMode == LaserMode::Dot)
            m_laserLines.clear();
        m_laserLines.append({{world}, 0});
        m_laserTimer->start();
        updateLaserDirtyRect();
        return;
    }
    if (m_tool == ToolType::Fill) {
        if (!isActiveLayerEditable()) {
            emit toastRequested(tr("La capa activa está oculta o bloqueada"));
            return;
        }
        beginFillAt(world);
        return;
    }

    if (m_tool == ToolType::Select && tryBeginSelectTool(world)) {
        tellOtherLayer(world);
        return;
    }
    if (m_tool == ToolType::Lasso && tryBeginLassoTool(world)) {
        return;
    }
    if ((m_tool == ToolType::Text || m_tool == ToolType::Select
         || (m_tool == ToolType::Lasso && m_lassoFilter.ink))
        && tryBeginTextInput(screenPos, world, false)) {
        return;
    }
    if (m_tool == ToolType::Select || m_tool == ToolType::Lasso || m_tool == ToolType::Text) {
        tellOtherLayer(world);
        return;
    }
    if (!isActiveLayerEditable()) {
        emit toastRequested(tr("La capa activa está oculta o bloqueada"));
        return;
    }

    const double zoom = m_doc.viewport().zoom;
    const bool drawingLine =
        (m_tool == ToolType::Polyline || (m_tool == ToolType::Shape && m_shapeKind == ShapeKind::Line));
    const bool writing = (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint);
    if (!m_polylineActive && hasSelection()) {
        if (auto* selected = findShapeById(m_selectedShapeId)) {
            if (!drawingLine && (writing || m_tool == ToolType::Shape)) {
                const int handle = hitTestHandle(*selected, world, (writing ? 12.0 : 10.0) / zoom);
                if (handle >= 0) {
                    m_shapeDragStartWorld = world;
                    startShapeEdit(*selected, InteractionMode::ShapeDragHandle, handle);
                    return;
                }
            }
            const double pad = 12.0 / zoom;
            const bool isLinearOrOpen = (selected->kind == ShapeKind::Line
                || selected->kind == ShapeKind::Curve
                || (selected->kind == ShapeKind::Polyline && !selected->closed)
                || selected->kind == ShapeKind::Axes
                || isEdgeMark(*selected)
                || isAutoVertexAngle(*selected));
            const bool insideSelected = isLinearOrOpen
                ? (hitTestHandle(*selected, world, pad) >= 0 || hitTestShape(*selected, world, pad))
                : selected->bounds.adjusted(-pad, -pad, pad, pad).contains(world);
            if (!insideSelected) {
                clearSelection();
                update();
                return;
            }
        } else if (!isPointInsideSelectionHandlesOrBounds(screenPos)) {
            clearSelection();
            update();
            return;
        }
    }

    if (m_tool == ToolType::Polyline) {
        beginPolylineTap(screenPos, world);
        return;
    }
    if (m_tool == ToolType::Shape) {
        beginShapeInput(world);
        return;
    }
    beginFreehandStroke(world, pressure, tiltX, tiltY, isHardwarePen, mods);
}

void CanvasWidget::movePan(const QPointF& screen) {
    const QPointF delta = screen - m_panStartScreen;
    if (m_rightClickPending) {
        if (std::hypot(delta.x(), delta.y()) < 4.0) {
            return;
        }
        m_rightClickPending = false;
    }
    Viewport& vp = m_doc.viewport();
    vp.x = m_panStartViewport.x() + delta.x();
    vp.y = m_panStartViewport.y() + delta.y();
    clampFiniteViewport();
    if (m_viewportSettleTimer)
        m_viewportSettleTimer->stop();
    showScrolled();
}

void CanvasWidget::updateHoverCursors(const QPointF& world, bool eraser, Qt::KeyboardModifiers mods) {
    const double zoom = m_doc.viewport().zoom;
    if (const ZoomGrip grip = zoomGripAt(worldToScreen(world)); grip != m_zoomGrip) {
        m_zoomGrip = grip;
        updateCursorShape();
    }
    if (m_polylineActive) {
        m_polylineSnapClose = (m_polylineVertices.size() >= 3
                               && pointDistance(world, m_polylineVertices.front()) * zoom <= 14.0);
        if (m_polylineSnapClose) {
            m_polylineHoverWorld = m_polylineVertices.front();
            m_activeGuides.clear();
        } else {
            const auto anchor = m_polylineVertices.isEmpty()
                ? std::nullopt
                : std::optional<QPointF>(m_polylineVertices.back());
            SmartGuideOptions opts = m_smartGuideOptions;
            if (mods.testFlag(Qt::AltModifier))
                opts.enabled = false;
            const auto snap = snapPointWithGuides(world, anchor, m_doc.shapes(), m_activeShape.id, zoom,
                                                  opts, mods.testFlag(Qt::ShiftModifier));
            m_polylineHoverWorld = snap.point;
            m_activeGuides = snap.guides;
        }
        m_activeShape.vertices = m_polylineVertices;
        if (m_activeShape.vertices.isEmpty()
            || pointDistance(m_activeShape.vertices.back(), m_polylineHoverWorld) > 0.001) {
            m_activeShape.vertices.append(m_polylineHoverWorld);
        }
        m_activeShape.closed = false;
        m_activeShape.bounds = computeShapeBounds(m_activeShape);
        update();
        return;
    }
    if (m_tool == ToolType::Select && !m_spaceHeld && !eraser && !m_markingZoom && m_zoomGrip == ZoomGrip::None) {
        const auto* shape = std::as_const(*this).findShapeById(m_selectedShapeId);
        const int side = shape ? hitTestResizeHandle(*shape, world, zoom) : -1;
        const Qt::CursorShape nextCursor =
            (side < 0) ? Qt::ArrowCursor : (side < 2) ? Qt::SizeHorCursor : Qt::SizeVerCursor;
        if (cursor().shape() != nextCursor) {
            setCursor(nextCursor);
        }
    }
    if (!eraser && !m_spaceHeld && !m_doc.noteAnchors().isEmpty()) {
        const int naIdx = noteAnchorIndexAtWorld(world);
        const QString nextId = (naIdx >= 0) ? m_doc.noteAnchors().at(naIdx).id : QString();
        if (nextId != m_hoveredNoteAnchorId) {
            m_hoveredNoteAnchorId = nextId;
            if (naIdx >= 0) {
                const auto& na = m_doc.noteAnchors().at(naIdx);
                setToolTip(na.isReturn
                               ? (na.label.isEmpty() ? QStringLiteral("Volver a la lámina") : na.label)
                               : QStringLiteral("Ir al apunte #%1 (Ctrl+clic o clic en Mano/Selección)").arg(na.number));
                if (m_tool == ToolType::Hand || m_tool == ToolType::Select)
                    setCursor(Qt::PointingHandCursor);
            } else {
                setToolTip({});
                updateCursorShape();
            }
            update();
        }
    } else if (!m_hoveredNoteAnchorId.isEmpty()) {
        m_hoveredNoteAnchorId.clear();
        update();
    }
    const bool showPen = !eraser && !m_spaceHeld
        && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
            || m_tool == ToolType::Highlighter || m_tool == ToolType::Laser
            || (tabletUi() && (m_tabletPointerVisible || m_presentationMode)
                && (m_tool == ToolType::Shape || m_tool == ToolType::Polyline
                    || m_tool == ToolType::Text || m_presentationMode)));
    updatePenCursor(world, showPen);
    updateEraserCursor(world, eraser || (m_tool == ToolType::Eraser));
}

void CanvasWidget::moveInput(const QPointF& screenPos,
                             double pressure,
                             double tiltX,
                             double tiltY,
                             bool isHardwarePen,
                             bool isEraserTip,
                             Qt::KeyboardModifiers mods) {
    Q_UNUSED(isHardwarePen);
    const QPointF world = screenToWorld(screenPos);
    if (m_mode == InteractionMode::StepPick || m_mode == InteractionMode::ZoomMark) {
        m_pickTo = world;
        update();
        return;
    }
    switch (m_mode) {
    case InteractionMode::LaserTrail:
        if (m_laserLines.isEmpty())
            m_laserLines.append(LaserLine{});
        if (m_laserMode == LaserMode::Dot)
            m_laserLines.last().points.clear();
        m_laserLines.last().points.append(world);
        if (!m_laserTimer->isActive()) {
            m_laserTimer->start();
        }
        updateLaserDirtyRect();
        return;
    case InteractionMode::TextMove:
        moveText(world, mods);
        return;
    case InteractionMode::Pan:
        movePan(screenPos);
        return;
    case InteractionMode::Erase:
        moveErase(world, mods);
        return;
    case InteractionMode::LassoDraw:
        moveLassoDraw(world);
        return;
    case InteractionMode::LassoMove: {
        const QPointF rawDelta = world - m_lassoDragStartWorld;
        if (m_lassoHasPartialLinks) {
            auto& strokes = m_doc.strokes();
            auto& shapes = m_doc.shapes();
            auto& texts = m_doc.texts();
            auto& images = m_doc.images();
            strokes = m_snapshotBeforeLassoTransform.strokes;
            shapes = m_snapshotBeforeLassoTransform.shapes;
            texts = m_snapshotBeforeLassoTransform.texts;
            images = m_snapshotBeforeLassoTransform.images;
            const QRectF origBounds = computeSelectionBounds(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds);
            QRectF snapBounds = origBounds;
            auto addSnapRect = [&](const QRectF& r) {
                if (!r.isEmpty())
                    snapBounds = snapBounds.isNull() ? r : snapBounds.united(r);
            };
            for (const auto& t : texts) {
                if (!t.locked && m_selectedTextIds.contains(t.id))
                    addSnapRect(t.bounds.isValid() ? t.bounds : computeTextWorldBounds(t));
            }
            for (const auto& img : images) {
                if (!img.locked && !img.isPdfPage && m_selectedImageIds.contains(img.id))
                    addSnapRect(img.rect);
            }
            const auto snap = snapMovingBoxWithGuides(
                snapBounds.translated(rawDelta),
                buildBoxSnapContext(m_selectedShapeIds, m_selectedTextIds, m_selectedImageIds,
                                    mods.testFlag(Qt::AltModifier)));
            const QPointF delta = rawDelta + snap.delta;
            translateSelection(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds, delta);
            for (auto& text : texts) {
                if (!text.locked && m_selectedTextIds.contains(text.id)) {
                    text.pos += delta;
                    text.bounds.translate(delta);
                }
            }
            for (auto& image : images) {
                if (!image.locked && !image.isPdfPage && m_selectedImageIds.contains(image.id))
                    image.rect.translate(delta);
            }
            updateLinkedPreview(m_snapshotBeforeLassoTransform.shapes, m_selectedShapeIds);
            m_lassoBounds = lassoSelectionBounds();
            m_lassoCommittedDelta = delta;
            m_lassoPreviewDelta = QPointF();
            m_activeGuides = snap.guides;
            invalidateStaticCache();
            return;
        }
        const auto snap = snapMovingBoxWithGuides(
            m_lassoBounds.translated(rawDelta),
            buildBoxSnapContext(m_selectedShapeIds, m_selectedTextIds, m_selectedImageIds,
                                mods.testFlag(Qt::AltModifier)));
        const QRect before = movingSelectionRect(m_lassoPreviewDelta);
        const bool guidesShown = !m_activeGuides.isEmpty() || !snap.guides.isEmpty();
        m_lassoPreviewDelta = rawDelta + snap.delta;
        m_activeGuides = snap.guides;
        const QRect after = movingSelectionRect(m_lassoPreviewDelta);
        if (guidesShown || (before.isEmpty() && after.isEmpty()))
            update(); // las guías cruzan toda la hoja
        else
            update(before.united(after));
        return;
    }
    case InteractionMode::LassoScale:
    case InteractionMode::LassoRotate:
        moveLassoTransform(world);
        return;
    case InteractionMode::ImageMove:
    case InteractionMode::ImageResize:
        moveImageTransform(world, mods);
        return;
    case InteractionMode::ImageCrop:
        moveCropDrag(world);
        return;
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeScale:
    case InteractionMode::ShapeTurn:
        moveShapeEdit(world, mods);
        return;
    case InteractionMode::ShapeCreate:
        moveShapeCreate(world, mods);
        return;
    case InteractionMode::Draw:
        moveFreehandStroke(world, pressure, tiltX, tiltY, mods);
        return;
    case InteractionMode::ZoomDrag:
        dragAudienceZoom(world);
        return;
    case InteractionMode::None:
    case InteractionMode::StepPick:
    case InteractionMode::ZoomMark:
        updateHoverCursors(world, isEraserTip, mods);
        return;
    }
}

void CanvasWidget::endInput(const QPointF& screenPos, Qt::KeyboardModifiers mods) {
    m_holdTimer->stop();
    if (m_mode == InteractionMode::None) {
        return;
    }
    if (m_mode == InteractionMode::StepPick) {
        m_mode = InteractionMode::None;
        finishStepPick(screenToWorld(screenPos));
        return;
    }
    if (m_mode == InteractionMode::ZoomMark) {
        m_mode = InteractionMode::None;
        if (m_markingZoom)
            finishZoomMark(screenToWorld(screenPos));
        else
            finishSceneMark(screenToWorld(screenPos));
        return;
    }
    if (m_mode == InteractionMode::ZoomDrag) {
        m_mode = InteractionMode::None;
        updateCursorShape();
        if (const int scene = focusedScene(); scene >= 0) {
            finishSceneDrag(scene);
            return;
        }
        m_lastZoomWidth = m_audienceZoom.width();
        emit audienceZoomChanged();
        return;
    }
    if (m_mode == InteractionMode::LaserTrail) {
        m_mode = InteractionMode::None;
        if (!m_laserLines.isEmpty()) {
            m_laserLines.last().releasedMs = nowMs();
            m_laserTimer->start();
        }
        updateLaserDirtyRect();
        return;
    }

    bool documentChanged = false;
    bool skipFullRepaint = false;
    bool plainStrokeCommit = false;
    const double zoom = m_doc.viewport().zoom;
    const QPointF world = screenToWorld(screenPos);

    switch (m_mode) {
    case InteractionMode::None:
    case InteractionMode::StepPick:
    case InteractionMode::ZoomMark:
    case InteractionMode::ZoomDrag:
    case InteractionMode::LaserTrail:
        break;
    case InteractionMode::ImageCrop:
        m_mode = InteractionMode::None;
        update();
        return;
    case InteractionMode::Pan:
        if (m_viewportSettleTimer)
            m_viewportSettleTimer->stop();
        if (m_tool == ToolType::Hand && !m_spaceHeld
            && pointDistance(screenPos, m_panStartScreen) < 6.0) {
            if (const int naIdx = noteAnchorIndexAtWorld(world); naIdx >= 0) {
                m_mode = InteractionMode::None;
                activateNoteAnchor(m_doc.noteAnchors().at(naIdx));
                return;
            }
            if (const auto link = pdfLinkAtWorld(world); link.valid()) {
                m_mode = InteractionMode::None;
                activatePdfLink(link);
                return;
            }
        }
        if (m_cacheViewport.x != m_doc.viewport().x || m_cacheViewport.y != m_doc.viewport().y
            || m_cacheViewport.zoom != m_doc.viewport().zoom) {
            invalidateStaticCache();
        }
        break;
    case InteractionMode::TextMove:
        if (std::exchange(m_textTapEdits, false) && pointDistance(world, m_textDragStartWorld) * zoom < 5.0) {
            m_mode = InteractionMode::None;
            moveText(m_textDragStartWorld, mods);
            dropInteractionSnapshots();
            updateCursorShape();
            beginTextEditAt(screenPos, m_textDragStartWorld);
            return;
        }
        moveText(world, mods);
        if (pointDistance(world, m_textDragStartWorld) * zoom > 0.01) {
            if (m_textHandleIndex >= 0 && m_textHandleIndex < 4)
                writeAppSetting(QStringLiteral("text/fontSize"), m_lastTextFontSize);
            pushUndoSnapshot(m_snapshotBeforeTextEdit);
            documentChanged = true;
        }
        m_textHandleIndex = -1;
        invalidateStaticCache();
        break;
    case InteractionMode::LassoDraw: {
        if (m_tool == ToolType::Select || m_touchSelectionActive || m_lassoRectMode) {
            const QRectF selR = QRectF(m_lassoRectOrigin, world).normalized();
            m_lassoPolygon = QPolygonF({selR.topLeft(), selR.topRight(), selR.bottomRight(), selR.bottomLeft()});
        } else if (m_lassoPolygon.isEmpty() || pointDistance(world, m_lassoPolygon.back()) > 0.001) {
            m_lassoPolygon.append(world);
        }
        const auto& strokes = m_doc.strokes();
        const auto& shapes = m_doc.shapes();
        const auto& texts = m_doc.texts();
        const auto& images = m_doc.images();
        const LassoTargetFilter filter =
            (m_tool == ToolType::Lasso) ? m_lassoFilter : LassoTargetFilter{};
        // La capa base y las capas ocultas/bloqueadas quedan fuera del lazo.
        QVector<Stroke> selectableStrokes;
        for (const auto& stroke : strokes) {
            if (isLayerEditable(stroke.layerId))
                selectableStrokes.append(stroke);
        }
        QVector<ShapeItem> selectableShapes;
        for (const auto& shape : shapes) {
            if (!shape.baseLayer && isLayerEditable(shape.layerId))
                selectableShapes.append(shape);
        }
        selectByLasso(m_lassoPolygon, selectableStrokes, selectableShapes,
                      m_selectedStrokeIds, m_selectedShapeIds, filter);
        // Un arco no se mueve sin su figura: se descolocaba del vértice.
        for (const auto& shape : shapes) {
            if (isAutoVertexAngle(shape) && !shape.attachments.isEmpty()
                && !m_selectedShapeIds.contains(shape.attachments.first().targetId))
                m_selectedShapeIds.remove(shape.id);
        }
        if (filter.ink && m_lassoPolygon.size() >= 3) {
            const bool isRectSelect = (m_tool == ToolType::Select || m_touchSelectionActive || m_lassoRectMode);
            const QRectF selR = m_lassoPolygon.boundingRect();
            for (const auto& text : texts) {
                if (text.baseLayer || !isLayerEditable(text.layerId))
                    continue;
                const QRectF tb = text.bounds.isEmpty() ? textBounds(text) : text.bounds;
                const QPolygonF tQuad = textOrientedQuad(text);
                const QRectF tRect = tQuad.size() == 4 ? tQuad.boundingRect() : tb;
                const bool hitText = isRectSelect
                    ? tRect.intersects(selR)
                    : (m_lassoPolygon.containsPoint(tRect.center(), Qt::OddEvenFill)
                       || m_lassoPolygon.intersects(tQuad.size() == 4 ? tQuad : QPolygonF(tb)));
                if (hitText) {
                    m_selectedTextIds.insert(text.id);
                }
            }
            for (const auto& image : images) {
                if (image.isPdfPage || image.baseLayer || !isLayerEditable(image.layerId))
                    continue;
                if (isRectSelect ? image.rect.intersects(selR)
                                 : m_lassoPolygon.containsPoint(image.rect.center(), Qt::OddEvenFill)) {
                    m_selectedImageIds.insert(image.id);
                }
            }
        }
        expandLassoSelection();
        if (!hasLassoSelection()) {
            const double tapTol = (tabletUi() ? 14.0 : 8.0) / zoom;
            const auto unrotateImgPt = [](const ImageItem& img, const QPointF& pt) {
                if (std::abs(img.rotationDeg) <= 1e-3)
                    return pt;
                const QPointF c = img.rect.center();
                const double rad = qDegreesToRadians(-img.rotationDeg);
                const QPointF d = pt - c;
                return QPointF(c.x() + d.x() * std::cos(rad) - d.y() * std::sin(rad),
                               c.y() + d.x() * std::sin(rad) + d.y() * std::cos(rad));
            };
            if (filter.shapes) {
                const ShapeItem* hit = nullptr;
                for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
                    if (!it->baseLayer && isLayerEditable(it->layerId)
                        && it->kind != ShapeKind::ShadedRegion
                        && hitTestShape(*it, world, tapTol)) {
                        hit = &*it;
                        break;
                    }
                }
                if (!hit) {
                    for (const bool shading : {false, true}) {
                        for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
                            if (!it->baseLayer && isLayerEditable(it->layerId)
                                && (it->kind == ShapeKind::ShadedRegion) == shading
                                && containsShapeInterior(*it, world)) {
                                hit = &*it;
                                break;
                            }
                        }
                        if (hit)
                            break;
                    }
                }
                if (hit) {
                    if (!hit->groupId.isEmpty() || !hit->shadeBoundary.isEmpty())
                        expandLassoSelection(hit->id);
                    else
                        m_selectedShapeId = hit->id;
                }
            }
            if (filter.ink && !hasLassoSelection() && m_selectedShapeId.isEmpty()) {
                for (auto it = strokes.crbegin(); it != strokes.crend(); ++it) {
                    if (isLayerEditable(it->layerId) && hitTestStroke(*it, world, tapTol)) {
                        m_selectedStrokeIds.insert(it->id);
                        expandLassoSelection();
                        break;
                    }
                }
            }
            if (filter.images && !hasLassoSelection() && m_selectedShapeId.isEmpty()) {
                for (qsizetype i = images.size(); i-- > 0;) {
                    const auto& img = images.at(i);
                    if (!img.isPdfPage && !img.baseLayer && isLayerEditable(img.layerId)
                        && img.rect.contains(unrotateImgPt(img, world))) {
                        if (!img.groupId.isEmpty())
                            expandLassoSelection(img.id);
                        else
                            m_selectedImageId = img.id;
                        break;
                    }
                }
            }
        }
        const bool isTap = (pointDistance(world, m_lassoRectOrigin) * zoom < 6.0);
        m_lastPdfLassoRegion = {};
        if (!isTap && m_lassoPolygon.size() >= 3) {
            const QRectF selR = m_lassoPolygon.boundingRect();
            for (const auto& img : images) {
                if (img.isPdfPage && img.rect.width() > 1.0 && img.rect.height() > 1.0) {
                    const QRectF inter = selR.intersected(img.rect);
                    if (inter.width() * zoom >= 18.0 && inter.height() * zoom >= 18.0) {
                        m_lastPdfLassoRegion = inter;
                        break;
                    }
                }
            }
        }
        if (!hasLassoSelection() && m_selectedShapeId.isEmpty() && m_selectedImageId.isEmpty()
            && m_selectedTextId.isEmpty()) {
            if (isTap) {
                if (const int naIdx = noteAnchorIndexAtWorld(world); naIdx >= 0) {
                    m_lassoPolygon.clear();
                    m_mode = InteractionMode::None;
                    activateNoteAnchor(m_doc.noteAnchors().at(naIdx));
                    return;
                }
                if (m_tool == ToolType::Select) {
                    if (const auto link = pdfLinkAtWorld(world); link.valid()) {
                        m_lassoPolygon.clear();
                        m_mode = InteractionMode::None;
                        activatePdfLink(link);
                        return;
                    }
                }
            } else if (!m_lastPdfLassoRegion.isEmpty()) {
                m_pdfRegionSelection = m_lastPdfLassoRegion;
            }
        }
        m_lassoPolygon.clear();
        invalidateStaticCache();
        break;
    }
    case InteractionMode::LassoMove: {
        const bool hadPartialLinks = std::exchange(m_lassoHasPartialLinks, false);
        const QPointF delta = hadPartialLinks ? std::exchange(m_lassoCommittedDelta, QPointF())
                                              : m_lassoPreviewDelta;
        m_lassoPreviewDelta = QPointF();
        m_lassoCommittedDelta = QPointF();
        if (std::hypot(delta.x(), delta.y()) * zoom > 0.01) {
            auto& strokes = m_doc.strokes();
            auto& shapes = m_doc.shapes();
            auto& texts = m_doc.texts();
            auto& images = m_doc.images();
            if (!hadPartialLinks) {
                translateSelection(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds, delta);
                for (auto& text : texts) {
                    if (!text.locked && m_selectedTextIds.contains(text.id)) {
                        text.pos += delta;
                        text.bounds.translate(delta);
                    }
                }
                for (auto& image : images) {
                    if (!image.locked && !image.isPdfPage && m_selectedImageIds.contains(image.id)) {
                        image.rect.translate(delta);
                    }
                }
            }
            if (!m_selectedShapeIds.isEmpty())
                updateShapeLinks(shapes, m_snapshotBeforeLassoTransform.shapes, m_selectedShapeIds);
            m_lassoBounds = lassoSelectionBounds();
            pushUndoSnapshot(m_snapshotBeforeLassoTransform);
            documentChanged = true;
        } else if (hadPartialLinks) {
            m_doc.strokes() = m_snapshotBeforeLassoTransform.strokes;
            m_doc.shapes() = m_snapshotBeforeLassoTransform.shapes;
            m_doc.texts() = m_snapshotBeforeLassoTransform.texts;
            m_doc.images() = m_snapshotBeforeLassoTransform.images;
            m_lassoBounds = lassoSelectionBounds();
        }
        invalidateStaticCache();
        break;
    }
    case InteractionMode::LassoScale:
    case InteractionMode::LassoRotate:
        moveLassoTransform(world, true);
        if (pointDistance(world, m_lassoDragStartWorld) * zoom > 0.01) {
            if (!m_selectedShapeIds.isEmpty())
                updateShapeLinks(m_doc.shapes(), m_snapshotBeforeLassoTransform.shapes, m_selectedShapeIds);
            pushUndoSnapshot(m_snapshotBeforeLassoTransform);
            documentChanged = true;
        }
        invalidateStaticCache();
        break;
    case InteractionMode::ImageMove:
    case InteractionMode::ImageResize:
        moveImageTransform(world, mods);
        if (pointDistance(world, m_imageDragStartWorld) * zoom > 0.01) {
            pushUndoSnapshot(m_snapshotBeforeImageEdit);
            documentChanged = true;
        }
        invalidateStaticCache();
        break;
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeScale:
    case InteractionMode::ShapeTurn:
        moveShapeEdit(world, mods);
        if (const auto* shape = findShapeById(m_selectedShapeId);
            shape
            && (shape->vertices != m_shapeDragOriginalVertices
                || shape->kind != m_shapeDragOriginalKind
                || shape->dimensionGap != m_shapeDragOriginalDimensionGap)) {
            pushUndoSnapshot(m_snapshotBeforeShapeEdit);
            documentChanged = true;
        }
        invalidateStaticCache();
        break;
    case InteractionMode::ShapeCreate:
        if (m_hasActiveShape) {
            if (!m_holdSnappedToShape) {
                moveShapeCreate(world, mods);
            }
            const QRectF bounds = computeShapeBounds(m_activeShape);
            const bool clickedFigure =
                !m_holdSnappedToShape && pointDistance(world, m_shapeDragStartWorld) * zoom <= 3.0;
            auto& shapes = m_doc.shapes();
            if (clickedFigure) {
                m_selectedShapeId.clear();
                for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
                    if (it->kind != ShapeKind::ShadedRegion
                        && (hitTestHandle(*it, m_shapeDragStartWorld, 9.0 / zoom) >= 0
                            || hitTestShape(*it, m_shapeDragStartWorld, 6.0 / zoom))) {
                        m_selectedShapeId = it->id;
                        break;
                    }
                }
            } else if (std::max(bounds.width() - m_activeShape.size, bounds.height() - m_activeShape.size)
                           * zoom
                       > 3.0) {
                pushUndoSnapshot(m_snapshotBeforeShapeEdit);
                documentChanged = true;
                m_activeShape.bounds = bounds;
                shapes.append(m_activeShape);
                attachNewShape(shapes);
                m_selectedShapeId = m_activeShape.id;
            } else {
                m_selectedShapeId.clear();
            }
            m_hasActiveShape = false;
            m_holdSnappedToShape = false;
            invalidateStaticCache();
        }
        break;
    case InteractionMode::Erase:
        moveErase(world, mods);
        if (m_eraserMode == EraserMode::Area) {
            eraseArea();
            m_lassoPolygon.clear();
            update();
        }
        if (m_erasedAnything) {
            reconcilePendingAutoInk(&m_snapshotBeforeErase.strokes,
                                    /*restartTimers=*/(m_tool != ToolType::Eraser));
            pushUndoSnapshot(m_snapshotBeforeErase);
            documentChanged = true;
        } else if (m_tool != ToolType::Eraser) {
            reconcilePendingAutoInk(nullptr, /*restartTimers=*/true);
        }
        if (!m_erasedAnything)
            tellOtherLayer(world);
        m_snapshotBeforeErase = {};
        m_erasedAnything = false;
        clearEraserCursor();
        break;
    case InteractionMode::Draw:
        cancelPendingInkPacing();
        if (m_tabletActive) {
            m_lastPenInkMs = nowMs();
            QTimer::singleShot(kWritingPauseMs + 50, this, &CanvasWidget::updateCursorShape);
        }
        if (!m_hasActiveStroke) {
            break;
        }
        if (!m_activeStroke.points.isEmpty()) {
            const auto& last = m_activeStroke.points.back();
            const StrokePoint end = makeInputPoint(world, last.pressure, last.tiltX, last.tiltY);
            if (m_holdSnappedToShape) {
                m_activeStroke.points = {m_rawStartPoint, snappedPoint(m_rawStartPoint, end)};
            } else if (straightHighlight()) {
                m_activeStroke.points = {m_rawStartPoint, straightHighlightEnd(end)};
            } else if ((!m_activeStroke.hasHardwarePressure || m_activeStroke.points.size() == 1)
                       && pointDistance({last.x, last.y}, {end.x, end.y}) > 0.001) {
                if (m_activeStroke.fluid)
                    m_fluidPen.add(m_activeStroke, end);
                else
                    m_inkSmoother.add(m_activeStroke, m_stabilizerFilter->filter(end));
            }
        }
        // La Pluma queda exactamente como se vio al escribir: nada se corrige al soltar.
        if (!m_activeStroke.fluid
            && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint)
            && m_activeStroke.tipStyle != int(PenTip::Calligraphy)) {
            trimPenHooks(m_activeStroke, zoom);
        }
        if (m_fountainFlickEnabled && !m_activeStroke.fluid && m_activeStroke.tool == ToolType::Pen
            && m_activeStroke.tipStyle == int(PenTip::Fountain)) {
            taperPenFlick(m_activeStroke, zoom);
        }
        if (m_refineStrokeOnRelease && !m_activeStroke.fluid && !m_holdSnappedToShape
            && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint)) {
            refineStrokePreservingCorners(m_activeStroke, zoom);
        }
        m_liveInk.reset(m_liveInkLayer);
        if (m_inkTrace)
            inkTraceEnd();
        if (m_activeStroke.tool == ToolType::Highlighter && m_highlighterSnapToText
            && !m_holdSnappedToShape) {
            updatePdfHighlightSnap(world, true);
            if (!m_activePdfHighlightRects.isEmpty()) {
                pushUndoSnapshot(currentSnapshot());
                documentChanged = true;
                for (const QRectF& hr : m_activePdfHighlightRects) {
                    Stroke s = m_activeStroke;
                    s.id = freshId();
                    s.tipStyle = 2; // Extremos rectos para coincidir exactamente con el bloque de texto
                    s.size = std::clamp(hr.height() * 1.08, 4.0, 120.0);
                    StrokePoint a = m_rawStartPoint;
                    StrokePoint b = m_rawStartPoint;
                    a.x = hr.left();
                    a.y = hr.center().y();
                    a.pressure = 0.5;
                    b.x = hr.right();
                    b.y = hr.center().y();
                    b.pressure = 0.5;
                    s.points = {a, b};
                    s.bounds = computeBounds(s.points, strokeBoundsPadding(s));
                    m_doc.strokes().append(std::move(s));
                }
                m_activePdfHighlightRects.clear();
                m_pdfHighlightLatched = false;
                m_hasActiveStroke = false;
                m_lastLiveDirtyRect = {};
                invalidateStaticCache();
                break;
            }
        }
        m_activePdfHighlightRects.clear();
        m_pdfHighlightLatched = false;
        m_activeStroke.bounds = computeBounds(m_activeStroke.points, strokeBoundsPadding(m_activeStroke));
        if (tryCommitFreehandGeometry(mods)) {
            m_lastLiveDirtyRect = {};
            return;
        }
        documentChanged = true;
        const bool hadUndo = m_doc.canUndo();
        const bool hadRedo = m_doc.canRedo();
        m_doc.appendStrokeWithUndo(m_activeStroke);
        if (m_hwConfig.autoEnabled && !m_holdSnappedToShape && m_hwAutoTimer
            && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint)) {
            if (m_hwPendingEpoch != m_doc.sessionEpoch() || m_hwPendingPage != m_doc.currentPageIndex()) {
                m_hwPendingStrokeIds.clear();
                m_hwPendingBounds = {};
                m_hwPendingEpoch = m_doc.sessionEpoch();
                m_hwPendingPage = m_doc.currentPageIndex();
            }
            m_hwPendingStrokeIds.append(m_activeStroke.id);
            m_hwPendingBounds = m_hwPendingBounds.isEmpty()
                ? m_activeStroke.bounds
                : m_hwPendingBounds.united(m_activeStroke.bounds);
            m_hwAutoTimer->start(1150);
        }
        if (m_smartCalcEnabled
            && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint)) {
            runSmartCalcIfEquals();
        }
        if (m_formulaAutoEnabled && !m_holdSnappedToShape && m_formulaAutoTimer
            && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint)) {
            if (m_formulaPendingEpoch != m_doc.sessionEpoch()
                || m_formulaPendingPage != m_doc.currentPageIndex()) {
                m_formulaPendingStrokeIds.clear();
                m_formulaPendingBounds = {};
                m_formulaPendingEpoch = m_doc.sessionEpoch();
                m_formulaPendingPage = m_doc.currentPageIndex();
            }
            m_formulaPendingStrokeIds.append(m_activeStroke.id);
            m_formulaPendingBounds = m_formulaPendingBounds.isEmpty()
                ? m_activeStroke.bounds
                : m_formulaPendingBounds.united(m_activeStroke.bounds);
            m_formulaAutoTimer->start(800);
        }
        m_hasActiveStroke = false;
        skipFullRepaint = appendStrokeToStaticCache(m_activeStroke);
        plainStrokeCommit = skipFullRepaint && !m_holdSnappedToShape
            && hadUndo == m_doc.canUndo() && hadRedo == m_doc.canRedo()
            && !hasSelection() && !m_textEditor;
        m_lastLiveDirtyRect = {};
        if (!skipFullRepaint)
            invalidateStaticCache();
        break;
    }

    m_mode = InteractionMode::None;
    dropInteractionSnapshots();
    m_lastShapeDirtyRect = {};
    m_lastLassoDirtyRect = {};
    m_idleMemoryTimer->start(); // la calma se cuenta desde el último trazo, no entre dos letras
    m_linkedPreview = false;
    m_activeGuides.clear();
    m_activeHandleIndex = -1;
    updateCursorShape();
    if (documentChanged) {
        saveAutosave();
    }
    m_lastStateChangeWasPlainStroke = plainStrokeCommit;
    emit stateChanged();
    m_lastStateChangeWasPlainStroke = false;
    if (!skipFullRepaint)
        update();
}

} // namespace finily
