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

QPointF unrotateImagePoint(const ImageItem& img, const QPointF& world) {
    if (std::abs(img.rotationDeg) <= 1e-3)
        return world;
    const QPointF c = img.rect.center();
    const double rad = qDegreesToRadians(-img.rotationDeg);
    const QPointF d = world - c;
    return QPointF(c.x() + d.x() * std::cos(rad) - d.y() * std::sin(rad),
                   c.y() + d.x() * std::sin(rad) + d.y() * std::cos(rad));
}

int hitTestImageHandle(const ImageItem& img, const QPointF& world, double zoom) {
    const QPointF local = unrotateImagePoint(img, world);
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

void CanvasWidget::startShapeEdit(const ShapeItem& shape, InteractionMode mode, int handle) {
    m_selectedShapeId = shape.id;
    if (shape.locked) {
        m_mode = InteractionMode::None;
        invalidateStaticCache();
        emit stateChanged();
        return;
    }
    m_snapshotBeforeShapeEdit = currentSnapshot();
    m_activeHandleIndex = handle;
    m_shapeDragOriginalVertices = shape.vertices;
    m_shapeDragOriginalKind = shape.kind;
    m_shapeDragOriginalDimensionGap = shape.dimensionGap;
    m_lastShapeDirtyRect = shapeScreenDirtyRect(shape);
    m_mode = mode;
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::startImageEdit(const ImageItem& image, int handle) {
    m_selectedImageId = image.id;
    if (image.locked) {
        m_mode = InteractionMode::None;
        invalidateStaticCache();
        emit stateChanged();
        return;
    }
    m_mode = (handle >= 0) ? InteractionMode::ImageResize : InteractionMode::ImageMove;
    m_imageHandleIndex = handle;
    m_imageOriginalRect = image.rect;
    m_imageOriginalRotation = image.rotationDeg;
    const QPointF c = image.rect.center();
    m_imageStartAngle = std::atan2(m_imageDragStartWorld.y() - c.y(), m_imageDragStartWorld.x() - c.x());
    m_snapshotBeforeImageEdit = currentSnapshot();
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::startSelectionTransform(int handle, const QPointF& world) {
    bool hasUnlocked = !m_selectedStrokeIds.isEmpty();
    if (!hasUnlocked) {
        for (const auto& s : m_doc.shapes()) {
            if (m_selectedShapeIds.contains(s.id) && !s.locked) {
                hasUnlocked = true;
                break;
            }
        }
    }
    if (!hasUnlocked) {
        for (const auto& im : m_doc.images()) {
            if (m_selectedImageIds.contains(im.id) && !im.isPdfPage && !im.locked) {
                hasUnlocked = true;
                break;
            }
        }
    }
    if (!hasUnlocked) {
        for (const auto& t : m_doc.texts()) {
            if (m_selectedTextIds.contains(t.id) && !t.locked) {
                hasUnlocked = true;
                break;
            }
        }
    }
    if (!hasUnlocked) {
        m_mode = InteractionMode::None;
        return;
    }

    m_lassoHandleIndex = handle;
    m_lassoTransformClock.invalidate();
    m_lassoPreviewDelta = QPointF();
    m_lassoCommittedDelta = QPointF();
    m_lassoHasPartialLinks = false;
    if (!m_selectedShapeIds.isEmpty()) {
        const auto& shapes = m_doc.shapes();
        auto isBoundaryLocked = [&](const QString& bid) {
            for (const auto& cand : shapes) {
                if (cand.id == bid)
                    return cand.locked;
            }
            return false;
        };
        for (const auto& s : shapes) {
            if (m_selectedShapeIds.contains(s.id))
                continue;
            if (s.kind == ShapeKind::ShadedRegion && !s.shadeBoundary.isEmpty()) {
                bool touchesSel = false;
                bool rigid = !s.locked;
                for (auto it = s.shadeBoundary.keyBegin(); it != s.shadeBoundary.keyEnd(); ++it) {
                    if (m_selectedShapeIds.contains(*it))
                        touchesSel = true;
                    else
                        rigid = false;
                    if (isBoundaryLocked(*it))
                        rigid = false;
                }
                if (touchesSel && !rigid) {
                    m_lassoHasPartialLinks = true;
                    break;
                }
            } else if (!s.attachments.isEmpty()) {
                bool touchesSel = false;
                const bool attachableKind = (s.kind == ShapeKind::AngleMarker
                                             || s.kind == ShapeKind::RightAngle
                                             || isEdgeMark(s)
                                             || isHighlightOverlay(s));
                bool rigid = attachableKind && !s.locked;
                for (const auto& att : s.attachments) {
                    if (att.targetId.isEmpty())
                        continue;
                    if (m_selectedShapeIds.contains(att.targetId))
                        touchesSel = true;
                    else
                        rigid = false;
                }
                if (touchesSel && !rigid) {
                    m_lassoHasPartialLinks = true;
                    break;
                }
            }
        }
    }
    m_moveLayer = {};
    m_snapshotBeforeLassoTransform = currentSnapshot();
    m_lassoDragStartWorld = world;
    m_mode = (handle == 4)  ? InteractionMode::LassoRotate
           : (handle >= 0)  ? InteractionMode::LassoScale
                            : InteractionMode::LassoMove;
    const QVector<QPointF> corners{
        m_lassoBounds.topLeft(),
        m_lassoBounds.topRight(),
        m_lassoBounds.bottomRight(),
        m_lassoBounds.bottomLeft(),
    };
    m_lassoTransformCenter =
        (handle >= 0 && handle < 4) ? corners.at((handle + 2) % 4) : m_lassoBounds.center();
    m_lassoStartAngle =
        std::atan2(world.y() - m_lassoTransformCenter.y(), world.x() - m_lassoTransformCenter.x());
}

void CanvasWidget::selectTogether(const QString& id, const QPointF& world) {
    if (!hasLassoSelection() || !selectedItemIds().contains(id)) {
        clearSelection();
        expandLassoSelection(id);
        invalidateStaticCache();
        emit stateChanged();
    }
    startSelectionTransform(-1, world);
}

bool CanvasWidget::tryBeginSelectTool(const QPointF& world) {
    if (m_tool != ToolType::Select && !m_touchSelectionActive) {
        return false;
    }
    const double zoom = m_doc.viewport().zoom;
    const double handleTol = (tabletUi() ? 14.0 : 8.0) / zoom;
    const double turnTolPx = tabletUi() ? 18.0 : 12.0;
    const double textTol = (tabletUi() ? 12.0 : 8.0) / zoom;
    if (const auto* selected = std::as_const(*this).findShapeById(m_selectedShapeId);
        selected && isLayerEditable(selected->layerId)) {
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
        if (canTurnShape(*selected) && pointDistance(world, shapeTurnHandle(*selected, zoom, activeFiniteSheetRect())) * zoom <= turnTolPx) {
            m_shapeDragStartWorld = world;
            startShapeEdit(*selected, InteractionMode::ShapeTurn, -1);
            return true;
        }
    }
    const auto& images = m_doc.images();
    for (const auto& image : images) {
        if (image.id != m_selectedImageId || image.isPdfPage || !isLayerEditable(image.layerId)) {
            continue;
        }
        const int handle = hitTestImageHandle(image, world, zoom);
        if (handle >= 0) {
            m_imageDragStartWorld = world;
            startImageEdit(image, handle);
            return true;
        }
    }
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

    // Textos por encima de formas, trazos e imágenes (salvo los tiradores ya activos).
    const auto& texts = m_doc.texts();
    for (qsizetype i = texts.size(); i-- > 0;) {
        const auto& t = texts.at(i);
        if (!isLayerEditable(t.layerId))
            continue;
        const int textHandle = (t.id == m_selectedTextId && !t.locked)
            ? hitTestTextHandle(t, world) : -1;
        if (textHandle >= 0) {
            m_snapshotBeforeTextEdit = currentSnapshot();
            m_textOriginalPos = t.pos;
            m_textOriginalFontSize = t.fontSize;
            m_textOriginalRotation = t.rotationDeg;
            m_textOriginalWrapWidth = t.wrapWidth;
            m_textOriginalBounds = t.bounds;
            m_textOriginalQuad = textOrientedQuad(t);
            const QPointF quadCenter = m_textOriginalQuad.boundingRect().center();
            m_textStartAngle = std::atan2(world.y() - quadCenter.y(), world.x() - quadCenter.x());
            m_textDragStartWorld = world;
            m_textTapEdits = false;
            m_textHandleIndex = textHandle;
            m_mode = InteractionMode::TextMove;
            invalidateStaticCache();
            emit stateChanged();
            return true;
        }
        if (hitTextBody(t, world, textTol)) {
            if (!m_touchSelectionActive)
                return false;
            const bool alreadySelected = (m_selectedTextId == t.id);
            if (!t.groupId.isEmpty()) {
                selectTogether(t.id, world);
                return true;
            }
            if (t.locked) {
                clearSelection();
                m_selectedTextId = t.id;
                m_mode = InteractionMode::None;
                invalidateStaticCache();
                emit stateChanged();
                return true;
            }
            clearSelection();
            m_selectedTextId = t.id;
            m_snapshotBeforeTextEdit = currentSnapshot();
            m_textOriginalPos = t.pos;
            m_textOriginalFontSize = t.fontSize;
            m_textOriginalRotation = t.rotationDeg;
            m_textOriginalWrapWidth = t.wrapWidth;
            m_textOriginalBounds = t.bounds;
            m_textOriginalQuad = textOrientedQuad(t);
            m_textStartAngle = 0.0;
            m_textDragStartWorld = world;
            m_textTapEdits = (alreadySelected && !t.isLatex && !t.locked);
            m_textHandleIndex = -1;
            m_mode = InteractionMode::TextMove;
            invalidateStaticCache();
            emit stateChanged();
            return true;
        }
    }

    const double tolerance = (tabletUi() ? 14.0 : 8.0) / zoom;
    const auto& shapes = m_doc.shapes();
    const auto& strokes = m_doc.strokes();
    auto selectShape = [&](const ShapeItem& shape) {
        if (!shape.groupId.isEmpty() || !shape.shadeBoundary.isEmpty()) {
            selectTogether(shape.id, world);
            return;
        }
        if (m_selectedShapeId != shape.id) {
            clearSelection();
        }
        m_shapeDragStartWorld = world;
        startShapeEdit(shape, InteractionMode::ShapeMove);
    };

    if (const auto* angle = autoAngleAt(world)) {
        selectShape(*angle);
        return true;
    }
    for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
        if (it->kind != ShapeKind::ShadedRegion && isLayerEditable(it->layerId)
            && hitTestShape(*it, world, tolerance)) {
            selectShape(*it);
            return true;
        }
    }
    for (auto it = strokes.crbegin(); it != strokes.crend(); ++it) {
        if (!isLayerEditable(it->layerId) || !hitTestStroke(*it, world, tolerance)) {
            continue;
        }
        if (!it->groupId.isEmpty()) {
            selectTogether(it->id, world);
            return true;
        }
        if (!m_selectedStrokeIds.contains(it->id)) {
            clearSelection();
            m_selectedStrokeIds.insert(it->id);
            m_lassoBounds = computeSelectionBounds(strokes, shapes, m_selectedStrokeIds, {});
            invalidateStaticCache();
            emit stateChanged();
        }
        startSelectionTransform(-1, world);
        return true;
    }
    // Interior taps pick the topmost outline before shaded underlays.
    for (const bool shading : {false, true}) {
        for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
            if ((it->kind == ShapeKind::ShadedRegion) == shading
                && isLayerEditable(it->layerId) && containsShapeInterior(*it, world)) {
                selectShape(*it);
                return true;
            }
        }
    }
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        if (!it->isPdfPage && isLayerEditable(it->layerId)
            && it->rect.contains(unrotateImagePoint(*it, world))) {
            if (!it->groupId.isEmpty()) {
                selectTogether(it->id, world);
                return true;
            }
            clearSelection();
            m_imageDragStartWorld = world;
            startImageEdit(*it);
            return true;
        }
    }
    if (hasLassoSelection() && m_lassoBounds.contains(world)) {
        startSelectionTransform(-1, world);
        return true;
    }

    clearSelection();
    if (m_touchSelectionActive && m_tool != ToolType::Select) {
        invalidateStaticCache();
        emit stateChanged();
        update();
        return true;
    }
    m_mode = InteractionMode::LassoDraw;
    m_lassoRectOrigin = world;
    m_lassoPolygon.append(world);
    update();
    return true;
}

