#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/GeometryEngine.h"
#include "engine/HandwritingRefiner.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/MathEvaluator.h"
#include "engine/MathOcrEngine.h"
#include "engine/MathRenderEngine.h"
#include "engine/OcrModelDownloader.h"
#include "engine/TextOcrEngine.h"
#include "engine/PageLayers.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/SmartCalc.h"
#include "engine/StickerLibrary.h"
#include "engine/SealLibrary.h"
#include "engine/TextEngine.h"
#include "ui/editor/EditorTheme.h"

#include <QBuffer>
#include <QClipboard>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFontMetricsF>
#include <QImageReader>
#include <QMovie>
#include <QGuiApplication>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QMetaObject>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QSizeF>
#include <QUrl>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <thread>

namespace finily {
namespace {
// Grosor del arco de un ángulo automático según el grosor de su figura.
double autoAngleStrokeWidth(double shapeSize) {
    return std::clamp(shapeSize * 0.85, 1.4, 24.0);
}

constexpr auto objectMimeType = "application/x-finily-objects";

QString singleSelectedShapeId(const QString& selectedShapeId, const QSet<QString>& selectedShapeIds) {
    if (!selectedShapeId.isEmpty())
        return selectedShapeId;
    if (selectedShapeIds.size() == 1)
        return *selectedShapeIds.cbegin();
    return {};
}

std::optional<QRectF> selectedObjectBounds(const NotebookDocument& doc,
                                           const ShapeItem* selectedShape,
                                           const QString& selectedImageId,
                                           const QString& selectedTextId) {
    if (selectedShape)
        return selectedShape->bounds;
    if (!selectedImageId.isEmpty()) {
        for (const auto& im : doc.images()) {
            if (im.id == selectedImageId)
                return im.rect;
        }
    }
    if (!selectedTextId.isEmpty()) {
        for (const auto& t : doc.texts()) {
            if (t.id == selectedTextId)
                return t.bounds;
        }
    }
    return std::nullopt;
}

ImageItem makePlacedImage(const QImage& image,
                          const QPointF& centerWorld,
                          const QSize& viewportSize,
                          double zoom) {
    const double visibleW = std::max(240.0, double(viewportSize.width()) / std::max(0.2, zoom));
    const double rawW = double(image.width()) / std::max(1.0, image.devicePixelRatio());
    const double targetW = std::min(visibleW * 0.48, rawW);
    const QSizeF imgSize(targetW, targetW * double(image.height()) / std::max(1, image.width()));
    ImageItem item;
    item.id = freshId();
    item.image = image;
    item.rect = QRectF(centerWorld - QPointF(imgSize.width() / 2.0, imgSize.height() / 2.0), imgSize);
    return item;
}

} // namespace

bool CanvasWidget::hasSelection() const {
    return hasLassoSelection() || hasSelectedShape() || hasSelectedImage()
        || hasSelectedText() || hasPdfRegionSelection();
}

bool CanvasWidget::hasLockableSelection() const {
    return hasSelectedShape() || hasSelectedImage() || hasSelectedText()
        || !m_selectedShapeIds.isEmpty() || !m_selectedImageIds.isEmpty()
        || !m_selectedTextIds.isEmpty();
}

QRectF CanvasWidget::selectionScreenRect() const {
    QRectF worldRect;
    if (hasLassoSelection() && !m_lassoBounds.isEmpty()) {
        worldRect = m_lassoBounds;
    } else if (!m_pdfRegionSelection.isEmpty()) {
        worldRect = m_pdfRegionSelection;
    } else if (const auto b = selectedObjectBounds(m_doc, findShapeById(m_selectedShapeId),
                                                   m_selectedImageId, m_selectedTextId)) {
        worldRect = *b;
    } else if (m_polylineActive && !m_polylineVertices.isEmpty()) {
        worldRect = computeShapeBounds(m_activeShape);
    }
    if (worldRect.isEmpty())
        return {};
    const Viewport& vp = m_doc.viewport();
    const QPointF off(vp.x, vp.y);
    return QRectF(worldRect.topLeft() * vp.zoom + off, worldRect.bottomRight() * vp.zoom + off)
        .normalized();
}

std::optional<ImageItem> CanvasWidget::selectedImage() const {
    QString targetId = m_selectedImageId;
    if (targetId.isEmpty() && m_selectedImageIds.size() == 1 && m_selectedStrokeIds.isEmpty()
        && m_selectedShapeIds.isEmpty() && m_selectedTextIds.isEmpty()) {
        targetId = *m_selectedImageIds.cbegin();
    }
    if (targetId.isEmpty())
        return std::nullopt;
    for (const auto& img : m_doc.images()) {
        if (img.id == targetId && !img.isPdfPage && !img.image.isNull())
            return img;
    }
    return std::nullopt;
}

void CanvasWidget::clearSelection() {
    resetSelectionState();
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::resetSelectionState() {
    clearPenCursor();
    m_selectedTextId.clear();
    m_selectedShapeId.clear();
    m_activeHandleIndex = -1;
    m_selectedStrokeIds.clear();
    m_selectedShapeIds.clear();
    m_selectedTextIds.clear();
    m_selectedImageIds.clear();
    m_linkedPreview = false;
    m_selectedImageId.clear();
    m_lassoPolygon.clear();
    m_pdfRegionSelection = {};
    m_lastPdfLassoRegion = {};
    m_lassoBounds = {};
    m_lassoPreviewDelta = QPointF();
    m_lassoCommittedDelta = QPointF();
    m_lassoHasPartialLinks = false;
    m_lassoHandleIndex = -1;
    m_imageHandleIndex = -1;
    m_cropImageId.clear();
}

QSet<QString> CanvasWidget::selectedItemIds() const {
    auto selected = m_selectedStrokeIds | m_selectedShapeIds | m_selectedTextIds | m_selectedImageIds;
    for (const auto& id : {m_selectedShapeId, m_selectedImageId, m_selectedTextId}) {
        if (!id.isEmpty())
            selected.insert(id);
    }
    return selected;
}

QRectF CanvasWidget::lassoSelectionBounds() const {
    auto bounds = computeSelectionBounds(m_doc.strokes(), m_doc.shapes(),
                                         m_selectedStrokeIds, m_selectedShapeIds);
    auto add = [&](const QRectF& rect) {
        bounds = bounds.isNull() ? rect : bounds.united(rect);
    };
    for (const auto& text : m_doc.texts()) {
        if (m_selectedTextIds.contains(text.id))
            add(text.bounds);
    }
    for (const auto& image : m_doc.images()) {
        if (m_selectedImageIds.contains(image.id))
            add(image.rect);
    }
    return bounds;
}

void CanvasWidget::expandLassoSelection(const QString& seed) {
    auto ids = selectedItemIds();
    if (!seed.isEmpty())
        ids.insert(seed);
    qsizetype previous;
    do {
        previous = ids.size();
        QSet<QString> groups;
        auto collect = [&](const auto& items) {
            for (const auto& item : items) {
                if constexpr (requires { item.baseLayer; }) {
                    if (item.baseLayer)
                        continue;
                }
                if (!isLayerEditable(item.layerId))
                    continue;
                if (ids.contains(item.id) && !item.groupId.isEmpty())
                    groups.insert(item.groupId);
            }
        };
        collect(m_doc.strokes());
        collect(m_doc.shapes());
        collect(m_doc.texts());
        collect(m_doc.images());
        auto add = [&](const auto& items, QSet<QString>& selected) {
            for (const auto& item : items) {
                if constexpr (requires { item.baseLayer; }) {
                    if (item.baseLayer)
                        continue;
                }
                if (!isLayerEditable(item.layerId))
                    continue;
                if (ids.contains(item.id) || (!item.groupId.isEmpty() && groups.contains(item.groupId))) {
                    selected.insert(item.id);
                    ids.insert(item.id);
                }
            }
        };
        add(m_doc.strokes(), m_selectedStrokeIds);
        add(m_doc.shapes(), m_selectedShapeIds);
        add(m_doc.texts(), m_selectedTextIds);
        add(m_doc.images(), m_selectedImageIds);
        for (const auto& shape : std::as_const(m_doc.shapes())) {
            if (!isLayerEditable(shape.layerId) || shape.shadeBoundary.isEmpty())
                continue;
            if (m_selectedShapeIds.contains(shape.id)) {
                for (auto it = shape.shadeBoundary.keyBegin(); it != shape.shadeBoundary.keyEnd(); ++it) {
                    if (const auto* b = std::as_const(*this).findShapeById(*it); b && isLayerEditable(b->layerId))
                        ids.insert(*it);
                }
            } else if (std::all_of(shape.shadeBoundary.keyBegin(), shape.shadeBoundary.keyEnd(),
                                   [&](const QString& bid) { return m_selectedShapeIds.contains(bid); })) {
                m_selectedShapeIds.insert(shape.id);
                ids.insert(shape.id);
            }
        }
    } while (ids.size() != previous);
    // Una vez promovidos a los QSet plurales, evitar doble representación singular+plural.
    m_selectedShapeId.clear();
    m_selectedImageId.clear();
    m_selectedTextId.clear();
    m_lassoBounds = lassoSelectionBounds();
}

int CanvasWidget::selectedElementCount() const {
    const auto ids = selectedItemIds();
    QSet<QString> groups;
    int loose = 0;
    const auto count = [&](const auto& items) {
        for (const auto& item : items) {
            if (!ids.contains(item.id))
                continue;
            if (item.groupId.isEmpty())
                ++loose;
            else
                groups.insert(item.groupId);
        }
    };
    count(m_doc.strokes());
    count(m_doc.shapes());
    count(m_doc.texts());
    count(m_doc.images());
    return loose + int(groups.size());
}

bool CanvasWidget::canUngroupSelection() const {
    const auto ids = selectedItemIds();
    if (ids.isEmpty())
        return false;
    auto grouped = [&](const auto& items) {
        return std::any_of(items.cbegin(), items.cend(), [&](const auto& item) {
            return ids.contains(item.id) && !item.groupId.isEmpty();
        });
    };
    return grouped(m_doc.strokes()) || grouped(m_doc.shapes()) || grouped(m_doc.texts())
        || grouped(m_doc.images());
}

bool CanvasWidget::canGroupSelection() const {
    const auto ids = selectedItemIds();
    if (ids.size() < 2)
        return false;
    QSet<QString> groups;
    auto collect = [&](const auto& items) {
        for (const auto& item : items) {
            if (ids.contains(item.id))
                groups.insert(item.groupId);
        }
    };
    collect(m_doc.strokes());
    collect(m_doc.shapes());
    collect(m_doc.texts());
    collect(m_doc.images());
    return groups.size() > 1 || groups.contains(QString());
}

void CanvasWidget::changeSelectionGroup(bool group) {
    if (m_mode != InteractionMode::None || (group ? !canGroupSelection() : !canUngroupSelection()))
        return;
    pushUndoSnapshot(currentSnapshot());
    const auto ids = selectedItemIds();
    const auto groupId = group ? freshId() : QString();
    auto assign = [&](auto& items) {
        for (auto& item : items) {
            if (ids.contains(item.id))
                item.groupId = groupId;
        }
    };
    assign(m_doc.strokes());
    assign(m_doc.shapes());
    assign(m_doc.texts());
    assign(m_doc.images());
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::groupSelection() {
    changeSelectionGroup(true);
}

void CanvasWidget::ungroupSelection() {
    changeSelectionGroup(false);
}

void CanvasWidget::deleteSelection() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return;
    const auto ids = selectedItemIds();
    if (ids.isEmpty())
        return;
    bool skippedLocked = false;
    for (const auto& s : m_doc.shapes()) {
        if (ids.contains(s.id) && s.locked)
            skippedLocked = true;
    }
    for (const auto& im : m_doc.images()) {
        if (ids.contains(im.id) && im.locked)
            skippedLocked = true;
    }
    for (const auto& t : m_doc.texts()) {
        if (ids.contains(t.id) && t.locked)
            skippedLocked = true;
    }
    const auto original = currentSnapshot();
    const auto strokesBefore = m_doc.strokes().size();
    const auto shapesBefore = m_doc.shapes().size();
    const auto imagesBefore = m_doc.images().size();
    const auto textsBefore = m_doc.texts().size();
    auto selected = [&](const auto& item) {
        return ids.contains(item.id);
    };
    QSet<QString> deletedStrokeIds;
    for (const Stroke& s : m_doc.strokes()) {
        if (selected(s))
            deletedStrokeIds.insert(s.id);
    }
    m_doc.strokes().removeIf(selected);

    QVector<ShapeItem> removed;
    for (const ShapeItem& s : std::as_const(m_doc.shapes()))
        if (!s.locked && selected(s))
            removed.append(s);
    m_doc.shapes().removeIf([&](const ShapeItem& s) { return !s.locked && selected(s); });
    removeOrphanAngles(m_doc.shapes(), removed, m_doc.viewport().zoom);
    m_doc.images().removeIf([&](const ImageItem& image) {
        return !image.isPdfPage && !image.locked && selected(image);
    });
    m_doc.texts().removeIf([&](const TextItem& t) {
        if (t.locked)
            return false;
        if (selected(t))
            return true;
        return t.isCalcResult
            && std::any_of(t.calcSourceStrokeIds.cbegin(), t.calcSourceStrokeIds.cend(),
                           [&](const QString& sid) { return deletedStrokeIds.contains(sid); });
    });
    const bool removedAnything = (m_doc.strokes().size() != strokesBefore
                                  || m_doc.shapes().size() != shapesBefore
                                  || m_doc.images().size() != imagesBefore
                                  || m_doc.texts().size() != textsBefore);
    if (removedAnything) {
        pushUndoSnapshot(original);
        updateShapeLinks(m_doc.shapes(), original.shapes, {});
        saveAutosave();
    }
    if (skippedLocked)
        emit toastRequested(QStringLiteral("Objeto bloqueado · desbloquéalo con el candado"));
    clearSelection();
    emit stateChanged();
}

bool CanvasWidget::isSelectionLocked() const {
    if (const auto* s = findShapeById(m_selectedShapeId))
        return s->locked;
    for (const auto& s : m_doc.shapes()) {
        if (m_selectedShapeIds.contains(s.id) && s.locked)
            return true;
    }
    for (const auto& im : m_doc.images()) {
        if ((im.id == m_selectedImageId || m_selectedImageIds.contains(im.id)) && im.locked)
            return true;
    }
    for (const auto& t : m_doc.texts()) {
        if ((t.id == m_selectedTextId || m_selectedTextIds.contains(t.id)) && t.locked)
            return true;
    }
    return false;
}

void CanvasWidget::toggleLockSelection() {
    const auto ids = selectedItemIds();
    if (!hasLockableSelection())
        return;
    const bool nextLocked = !isSelectionLocked();
    pushUndoSnapshot(currentSnapshot());
    for (auto& s : m_doc.shapes()) {
        // Los ángulos, marcas, resaltados y rellenos propios de una figura se bloquean con ella.
        const bool attachedToSelected = (isAutoVertexAngle(s) || isEdgeMark(s) || isHighlightOverlay(s))
            && !s.attachments.isEmpty()
            && std::any_of(s.attachments.cbegin(), s.attachments.cend(),
                           [&](const ShapeAttachment& att) { return ids.contains(att.targetId); });
        const bool boundedBySelected = s.kind == ShapeKind::ShadedRegion && !s.shadeBoundary.isEmpty()
            && std::all_of(s.shadeBoundary.keyBegin(), s.shadeBoundary.keyEnd(),
                           [&](const QString& bid) { return ids.contains(bid); });
        if (ids.contains(s.id) || attachedToSelected || boundedBySelected)
            s.locked = nextLocked;
    }
    for (auto& im : m_doc.images()) {
        if (ids.contains(im.id) && !im.isPdfPage)
            im.locked = nextLocked;
    }
    for (auto& t : m_doc.texts()) {
        if (ids.contains(t.id))
            t.locked = nextLocked;
    }
    emit toastRequested(nextLocked ? QStringLiteral("Bloqueado") : QStringLiteral("Desbloqueado"));
    saveAutosave();
    emit stateChanged();
}

SelectionStyle CanvasWidget::selectionStyle() const {
    SelectionStyle style;
    if (m_textEditor) {
        style.color = m_textEditor->draft.color;
        return style;
    }
    const auto ids = selectedItemIds();
    auto readStroke = [&](const auto& item) {
        if (!style.color)
            style.color = item.color;
        if (!style.width)
            style.width = item.size;
        if (!style.pattern && int(item.linePattern) <= int(LinePattern::Dotted))
            style.pattern = item.linePattern;
    };
    auto readFill = [&](const ShapeItem& fill) {
        if (!style.fillColor)
            style.fillColor = fill.color;
        if (!style.fillPattern)
            style.fillPattern = fill.shadePattern;
    };
    for (const auto& shape : m_doc.shapes()) {
        if (!ids.contains(shape.id) || shape.locked)
            continue;
        if (shape.kind == ShapeKind::ShadedRegion) {
            readFill(shape);
            continue;
        }
        readStroke(shape);
        if (!style.ending && supportsLineEnding(shape))
            style.ending = shape.lineEnding;
        if (!style.label && hasEditableMeasurementLabel(shape))
            style.label = shape.label;
    }
    for (const auto& stroke : m_doc.strokes()) {
        if (ids.contains(stroke.id))
            readStroke(stroke);
    }
    qsizetype markers = 0;
    for (const auto& stroke : m_doc.strokes()) {
        if (ids.contains(stroke.id) && stroke.tool == ToolType::Highlighter) {
            ++markers;
            // Los antiguos guardan 1.0, que se pinta como 0.24.
            style.opacity = stroke.opacity >= 0.99 ? 0.24 : stroke.opacity;
        }
    }
    if (markers != ids.size())
        style.opacity.reset();
    for (const auto& item : m_doc.texts()) {
        if (!style.color && !item.locked && ids.contains(item.id))
            style.color = item.color;
    }
    return style;
}

// Al arrastrar un deslizador se ve en vivo y al soltar queda un solo paso de «deshacer».
void CanvasWidget::recordStyleStep(bool live) {
    if (!live)
        pushUndoSnapshot(m_styleBefore ? *std::exchange(m_styleBefore, std::nullopt) : currentSnapshot());
    else if (!m_styleBefore)
        m_styleBefore = currentSnapshot();
}

void CanvasWidget::setTextOrSelectionColor(const QColor& color, bool live) {
    if (m_textEditor || hasSelection()) {
        SelectionStyle style;
        // Una zona pintada con el bote no tiene línea: su color es el del relleno.
        const SelectionStyle now = selectionStyle();
        (now.color || !now.fillColor ? style.color : style.fillColor) = color;
        setSelectionStyle(style, live);
        return;
    }
    writeAppSetting(QStringLiteral("text/color"), color.name());
    announceStyle(live);
}

QColor CanvasWidget::textColor() const {
    const QColor last(readAppSetting(QStringLiteral("text/color")).toString());
    return last.isValid() ? resolveAdaptableInkColor(last, isCurrentSheetDark()) : m_color;
}

void CanvasWidget::setSelectionStyle(const SelectionStyle& style, bool live) {
    if (m_textEditor && style.color) {
        m_textEditor->draft.color = *style.color;
        writeAppSetting(QStringLiteral("text/color"), style.color->name());
        m_textEditor->applyTextStyle(m_doc.viewport().zoom, *style.color);
        keepTextEditorInView();
        emit stateChanged();
        update();
        return;
    }
    if (m_mode != InteractionMode::None || m_polylineActive)
        return;
    const auto ids = selectedItemIds();
    if (ids.isEmpty())
        return;
    auto updated = currentSnapshot();
    bool changed = false, sheetTouched = false;
    auto assign = [&](auto& current, const auto& next) {
        if (next && current != *next) {
            current = *next;
            changed = true;
        }
    };
    auto setStroke = [&](auto& item) {
        assign(item.color, style.color);
        assign(item.size, style.width);
        if (style.pattern && item.linePattern != LinePattern::Dimension)
            assign(item.linePattern, style.pattern);
    };
    for (auto& stroke : updated.strokes) {
        if (ids.contains(stroke.id)) {
            setStroke(stroke);
            assign(stroke.opacity, style.opacity);
            stroke.cachedPath = QPainterPath{};
            stroke.cachedOrigin = QPointF{};
            stroke.cachedShapeHash = 0;
            stroke.bounds = computeBounds(stroke.points, strokeBoundsPadding(stroke));
        }
    }
    for (auto& item : updated.texts) {
        if (!item.locked && ids.contains(item.id)) {
            assign(item.color, style.color);
            if (style.color)
                writeAppSetting(QStringLiteral("text/color"), style.color->name());
        }
    }

    for (auto& shape : updated.shapes) {
        if (!ids.contains(shape.id) || shape.locked)
            continue;
        if (shape.kind == ShapeKind::ShadedRegion) {
            assign(shape.color, style.fillColor);
            assign(shape.shadePattern, style.fillPattern);
            continue;
        }
        setStroke(shape);
        if (supportsLineEnding(shape))
            assign(shape.lineEnding, style.ending);
        if (hasEditableMeasurementLabel(shape))
            assign(shape.label, style.label);
        shape.bounds = computeShapeBounds(shape);
    }
    // Los ángulos automáticos siguen el color y grosor de su figura.
    if (style.color || style.width) {
        const double tol = 6.0 / std::max(0.25, m_doc.viewport().zoom);
        QVector<const ShapeItem*> owners;
        for (const auto& shape : updated.shapes) {
            if (ids.contains(shape.id) && !shape.locked && !isAutoVertexAngle(shape)
                && shape.kind != ShapeKind::ShadedRegion)
                owners.append(&shape);
        }
        QVector<std::pair<qsizetype, const ShapeItem*>> targets;
        for (qsizetype m = 0; m < updated.shapes.size(); ++m) {
            const auto& marker = updated.shapes[m];
            if (!isAutoVertexAngle(marker) || marker.locked || marker.vertices.isEmpty())
                continue;
            for (const ShapeItem* owner : owners) {
                if (!marker.attachments.isEmpty()) {
                    if (std::any_of(marker.attachments.cbegin(), marker.attachments.cend(),
                                    [&](const ShapeAttachment& att) { return att.targetId == owner->id; })) {
                        targets.append({m, owner});
                        break;
                    }
                    continue;
                }
                QVector<QPointF> poly = owner->vertices;
                if (owner->kind == ShapeKind::Rectangle && poly.size() == 2) {
                    const QRectF r = QRectF(poly[0], poly[1]).normalized();
                    poly = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
                }
                if (poly.size() >= 3 && std::any_of(poly.cbegin(), poly.cend(), [&](const QPointF& v) {
                        return pointDistance(marker.vertices.front(), v) <= tol;
                    })) {
                    targets.append({m, owner});
                    break;
                }
            }
        }
        for (const auto& [m, owner] : targets) {
            auto& marker = updated.shapes[m];
            if (style.color)
                assign(marker.color, std::optional<QColor>(owner->color));
            if (style.width)
                assign(marker.size, std::optional<double>(autoAngleStrokeWidth(owner->size)));
            marker.bounds = computeShapeBounds(marker);
            sheetTouched = sheetTouched || (!ids.contains(marker.id) && !isAngleAttachedTo(marker, m_selectedShapeIds));
        }
    }
    if (!changed && (live || !m_styleBefore)) // al soltar sí: falta guardar lo que se vio en vivo
        return;
    recordStyleStep(live);
    m_doc.strokes() = std::move(updated.strokes);
    m_doc.shapes() = std::move(updated.shapes);
    m_doc.texts() = std::move(updated.texts);
    m_lassoBounds = lassoSelectionBounds();
    m_moveLayer = {};
    if (sheetTouched)
        invalidateStaticCache();
    else
        update(); // lo elegido se dibuja encima de la hoja guardada: esa no cambia
    if (!live)
        saveAutosave();
    announceStyle(live);
}

void CanvasWidget::duplicateSelection() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return;
    const auto selection = selectedItemIds();
    if (selection.isEmpty())
        return;
    cloneObjects(currentSnapshot(), selection, QPointF(24, 24), hasLassoSelection());
}

void CanvasWidget::cloneObjects(const DocumentSnapshot& base,
                                const QSet<QString>& selection,
                                const QPointF& offset,
                                bool multiple,
                                bool toActiveLayer) {
    if (selection.isEmpty())
        return;
    pushUndoSnapshot(currentSnapshot());
    QHash<QString, QString> copies;
    QHash<QString, QString> groups;
    for (const auto& id : selection)
        copies.insert(id, freshId());
    bool addedDependent = true;
    while (addedDependent) {
        addedDependent = false;
        for (const auto& shape : base.shapes) {
            if (copies.contains(shape.id))
                continue;
            const bool copyShade = !shape.shadeBoundary.isEmpty()
                && std::all_of(shape.shadeBoundary.keyBegin(), shape.shadeBoundary.keyEnd(),
                               [&](const auto& id) { return copies.contains(id); });
            const bool copyAttached = (isAutoVertexAngle(shape) || isEdgeMark(shape) || isHighlightOverlay(shape))
                && !shape.attachments.isEmpty()
                && std::all_of(shape.attachments.cbegin(), shape.attachments.cend(),
                               [&](const ShapeAttachment& att) { return !att.targetId.isEmpty() && copies.contains(att.targetId); });
            if (copyShade || copyAttached) {
                copies.insert(shape.id, freshId());
                addedDependent = true;
            }
        }
    }
    auto identifyCopy = [&](auto& item) {
        item.id = copies.value(item.id);
        item.step = 0;
        if constexpr (requires { item.locked; })
            item.locked = false;
        if (toActiveLayer)
            item.layerId = activeLayerId();
        if (!item.groupId.isEmpty()) {
            if (!groups.contains(item.groupId))
                groups.insert(item.groupId, freshId());
            item.groupId = groups.value(item.groupId);
        }
    };
    QSet<QString> newStrokes;
    QSet<QString> newShapes;
    QSet<QString> newImages;
    QSet<QString> newTexts;
    for (Stroke stroke : base.strokes) {
        if (!copies.contains(stroke.id))
            continue;
        identifyCopy(stroke);
        for (auto& point : stroke.points) {
            point.x += offset.x();
            point.y += offset.y();
        }
        stroke.cachedPath = QPainterPath{};
        stroke.cachedOrigin = QPointF{};
        stroke.cachedShapeHash = 0;
        stroke.bounds = computeBounds(stroke.points, strokeBoundsPadding(stroke));
        newStrokes.insert(stroke.id);
        m_doc.strokes().append(stroke);
    }
    for (ShapeItem shape : base.shapes) {
        if (!copies.contains(shape.id))
            continue;
        const bool selected = selection.contains(shape.id);
        identifyCopy(shape);
        translateShape(shape, offset);
        shape.attachments.removeIf([&](const auto& link) { return !copies.contains(link.targetId); });
        for (auto& link : shape.attachments)
            link.targetId = copies.value(link.targetId);
        QHash<QString, int> boundary;
        for (auto it = shape.shadeBoundary.cbegin(); it != shape.shadeBoundary.cend(); ++it) {
            if (copies.contains(it.key()))
                boundary.insert(copies.value(it.key()), it.value());
        }
        if (boundary.size() != shape.shadeBoundary.size())
            boundary.clear();
        shape.shadeBoundary = boundary;
        shape.shadeProbe += offset;
        if (selected)
            newShapes.insert(shape.id);
        m_doc.shapes().append(shape);
    }
    for (ImageItem image : base.images) {
        if (image.isPdfPage || !copies.contains(image.id))
            continue;
        identifyCopy(image);
        image.rect.translate(offset);
        newImages.insert(image.id);
        m_doc.images().append(image);
    }
    for (TextItem item : base.texts) {
        if (!copies.contains(item.id))
            continue;
        identifyCopy(item);
        if (!item.calcSourceStrokeIds.isEmpty()) {
            QStringList remapped;
            for (const QString& sid : item.calcSourceStrokeIds) {
                if (copies.contains(sid))
                    remapped.append(copies.value(sid));
            }
            item.calcSourceStrokeIds = std::move(remapped);
        }
        item.pos += offset;
        item.bounds = textBounds(item);
        newTexts.insert(item.id);
        m_doc.texts().append(item);
    }
    clearSelection();
    m_selectedStrokeIds = newStrokes;
    if (!multiple && newShapes.size() == 1 && m_tool == ToolType::Select)
        m_selectedShapeId = *newShapes.cbegin();
    else
        m_selectedShapeIds = newShapes;
    if (!multiple && newImages.size() == 1)
        m_selectedImageId = *newImages.cbegin();
    else
        m_selectedImageIds = newImages;
    if (!multiple && newTexts.size() == 1)
        m_selectedTextId = *newTexts.cbegin();
    else
        m_selectedTextIds = newTexts;
    if (m_tool != ToolType::Select)
        m_tool = ToolType::Lasso;
    m_lassoBounds = lassoSelectionBounds();
    updateCursorShape();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::flipSelectionAxis(bool horizontal) {
    if (m_mode != InteractionMode::None || m_polylineActive || !hasSelection())
        return;
    QSet<QString> shapeIds = m_selectedShapeIds;
    if (!m_selectedShapeId.isEmpty())
        shapeIds.insert(m_selectedShapeId);
    QSet<QString> textIds = m_selectedTextIds;
    if (!m_selectedTextId.isEmpty())
        textIds.insert(m_selectedTextId);
    QSet<QString> imageIds = m_selectedImageIds;
    if (!m_selectedImageId.isEmpty())
        imageIds.insert(m_selectedImageId);

    QRectF bounds = !m_lassoBounds.isEmpty()
        ? m_lassoBounds
        : computeSelectionBounds(m_doc.strokes(), m_doc.shapes(), m_selectedStrokeIds, shapeIds);
    auto addRect = [&](const QRectF& r) {
        if (!r.isEmpty())
            bounds = bounds.isNull() ? r : bounds.united(r);
    };
    if (bounds.isEmpty()) {
        for (const auto& t : m_doc.texts()) {
            if (!t.locked && textIds.contains(t.id))
                addRect(t.bounds);
        }
        for (const auto& img : m_doc.images()) {
            if (!img.locked && imageIds.contains(img.id))
                addRect(img.rect);
        }
    }
    if (bounds.isEmpty())
        return;

    bool hasUnlocked = !m_selectedStrokeIds.isEmpty();
    if (!hasUnlocked) {
        for (const auto& s : m_doc.shapes()) {
            if (shapeIds.contains(s.id) && !s.locked) {
                hasUnlocked = true;
                break;
            }
        }
    }
    if (!hasUnlocked) {
        for (const auto& img : m_doc.images()) {
            if (imageIds.contains(img.id) && !img.isPdfPage && !img.locked) {
                hasUnlocked = true;
                break;
            }
        }
    }
    if (!hasUnlocked) {
        for (const auto& t : m_doc.texts()) {
            if (textIds.contains(t.id) && !t.locked) {
                hasUnlocked = true;
                break;
            }
        }
    }
    if (!hasUnlocked) {
        emit toastRequested(QStringLiteral("Objeto bloqueado · desbloquéalo con el candado"));
        return;
    }

    const QPointF c = bounds.center();
    const auto originalShapes = m_doc.shapes();
    pushUndoSnapshot(currentSnapshot());
    flipSelection(m_doc.strokes(), m_doc.shapes(), m_selectedStrokeIds, shapeIds, bounds, horizontal);

    for (auto& img : m_doc.images()) {
        if (img.locked || img.isPdfPage || !imageIds.contains(img.id))
            continue;
        const QPointF oldCenter = img.rect.center();
        const QPointF newCenter = horizontal
            ? QPointF(2.0 * c.x() - oldCenter.x(), oldCenter.y())
            : QPointF(oldCenter.x(), 2.0 * c.y() - oldCenter.y());
        img.rect.moveCenter(newCenter);
        if (horizontal) {
            img.flippedH = !img.flippedH;
        } else if (!img.image.isNull()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
            img.image = img.image.flipped(Qt::Vertical);
#else
            img.image = img.image.mirrored(false, true);
#endif
            img.pngBytes.clear();
            img.pngKey = 0;
        }
        if (std::abs(img.rotationDeg) > 1e-6)
            img.rotationDeg = -img.rotationDeg;
    }

    for (auto& t : m_doc.texts()) {
        if (t.locked || !textIds.contains(t.id))
            continue;
        const QRectF b = t.bounds.isValid() ? t.bounds : computeTextWorldBounds(t);
        const QPointF oldCenter = b.center();
        const QPointF newCenter = horizontal
            ? QPointF(2.0 * c.x() - oldCenter.x(), oldCenter.y())
            : QPointF(oldCenter.x(), 2.0 * c.y() - oldCenter.y());
        if (std::abs(t.rotationDeg) > 1e-6)
            t.rotationDeg = -t.rotationDeg;
        t.pos += (newCenter - oldCenter);
        t.bounds = computeTextWorldBounds(t);
    }

    if (!shapeIds.isEmpty()) {
        updateShapeLinks(m_doc.shapes(), originalShapes, shapeIds);
        for (const QString& sid : shapeIds) {
            const ShapeItem* oldShape = nullptr;
            for (const auto& s : originalShapes) {
                if (s.id == sid) {
                    oldShape = &s;
                    break;
                }
            }
            if (!oldShape || oldShape->kind == ShapeKind::AngleMarker)
                continue;
            if (const auto* newShape = findShapeById(sid)) {
                syncAutoAnglesAfterShapeChange(*oldShape, *newShape);
            }
        }
    }
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(horizontal ? QStringLiteral("Volteado horizontalmente ✓")
                                   : QStringLiteral("Volteado verticalmente ✓"));
}

void CanvasWidget::flipSelectionHorizontal() {
    flipSelectionAxis(true);
}

void CanvasWidget::flipSelectionVertical() {
    flipSelectionAxis(false);
}

void CanvasWidget::bringSelectionToFront() {
    if (m_mode != InteractionMode::None || m_polylineActive || !hasSelection())
        return;
    const auto ids = selectedItemIds();
    if (ids.isEmpty())
        return;
    pushUndoSnapshot(currentSnapshot());
    auto partitionToBack = [&](auto& vec, auto pred) {
        std::stable_partition(vec.begin(), vec.end(), [&](const auto& item) { return !pred(item); });
    };
    partitionToBack(m_doc.strokes(), [&](const Stroke& s) { return ids.contains(s.id); });
    partitionToBack(m_doc.shapes(), [&](const ShapeItem& s) {
        return s.kind != ShapeKind::ShadedRegion && ids.contains(s.id);
    });
    partitionToBack(m_doc.images(), [&](const ImageItem& im) {
        return !im.isPdfPage && ids.contains(im.id);
    });
    partitionToBack(m_doc.texts(), [&](const TextItem& t) { return ids.contains(t.id); });
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Traído al frente ✓"));
}

void CanvasWidget::sendSelectionToBack() {
    if (m_mode != InteractionMode::None || m_polylineActive || !hasSelection())
        return;
    const auto ids = selectedItemIds();
    if (ids.isEmpty())
        return;
    pushUndoSnapshot(currentSnapshot());
    auto partitionToFront = [&](auto& vec, auto pred) {
        std::stable_partition(vec.begin(), vec.end(), pred);
    };
    partitionToFront(m_doc.strokes(), [&](const Stroke& s) { return ids.contains(s.id); });
    std::stable_partition(m_doc.shapes().begin(), m_doc.shapes().end(), [&](const ShapeItem& s) {
        return s.kind == ShapeKind::ShadedRegion || ids.contains(s.id);
    });
    std::stable_partition(m_doc.shapes().begin(), m_doc.shapes().end(), [](const ShapeItem& s) {
        return s.kind == ShapeKind::ShadedRegion;
    });
    std::stable_partition(m_doc.images().begin(), m_doc.images().end(), [&](const ImageItem& im) {
        return im.isPdfPage || ids.contains(im.id);
    });
    std::stable_partition(m_doc.images().begin(), m_doc.images().end(), [](const ImageItem& im) {
        return im.isPdfPage;
    });
    partitionToFront(m_doc.texts(), [&](const TextItem& t) { return ids.contains(t.id); });
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Enviado al fondo ✓"));
}

bool CanvasWidget::hasSelectedAxes() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const auto* s = findShapeById(id);
    return s && s->kind == ShapeKind::Axes;
}

QString CanvasWidget::selectedAxesFunction() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    if (const auto* s = findShapeById(id); s && s->kind == ShapeKind::Axes)
        return s->label;
    return {};
}