// Tocar dentro del arco elige el ángulo, no la recta que tiene al lado; justo sobre la recta, la recta.
const ShapeItem* CanvasWidget::autoAngleAt(const QPointF& world) const {
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const auto& shapes = m_doc.shapes();
    const ShapeItem* angle = nullptr;
    double nearest = 5.0 / zoom;
    for (const auto& s : shapes) {
        if (s.baseLayer || !isLayerEditable(s.layerId))
            continue;
        if (const double d = autoAngleDistance(s, world); d < nearest) {
            nearest = d;
            angle = &s;
        }
    }
    if (angle && std::any_of(shapes.cbegin(), shapes.cend(), [&](const ShapeItem& s) {
            return s.kind != ShapeKind::ShadedRegion && !isAutoVertexAngle(s) && hitTestShape(s, world, 2.0 / zoom);
        }))
        return nullptr;
    return angle;
}

void CanvasWidget::setTouchSelectionActive(bool active) {
    m_touchSelectionActive = active;
}

bool CanvasWidget::canFingerManipulateSelectionAt(const QPointF& canvasPos) const {
    if (isCroppingImage())
        return true;
    if (!hasSelection())
        return false;
    const QPointF world = screenToWorld(canvasPos);
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const double handleTol = 14.0 / zoom;
    const double turnTolPx = 18.0;
    const double textTol = 12.0 / zoom;

    if (const auto* shape = findShapeById(m_selectedShapeId)) {
        if (hitTestHandle(*shape, world, handleTol) >= 0
            || hitTestResizeHandle(*shape, world, zoom) >= 0
            || (canTurnShape(*shape)
                && pointDistance(world, shapeTurnHandle(*shape, zoom, activeFiniteSheetRect())) * zoom <= turnTolPx)
            || hitTestShape(*shape, world, handleTol)
            || containsShapeInterior(*shape, world)) {
            return true;
        }
    }
    for (const auto& image : m_doc.images()) {
        if (image.id == m_selectedImageId && !image.isPdfPage) {
            if (hitTestImageHandle(image, world, zoom) >= 0
                || image.rect.contains(unrotateImagePoint(image, world))) {
                return true;
            }
        }
    }
    for (const auto& t : m_doc.texts()) {
        if (t.id == m_selectedTextId) {
            if ((!t.locked && hitTestTextHandle(t, world) >= 0)
                || hitTextBody(t, world, textTol)) {
                return true;
            }
        }
    }
    if (hasLassoSelection()) {
        if (hitTestLassoHandle(m_lassoBounds, world, zoom) >= 0 || m_lassoBounds.contains(world))
            return true;
    }
    return false;
}

bool CanvasWidget::touchTapAt(const QPointF& canvasPos) {
    if (m_textEditor) {
        finishTextEditor(true);
        return true;
    }
    if (isCroppingImage())
        return false;

    const QPointF world = screenToWorld(canvasPos);
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const double tol = 14.0 / zoom;
    const double textTol = 12.0 / zoom;

    const auto& texts = m_doc.texts();
    for (qsizetype i = texts.size(); i-- > 0;) {
        const TextItem& t = texts.at(i);
        if (t.id == m_selectedTextId && isLayerEditable(t.layerId) && hitTextBody(t, world, textTol)) {
            if (!t.isLatex && !t.locked)
                beginTextEditAt(canvasPos, world);
            return true;
        }
    }

    auto pickShape = [&](const ShapeItem& s) {
        clearSelection();
        if (!s.groupId.isEmpty() || !s.shadeBoundary.isEmpty())
            expandLassoSelection(s.id);
        else
            m_selectedShapeId = s.id;
    };

    bool selected = false;
    // 1. Textos
    for (qsizetype i = texts.size(); i-- > 0;) {
        const TextItem& t = texts.at(i);
        if (!t.baseLayer && isLayerEditable(t.layerId) && hitTextBody(t, world, textTol)) {
            clearSelection();
            if (!t.groupId.isEmpty())
                expandLassoSelection(t.id);
            else
                m_selectedTextId = t.id;
            selected = true;
            break;
        }
    }
    // 2. Contornos de figuras (sin regiones sombreadas)
    const auto& shapes = m_doc.shapes();
    if (const auto* angle = selected ? nullptr : autoAngleAt(world)) {
        pickShape(*angle);
        selected = true;
    }
    if (!selected) {
        for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
            if (!it->baseLayer && isLayerEditable(it->layerId)
                && it->kind != ShapeKind::ShadedRegion && hitTestShape(*it, world, tol)) {
                pickShape(*it);
                selected = true;
                break;
            }
        }
    }
    // 3. Trazos libres
    if (!selected) {
        const auto& strokes = m_doc.strokes();
        for (auto it = strokes.crbegin(); it != strokes.crend(); ++it) {
            if (isLayerEditable(it->layerId) && hitTestStroke(*it, world, tol)) {
                clearSelection();
                if (!it->groupId.isEmpty()) {
                    expandLassoSelection(it->id);
                } else {
                    m_selectedStrokeIds.insert(it->id);
                    m_lassoBounds = computeSelectionBounds(strokes, shapes, m_selectedStrokeIds, {});
                }
                selected = true;
                break;
            }
        }
    }
    // 4. Interiores de figuras (primero contorno normal, luego sombreados)
    if (!selected) {
        for (const bool shading : {false, true}) {
            for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
                if (!it->baseLayer && isLayerEditable(it->layerId)
                    && (it->kind == ShapeKind::ShadedRegion) == shading
                    && containsShapeInterior(*it, world)) {
                    pickShape(*it);
                    selected = true;
                    break;
                }
            }
            if (selected)
                break;
        }
    }
    // 5. Imágenes (no PDF)
    if (!selected) {
        const auto& images = m_doc.images();
        for (auto it = images.crbegin(); it != images.crend(); ++it) {
            if (!it->isPdfPage && !it->baseLayer && isLayerEditable(it->layerId)
                && it->rect.contains(unrotateImagePoint(*it, world))) {
                clearSelection();
                if (!it->groupId.isEmpty())
                    expandLassoSelection(it->id);
                else
                    m_selectedImageId = it->id;
                selected = true;
                break;
            }
        }
    }

    if (selected) {
        invalidateStaticCache();
        emit stateChanged();
        update();
        return true;
    }
    if (hasSelection()) {
        clearSelection();
        invalidateStaticCache();
        emit stateChanged();
        update();
        return true;
    }
    return false;
}