void CanvasWidget::setSelectedAxesFunction(const QString& expr) {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    auto* s = findShapeById(id);
    if (!s || s->kind != ShapeKind::Axes)
        return;
    const QString cleaned = expr.trimmed();
    if (!cleaned.isEmpty() && !isValidMathFunction(cleaned)) {
        emit toastRequested(QStringLiteral("Fórmula no válida (ej: x^2 - 4, sin(x), 2*x + 1)"));
        return;
    }
    if (s->label == cleaned)
        return;
    pushUndoSnapshot(currentSnapshot());
    if (auto* target = findShapeById(id)) {
        target->label = cleaned;
        target->bounds = computeShapeBounds(*target);
    }
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(cleaned.isEmpty() ? QStringLiteral("Función borrada")
                                          : QStringLiteral("Función graficada ✓"));
}

void CanvasWidget::createTableShape(int rows, int cols) {
    if (m_mode != InteractionMode::None)
        return;
    if (m_polylineActive)
        finishActivePolyline();
    rows = std::clamp(rows, 1, 12);
    cols = std::clamp(cols, 1, 12);
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    const QPointF center = screenToWorld(QPointF(width() / 2.0, height() / 2.0));
    const double w = std::clamp(cols * 76.0, 120.0, 720.0);
    const double h = std::clamp(rows * 44.0, 72.0, 520.0);
    ShapeItem table;
    table.id = freshId();
    table.layerId = activeLayerId();
    table.kind = ShapeKind::Rectangle;
    table.color = m_color;
    table.size = m_size;
    table.linePattern = LinePattern::Solid;
    table.closed = true;
    table.label = formatTableSpec(rows, cols);
    table.vertices = {center - QPointF(w / 2.0, h / 2.0), center + QPointF(w / 2.0, h / 2.0)};
    table.bounds = computeShapeBounds(table);
    m_doc.shapes().append(table);
    m_selectedShapeId = table.id;
    m_tool = ToolType::Select;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Tabla %1×%2 creada ✓").arg(rows).arg(cols));
}