bool CanvasWidget::isPointInsideSelectionHandlesOrBounds(const QPointF& screenPos) const {
    if (!hasSelection())
        return false;
    if (selectionScreenRect().adjusted(-18.0, -18.0, 18.0, 18.0).contains(screenPos))
        return true;
    const QPointF world = screenToWorld(screenPos);
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    if (const auto* shape = findShapeById(m_selectedShapeId)) {
        if (hitTestHandle(*shape, world, 16.0 / zoom) >= 0 || hitTestResizeHandle(*shape, world, zoom) >= 0)
            return true;
    }
    if (hasLassoSelection() && hitTestLassoHandle(m_lassoBounds, world, zoom) >= 0)
        return true;
    for (const auto& image : m_doc.images()) {
        if (image.id == m_selectedImageId && !image.isPdfPage
            && hitTestImageHandle(image, world, zoom) >= 0) {
            return true;
        }
    }
    return false;
}

bool CanvasWidget::selectAt(const QPointF& world, double tol) {
    // De arriba abajo, igual que se pinta: textos, trazos, figuras e imágenes.
    const auto topmost = [](const auto& items, const auto& touches) {
        const auto it = std::find_if(items.crbegin(), items.crend(), touches);
        return it == items.crend() ? nullptr : &*it;
    };
    QString id, group;
    QString* single = nullptr; // los trazos y los grupos van siempre como conjunto
    if (const TextItem* text = topmost(std::as_const(m_doc.texts()), [&](const TextItem& t) { return isLayerEditable(t.layerId) && hitTextBody(t, world, tol); })) {
        id = text->id, group = text->groupId, single = &m_selectedTextId;
    } else if (const Stroke* stroke = topmost(std::as_const(m_doc.strokes()), [&](const Stroke& s) {
                   return isLayerEditable(s.layerId) && hitTestStroke(s, world, tol); })) {
        id = stroke->id, group = stroke->groupId;
    } else if (const ShapeItem* shape = topmost(std::as_const(m_doc.shapes()), [&](const ShapeItem& s) {
                   return isLayerEditable(s.layerId) && s.kind != ShapeKind::ShadedRegion && (hitTestShape(s, world, tol) || containsShapeInterior(s, world)); })) {
        id = shape->id, group = shape->groupId, single = &m_selectedShapeId;
    } else if (const ImageItem* image = topmost(std::as_const(m_doc.images()), [&](const ImageItem& i) {
                   return !i.isPdfPage && isLayerEditable(i.layerId) && i.rect.contains(unrotateImagePoint(i, world)); })) {
        id = image->id, group = image->groupId, single = &m_selectedImageId;
    }
    if (id.isEmpty())
        return false;
    clearSelection();
    if (single && group.isEmpty())
        *single = id;
    else
        expandLassoSelection(id);
    return true;
}

void CanvasWidget::showSelection() {
    if (m_tool != ToolType::Select)
        m_tool = ToolType::Lasso;
    invalidateStaticCache();
    updateCursorShape();
    emit stateChanged();
    update();
}

void CanvasWidget::selectAll() {
    if (m_mode != InteractionMode::None)
        return;
    if (m_polylineActive)
        finishActivePolyline();
    clearSelection();
    const auto add = [this](const auto& items, QSet<QString>& ids) {
        for (const auto& item : items) {
            if (!isLayerEditable(item.layerId))
                continue;
            if constexpr (requires { item.baseLayer; }) {
                if (item.baseLayer)
                    continue;
            }
            if constexpr (requires { item.isPdfPage; }) {
                if (item.isPdfPage)
                    continue;
            }
            ids.insert(item.id);
        }
    };
    add(std::as_const(m_doc.strokes()), m_selectedStrokeIds);
    add(std::as_const(m_doc.shapes()), m_selectedShapeIds);
    add(std::as_const(m_doc.texts()), m_selectedTextIds);
    add(std::as_const(m_doc.images()), m_selectedImageIds);
    if (selectedItemIds().isEmpty())
        return;
    m_lassoBounds = lassoSelectionBounds();
    showSelection();
}

void CanvasWidget::openContextMenu(const QPointF& screenPos) {
    const QPointF world = screenToWorld(screenPos);
    const bool onSelection = hasSelection()
        && selectionScreenRect().adjusted(-8.0, -8.0, 8.0, 8.0).contains(screenPos);
    if (!onSelection) {
        if (selectAt(world, 8.0 / std::max(0.05, m_doc.viewport().zoom))) {
            showSelection();
        } else {
            if (hasSelection()) {
                clearSelection();
                invalidateStaticCache();
                emit stateChanged();
                update();
            }
            // En cualquier punto de lo marcado para un apunte, no solo en su número.
            const auto& anchors = m_doc.noteAnchors();
            const auto marked = std::find_if(anchors.crbegin(), anchors.crend(), [&](const NoteAnchor& a) { return a.rect.contains(world); });
            if (marked != anchors.crend()) {
                emit noteAnchorMenuRequested(mapToGlobal(screenPos.toPoint()), QString(marked->id));
                return;
            }
        }
    }
    emit contextMenuRequested(mapToGlobal(screenPos.toPoint()), world);
}