bool CanvasWidget::insertStickerTemplate(const QString& stickerId, StickerStyle style, const QPointF* screenDrop) {
    if (m_mode != InteractionMode::None)
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    const auto tpl = findStickerTemplate(stickerId);
    if (!tpl)
        return false;
    const QPointF centerWorld = screenToWorld(screenDrop ? *screenDrop : QPointF(width() * 0.5, height() * 0.5));
    const double scale = std::clamp(1.0 / std::max(0.25, m_doc.viewport().zoom), 0.65, 1.8);
    const InstantiatedSticker inst =
        instantiateSticker(*tpl, centerWorld,
                           effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()), style, scale);
    if (inst.shapes.isEmpty() && inst.strokes.isEmpty() && inst.texts.isEmpty())
        return false;

    appendInstantiated(inst);
    return true;
}

bool CanvasWidget::insertLatexFormula(const QString& latex, const QPointF* screenDrop) {
    if (m_mode != InteractionMode::None)
        return false;
    const QString trimmed = latex.trimmed();
    if (trimmed.isEmpty())
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    finishTextEditor(true);

    initMathRenderer();
    const QPointF centerWorld = screenToWorld(screenDrop ? *screenDrop : QPointF(width() * 0.5, height() * 0.5));
    const double scale = std::clamp(1.0 / std::max(0.25, m_doc.viewport().zoom), 0.7, 1.6);

    TextItem item;
    item.id = freshId();
    item.layerId = activeLayerId();
    item.text = trimmed;
    item.isLatex = true;
    item.fontSize = 32.0 * scale;
    item.color = isCurrentSheetDark() ? QColor(QStringLiteral("#F5F5F7"))
                                      : QColor(QStringLiteral("#1D1D1F"));
    const QSizeF sz = measureLatexFormula(item.text, item.fontSize, true);
    item.pos = centerWorld - QPointF(sz.width() * 0.5, sz.height() * 0.5);
    item.bounds = textBounds(item);

    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    m_doc.texts().append(item);
    m_selectedTextId = item.id;
    m_tool = ToolType::Select;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    update();
    return true;
}

bool CanvasWidget::insertSeal(const QString& text, const QColor& color) {
    if (m_mode != InteractionMode::None)
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    const QPointF centerWorld = screenToWorld(QPointF(width() * 0.5, height() * 0.5));
    const double scale = std::clamp(1.0 / std::max(0.25, m_doc.viewport().zoom), 0.65, 1.8);
    const InstantiatedSticker inst = instantiateSeal(text, color, centerWorld,
                                                     effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()), scale);
    appendInstantiated(inst);
    return true;
}

void CanvasWidget::appendInstantiated(const InstantiatedSticker& inst) {
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    for (auto shape : inst.shapes) {
        shape.layerId = activeLayerId();
        m_doc.shapes().append(shape);
        m_selectedShapeIds.insert(shape.id);
    }
    for (auto stroke : inst.strokes) {
        stroke.layerId = activeLayerId();
        m_doc.strokes().append(stroke);
        m_selectedStrokeIds.insert(stroke.id);
    }
    for (auto text : inst.texts) {
        text.layerId = activeLayerId();
        m_doc.texts().append(text);
        m_selectedTextIds.insert(text.id);
    }
    m_tool = ToolType::Lasso;
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit toastRequested(inst.title + QStringLiteral(" ✓"));
    emit stateChanged();
    update();
}

PageData CanvasWidget::selectedItems() const {
    const auto ids = selectedItemIds();
    PageData copy;
    for (const auto& item : m_doc.strokes()) {
        if (ids.contains(item.id))
            copy.strokes.append(item);
    }
    for (const auto& item : m_doc.shapes()) {
        if (ids.contains(item.id)
            || (!item.shadeBoundary.isEmpty()
                && std::all_of(item.shadeBoundary.keyBegin(), item.shadeBoundary.keyEnd(),
                               [&](const auto& id) { return ids.contains(id); }))) {
            copy.shapes.append(item);
        }
    }
    for (const auto& item : m_doc.images()) {
        if (!item.isPdfPage && ids.contains(item.id))
            copy.images.append(item);
    }
    for (const auto& item : m_doc.texts()) {
        if (ids.contains(item.id))
            copy.texts.append(item);
    }
    return copy;
}

bool CanvasWidget::copySelection() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    const PageData copy = selectedItems();
    if (copy.strokes.isEmpty() && copy.shapes.isEmpty() && copy.images.isEmpty()
        && copy.texts.isEmpty()) {
        return false;
    }
    bool valid = true;
    const auto object = serializePage(copy, valid);
    if (!valid)
        return false;
    auto* data = new QMimeData;
    data->setData(objectMimeType, QJsonDocument(object).toJson(QJsonDocument::Compact));
    QGuiApplication::clipboard()->setMimeData(data);
    emit toastRequested(tr("Selección copiada"));
    return true;
}

void CanvasWidget::cutSelection() {
    if (isSelectionLocked()) {
        emit toastRequested(tr("Desbloquea la selección antes de cortarla"));
        return;
    }
    if (copySelection())
        deleteSelection();
}

bool CanvasWidget::canPaste() {
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    return mime && (mime->hasFormat(objectMimeType) || mime->hasImage() || mime->hasUrls());
}

bool CanvasWidget::placeItems(const PageData& items, const QPointF& center) {
    const DocumentSnapshot source{items.strokes, items.shapes, items.images, items.texts, {}, {}, {}, {}};
    QSet<QString> ids;
    QRectF bounds;
    auto include = [&](const auto& vec, auto extent) {
        for (const auto& item : vec) {
            ids.insert(item.id);
            bounds = bounds.united(extent(item));
        }
    };
    include(items.strokes, [](const auto& item) { return item.bounds; });
    include(items.shapes, [](const auto& item) { return item.bounds; });
    include(items.texts, [](const auto& item) { return item.bounds; });
    include(items.images, [](const auto& item) { return item.rect; });
    if (ids.isEmpty())
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    cloneObjects(source, ids, center - bounds.center(), ids.size() > 1, true);
    return true;
}

// Todo junto y sin nada propio de la página de donde sale: ni capa, ni paso de la clase, ni candado.
bool CanvasWidget::saveSelectionAsSeal() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    PageData copy = selectedItems();
    const QString group = freshId();
    const bool several = copy.strokes.size() + copy.shapes.size() + copy.images.size() + copy.texts.size() > 1;
    const auto clean = [&](auto& items) {
        for (auto& item : items) {
            item.layerId.clear();
            item.step = 0;
            if (several)
                item.groupId = group;
            if constexpr (requires { item.locked; })
                item.locked = false;
        }
    };
    clean(copy.strokes);
    clean(copy.shapes);
    clean(copy.images);
    clean(copy.texts);
    const LayerSlice slice = pageSlices(copy).first();
    if (slice.isEmpty())
        return false;
    bool valid = true;
    const auto object = serializePage(copy, valid);

    const QRectF area = slice.bounds();
    const double scale = std::min(4.0, 360.0 / std::max({1.0, area.width(), area.height()}));
    constexpr double kEdge = 14.0;
    QImage preview((area.size() * scale + QSizeF(2 * kEdge, 2 * kEdge)).toSize(), QImage::Format_ARGB32_Premultiplied);
    preview.fill(Qt::transparent);
    {
        QPainter p(&preview);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        p.setPen(Qt::NoPen);
        p.setBrush(paperColor()); // sobre su papel: una tinta oscura no se vería en el panel oscuro
        p.drawRoundedRect(QRectF(preview.rect()), 24.0, 24.0);
        p.translate(kEdge, kEdge);
        p.scale(scale, scale);
        p.translate(-area.topLeft());
        slice.draw(p, !isCurrentSheetDark());
    }
    const QString base = savedSealsDir() + QStringLiteral("/%1-%2").arg(QDateTime::currentMSecsSinceEpoch(), 14, 10, QLatin1Char('0')).arg(group.left(8));
    QDir().mkpath(savedSealsDir());
    QSaveFile data(base + QStringLiteral(".json"));
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (!valid || !data.open(QIODevice::WriteOnly) || data.write(bytes) != bytes.size() || !data.commit()
        || !preview.save(base + QStringLiteral(".png"))) {
        QFile::remove(base + QStringLiteral(".json"));
        emit toastRequested(tr("No se pudo guardar el sello"));
        return false;
    }
    emit toastRequested(tr("Guardado en tus sellos ✓"));
    return true;
}

bool CanvasWidget::insertSavedSeal(const QString& preview) {
    if (m_mode != InteractionMode::None)
        return false;
    if (!isActiveLayerEditable()) {
        emit toastRequested(tr("La capa activa está oculta o bloqueada"));
        return false;
    }
    QFile file(savedSealData(preview));
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const auto document = QJsonDocument::fromJson(file.readAll());
    return document.isObject() && placeItems(deserializePage(document.object()), screenToWorld(QRectF(rect()).center()));
}

bool CanvasWidget::pasteFromClipboard(std::optional<QPointF> at) {
    if (m_mode != InteractionMode::None)
        return false;
    if (!isActiveLayerEditable()) {
        emit toastRequested(tr("La capa activa está oculta o bloqueada"));
        return false;
    }
    const QPointF place = at.value_or(screenToWorld(QRectF(rect()).center()));
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime && mime->hasFormat(objectMimeType)) {
        const auto document = QJsonDocument::fromJson(mime->data(objectMimeType));
        if (!document.isObject())
            return false;
        return placeItems(deserializePage(document.object()), place);
    }
    const QImage image = QGuiApplication::clipboard()->image();
    if (image.isNull() && mime && mime->hasUrls()) {
        for (const QUrl& url : mime->urls()) {
            const QString local = url.toLocalFile();
            if (local.isEmpty())
                continue;
            if (local.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
                return importPdfFile(local);
            if (importImageFile(local))
                return true;
        }
    }
    if (image.isNull())
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    if (m_tool != ToolType::Select)
        m_tool = ToolType::Lasso;
    ImageItem item = makePlacedImage(
        image, place, size(), m_doc.viewport().zoom);
    item.layerId = activeLayerId();
    m_doc.images().append(item);
    m_selectedImageId = item.id;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Imagen pegada ✓"));
    return true;
}

bool CanvasWidget::importImageFile(const QString& path) {
    if (m_mode != InteractionMode::None)
        return false;
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize source = reader.size();
    if (source.width() > 4096 || source.height() > 4096)
        reader.setScaledSize(source.scaled(4096, 4096, Qt::KeepAspectRatio));
    const QImage image = reader.read();
    if (image.isNull()) {
        emit toastRequested(QStringLiteral("No se pudo abrir la imagen"));
        return false;
    }
    if (m_polylineActive)
        finishActivePolyline();
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    if (m_tool != ToolType::Select)
        m_tool = ToolType::Lasso;
    ImageItem item = makePlacedImage(
        image, screenToWorld(QPointF(width() / 2.0, height() / 2.0)), size(), m_doc.viewport().zoom);
    item.layerId = activeLayerId();
    m_doc.images().append(item);
    m_selectedImageId = item.id;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Imagen insertada ✓"));
    return true;
}

bool CanvasWidget::importPdfFile(const QString& path, bool newNotebook) {
    if (m_mode != InteractionMode::None)
        return false;
    const auto imported = importPdfPages(path, 0.0);
    if (imported.isEmpty()) {
        emit toastRequested(tr("No se pudo importar el PDF"));
        return false;
    }
    if (!preparePageChange())
        return false;
    if (newNotebook)
        newDocument();
    m_doc.insertPdfPages(imported, true);
    afterPageLoaded(true);
    emit toastRequested(tr("PDF importado · %1 páginas").arg(imported.size()));
    return true;
}

ShapeFamily CanvasWidget::selectedShapeFamily(int* outVariant) const {
    if (outVariant)
        *outVariant = 0;
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* shape = id.isEmpty() ? nullptr : findShapeById(id);
    return shape ? classifyShapeFamily(*shape, outVariant) : ShapeFamily::None;
}

bool CanvasWidget::selectedShapeIsDimension() const {
    const ShapeItem* shape = findShapeById(singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds));
    return shape && shape->kind == ShapeKind::Line && shape->linePattern == LinePattern::Dimension;
}

void CanvasWidget::setSelectedLineEnding(LineEnding ending, bool dimension) {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return;
    ShapeItem* shape = findShapeById(singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds));
    if (!shape || shape->locked || !(supportsLineEnding(*shape) || selectedShapeIsDimension()))
        return;
    LinePattern pattern = shape->linePattern;
    if (dimension && shape->kind == ShapeKind::Line)
        pattern = LinePattern::Dimension;
    else if (pattern == LinePattern::Dimension)
        pattern = LinePattern::Solid;
    if (shape->lineEnding == ending && shape->linePattern == pattern)
        return;
    pushUndoSnapshot(currentSnapshot());
    shape->lineEnding = ending;
    shape->linePattern = pattern;
    shape->bounds = computeShapeBounds(*shape);
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

bool CanvasWidget::applySelectedShapeVariant(ShapeFamily family, int variant) {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    if (id.isEmpty())
        return false;
    auto& shapes = m_doc.shapes();
    qsizetype found = -1;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        if (shapes.at(i).id == id) {
            found = i;
            break;
        }
    }
    if (found < 0 || shapes.at(found).locked)
        return false;
    const ShapeItem oldShape = shapes.at(found);
    ShapeItem updated = oldShape;
    const bool frees = classifyShapeFamily(oldShape) == family
        && ((family == ShapeFamily::Quad && variant == kFreeQuad) || (family == ShapeFamily::Polygon && variant == kFreePolygon));
    if (frees) { // «Libre»: se queda como está y cada vértice va por su cuenta
        if (oldShape.kind == ShapeKind::Rectangle)
            updated.vertices = getShapeHandles(oldShape);
        updated.kind = ShapeKind::Polyline;
        updated.closed = true;
        updated.shapeVariant = variant;
        updated.bounds = computeShapeBounds(updated);
    } else if (!morphShapeToVariant(updated, family, variant)) {
        return false;
    }
    const DocumentSnapshot before = currentSnapshot();
    shapes[found] = updated;
    updateShapeLinks(shapes, before.shapes, {id});
    syncAutoAnglesAfterShapeChange(oldShape, updated);
    pushUndoSnapshot(before);
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    return true;
}

void CanvasWidget::syncAutoAnglesAfterShapeChange(const ShapeItem& oldShape, const ShapeItem& newShape) {
    auto polyFor = [](const ShapeItem& sh) {
        QVector<QPointF> p = sh.vertices;
        if (sh.kind == ShapeKind::Rectangle && p.size() == 2) {
            const QRectF r = QRectF(p[0], p[1]).normalized();
            p = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
        }
        return p;
    };
    const QVector<QPointF> oldPoly = polyFor(oldShape);
    if (oldPoly.size() < 3)
        return;

    const double zoom = std::max(0.25, m_doc.viewport().zoom);
    const double tol = 6.0 / zoom;
    double savedArm = 70.0 / zoom;
    QSet<QString> oldAngleIds;
    for (const ShapeItem& s : m_doc.shapes()) {
        if (!isAutoVertexAngle(s) || s.vertices.isEmpty())
            continue;
        bool match = false;
        if (!s.attachments.isEmpty()) {
            match = std::any_of(s.attachments.cbegin(), s.attachments.cend(),
                                [&](const ShapeAttachment& att) { return att.targetId == oldShape.id; });
        } else {
            for (const QPointF& v : oldPoly) {
                if (pointDistance(s.vertices.front(), v) <= tol) {
                    match = true;
                    break;
                }
            }
        }
        if (match) {
            oldAngleIds.insert(s.id);
            if (s.vertices.size() >= 2) {
                const double d = pointDistance(s.vertices[0], s.vertices[1]);
                if (d > 1e-3)
                    savedArm = d;
            }
        }
    }
    if (oldAngleIds.isEmpty())
        return;

    m_doc.shapes().removeIf([&](const ShapeItem& s) { return oldAngleIds.contains(s.id); });
    m_selectedShapeIds.subtract(oldAngleIds);

    const QVector<QPointF> newPoly = polyFor(newShape);
    if (newPoly.size() < 3)
        return;

    const qsizetype n = newPoly.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QPointF prev = newPoly[(i - 1 + n) % n];
        const QPointF curr = newPoly[i];
        const QPointF next = newPoly[(i + 1) % n];
        const double l1 = pointDistance(curr, prev);
        const double l2 = pointDistance(curr, next);
        if (l1 < 1e-3 || l2 < 1e-3)
            continue;
        const double arm = std::min({savedArm, l1 * 0.45, l2 * 0.45});
        ShapeItem marker;
        marker.id = freshId();
        marker.layerId = newShape.layerId.isEmpty() ? activeLayerId() : newShape.layerId;
        marker.kind = ShapeKind::AngleMarker;
        marker.label = autoVertexAngleLabel();
        marker.closed = false;
        marker.color = newShape.color;
        marker.size = autoAngleStrokeWidth(newShape.size);
        marker.opacity = newShape.opacity;
        const qsizetype prevEdge = (i - 1 + n) % n;
        const qsizetype nextEdge = i;
        marker.attachments = {
            ShapeAttachment{0, newShape.id, int(nextEdge), 0.0},
            ShapeAttachment{1, newShape.id, int(prevEdge), std::clamp(1.0 - arm / l1, 0.05, 0.99)},
            ShapeAttachment{2, newShape.id, int(nextEdge), std::clamp(arm / l2, 0.01, 0.95)},
        };
        marker.attachmentsKnown = true;
        marker.vertices = {
            curr,
            curr + ((prev - curr) / l1) * arm,
            curr + ((next - curr) / l2) * arm
        };
        marker.bounds = computeShapeBounds(marker);
        m_doc.shapes().append(std::move(marker));
    }
}

double CanvasWidget::selectedCircleSweepDegrees() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* shape = id.isEmpty() ? nullptr : findShapeById(id);
    if (!shape)
        return 360.0;
    if (shape->kind == ShapeKind::Sector && shape->vertices.size() >= 3) {
        const QPointF c = shape->vertices[0];
        const QPointF r1 = shape->vertices[1] - c;
        const QPointF r2 = shape->vertices[2] - c;
        const double a1 = std::atan2(-r1.y(), r1.x());
        const double a2 = std::atan2(-r2.y(), r2.x());
        double deg = (a2 - a1) * 180.0 / M_PI;
        while (deg <= 0.0)
            deg += 360.0;
        while (deg > 360.0)
            deg -= 360.0;
        return std::clamp(deg, 15.0, 360.0);
    }
    return 360.0;
}

bool CanvasWidget::setSelectedCircleSweepDegrees(double degrees) {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    if (id.isEmpty())
        return false;
    auto& shapes = m_doc.shapes();
    qsizetype found = -1;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        if (shapes.at(i).id == id) {
            found = i;
            break;
        }
    }
    if (found < 0 || shapes.at(found).locked)
        return false;
    ShapeItem updated = shapes.at(found);
    if (updated.kind != ShapeKind::Circle && updated.kind != ShapeKind::Sector
        && updated.kind != ShapeKind::Ellipse) {
        return false;
    }
    QPointF center;
    double rad = 40.0;
    double startAngle = 0.0;
    if ((updated.kind == ShapeKind::Circle || updated.kind == ShapeKind::Sector)
        && updated.vertices.size() >= 2) {
        center = updated.vertices[0];
        const QPointF ray = updated.vertices[1] - center;
        rad = std::max(4.0, std::hypot(ray.x(), ray.y()));
        startAngle = std::atan2(-ray.y(), ray.x());
    } else if (updated.vertices.size() >= 2) {
        const QRectF r = QRectF(updated.vertices[0], updated.vertices[1]).normalized();
        center = r.center();
        rad = std::max(4.0, (r.width() + r.height()) * 0.25);
    } else {
        return false;
    }
    const double clamped = std::clamp(degrees, 15.0, 360.0);
    if (clamped >= 359.0) {
        updated.kind = ShapeKind::Circle;
        updated.closed = true;
        updated.vertices = {center, center + QPointF(rad * std::cos(startAngle), -rad * std::sin(startAngle))};
    } else {
        const double endAngle = startAngle + clamped * M_PI / 180.0;
        updated.kind = ShapeKind::Sector;
        updated.closed = true;
        updated.vertices = {
            center,
            center + QPointF(rad * std::cos(startAngle), -rad * std::sin(startAngle)),
            center + QPointF(rad * std::cos(endAngle), -rad * std::sin(endAngle)),
        };
    }
    updated.bounds = computeShapeBounds(updated);
    const DocumentSnapshot before = currentSnapshot();
    shapes[found] = std::move(updated);
    updateShapeLinks(shapes, before.shapes, {id});
    pushUndoSnapshot(before);
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    return true;
}

bool CanvasWidget::selectedShapeHasAngles() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* base = id.isEmpty() ? nullptr : findShapeById(id);
    if (!base)
        return false;
    QVector<QPointF> poly = base->vertices;
    if (base->kind == ShapeKind::Rectangle && poly.size() == 2) {
        const QRectF r = QRectF(poly[0], poly[1]).normalized();
        poly = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    }
    if (poly.size() < 3)
        return false;
    const double tol = 6.0 / std::max(0.25, m_doc.viewport().zoom);
    for (const ShapeItem& s : m_doc.shapes()) {
        if (!isAutoVertexAngle(s) || s.vertices.isEmpty())
            continue;
        for (const QPointF& v : poly) {
            if (pointDistance(s.vertices.front(), v) <= tol)
                return true;
        }
    }
    return false;
}

// Los arcos de una figura van juntos: tirar de cualquiera cambia el tamaño de todos.
void CanvasWidget::resizeAutoAngles(const ShapeItem& dragged, const QPointF& world) {
    if (dragged.attachments.size() < 3 || dragged.vertices.size() < 3)
        return;
    const QString parentId = dragged.attachments.first().targetId;
    const double zoom = std::max(0.25, m_doc.viewport().zoom);
    // En proporción a donde se agarró: sirve igual tirando del arco que de dentro.
    const QPointF apex = dragged.vertices.first();
    const double grabbed = std::max(4.0 / zoom, pointDistance(apex, m_shapeDragStartWorld));
    const double arm = std::max(30.0 / zoom, pointDistance(apex, dragged.vertices[1]) * pointDistance(apex, world) / grabbed);
    auto& shapes = m_doc.shapes();
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        if (shapes[i].locked || !isAutoVertexAngle(shapes[i]) || shapes[i].attachments.size() < 3
            || shapes[i].attachments.first().targetId != parentId)
            continue;
        ShapeItem resized = shapes[i];
        if (setAutoAngleArm(resized, shapes, arm))
            shapes[i] = resized;
    }
}

bool CanvasWidget::toggleSelectedShapeAngles() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* base = id.isEmpty() ? nullptr : findShapeById(id);
    if (!base || base->locked)
        return false;

    QVector<QPointF> poly = base->vertices;
    if (base->kind == ShapeKind::Rectangle && poly.size() == 2) {
        const QRectF r = QRectF(poly[0], poly[1]).normalized();
        poly = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    }
    if (poly.size() < 3)
        return false;

    const double tol = 6.0 / std::max(0.25, m_doc.viewport().zoom);
    QSet<QString> existingIds;
    for (const ShapeItem& s : m_doc.shapes()) {
        if (!isAutoVertexAngle(s) || s.vertices.isEmpty())
            continue;
        bool match = false;
        if (!s.attachments.isEmpty()) {
            match = std::any_of(s.attachments.cbegin(), s.attachments.cend(),
                                [&](const ShapeAttachment& att) { return att.targetId == base->id; });
        } else {
            for (const QPointF& v : poly) {
                if (pointDistance(s.vertices.front(), v) <= tol) {
                    match = true;
                    break;
                }
            }
        }
        if (match)
            existingIds.insert(s.id);
    }

    if (!existingIds.isEmpty()) {
        pushUndoSnapshot(currentSnapshot());
        m_doc.shapes().removeIf([&](const ShapeItem& s) { return existingIds.contains(s.id); });
        m_selectedShapeIds.subtract(existingIds);
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        return true;
    }

    QVector<ShapeItem> added;
    const qsizetype n = poly.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QPointF prev = poly[(i - 1 + n) % n];
        const QPointF curr = poly[i];
        const QPointF next = poly[(i + 1) % n];
        const double l1 = pointDistance(curr, prev);
        const double l2 = pointDistance(curr, next);
        if (l1 < 1e-3 || l2 < 1e-3)
            continue;
        const double arm = std::min({70.0 / std::max(0.25, m_doc.viewport().zoom), l1 * 0.45, l2 * 0.45});
        ShapeItem marker;
        marker.id = freshId();
        marker.layerId = base->layerId.isEmpty() ? activeLayerId() : base->layerId;
        marker.kind = ShapeKind::AngleMarker;
        marker.label = autoVertexAngleLabel();
        marker.closed = false;
        marker.color = base->color;
        marker.size = autoAngleStrokeWidth(base->size);
        marker.opacity = base->opacity;
        const qsizetype prevEdge = (i - 1 + n) % n;
        const qsizetype nextEdge = i;
        marker.attachments = {
            ShapeAttachment{0, base->id, int(nextEdge), 0.0},
            ShapeAttachment{1, base->id, int(prevEdge), std::clamp(1.0 - arm / l1, 0.05, 0.99)},
            ShapeAttachment{2, base->id, int(nextEdge), std::clamp(arm / l2, 0.01, 0.95)},
        };
        marker.attachmentsKnown = true;
        marker.vertices = {
            curr,
            curr + ((prev - curr) / l1) * arm,
            curr + ((next - curr) / l2) * arm
        };
        marker.bounds = computeShapeBounds(marker);
        added.append(std::move(marker));
    }
    if (added.isEmpty())
        return false;
    pushUndoSnapshot(currentSnapshot());
    m_doc.shapes().append(added);
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    return true;
}

bool CanvasWidget::insertStickerFile(const QString& filePath) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    const QByteArray bytes = file.readAll();
    if (bytes.isEmpty())
        return false;

    QBuffer probe;
    probe.setData(bytes);
    probe.open(QIODevice::ReadOnly);
    QImageReader reader(&probe);
    reader.setAutoTransform(true);
    const bool isAnim = reader.supportsAnimation() && reader.imageCount() > 1;
    const QImage firstFrame = reader.read();
    if (firstFrame.isNull())
        return false;

    finishTextEditor(true);
    clearSelection();
    const Viewport& vp = m_doc.viewport();
    const double zoom = std::max(0.05, vp.zoom);
    const QPointF centerWorld = screenToWorld(QPointF(width() * 0.52, height() * 0.50));
    const double maxSide = 180.0 / zoom;
    const double aspect = double(firstFrame.width()) / std::max(1, firstFrame.height());
    double w = maxSide;
    double h = maxSide;
    if (aspect >= 1.0)
        h = maxSide / aspect;
    else
        w = maxSide * aspect;

    ImageItem item;
    item.id = freshId();
    item.layerId = activeLayerId();
    item.rect = QRectF(centerWorld.x() - w * 0.5, centerWorld.y() - h * 0.5, w, h);
    item.image = firstFrame;
    item.isSticker = true;
    item.stickerSourcePath = filePath;
    if (isAnim)
        item.animatedBytes = bytes;

    pushUndoSnapshot(currentSnapshot());
    m_doc.images().append(item);
    m_selectedImageId = item.id;
    m_tool = ToolType::Select;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    return true;
}

bool CanvasWidget::selectedImageIsSticker() const {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == targetId)
            return img.isSticker;
    }
    return false;
}

bool CanvasWidget::selectedImageIsFavoriteSticker() const {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == targetId && !img.stickerSourcePath.isEmpty()) {
            const QStringList favs = readAppSetting(QStringLiteral("stickers/favorites")).toStringList();
            return favs.contains(img.stickerSourcePath);
        }
    }
    return false;
}

bool CanvasWidget::hasSelectedHighlighter() const {
    const auto& strokes = m_doc.strokes();
    return std::any_of(strokes.cbegin(), strokes.cend(), [this](const Stroke& s) {
        return s.tool == ToolType::Highlighter && m_selectedStrokeIds.contains(s.id);
    });
}

bool CanvasWidget::selectedImageRounded() const {
    const QString id = m_selectedImageId.isEmpty() && m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : m_selectedImageId;
    const auto& images = m_doc.images();
    return std::any_of(images.cbegin(), images.cend(), [&](const ImageItem& i) { return i.id == id && i.rounded; });
}

void CanvasWidget::toggleSelectedImageRounded() {
    const QString id = m_selectedImageId.isEmpty() && m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : m_selectedImageId;
    for (ImageItem& img : m_doc.images()) {
        if (img.id != id || img.isPdfPage || img.locked)
            continue;
        pushUndoSnapshot(currentSnapshot());
        img.rounded = !img.rounded;
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        return;
    }
}

double CanvasWidget::selectedImageOpacity() const {
    const QString id = m_selectedImageId.isEmpty() && m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : m_selectedImageId;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == id && !img.isPdfPage)
            return std::clamp(img.opacity, 0.10, 1.0);
    }
    return 1.0;
}

void CanvasWidget::setSelectedImageOpacity(double opacity, bool live) {
    const QString id = m_selectedImageId.isEmpty() && m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : m_selectedImageId;
    const double clamped = std::clamp(opacity, 0.10, 1.0);
    qsizetype hit = -1;
    const auto& list = m_doc.images();
    for (qsizetype i = 0; i < list.size(); ++i) {
        if (list.at(i).id == id && !list.at(i).isPdfPage && !list.at(i).locked) {
            hit = i;
            break;
        }
    }
    if (hit < 0)
        return;
    if (!live)
        pushUndoSnapshot(currentSnapshot());
    // Indexar después de pushUndoSnapshot para que Qt separe la copia COW antes de mutar.
    m_doc.images()[hit].opacity = clamped;
    invalidateStaticCache();
    if (!live)
        saveAutosave();
    update();
    if (!live)
        emit stateChanged();
    else
        emit styleSliding();
}