BoxSnapContext CanvasWidget::buildBoxSnapContext(const QSet<QString>& excludeShapeIds,
                                                 const QSet<QString>& excludeTextIds,
                                                 const QSet<QString>& excludeImageIds,
                                                 bool bypassSnap) const {
    BoxSnapContext ctx;
    ctx.zoom = std::max(0.05, m_doc.viewport().zoom);
    ctx.options = m_smartGuideOptions;
    ctx.bypassSnap = bypassSnap;
    const QRectF sheet = activeFiniteSheetRect();
    if (!sheet.isEmpty())
        ctx.sheetRect = sheet;

    for (const ShapeItem& s : m_doc.shapes()) {
        if (excludeShapeIds.contains(s.id) || s.kind == ShapeKind::ShadedRegion
            || isAutoVertexAngle(s) || isEdgeMark(s) || isHighlightOverlay(s)) {
            continue;
        }
        const QRectF b = shapeGeometryBounds(s);
        if (b.isValid() && (b.width() > 1.0 || b.height() > 1.0))
            ctx.otherBoxes.append(b);
    }
    for (const TextItem& t : m_doc.texts()) {
        if (excludeTextIds.contains(t.id))
            continue;
        const QRectF b = t.bounds.isValid() ? t.bounds : computeTextWorldBounds(t);
        if (b.isValid() && b.width() > 1.0 && b.height() > 1.0)
            ctx.otherBoxes.append(b);
    }
    for (const ImageItem& img : m_doc.images()) {
        if (img.isPdfPage || excludeImageIds.contains(img.id))
            continue;
        if (img.rect.isValid() && img.rect.width() > 1.0 && img.rect.height() > 1.0)
            ctx.otherBoxes.append(img.rect);
    }
    return ctx;
}