void CanvasWidget::toggleSelectedImageFavoriteSticker() {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == targetId && !img.stickerSourcePath.isEmpty()) {
            QStringList favs = readAppSetting(QStringLiteral("stickers/favorites")).toStringList();
            if (favs.contains(img.stickerSourcePath)) {
                favs.removeAll(img.stickerSourcePath);
                emit toastRequested(QStringLiteral("Quitado de favoritos"));
            } else {
                favs.prepend(img.stickerSourcePath);
                emit toastRequested(QStringLiteral("Guardado en favoritos"));
            }
            writeAppSetting(QStringLiteral("stickers/favorites"), favs);
            emit stateChanged();
            return;
        }
    }
}

bool CanvasWidget::selectedImageIsAnimated() const {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == targetId)
            return !img.animatedBytes.isEmpty();
    }
    return false;
}

bool CanvasWidget::selectedImageAnimatedPaused() const {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == targetId)
            return img.animatedPaused;
    }
    return false;
}

void CanvasWidget::toggleSelectedImageAnimatedPaused() {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return;
    for (ImageItem& img : m_doc.images()) {
        if (img.id == targetId && !img.animatedBytes.isEmpty()) {
            img.animatedPaused = !img.animatedPaused;
            if (auto it = m_animatedPlayers.find(img.id); it != m_animatedPlayers.end() && it->movie) {
                it->movie->setPaused(img.animatedPaused);
                if (img.animatedPaused) {
                    const QImage cur = it->movie->currentImage();
                    if (!cur.isNull())
                        img.image = cur;
                }
            }
            m_doc.markDirty(); // el estado de pausa se guarda en el archivo
            invalidateStaticCache();
            saveAutosave();
            update();
            emit stateChanged();
            return;
        }
    }
}

namespace {

int clampedEnumValue(int value, int maxValue) {
    return (value >= 0 && value <= maxValue) ? value : 0;
}

} // namespace

InlineTextState CanvasWidget::inlineTextState() const {
    InlineTextState st;
    // Últimos valores usados (fuente / tamaño / estilo / effects) como punto de
    // partida para el texto nuevo y para la cápsula C3 cuando no hay selección.
    auto settings = appSettings();
    st.fontFamilyIndex = std::clamp(settings->value(QStringLiteral("text/fontFamily"), 0).toInt(), 0, 9);
    st.fontSize = std::clamp(settings->value(QStringLiteral("text/fontSize"), 22.0).toDouble(), 10.0, 180.0);
    st.bold = settings->value(QStringLiteral("text/bold"), false).toBool();
    st.italic = settings->value(QStringLiteral("text/italic"), false).toBool();
    st.align = TextAlign(clampedEnumValue(settings->value(QStringLiteral("text/align"), 0).toInt(), 2));
    st.listKind = TextListKind(clampedEnumValue(settings->value(QStringLiteral("text/list"), 0).toInt(), 2));
    st.effect = TextEffect(clampedEnumValue(settings->value(QStringLiteral("text/fx"), 0).toInt(), 5));
    const QColor savedEffect(settings->value(QStringLiteral("text/fxColor")).toString());
    if (savedEffect.isValid())
        st.effectColor = savedEffect;

    if (m_textEditor) {
        st.active = true;
        st.fontFamilyIndex = m_textEditor->draft.fontFamilyIndex;
        st.fontSize = m_textEditor->draft.fontSize;
        st.bold = m_textEditor->draft.bold;
        st.italic = m_textEditor->draft.italic;
        st.align = m_textEditor->draft.align;
        st.listKind = m_textEditor->draft.listKind;
        st.effect = m_textEditor->draft.effect;
        st.effectColor = m_textEditor->draft.effectColor;
        st.baseLayer = m_textEditor->draft.baseLayer;
        st.isLatex = m_textEditor->draft.isLatex;
        st.screenRect = m_textEditor->geometry();
        return st;
    }
    const QString tid = !m_selectedTextId.isEmpty()
        ? m_selectedTextId
        : (m_selectedTextIds.size() == 1 ? *m_selectedTextIds.cbegin() : QString());
    if (!tid.isEmpty()) {
        for (const TextItem& item : m_doc.texts()) {
            if (item.id == tid) {
                st.active = false;
                st.fontFamilyIndex = item.fontFamilyIndex;
                st.fontSize = item.fontSize;
                st.bold = item.bold;
                st.italic = item.italic;
                st.align = item.align;
                st.listKind = item.listKind;
                st.effect = item.effect;
                st.effectColor = item.effectColor;
                st.baseLayer = item.baseLayer;
                st.isLatex = item.isLatex;
                return st;
            }
        }
    }
    return st;
}

bool CanvasWidget::setInlineTextStyle(int familyIdx, double fontSize, bool bold, bool italic) {
    const int fam = std::clamp(familyIdx, 0, int(bundledFonts().size()) - 1);
    const double sz = std::clamp(fontSize, 2.0, 200.0);
    if (m_textEditor) {
        if (!m_textEditor->draft.isLatex) {
            m_lastTextFontSize = sz;
            writeAppSetting(QStringLiteral("text/fontFamily"), fam);
            writeAppSetting(QStringLiteral("text/fontSize"), sz);
            writeAppSetting(QStringLiteral("text/bold"), bold);
            writeAppSetting(QStringLiteral("text/italic"), italic);
            m_textEditor->draft.fontFamilyIndex = fam;
            m_textEditor->draft.bold = bold;
            m_textEditor->draft.italic = italic;
        }
        m_textEditor->draft.fontSize = sz;
        if (!m_textEditor->draft.isLatex) {
            m_textEditor->applyTextStyle(m_doc.viewport().zoom, m_textEditor->draft.color);
        }
        keepTextEditorInView();
        emit stateChanged();
        update();
        return true;
    }
    QSet<QString> ids = m_selectedTextIds;
    if (!m_selectedTextId.isEmpty())
        ids.insert(m_selectedTextId);
    if (ids.isEmpty()) {
        m_lastTextFontSize = sz;
        writeAppSetting(QStringLiteral("text/fontFamily"), fam);
        writeAppSetting(QStringLiteral("text/fontSize"), sz);
        writeAppSetting(QStringLiteral("text/bold"), bold);
        writeAppSetting(QStringLiteral("text/italic"), italic);
        emit stateChanged();
        return false;
    }
    bool touched = false;
    bool anyPlainText = false;
    DocumentSnapshot before = currentSnapshot();
    for (TextItem& item : m_doc.texts()) {
        if (!ids.contains(item.id) || item.locked)
            continue;
        if (!item.isLatex) {
            item.fontFamilyIndex = fam;
            item.bold = bold;
            item.italic = italic;
            anyPlainText = true;
        }
        item.fontSize = sz;
        item.bounds = computeTextWorldBounds(item);
        touched = true;
    }
    if (anyPlainText) {
        m_lastTextFontSize = sz;
        writeAppSetting(QStringLiteral("text/fontFamily"), fam);
        writeAppSetting(QStringLiteral("text/fontSize"), sz);
        writeAppSetting(QStringLiteral("text/bold"), bold);
        writeAppSetting(QStringLiteral("text/italic"), italic);
    }
    if (!touched)
        return false;
    pushUndoSnapshot(before);
    m_lassoBounds = lassoSelectionBounds();
    update();
    saveAutosave();
    emit stateChanged();
    return true;
}

void CanvasWidget::insertLatexFormulaAtCenter() {
    if (m_mode != InteractionMode::None)
        return;
    finishTextEditor(true);
    clearSelection();
    const QPointF centerScreen(width() * 0.5, height() * 0.48);
    const QPointF centerWorld = screenToWorld(centerScreen);
    TextItem draft;
    draft.id = freshId();
    draft.layerId = activeLayerId();
    draft.pos = centerWorld;
    draft.color = m_color;
    draft.fontSize = 32.0;
    draft.isLatex = true;
    const QPointF anchorScreen(std::max(24.0, centerScreen.x() - 130.0),
                               std::max(84.0, centerScreen.y() - 18.0));
    openInlineTextEditor(draft, anchorScreen, {});
}

void CanvasWidget::editSelectedLatexFormula() {
    if (m_mode != InteractionMode::None)
        return;
    const QString tid = !m_selectedTextId.isEmpty()
        ? m_selectedTextId
        : (m_selectedTextIds.size() == 1 ? *m_selectedTextIds.cbegin() : QString());
    if (tid.isEmpty())
        return;
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == tid) {
            if (item.locked) {
                emit toastRequested(QStringLiteral("Fórmula bloqueada · desbloquéala con el candado"));
                return;
            }
            const Viewport& vp = m_doc.viewport();
            const QPointF anchorScreen = item.pos * vp.zoom + QPointF(vp.x, vp.y);
            openInlineTextEditor(item, anchorScreen, item.id);
            return;
        }
    }
}

void CanvasWidget::copySelectedLatex() {
    const QString tid = !m_selectedTextId.isEmpty()
        ? m_selectedTextId
        : (m_selectedTextIds.size() == 1 ? *m_selectedTextIds.cbegin() : QString());
    if (tid.isEmpty())
        return;
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == tid) {
            if (QClipboard* cb = QGuiApplication::clipboard())
                cb->setText(item.text);
            emit toastRequested(QStringLiteral("LaTeX copiado ✓"));
            return;
        }
    }
}

bool CanvasWidget::isPresentationDocument() const {
    return m_doc.documentKind() == DocumentKind::Presentation
        || m_doc.pageFormat() == PageFormat::Slide16x9;
}

void CanvasWidget::clearPendingHandwriting() {
    if (m_hwAutoTimer)
        m_hwAutoTimer->stop();
    m_hwPendingStrokeIds.clear();
    m_hwPendingBounds = {};
    m_hwPendingEpoch = 0;
    m_hwPendingPage = -1;
}

void CanvasWidget::flushPendingHandwritingParagraph() {
    if (m_hwAutoTimer)
        m_hwAutoTimer->stop();
    if (m_hwPendingStrokeIds.isEmpty())
        return;
    if (m_hwPendingEpoch != m_doc.sessionEpoch() || m_hwPendingPage != m_doc.currentPageIndex()) {
        clearPendingHandwriting();
        return;
    }
    if (m_hwBusy && m_hwConfig.mode == HandwritingMode::Font) {
        if (m_hwAutoTimer)
            m_hwAutoTimer->start(150);
        return;
    }
    QSet<QString> ids;
    ids.reserve(m_hwPendingStrokeIds.size());
    for (const QString& id : std::as_const(m_hwPendingStrokeIds))
        ids.insert(id);
    clearPendingHandwriting();
    runHandwritingBeautify(ids, true);
}

bool CanvasWidget::beautifySelectedStrokes() {
    if (m_mode != InteractionMode::None || m_selectedStrokeIds.isEmpty())
        return false;
    runHandwritingBeautify(m_selectedStrokeIds, false);
    return true;
}

QRect CanvasWidget::hwTransitionScreenRect() const {
    if (m_hwTransition.worldBounds.isEmpty())
        return rect();
    const Viewport& vp = m_doc.viewport();
    const QPointF offset(vp.x, vp.y);
    return QRectF(m_hwTransition.worldBounds.topLeft() * vp.zoom + offset,
                  m_hwTransition.worldBounds.bottomRight() * vp.zoom + offset)
        .adjusted(-32, -32, 32, 32)
        .toAlignedRect()
        .intersected(rect());
}

void CanvasWidget::finishHandwritingTransition(bool applyRepaint) {
    if (m_hwTransitionAnim)
        m_hwTransitionAnim->stop();
    if (!m_hwTransition.active)
        return;
    const QRect dirty = hwTransitionScreenRect();
    m_hwTransition = {};
    invalidateStaticCache();
    if (applyRepaint) {
        if (!dirty.isEmpty())
            update(dirty);
        else
            update();
    }
}

void CanvasWidget::startHandwritingFontTransition(QVector<Stroke> fromStrokes,
                                                    const QSet<QString>& newTextIds,
                                                    const QRectF& worldBounds) {
    if (!m_hwTransitionAnim || (fromStrokes.isEmpty() && newTextIds.isEmpty())) {
        invalidateStaticCache();
        return;
    }
    finishHandwritingTransition(false);
    m_hwTransition.active = true;
    m_hwTransition.isStrokeMorph = false;
    m_hwTransition.progress = 0.0;
    m_hwTransition.fromStrokes = std::move(fromStrokes);
    m_hwTransition.toStrokes.clear();
    m_hwTransition.hiddenTextIds = newTextIds;
    m_hwTransition.hiddenStrokeIds.clear();
    m_hwTransition.worldBounds = worldBounds;
    invalidateStaticCache();
    m_hwTransitionAnim->start();
}

void CanvasWidget::startHandwritingMorphTransition(QVector<Stroke> fromStrokes,
                                                     QVector<Stroke> toStrokes,
                                                     const QRectF& worldBounds) {
    if (!m_hwTransitionAnim || fromStrokes.isEmpty() || toStrokes.isEmpty()) {
        invalidateStaticCache();
        return;
    }
    finishHandwritingTransition(false);
    m_hwTransition.active = true;
    m_hwTransition.isStrokeMorph = true;
    m_hwTransition.progress = 0.0;
    m_hwTransition.fromStrokes = std::move(fromStrokes);
    m_hwTransition.toStrokes = std::move(toStrokes);
    m_hwTransition.hiddenTextIds.clear();
    m_hwTransition.hiddenStrokeIds.clear();
    for (const Stroke& s : m_hwTransition.toStrokes)
        m_hwTransition.hiddenStrokeIds.insert(s.id);
    m_hwTransition.worldBounds = worldBounds;
    invalidateStaticCache();
    m_hwTransitionAnim->start();
}

void CanvasWidget::runHandwritingBeautify(const QSet<QString>& ids, bool isAuto) {
    if (ids.isEmpty())
        return;

    const double worldPerPx = 1.0 / std::max(0.2, m_doc.viewport().zoom);
    const double paperStep = m_hwConfig.snapToPaperLines ? currentPaperLineStepWorld() : 0.0;
    auto applyPolish = [this, &ids, isAuto, paperStep, worldPerPx]() {
        HandwritingRefinerOptions opts;
        opts.preserveNaturalSlant = true;
        opts.snapToPaperLines = m_hwConfig.snapToPaperLines && paperStep > 0.0;
        opts.paperStepWorld = paperStep;
        opts.skipDrawings = isAuto;
        opts.worldPerScreenPx = worldPerPx;
        QVector<Stroke> updated = m_doc.strokes();
        if (!refineHandwritingStrokes(updated, ids, opts))
            return;
        QVector<Stroke> fromStrokes;
        QVector<Stroke> toStrokes;
        QRectF worldBounds;
        const auto& origStrokes = m_doc.strokes();
        for (qsizetype i = 0; i < origStrokes.size() && i < updated.size(); ++i) {
            if (!ids.contains(origStrokes[i].id))
                continue;
            fromStrokes.append(origStrokes[i]);
            toStrokes.append(updated[i]);
            const QRectF fb = origStrokes[i].bounds;
            const QRectF tb = updated[i].bounds;
            worldBounds = worldBounds.isEmpty() ? fb.united(tb) : worldBounds.united(fb).united(tb);
        }
        pushUndoSnapshot(currentSnapshot());
        m_doc.strokes() = std::move(updated);
        if (!isAuto)
            clearSelection();
        saveAutosave();
        emit stateChanged();
        startHandwritingMorphTransition(std::move(fromStrokes), std::move(toStrokes), worldBounds);
    };

    if (m_hwConfig.mode == HandwritingMode::PolishStrokes) {
        applyPolish();
        return;
    }

    auto& ocr = TextOcrEngine::instance();
    QString rtErr;
    if (!ocr.isRuntimeAvailable(&rtErr)) {
        if (!m_hwOcrUnavailableNotified) {
            m_hwOcrUnavailableNotified = true;
            emit toastRequested(QStringLiteral("Motor de fuentes no disponible: puliendo tus trazos"));
        }
        applyPolish();
        return;
    }

    if (!ocr.isModelReady()) {
        auto& downloader = OcrModelDownloader::instance();
        if (!isAuto)
            m_pendingHwManualIds = ids;
        if (!downloader.isDownloading(OcrModelPack::TextLatin))
            downloader.ensureModelDownloaded(OcrModelPack::TextLatin);
        else if (!isAuto)
            emit toastRequested(QStringLiteral("Descargando motor de letra bonita…"));
        if (isAuto)
            applyPolish();
        return;
    }

    if (m_hwBusy) {
        if (!isAuto)
            emit toastRequested(QStringLiteral("Ya hay una corrección en curso…"));
        return;
    }

    QVector<Stroke> candidateStrokes;
    for (const Stroke& s : m_doc.strokes()) {
        if (ids.contains(s.id))
            candidateStrokes.append(s);
    }
    if (candidateStrokes.isEmpty())
        return;

    const HandwritingBeautifyConfig cfg = m_hwConfig;
    TextOcrOptions opts;
    opts.autoMode = isAuto;
    opts.paperStepWorld = paperStep;
    opts.worldPerScreenPx = worldPerPx;
    opts.skipTrailingEquals = m_smartCalcEnabled;
    const uint64_t expectedEpoch = m_doc.sessionEpoch();
    const int expectedPage = m_doc.currentPageIndex();

    m_hwBusy = true;
    if (!isAuto)
        emit toastRequested(QStringLiteral("Embelleciendo escritura…"));

    QPointer<CanvasWidget> guard(this);
    std::thread([guard,
                 candidateStrokes = std::move(candidateStrokes),
                 ids,
                 cfg,
                 opts,
                 isAuto,
                 expectedEpoch,
                 expectedPage]() mutable {
        const TextOcrResult res =
            TextOcrEngine::instance().recognizeParagraph(candidateStrokes, ids, cfg, opts);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, res, isAuto, expectedEpoch, expectedPage]() {
                if (!guard)
                    return;
                auto commit = std::make_shared<std::function<void(int)>>();
                *commit = [guard, res, isAuto, expectedEpoch, expectedPage, commit](int retries) {
                    if (!guard)
                        return;
                    if (guard->m_doc.sessionEpoch() != expectedEpoch
                        || guard->m_doc.currentPageIndex() != expectedPage) {
                        guard->m_hwBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    if (guard->m_mode != InteractionMode::None || (isAuto && guard->m_textEditor)) {
                        if (retries < 25) {
                            QTimer::singleShot(80, guard, [commit, retries] { (*commit)(retries + 1); });
                            return;
                        }
                        guard->m_hwBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    guard->m_hwBusy = false;
                    guard->touchOcrIdleTimer();
                    if (!res.ok || res.blocks.isEmpty()) {
                        if (!isAuto && !res.error.isEmpty())
                            emit guard->toastRequested(res.error);
                        else if (!isAuto)
                            emit guard->toastRequested(QStringLiteral("No se reconoció texto en la selección"));
                        return;
                    }

                    QHash<QString, QString> strokeLayerById;
                    strokeLayerById.reserve(guard->m_doc.strokes().size());
                    for (const Stroke& s : guard->m_doc.strokes())
                        strokeLayerById.insert(s.id, s.layerId);

                    QVector<TextOcrBlock> validBlocks;
                    QSet<QString> consumedAll;
                    for (const TextOcrBlock& block : res.blocks) {
                        if (block.consumedStrokeIds.isEmpty())
                            continue;
                        const bool allAlive = std::all_of(
                            block.consumedStrokeIds.cbegin(), block.consumedStrokeIds.cend(),
                            [&](const QString& sid) { return strokeLayerById.contains(sid); });
                        if (allAlive) {
                            validBlocks.append(block);
                            consumedAll.unite(block.consumedStrokeIds);
                        }
                    }
                    if (validBlocks.isEmpty())
                        return;

                    QVector<Stroke> outgoingStrokes;
                    QRectF worldBounds;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (consumedAll.contains(s.id)) {
                            outgoingStrokes.append(s);
                            worldBounds = worldBounds.isEmpty() ? s.bounds : worldBounds.united(s.bounds);
                        }
                    }
                    QSet<QString> newTextIds;
                    for (const TextOcrBlock& block : validBlocks) {
                        newTextIds.insert(block.item.id);
                        worldBounds = worldBounds.isEmpty() ? block.item.bounds : worldBounds.united(block.item.bounds);
                    }

                    if (!isAuto)
                        guard->finishTextEditor(true);
                    guard->pushUndoSnapshot(guard->currentSnapshot());
                    guard->m_doc.strokes().removeIf([&](const Stroke& s) {
                        return consumedAll.contains(s.id);
                    });
                    if (guard->m_hwOcrAltEpoch != guard->m_doc.sessionEpoch()) {
                        guard->m_hwOcrAlternatives.clear();
                        guard->m_hwOcrAltOrder.clear();
                        guard->m_hwOcrAltEpoch = guard->m_doc.sessionEpoch();
                    }
                    for (TextOcrBlock block : validBlocks) {
                        QString sourceLayerId = guard->activeLayerId();
                        if (!block.consumedStrokeIds.isEmpty()) {
                            const auto lit = strokeLayerById.constFind(*block.consumedStrokeIds.cbegin());
                            if (lit != strokeLayerById.cend())
                                sourceLayerId = lit.value();
                        }
                        block.item.layerId = sourceLayerId;
                        guard->m_doc.texts().append(block.item);
                        QStringList alts = block.alternatives;
                        if (alts.isEmpty())
                            alts.append(block.item.text);
                        else if (alts.first() != block.item.text) {
                            alts.removeAll(block.item.text);
                            alts.prepend(block.item.text);
                        }
                        guard->m_hwOcrAlternatives.insert(block.item.id, alts);
                        guard->m_hwOcrAltOrder.removeAll(block.item.id);
                        guard->m_hwOcrAltOrder.append(block.item.id);
                        while (guard->m_hwOcrAltOrder.size() > 48) {
                            const QString evicted = guard->m_hwOcrAltOrder.takeFirst();
                            guard->m_hwOcrAlternatives.remove(evicted);
                        }
                    }
                    if (!isAuto) {
                        guard->clearSelection();
                        if (validBlocks.size() == 1)
                            guard->m_selectedTextId = validBlocks.first().item.id;
                    } else if (!guard->m_selectedStrokeIds.isEmpty()) {
                        guard->m_selectedStrokeIds.subtract(consumedAll);
                        guard->m_lassoBounds = guard->hasLassoSelection()
                            ? guard->lassoSelectionBounds()
                            : QRectF();
                    }
                    guard->saveAutosave();
                    emit guard->stateChanged();
                    guard->startHandwritingFontTransition(std::move(outgoingStrokes), newTextIds, worldBounds);
                };
                (*commit)(0);
            },
            Qt::QueuedConnection);
    }).detach();
}

QStringList CanvasWidget::selectedTextAlternatives() const {
    if (m_selectedTextId.isEmpty() || m_doc.sessionEpoch() != m_hwOcrAltEpoch)
        return {};
    const auto it = m_hwOcrAlternatives.constFind(m_selectedTextId);
    if (it == m_hwOcrAlternatives.cend() || it.value().size() <= 1)
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? QStringList{} : it.value();
    }
    return {};
}

QString CanvasWidget::selectedPlainText() const {
    if (m_selectedTextId.isEmpty())
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? QString{} : item.text;
    }
    return {};
}

bool CanvasWidget::selectedTextIsHandwriting() const {
    if (m_selectedTextId.isEmpty() || m_doc.sessionEpoch() != m_hwOcrAltEpoch)
        return false;
    if (!m_hwOcrAlternatives.contains(m_selectedTextId))
        return false;
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return !item.isLatex;
    }
    return false;
}

void CanvasWidget::applySelectedTextAlternative(const QString& newText) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    const QString cleaned = newText.trimmed();
    if (cleaned.isEmpty())
        return;
    finishTextEditor(true);
    for (qsizetype idx = 0; idx < m_doc.texts().size(); ++idx) {
        if (m_doc.texts()[idx].id != m_selectedTextId)
            continue;
        if (m_doc.texts()[idx].isLatex)
            return;
        if (m_doc.texts()[idx].locked) {
            emit toastRequested(QStringLiteral("Texto bloqueado · desbloquéalo con el candado"));
            return;
        }
        if (m_doc.texts()[idx].text.trimmed() == cleaned)
            return;

        pushUndoSnapshot(currentSnapshot());
        TextItem& item = m_doc.texts()[idx]; // Re-fetch after snapshot so Qt detaches safely.
        const QRectF oldBounds = item.bounds.isEmpty() ? computeTextWorldBounds(item) : item.bounds;
        const double oldLeft = oldBounds.left();
        const double oldCenterY = oldBounds.center().y();
        item.text = cleaned;
        const QRectF nextBounds = computeTextWorldBounds(item);
        if (!nextBounds.isEmpty())
            item.pos += QPointF(oldLeft - nextBounds.left(), oldCenterY - nextBounds.center().y());
        item.bounds = computeTextWorldBounds(item);

        if (m_hwOcrAltEpoch == m_doc.sessionEpoch()) {
            auto& alts = m_hwOcrAlternatives[item.id];
            if (!alts.contains(cleaned)) {
                if (alts.size() < 4)
                    alts.append(cleaned);
                else if (!alts.isEmpty())
                    alts.last() = cleaned;
            }
            m_hwOcrAltOrder.removeAll(item.id);
            m_hwOcrAltOrder.append(item.id);
        }

        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

void CanvasWidget::applyHandwritingStyleToSelectedText(int fontIndex) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    const int clamped = std::clamp(fontIndex, 0, int(bundledFonts().size()) - 1);
    finishTextEditor(true);
    for (qsizetype idx = 0; idx < m_doc.texts().size(); ++idx) {
        if (m_doc.texts()[idx].id != m_selectedTextId)
            continue;
        if (m_doc.texts()[idx].isLatex)
            return;
        if (m_doc.texts()[idx].locked) {
            emit toastRequested(QStringLiteral("Texto bloqueado · desbloquéalo con el candado"));
            return;
        }
        if (m_doc.texts()[idx].fontFamilyIndex == clamped)
            return;

        pushUndoSnapshot(currentSnapshot());
        TextItem& item = m_doc.texts()[idx]; // Re-fetch after snapshot so Qt detaches safely.
        constexpr double kRefPx = 64.0;
        const QString firstLine = item.text.section(QLatin1Char('\n'), 0, 0);
        const QString sampleText = firstLine.isEmpty() ? QStringLiteral("Hola") : firstLine;

        QFont oldRefFont = makeCatalogFont(item.fontFamilyIndex, kRefPx, item.bold, item.italic);
        oldRefFont.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF oldFm(oldRefFont);
        QPainterPath oldPath;
        oldPath.addText(QPointF(0.0, oldFm.ascent()), oldRefFont, sampleText);
        const QRectF oldRefRect = oldPath.boundingRect();
        const double oldRefH = std::max(8.0, oldRefRect.height());
        const double oldRefBase = oldRefRect.isEmpty() ? oldFm.ascent() : oldRefRect.bottom();
        const double oldInkH = oldRefH * (item.fontSize / kRefPx);
        const double oldLeft = item.pos.x();
        const double oldBaseline = item.pos.y() + oldRefBase * (item.fontSize / kRefPx);

        QFont newRefFont = makeCatalogFont(clamped, kRefPx, item.bold, item.italic);
        newRefFont.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF newFm(newRefFont);
        QPainterPath newPath;
        newPath.addText(QPointF(0.0, newFm.ascent()), newRefFont, sampleText);
        const QRectF newRefRect = newPath.boundingRect();
        const double newRefH = std::max(8.0, newRefRect.height());
        const double newRefBase = newRefRect.isEmpty() ? newFm.ascent() : newRefRect.bottom();

        item.fontFamilyIndex = clamped;
        item.fontSize = std::clamp((oldInkH / newRefH) * kRefPx, 2.0, 200.0);
        item.pos = QPointF(oldLeft, oldBaseline - newRefBase * (item.fontSize / kRefPx));
        item.bounds = computeTextWorldBounds(item);

        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

void CanvasWidget::clearPendingFormula() {
    if (m_formulaAutoTimer)
        m_formulaAutoTimer->stop();
    m_formulaPendingStrokeIds.clear();
    m_formulaPendingBounds = {};
    m_formulaPendingEpoch = 0;
    m_formulaPendingPage = -1;
}

void CanvasWidget::reconcilePendingAutoInk(const QVector<Stroke>* strokesBeforeErase,
                                           bool restartTimers) {
    QHash<QString, QRectF> liveInk;
    for (const Stroke& s : m_doc.strokes()) {
        if (s.tool == ToolType::Pen || s.tool == ToolType::Ballpoint)
            liveInk.insert(s.id, s.bounds);
    }

    QHash<QString, QRectF> beforeMap;
    QVector<const Stroke*> newFragments;
    if (strokesBeforeErase) {
        beforeMap.reserve(strokesBeforeErase->size());
        for (const Stroke& s : *strokesBeforeErase)
            beforeMap.insert(s.id, s.bounds);
        for (const Stroke& s : m_doc.strokes()) {
            if ((s.tool == ToolType::Pen || s.tool == ToolType::Ballpoint)
                && !beforeMap.contains(s.id)) {
                newFragments.append(&s);
            }
        }
    }

    const auto reconcileList = [&](QVector<QString>& ids,
                                   QRectF& bounds,
                                   uint64_t epoch,
                                   int page,
                                   bool autoOn,
                                   QTimer* timer,
                                   int delayMs,
                                   const auto& clearFn) {
        if (ids.isEmpty())
            return;
        if (epoch != m_doc.sessionEpoch() || page != m_doc.currentPageIndex()) {
            clearFn();
            return;
        }
        QVector<QString> kept;
        kept.reserve(ids.size());
        QSet<QString> keptSet;
        QRectF removedPendingBounds;
        for (const QString& id : std::as_const(ids)) {
            if (liveInk.contains(id)) {
                if (!keptSet.contains(id)) {
                    keptSet.insert(id);
                    kept.append(id);
                }
            } else if (strokesBeforeErase) {
                const auto it = beforeMap.constFind(id);
                if (it != beforeMap.cend() && !it.value().isEmpty()) {
                    removedPendingBounds = removedPendingBounds.isEmpty()
                        ? it.value()
                        : removedPendingBounds.united(it.value());
                }
            }
        }
        if (!removedPendingBounds.isEmpty() && !newFragments.isEmpty()) {
            const QRectF hitZone = removedPendingBounds.adjusted(-4.0, -4.0, 4.0, 4.0);
            for (const Stroke* frag : std::as_const(newFragments)) {
                if (!keptSet.contains(frag->id) && frag->bounds.intersects(hitZone)) {
                    keptSet.insert(frag->id);
                    kept.append(frag->id);
                }
            }
        }
        if (kept.isEmpty()) {
            clearFn();
            return;
        }
        ids = std::move(kept);
        QRectF united;
        for (const QString& id : std::as_const(ids)) {
            const QRectF b = liveInk.value(id);
            if (!b.isEmpty())
                united = united.isEmpty() ? b : united.united(b);
        }
        bounds = united;
        if (timer) {
            if (restartTimers && autoOn)
                timer->start(delayMs);
            else
                timer->stop();
        }
    };

    reconcileList(m_hwPendingStrokeIds, m_hwPendingBounds,
                  m_hwPendingEpoch, m_hwPendingPage,
                  m_hwConfig.autoEnabled, m_hwAutoTimer, 1000,
                  [this] { clearPendingHandwriting(); });
    reconcileList(m_formulaPendingStrokeIds, m_formulaPendingBounds,
                  m_formulaPendingEpoch, m_formulaPendingPage,
                  m_formulaAutoEnabled, m_formulaAutoTimer, 1100,
                  [this] { clearPendingFormula(); });
}

void CanvasWidget::flushPendingFormula() {
    if (m_formulaAutoTimer)
        m_formulaAutoTimer->stop();
    if (m_formulaPendingStrokeIds.isEmpty())
        return;
    if (m_formulaPendingEpoch != m_doc.sessionEpoch() || m_formulaPendingPage != m_doc.currentPageIndex()) {
        clearPendingFormula();
        return;
    }
    if (m_mathOcrBusy || !m_pendingSmartCalcs.isEmpty()) {
        if (m_formulaAutoTimer)
            m_formulaAutoTimer->start(180);
        return;
    }
    QSet<QString> ids;
    ids.reserve(m_formulaPendingStrokeIds.size());
    for (const QString& id : std::as_const(m_formulaPendingStrokeIds))
        ids.insert(id);
    clearPendingFormula();
    runFormulaToLatex(ids, true);
}

void CanvasWidget::convertSelectionToLatex() {
    if (m_mode != InteractionMode::None || m_selectedStrokeIds.isEmpty())
        return;
    runFormulaToLatex(m_selectedStrokeIds, false);
}

void CanvasWidget::runFormulaToLatex(const QSet<QString>& ids, bool isAuto) {
    if (ids.isEmpty())
        return;
    if (m_mathOcrBusy) {
        if (!isAuto)
            emit toastRequested(QStringLiteral("Ya hay un reconocimiento en curso…"));
        return;
    }

    QString err;
    auto& ocr = MathOcrEngine::instance();
    if (!ocr.isRuntimeAvailable(&err)) {
        if (!isAuto)
            emit toastRequested(QStringLiteral("Falta runtime ONNX: ") + err);
        return;
    }
    if (!ocr.isModelReady()) {
        if (!isAuto)
            m_pendingFormulaIds = ids;
        m_pendingMathOcrAfterDownload = !isAuto;
        auto& downloader = OcrModelDownloader::instance();
        if (downloader.isDownloading(OcrModelPack::Math)) {
            if (!isAuto)
                emit toastRequested(QStringLiteral("Descargando modelo matemático…"));
        } else {
            downloader.ensureModelDownloaded(OcrModelPack::Math);
        }
        return;
    }

    const double zoom = std::max(0.2, m_doc.viewport().zoom);
    const double worldPerPx = 1.0 / zoom;
    QVector<Stroke> selectedStrokes;
    QColor inkColor = m_color;
    bool gotColor = false;
    for (const Stroke& s : m_doc.strokes()) {
        if (ids.contains(s.id)) {
            selectedStrokes.append(s);
            if (!gotColor && s.tool != ToolType::Highlighter && s.tool != ToolType::Laser) {
                inkColor = s.color;
                gotColor = true;
            }
        }
    }
    if (selectedStrokes.isEmpty())
        return;

    const QRectF bounds = computeSelectionBounds(m_doc.strokes(), m_doc.shapes(), ids, {});
    if (bounds.isEmpty())
        return;

    if (isAuto) {
        const double maxSpan = std::max(bounds.width(), bounds.height());
        if (maxSpan < 6.0 * worldPerPx)
            return;
        if (selectedStrokes.size() == 1) {
            const double w = bounds.width();
            const double h = bounds.height();
            if ((w > h * 8.0 && w > 140.0 * worldPerPx) || (h > w * 8.0 && h > 140.0 * worldPerPx))
                return;
        }
    }

    // Escalar trazos a píxeles de pantalla para que el OCR sea independiente del zoom.
    QVector<Stroke> scaledStrokes;
    scaledStrokes.reserve(selectedStrokes.size());
    for (const Stroke& s : std::as_const(selectedStrokes)) {
        Stroke scaled = s;
        for (StrokePoint& pt : scaled.points) {
            pt.x *= zoom;
            pt.y *= zoom;
        }
        scaled.size *= zoom;
        scaledStrokes.append(std::move(scaled));
    }

    const QSet<QString> idsToReplace = ids;
    const uint64_t expectedEpoch = m_doc.sessionEpoch();
    const int expectedPage = m_doc.currentPageIndex();

    m_mathOcrBusy = true;
    if (!isAuto)
        emit toastRequested(QStringLiteral("Reconociendo fórmula…"));

    QPointer<CanvasWidget> guard(this);
    std::thread([guard,
                 scaledStrokes = std::move(scaledStrokes),
                 idsToReplace,
                 bounds,
                 inkColor,
                 isAuto,
                 expectedEpoch,
                 expectedPage]() mutable {
        const MathOcrResult res =
            MathOcrEngine::instance().recognizeStrokes(scaledStrokes, idsToReplace);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, res, idsToReplace, bounds, inkColor, isAuto, expectedEpoch, expectedPage]() {
                if (!guard)
                    return;
                auto commit = std::make_shared<std::function<void(int)>>();
                *commit = [guard, res, idsToReplace, bounds, inkColor, isAuto, expectedEpoch, expectedPage, commit](int retries) {
                    if (!guard)
                        return;
                    if (guard->m_doc.sessionEpoch() != expectedEpoch
                        || guard->m_doc.currentPageIndex() != expectedPage) {
                        guard->m_mathOcrBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    if (guard->m_mode != InteractionMode::None || (isAuto && guard->m_textEditor)) {
                        if (retries < 25) {
                            QTimer::singleShot(80, guard, [commit, retries] { (*commit)(retries + 1); });
                            return;
                        }
                        guard->m_mathOcrBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    guard->m_mathOcrBusy = false;
                    guard->touchOcrIdleTimer();
                    if (!res.ok || res.latex.trimmed().isEmpty()) {
                        if (!isAuto) {
                            emit guard->toastRequested(
                                res.error.isEmpty()
                                    ? QStringLiteral("No se pudo reconocer la fórmula")
                                    : res.error);
                        }
                        return;
                    }
                    // Confirmar que TODOS los trazos siguen presentes en la página antes de reemplazar.
                    QVector<Stroke> outgoingStrokes;
                    QRectF worldBounds;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (idsToReplace.contains(s.id)) {
                            outgoingStrokes.append(s);
                            worldBounds = worldBounds.isEmpty() ? s.bounds : worldBounds.united(s.bounds);
                        }
                    }
                    if (outgoingStrokes.isEmpty() || outgoingStrokes.size() != idsToReplace.size())
                        return;

                    if (!isAuto)
                        guard->finishTextEditor(true);
                    const QString sourceLayerId = outgoingStrokes.first().layerId;
                    const QString latex = res.latex.trimmed();
                    const QSizeF refSz = measureLatexFormula(latex, 32.0, true);
                    double fittedFontSize = 32.0;
                    if (refSz.isValid() && refSz.height() > 4.0) {
                        const double byH = 32.0 * (bounds.height() / refSz.height());
                        const double byW = (refSz.width() > 4.0)
                            ? 32.0 * (bounds.width() / refSz.width())
                            : byH;
                        fittedFontSize = std::clamp(std::min(byH, byW * 1.05), 2.0, 140.0);
                    }

                    TextItem formula;
                    formula.id = freshId();
                    formula.text = latex;
                    formula.color = inkColor;
                    formula.fontSize = fittedFontSize;
                    formula.isLatex = true;
                    const QSizeF finalSz = measureLatexFormula(latex, fittedFontSize, true);
                    if (finalSz.isValid() && finalSz.width() > 0.0 && finalSz.height() > 0.0) {
                        formula.pos = QPointF(bounds.center().x() - finalSz.width() * 0.5,
                                              bounds.center().y() - finalSz.height() * 0.5);
                    } else {
                        formula.pos = bounds.topLeft();
                    }
                    formula.bounds = computeTextWorldBounds(formula);
                    worldBounds = worldBounds.isEmpty() ? formula.bounds : worldBounds.united(formula.bounds);

                    guard->pushUndoSnapshot(guard->currentSnapshot());
                    guard->m_doc.strokes().removeIf([&](const Stroke& s) {
                        return idsToReplace.contains(s.id);
                    });
                    formula.layerId = sourceLayerId;
                    guard->m_doc.texts().append(formula);

                    // Guardar alternativas OCR normalizadas (únicas, máximo 4) ligadas al id de la fórmula.
                    QStringList alts;
                    auto appendUnique = [&alts](const QString& raw) {
                        const QString cleaned = raw.trimmed();
                        if (cleaned.isEmpty() || alts.size() >= 4)
                            return;
                        if (!alts.contains(cleaned))
                            alts.append(cleaned);
                    };
                    appendUnique(latex);
                    for (const QString& cand : res.candidates)
                        appendUnique(cand);

                    if (guard->m_latexOcrAltEpoch != guard->m_doc.sessionEpoch()) {
                        guard->m_latexOcrAlternatives.clear();
                        guard->m_latexOcrAltOrder.clear();
                        guard->m_latexOcrAltEpoch = guard->m_doc.sessionEpoch();
                    }
                    if (alts.size() > 1) {
                        guard->m_latexOcrAlternatives.insert(formula.id, alts);
                        guard->m_latexOcrAltOrder.removeAll(formula.id);
                        guard->m_latexOcrAltOrder.append(formula.id);
                        while (guard->m_latexOcrAltOrder.size() > 24) {
                            const QString evicted = guard->m_latexOcrAltOrder.takeFirst();
                            guard->m_latexOcrAlternatives.remove(evicted);
                        }
                    }

                    if (!isAuto) {
                        guard->clearSelection();
                        guard->m_selectedTextId = formula.id;
                        emit guard->toastRequested(
                            QStringLiteral("Fórmula LaTeX lista (%1 ms) ✓").arg(res.elapsedMs));
                    } else if (!guard->m_selectedStrokeIds.isEmpty()) {
                        guard->m_selectedStrokeIds.subtract(idsToReplace);
                        guard->m_lassoBounds = guard->hasLassoSelection()
                            ? guard->lassoSelectionBounds()
                            : QRectF();
                    }
                    guard->saveAutosave();
                    emit guard->stateChanged();
                    guard->startHandwritingFontTransition(std::move(outgoingStrokes), {formula.id}, worldBounds);
                };
                (*commit)(0);
            },
            Qt::QueuedConnection);
    }).detach();
}

QStringList CanvasWidget::selectedLatexAlternatives() const {
    if (m_selectedTextId.isEmpty() || m_doc.sessionEpoch() != m_latexOcrAltEpoch)
        return {};
    const auto it = m_latexOcrAlternatives.constFind(m_selectedTextId);
    if (it == m_latexOcrAlternatives.cend() || it.value().size() <= 1)
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId) {
            if (!item.isLatex)
                return {};
            if (!it.value().contains(item.text.trimmed()))
                return {};
            return it.value();
        }
    }
    return {};
}