void CanvasWidget::moveImageTransform(const QPointF& world, Qt::KeyboardModifiers mods) {
    m_activeGuides.clear();
    const bool bypass = mods.testFlag(Qt::AltModifier);
    auto& images = m_doc.images();
    images = m_snapshotBeforeImageEdit.images;
    for (auto& image : images) {
        if (image.id != m_selectedImageId || image.isPdfPage || !isLayerEditable(image.layerId)) {
            continue;
        }
        if (m_mode == InteractionMode::ImageMove) {
            const QPointF rawDelta = world - m_imageDragStartWorld;
            const QRectF proposed = m_imageOriginalRect.translated(rawDelta);
            const auto snap = snapMovingBoxWithGuides(
                proposed, buildBoxSnapContext({}, {}, {image.id}, bypass));
            image.rect = proposed.translated(snap.delta);
            m_activeGuides = snap.guides;
        } else if (m_imageHandleIndex == 4) {
            const QPointF center = m_imageOriginalRect.center();
            const double angle = std::atan2(world.y() - center.y(), world.x() - center.x());
            double degrees = m_imageOriginalRotation + qRadiansToDegrees(angle - m_imageStartAngle);
            while (degrees > 180.0)
                degrees -= 360.0;
            while (degrees < -180.0)
                degrees += 360.0;
            if (m_smartGuidesEnabled && m_smartGuideOptions.orthoPerpGuides && !bypass) {
                constexpr double step = 15.0;
                const double snapped = std::round(degrees / step) * step;
                if (std::abs(degrees - snapped) <= 3.0) {
                    degrees = snapped;
                    const double rad = qDegreesToRadians(degrees);
                    const double arm = std::max(45.0, m_imageOriginalRect.width() * 0.55);
                    m_activeGuides = {{
                        center - QPointF(std::cos(rad), std::sin(rad)) * arm,
                        center + QPointF(std::cos(rad), std::sin(rad)) * arm,
                        QStringLiteral("%1°").arg(qRound(degrees)),
                        true,
                        SmartGuideKind::Angle,
                    }};
                }
            }
            image.rotationDeg = degrees;
        } else if (m_imageHandleIndex >= 0 && m_imageHandleIndex < 4) {
            const QVector<QPointF> corners{
                m_imageOriginalRect.topLeft(),
                m_imageOriginalRect.topRight(),
                m_imageOriginalRect.bottomRight(),
                m_imageOriginalRect.bottomLeft(),
            };
            const QPointF anchor = corners.at((m_imageHandleIndex + 2) % 4);
            const QPointF diagonal = corners.at(m_imageHandleIndex) - anchor;
            const double rotRad = qDegreesToRadians(image.rotationDeg);
            const bool rotated = std::abs(image.rotationDeg) > 1e-3;
            QPointF dragDelta = world - m_imageDragStartWorld;
            if (rotated) {
                // Llevar el arrastre al marco local (sin rotar) de la imagen.
                const double c = std::cos(-rotRad), sn = std::sin(-rotRad);
                dragDelta = QPointF(dragDelta.x() * c - dragDelta.y() * sn, dragDelta.x() * sn + dragDelta.y() * c);
            }
            const QPointF target = diagonal + dragDelta;
            const double denominator = diagonal.x() * diagonal.x() + diagonal.y() * diagonal.y();
            const double scale = std::clamp(
                denominator > 1e-10
                    ? (diagonal.x() * target.x() + diagonal.y() * target.y()) / denominator
                    : 1.0,
                0.05,
                20.0);
            const QRectF proposed = QRectF(anchor, anchor + diagonal * scale).normalized();
            if (rotated) {
                // La rotación es alrededor del centro: recolocar para que la esquina opuesta quede fija en pantalla.
                const auto rot = [rotRad](const QPointF& v) {
                    const double c = std::cos(rotRad), sn = std::sin(rotRad);
                    return QPointF(v.x() * c - v.y() * sn, v.x() * sn + v.y() * c);
                };
                const QPointF c0 = m_imageOriginalRect.center();
                const QPointF anchorWorld = c0 + rot(anchor - c0);
                const QPointF newCenter = anchorWorld - rot(anchor - proposed.center());
                image.rect = proposed.translated(newCenter - proposed.center());
                m_activeGuides.clear();
                update();
                return;
            }
            const bool moveLeft = (m_imageHandleIndex == 0 || m_imageHandleIndex == 3);
            const bool moveRight = !moveLeft;
            const bool moveTop = (m_imageHandleIndex == 0 || m_imageHandleIndex == 1);
            const bool moveBottom = !moveTop;
            const auto snap = snapResizedBoxWithGuides(
                proposed, moveLeft, moveRight, moveTop, moveBottom,
                buildBoxSnapContext({}, {}, {image.id}, bypass), false);
            if (snap.snappedX || snap.snappedY) {
                // Conservar la relación de aspecto de la imagen ajustando al eje imantado.
                const double ratio = std::max(1e-4, m_imageOriginalRect.width() / std::max(1e-4, m_imageOriginalRect.height()));
                double newW = snap.snappedX ? snap.rect.width() : snap.rect.height() * ratio;
                double newH = newW / ratio;
                if (snap.snappedY && !snap.snappedX) {
                    newH = snap.rect.height();
                    newW = newH * ratio;
                }
                const double sx = (diagonal.x() >= 0.0) ? newW : -newW;
                const double sy = (diagonal.y() >= 0.0) ? newH : -newH;
                image.rect = QRectF(anchor, anchor + QPointF(sx, sy)).normalized();
                m_activeGuides = snap.guides;
            } else {
                image.rect = proposed;
            }
        }
    }
    update();
}

} // namespace finily