QString CanvasWidget::selectedLatexText() const {
    if (m_selectedTextId.isEmpty())
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? item.text : QString();
    }
    return {};
}

void CanvasWidget::applySelectedLatexAlternative(const QString& newLatex) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    const QString cleaned = newLatex.trimmed();
    if (cleaned.isEmpty())
        return;
    finishTextEditor(true);
    for (qsizetype idx = 0; idx < m_doc.texts().size(); ++idx) {
        if (m_doc.texts()[idx].id != m_selectedTextId)
            continue;
        if (!m_doc.texts()[idx].isLatex)
            return;
        if (m_doc.texts()[idx].locked) {
            emit toastRequested(QStringLiteral("Fórmula bloqueada · desbloquéala con el candado"));
            return;
        }
        if (m_doc.texts()[idx].text.trimmed() == cleaned)
            return;

        MathOcrEngine::recordUserCorrection(m_doc.texts()[idx].text, cleaned);

        pushUndoSnapshot(currentSnapshot());
        TextItem& item = m_doc.texts()[idx]; // Re-fetch after snapshot so Qt detaches safely.
        const QRectF oldBounds = item.bounds.isEmpty() ? computeTextWorldBounds(item) : item.bounds;
        const QPointF oldCenter = oldBounds.center();
        item.text = cleaned;
        const QRectF nextBounds = computeTextWorldBounds(item);
        if (!nextBounds.isEmpty())
            item.pos += (oldCenter - nextBounds.center());
        item.bounds = computeTextWorldBounds(item);

        if (m_latexOcrAltEpoch != m_doc.sessionEpoch()) {
            m_latexOcrAlternatives.clear();
            m_latexOcrAltOrder.clear();
            m_latexOcrAltEpoch = m_doc.sessionEpoch();
        }
        auto& alts = m_latexOcrAlternatives[item.id];
        if (!alts.contains(cleaned)) {
            if (alts.size() < 4)
                alts.append(cleaned);
            else if (!alts.isEmpty())
                alts.last() = cleaned;
        }
        m_latexOcrAltOrder.removeAll(item.id);
        m_latexOcrAltOrder.append(item.id);
        while (m_latexOcrAltOrder.size() > 24) {
            const QString evicted = m_latexOcrAltOrder.takeFirst();
            m_latexOcrAlternatives.remove(evicted);
        }

        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

namespace {

double colorLuminance(const QColor& c) {
    return 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue();
}

double colorDistance(const QColor& a, const QColor& b) {
    const double dr = a.red() - b.red();
    const double dg = a.green() - b.green();
    const double db = a.blue() - b.blue();
    return std::sqrt(2.0 * dr * dr + 4.0 * dg * dg + 3.0 * db * db);
}

// Elige un color de acento claramente distinto al de la tinta del usuario y con
// buen contraste sobre el fondo del lienzo (claro u oscuro).
QColor smartCalcResultColor(const QColor& inkColor, const QColor& bgColor) {
    const bool isDark = colorLuminance(bgColor) < 140.0;
    const QVector<QColor> candidates = isDark
        ? QVector<QColor>{QColor(QStringLiteral("#38bdf8")), // Celeste luminoso
                          QColor(QStringLiteral("#fde047")), // Amarillo academia
                          QColor(QStringLiteral("#4ade80")), // Verde menta
                          QColor(QStringLiteral("#f472b6"))} // Rosa coral
        : QVector<QColor>{QColor(QStringLiteral("#0f766e")), // Teal académico
                          QColor(QStringLiteral("#2563eb")), // Azul vivo
                          QColor(QStringLiteral("#7c3aed")), // Violeta
                          QColor(QStringLiteral("#be123c"))}; // Carmesí

    const double bgLum = colorLuminance(bgColor);
    for (const QColor& c : candidates) {
        const double distInk = inkColor.isValid() ? colorDistance(c, inkColor) : 999.0;
        const double contrastBg = std::abs(colorLuminance(c) - bgLum);
        if (distInk >= 135.0 && contrastBg >= 65.0)
            return c;
    }

    QColor best = candidates.front();
    double bestScore = -1.0;
    for (const QColor& c : candidates) {
        const double distInk = inkColor.isValid() ? colorDistance(c, inkColor) : 999.0;
        const double contrastBg = std::abs(colorLuminance(c) - bgLum);
        const double score = std::min(distInk, contrastBg * 2.5);
        if (score > bestScore) {
            bestScore = score;
            best = c;
        }
    }
    return best;
}

} // namespace

void CanvasWidget::runSmartCalcIfEquals() {
    if (!m_smartCalcEnabled)
        return;

    QVector<Stroke> strokes;
    strokes.reserve(m_doc.strokes().size());
    for (const Stroke& s : m_doc.strokes()) {
        if (isLayerVisible(s.layerId))
            strokes.append(s);
    }
    // Los umbrales del detector están en px de pantalla: con zoom alto la tinta
    // mide muy poco en unidades del documento.
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const double worldPerPx = 1.0 / zoom;
    const EqualsSignMatch eq = detectEqualsSign(strokes, worldPerPx);
    if (!eq.found) {
        // Solo logueamos si el último trazo parece una raya horizontal, para no inundar.
        if (!strokes.isEmpty() && strokes.last().points.size() >= 2) {
            const auto& pts = strokes.last().points;
            const double dx = pts.last().x - pts.first().x;
            const double dy = pts.last().y - pts.first().y;
            const double chord = std::hypot(dx, dy);
            const double angleDeg = chord > 0.0
                ? std::atan2(std::abs(dy), std::abs(dx)) * 180.0 / 3.14159265358979323846
                : 180.0;
            if (chord >= 6.0 * worldPerPx && angleDeg <= 28.0)
                qInfo() << "SmartCalc: '=' rechazado:" << eq.rejectReason;
        }
        return;
    }

    // Excluir trazos de operaciones ya resueltas para que dos cálculos en la misma
    // fila horizontal no se mezclen al escribir uno junto a otro.
    QSet<QString> alreadySolvedIds;
    for (const TextItem& item : m_doc.texts()) {
        if (!item.isCalcResult)
            continue;
        for (const QString& sid : item.calcSourceStrokeIds)
            alreadySolvedIds.insert(sid);
    }
    const CalcExpressionGroup group = groupExpressionLeftOf(strokes, eq, alreadySolvedIds, worldPerPx);
    if (!group.found) {
        qInfo() << "SmartCalc: no hay expresión a la izquierda del '=' (bounds" << eq.bounds << ")";
        return;
    }
    qInfo() << "SmartCalc: grupo" << group.strokeIds.size() << "trazos, bounds" << group.bounds
            << "lineHeight" << group.lineHeight;

    auto& ocr = MathOcrEngine::instance();
    QString err;
    if (!ocr.isRuntimeAvailable(&err)) {
        qInfo() << "SmartCalc: runtime ONNX no disponible:" << err;
        if (!m_smartCalcOcrWarningShown) {
            m_smartCalcOcrWarningShown = true;
            emit toastRequested(QStringLiteral("Calculadora: falta runtime ONNX: ") + err);
        }
        return;
    }
    if (!ocr.isModelReady()) {
        auto& downloader = OcrModelDownloader::instance();
        if (!downloader.isDownloading(OcrModelPack::Math)) {
            downloader.ensureModelDownloaded(OcrModelPack::Math);
        } else if (!m_smartCalcOcrWarningShown) {
            m_smartCalcOcrWarningShown = true;
            emit toastRequested(QStringLiteral("Descargando modelo matemático para la calculadora…"));
        }
        return;
    }

    // Tinta del usuario (trazo inferior del "="), usada para elegir un color distinto.
    QColor inkColor = m_color;
    for (const Stroke& s : m_doc.strokes()) {
        if (s.id == eq.bottomStrokeId) {
            inkColor = s.color;
            break;
        }
    }

    QVector<Stroke> exprStrokes;
    for (const Stroke& s : m_doc.strokes()) {
        if (!group.strokeIds.contains(s.id))
            continue;
        // El OCR está calibrado en px de pantalla: se le pasa la tinta tal como se ve.
        Stroke scaled = s;
        for (StrokePoint& p : scaled.points) {
            p.x *= zoom;
            p.y *= zoom;
        }
        scaled.size *= zoom;
        exprStrokes.append(scaled);
    }
    if (exprStrokes.isEmpty())
        return;

    PendingSmartCalc job;
    job.exprStrokes = std::move(exprStrokes);
    job.groupIds = group.strokeIds;
    job.topId = eq.topStrokeId;
    job.bottomId = eq.bottomStrokeId;
    job.eqBounds = eq.bounds;
    job.lineHeight = group.lineHeight;
    job.inkColor = inkColor;
    job.worldPerPx = worldPerPx;
    job.expectedEpoch = m_doc.sessionEpoch();
    job.expectedPage = m_doc.currentPageIndex();

    if (m_pendingSmartCalcs.size() >= 4)
        m_pendingSmartCalcs.removeFirst();
    m_pendingSmartCalcs.append(std::move(job));
    if (!m_mathOcrBusy)
        startNextPendingSmartCalc();
}

namespace {

bool looksLikeTwoDimFraction(const QVector<Stroke>& strokes) {
    struct Box {
        double minX = 0.0, maxX = 0.0, minY = 0.0, maxY = 0.0;
        double width() const { return maxX - minX; }
        double height() const { return maxY - minY; }
        double centerY() const { return 0.5 * (minY + maxY); }
    };
    QVector<Box> boxes;
    boxes.reserve(strokes.size());
    for (const Stroke& s : strokes) {
        if (s.points.isEmpty())
            continue;
        Box b{s.points.front().x, s.points.front().x, s.points.front().y, s.points.front().y};
        for (const StrokePoint& p : s.points) {
            b.minX = std::min(b.minX, p.x);
            b.maxX = std::max(b.maxX, p.x);
            b.minY = std::min(b.minY, p.y);
            b.maxY = std::max(b.maxY, p.y);
        }
        boxes.append(b);
    }
    for (qsizetype i = 0; i < boxes.size(); ++i) {
        const Box& bar = boxes[i];
        if (bar.width() < 12.0 || bar.width() < 2.2 * bar.height())
            continue;
        const double barCenterY = bar.centerY();
        const double padMinX = bar.minX - 6.0;
        const double padMaxX = bar.maxX + 6.0;
        bool hasAbove = false;
        bool hasBelow = false;
        for (qsizetype j = 0; j < boxes.size(); ++j) {
            if (j == i)
                continue;
            const Box& o = boxes[j];
            if (o.maxX < padMinX || o.minX > padMaxX)
                continue;
            if (o.centerY() < barCenterY - 2.0)
                hasAbove = true;
            else if (o.centerY() > barCenterY + 2.0)
                hasBelow = true;
            if (hasAbove && hasBelow)
                return true;
        }
    }
    return false;
}

bool hasExplicitMathOpOrFunc(const QString& text) {
    static const QString kOps = QStringLiteral("+-−–—*×·/÷:^%!√²³");
    for (const QChar ch : text) {
        if (kOps.contains(ch))
            return true;
    }
    static const QRegularExpression funcRe(
        QStringLiteral(R"((?<![A-Za-z])(?:sen|sin|cos|tan|tg|sec|csc|cosec|cot|ctg|arcsin|arccos|arctan|asin|acos|atan|log|ln)(?![A-Za-z]))"),
        QRegularExpression::CaseInsensitiveOption);
    return funcRe.match(text).hasMatch();
}

} // namespace

void CanvasWidget::startNextPendingSmartCalc() {
    if (m_mathOcrBusy || m_pendingSmartCalcs.isEmpty())
        return;

    PendingSmartCalc job = m_pendingSmartCalcs.takeFirst();
    if (m_doc.sessionEpoch() != job.expectedEpoch
        || m_doc.currentPageIndex() != job.expectedPage) {
        startNextPendingSmartCalc();
        return;
    }

    m_mathOcrBusy = true;
    QPointer<CanvasWidget> guard(this);
    std::thread([guard, job = std::move(job)]() mutable {
        auto& ocr = MathOcrEngine::instance();
        const MathOcrResult res = ocr.recognizeStrokesFast(job.exprStrokes, job.groupIds);

        static const QRegularExpression secLatexRe(
            QStringLiteral(R"((?:\\sec|(?<![\\A-Za-z])sec)(?![A-Za-z]))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression senOrSinRe(
            QStringLiteral(R"((?<![A-Za-z])(?:sen|sin))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression secPlainRe(
            QStringLiteral(R"((?<![A-Za-z])sec)"),
            QRegularExpression::CaseInsensitiveOption);

        MathEvalResult firstTry;
        bool firstTryOk = false;
        if (res.ok && !res.latex.trimmed().isEmpty()) {
            firstTry = evaluateLatex(res.latex);
            firstTryOk = firstTry.ok;
        }

        QString textFallbackLatex;
        bool preferTextOverride = false;
        bool triedTextFallback = false;

        // 2) Desambiguación rápida de "Sen" leído como "\sec" (~20 ms) con TextOcrEngine (sin corrección española).
        if (res.ok && firstTryOk && secLatexRe.match(res.latex).hasMatch()
            && TextOcrEngine::instance().isModelReady()) {
            const QImage lineImg = TextOcrEngine::rasterizeLineForOcr(job.exprStrokes, job.groupIds);
            QString textLine;
            double textConf = 0.0;
            if (!lineImg.isNull()
                && TextOcrEngine::instance().recognizeLineImage(lineImg, textLine, textConf, nullptr, false)
                && textConf >= 0.50
                && senOrSinRe.match(textLine).hasMatch()
                && !secPlainRe.match(textLine).hasMatch()
                && evaluateLatex(textLine).ok) {
                textFallbackLatex = textLine;
                preferTextOverride = true;
            }
        }

        // 2b) Si falló la pasada 1 y no es una fracción 2D, probar TextOcrEngine rápido (~25 ms)
        // antes de lanzar la pasada 2 pesada (lectura completa con alternativas).
        const bool isFraction2D = !firstTryOk && looksLikeTwoDimFraction(job.exprStrokes);
        if (!firstTryOk && !isFraction2D && TextOcrEngine::instance().isModelReady()) {
            triedTextFallback = true;
            const QImage lineImg = TextOcrEngine::rasterizeLineForOcr(job.exprStrokes, job.groupIds);
            QString textLine;
            double textConf = 0.0;
            if (!lineImg.isNull()
                && TextOcrEngine::instance().recognizeLineImage(lineImg, textLine, textConf, nullptr, false)
                && textConf >= 0.50
                && hasExplicitMathOpOrFunc(textLine)
                && evaluateLatex(textLine).ok) {
                textFallbackLatex = textLine;
                preferTextOverride = true;
            }
        }

        // 3) Pasada 2 (solo si falló la pasada 1 y no resolvió TextOcrEngine): reintento con encuadre nativo del modelo.
        MathOcrResult altRes;
        if (!firstTryOk && !preferTextOverride && !ocr.isLineMode()) {
            const QImage boldImg =
                MathOcrEngine::rasterizeStrokesForOcrBold(job.exprStrokes, job.groupIds);
            if (!boldImg.isNull())
                altRes = ocr.recognizeImage(boldImg);
        }

        // 4) Pasada 3 (solo si ni pasada 1 ni candidatos de pasada 2 evalúan): respaldo 1 línea con TextOcrEngine.
        bool anyMathEvaluates = firstTryOk || preferTextOverride;
        if (!anyMathEvaluates && altRes.ok) {
            if (!altRes.latex.trimmed().isEmpty() && evaluateLatex(altRes.latex).ok)
                anyMathEvaluates = true;
            for (const QString& cand : altRes.candidates) {
                if (anyMathEvaluates)
                    break;
                if (cand != altRes.latex && !cand.trimmed().isEmpty() && evaluateLatex(cand).ok)
                    anyMathEvaluates = true;
            }
        }
        if (!anyMathEvaluates && res.ok) {
            for (const QString& cand : res.candidates) {
                if (cand != res.latex && !cand.trimmed().isEmpty() && evaluateLatex(cand).ok) {
                    anyMathEvaluates = true;
                    break;
                }
            }
        }
        if (!anyMathEvaluates && !triedTextFallback && TextOcrEngine::instance().isModelReady()
            && !isFraction2D) {
            const QImage lineImg = TextOcrEngine::rasterizeLineForOcr(job.exprStrokes, job.groupIds);
            QString textLine;
            double textConf = 0.0;
            if (!lineImg.isNull()
                && TextOcrEngine::instance().recognizeLineImage(lineImg, textLine, textConf, nullptr, false)
                && textConf >= 0.55
                && hasExplicitMathOpOrFunc(textLine)
                && evaluateLatex(textLine).ok) {
                textFallbackLatex = textLine;
            }
        }

        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, res, altRes, textFallbackLatex, preferTextOverride, job = std::move(job)]() mutable {
                if (!guard)
                    return;
                auto commit = std::make_shared<std::function<void(int)>>();
                *commit = [guard, res, altRes, textFallbackLatex, preferTextOverride,
                           job = std::move(job), commit](int retries) {
                    if (!guard)
                        return;
                    auto finish = [&]() {
                        guard->m_mathOcrBusy = false;
                        guard->touchOcrIdleTimer();
                        guard->startNextPendingSmartCalc();
                    };
                    if (guard->m_doc.sessionEpoch() != job.expectedEpoch
                        || guard->m_doc.currentPageIndex() != job.expectedPage) {
                        finish();
                        return;
                    }
                    if (guard->m_mode != InteractionMode::None || guard->m_textEditor) {
                        if (retries < 25) {
                            QTimer::singleShot(80, guard, [commit, retries] { (*commit)(retries + 1); });
                            return;
                        }
                        finish();
                        return;
                    }

                    QString chosenLatex;
                    MathEvalResult eval;
                    auto tryCandidate = [&](const QString& cand) -> bool {
                        if (cand.trimmed().isEmpty())
                            return false;
                        const MathEvalResult r = evaluateLatex(cand);
                        if (r.ok) {
                            chosenLatex = cand;
                            eval = r;
                            return true;
                        }
                        return false;
                    };

                    if (preferTextOverride && tryCandidate(textFallbackLatex)) {
                        qInfo() << "SmartCalc: TextOcr corrigió '\\sec' ->" << textFallbackLatex;
                    } else {
                        // 1) Primer candidato de la pasada estándar
                        if (res.ok && !tryCandidate(res.latex)) {
                            // 2) Candidatos de la pasada 2 (trazo lleno 1:1 + beam search)
                            if (altRes.ok) {
                                if (!tryCandidate(altRes.latex)) {
                                    for (const QString& cand : altRes.candidates) {
                                        if (cand != altRes.latex && tryCandidate(cand))
                                            break;
                                    }
                                }
                            }
                            // 3) Resto de candidatos del beam search de la pasada estándar
                            if (!eval.ok) {
                                for (const QString& cand : res.candidates) {
                                    if (cand != res.latex && tryCandidate(cand))
                                        break;
                                }
                            }
                        } else if (!res.ok && altRes.ok) {
                            if (!tryCandidate(altRes.latex)) {
                                for (const QString& cand : altRes.candidates) {
                                    if (cand != altRes.latex && tryCandidate(cand))
                                        break;
                                }
                            }
                        }
                        // 4) Respaldo de una línea con TextOcrEngine
                        if (!eval.ok && !textFallbackLatex.isEmpty())
                            tryCandidate(textFallbackLatex);
                    }

                    if (!eval.ok) {
                        qInfo() << "SmartCalc: no evaluable. pass1:" << res.latex
                                << "pass2:" << altRes.latex
                                << "textFallback:" << textFallbackLatex
                                << "err:" << eval.error;
                        finish();
                        return; // silencio para el usuario
                    }
                    qInfo() << "SmartCalc: evaluación" << chosenLatex << "->" << eval.value;

                    // El "=" y TODOS los trazos de la expresión deben seguir ahí.
                    bool topPresent = false, bottomPresent = false;
                    int foundGroupStrokes = 0;
                    QString sourceLayerId;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (s.id == job.topId) {
                            topPresent = true;
                            if (sourceLayerId.isEmpty())
                                sourceLayerId = s.layerId;
                        }
                        if (s.id == job.bottomId)
                            bottomPresent = true;
                        if (job.groupIds.contains(s.id)) {
                            ++foundGroupStrokes;
                            if (sourceLayerId.isEmpty())
                                sourceLayerId = s.layerId;
                        }
                    }
                    if (!topPresent || !bottomPresent || foundGroupStrokes != job.groupIds.size()) {
                        finish();
                        return;
                    }

                    // Si ya hay trazos a la derecha del "=" en la misma línea, se trata de una ecuación
                    // (p. ej. "α + β = ω" o "2 + 3 = x"), no de una operación esperando resultado.
                    const double rhsMinX = job.eqBounds.center().x();
                    const double rhsMaxX = job.eqBounds.right()
                        + std::max(2.5 * job.lineHeight, 36.0 * job.worldPerPx);
                    const double rhsMinY = job.eqBounds.top() - 1.5 * job.lineHeight;
                    const double rhsMaxY = job.eqBounds.bottom() + 1.5 * job.lineHeight;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (s.tool != ToolType::Pen && s.tool != ToolType::Ballpoint)
                            continue;
                        if (s.id == job.topId || s.id == job.bottomId || job.groupIds.contains(s.id))
                            continue;
                        if (!s.bounds.isEmpty()
                            && s.bounds.left() >= rhsMinX && s.bounds.left() <= rhsMaxX
                            && s.bounds.bottom() >= rhsMinY && s.bounds.top() <= rhsMaxY) {
                            finish();
                            return;
                        }
                    }

                    const ThemeConfig theme =
                        effectiveThemeConfig(guard->m_doc.themeId(), guard->m_doc.customBackground());
                    QColor canvasBg = theme.background;
                    if (const auto& backdrop = guard->m_doc.currentPage().backdrop;
                        backdrop && backdrop->isValid()) {
                        canvasBg = backdrop->solidColor;
                    }

                    TextItem result;
                    result.id = freshId();
                    result.text = readAppSetting(QStringLiteral("ink/smartCalcFraction"), false).toBool()
                        ? formatMathResultAsFraction(eval.value)
                        : formatMathResult(eval.value);
                    result.color = smartCalcResultColor(job.inkColor, canvasBg);
                    result.fontFamilyIndex = 8; // Kalam (Plumón de pizarra, legible y de grosor equilibrado)
                    result.isLatex = false;
                    result.isCalcResult = true;
                    result.calcSourceStrokeIds.reserve(job.groupIds.size() + 2);
                    result.calcSourceStrokeIds.append(job.topId);
                    result.calcSourceStrokeIds.append(job.bottomId);
                    for (const QString& sid : job.groupIds)
                        result.calcSourceStrokeIds.append(sid);

                    // Calibrar el fontSize midiendo la altura real de tinta de dígitos ("08")
                    // para que la respuesta tenga el mismo tamaño visual que la escritura a mano.
                    constexpr double kRefPx = 100.0;
                    QFont refFont = makeCatalogFont(result.fontFamilyIndex, kRefPx, result.bold, result.italic);
                    refFont.setHintingPreference(QFont::PreferNoHinting);
                    const QFontMetricsF refMetrics(refFont);
                    const double refAscent = refMetrics.ascent();

                    QPainterPath digitRefPath;
                    digitRefPath.addText(QPointF(0.0, refAscent), refFont, QStringLiteral("08"));
                    const double refDigitH = std::max(20.0, digitRefPath.boundingRect().height());

                    const double targetVisualH =
                        std::clamp(job.lineHeight * 1.0, 12.0 * job.worldPerPx, 140.0 * job.worldPerPx);
                    result.fontSize = std::clamp(targetVisualH * (kRefPx / refDigitH),
                                                 6.0 * job.worldPerPx, 260.0 * job.worldPerPx);

                    QPainterPath textRefPath;
                    textRefPath.addText(QPointF(0.0, refAscent), refFont, result.text);
                    const QRectF refInk = textRefPath.boundingRect();
                    const double s = result.fontSize / kRefPx;
                    const double localInkLeft = refInk.isEmpty() ? 0.0 : refInk.left() * s;
                    const double localInkCenterY = refInk.isEmpty()
                        ? computeTextWorldBounds(result).center().y()
                        : refInk.center().y() * s;
                    result.pos = QPointF(job.eqBounds.right() + 0.35 * job.lineHeight - localInkLeft,
                                         job.eqBounds.center().y() - localInkCenterY);
                    result.bounds = computeTextWorldBounds(result);

                    guard->pushUndoSnapshot(guard->currentSnapshot());
                    guard->m_doc.texts().removeIf([&](const TextItem& existing) {
                        return existing.isCalcResult
                            && (existing.calcSourceStrokeIds.contains(job.topId)
                                || existing.calcSourceStrokeIds.contains(job.bottomId));
                    });
                    result.layerId = sourceLayerId;
                    guard->m_doc.texts().append(result);
                    if (!guard->m_formulaPendingStrokeIds.isEmpty()
                        && guard->m_formulaPendingEpoch == job.expectedEpoch
                        && guard->m_formulaPendingPage == job.expectedPage) {
                        QSet<QString> solved = job.groupIds;
                        solved.insert(job.topId);
                        solved.insert(job.bottomId);
                        guard->m_formulaPendingStrokeIds.removeIf([&](const QString& id) {
                            return solved.contains(id);
                        });
                        if (guard->m_formulaPendingStrokeIds.isEmpty()) {
                            guard->clearPendingFormula();
                        } else {
                            QRectF nextBounds;
                            for (const Stroke& s : guard->m_doc.strokes()) {
                                if (guard->m_formulaPendingStrokeIds.contains(s.id)) {
                                    nextBounds = nextBounds.isEmpty()
                                        ? s.bounds
                                        : nextBounds.united(s.bounds);
                                }
                            }
                            guard->m_formulaPendingBounds = nextBounds;
                        }
                    }
                    guard->invalidateStaticCache();
                    guard->saveAutosave();
                    guard->update();
                    emit guard->stateChanged();
                    finish();
                };
                (*commit)(0);
            },
            Qt::QueuedConnection);
    }).detach();
}

} // namespace finily
