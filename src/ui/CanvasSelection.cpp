#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/GeometryEngine.h"
#include "engine/HandwritingOcrEngine.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/MathEvaluator.h"
#include "engine/MathOcrEngine.h"
#include "engine/MathRenderEngine.h"
#include "engine/OcrModelDownloader.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/SmartCalc.h"
#include "engine/SlideBlocks.h"
#include "engine/SlideTemplates.h"
#include "engine/SpellChecker.h"
#include "engine/StickerLibrary.h"
#include "engine/TextEngine.h"

#include <QBuffer>
#include <QClipboard>
#include <QDebug>
#include <QFile>
#include <QFontMetricsF>
#include <QImageReader>
#include <QMovie>
#include <QGuiApplication>
#include <QHash>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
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

bool linkedFillOf(const ShapeItem& fill, const QString& id) {
    return fill.kind == ShapeKind::ShadedRegion && fill.shadeBoundary.size() == 1
        && fill.shadeBoundary.contains(id);
}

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

bool CanvasWidget::currentPageHasPdf() const {
    for (const auto& img : m_doc.images()) {
        if (img.isPdfPage && img.rect.width() > 1.0 && img.rect.height() > 1.0)
            return true;
    }
    return false;
}

void CanvasWidget::clearPdfRegionSelection() {
    if (m_pdfRegionSelection.isEmpty())
        return;
    m_pdfRegionSelection = {};
    emit stateChanged();
    update();
}

int CanvasWidget::noteAnchorIndexAtWorld(const QPointF& world) const {
    const auto& anchors = m_doc.noteAnchors();
    const double pad = 4.0 / std::max(0.2, m_doc.viewport().zoom);
    for (int i = int(anchors.size()) - 1; i >= 0; --i) {
        const auto& na = anchors.at(i);
        const QRectF hit = noteAnchorBadgeRect(na).adjusted(-pad, -pad, pad, pad);
        if (hit.contains(world))
            return i;
    }
    return -1;
}

bool CanvasWidget::activateNoteAnchor(const NoteAnchor& anchor) {
    const int dstIdx = m_doc.pageIndexById(anchor.targetPageId);
    if (dstIdx < 0)
        return false;
    jumpToPageFromLink(dstIdx);
    // Centrar la vista en el marcador destino si existe
    const auto& dstAnchors = m_doc.noteAnchors();
    for (const auto& da : dstAnchors) {
        if ((!anchor.targetAnchorId.isEmpty() && da.id == anchor.targetAnchorId)
            || (da.number == anchor.number && da.isReturn != anchor.isReturn)) {
            const Viewport& vp = m_doc.viewport();
            const QPointF c = da.rect.center();
            m_doc.viewport().x = width() * 0.5 - c.x() * vp.zoom;
            m_doc.viewport().y = height() * 0.35 - c.y() * vp.zoom;
            invalidateStaticCache();
            update();
            break;
        }
    }
    return true;
}

static QImage renderCroppedPdfRegion(const ImageItem& pdfImg, const QRectF& worldRect) {
    const QRectF clipped = worldRect.intersected(pdfImg.rect);
    if (clipped.width() < 2.0 || clipped.height() < 2.0)
        return {};
    const QRectF normRect(
        (clipped.left() - pdfImg.rect.left()) / pdfImg.rect.width(),
        (clipped.top() - pdfImg.rect.top()) / pdfImg.rect.height(),
        clipped.width() / pdfImg.rect.width(),
        clipped.height() / pdfImg.rect.height());

    if (pdfImg.pdfPageIndex >= 0 && !pdfImg.pdfSourcePath.isEmpty()) {
        // Render directo del recorte a alta nitidez (hasta 1600 px en el lado mayor del recorte)
        const QImage hiCrop =
            PdfPageCache::renderCropSync(pdfImg.pdfSourcePath, pdfImg.pdfPageIndex, normRect, 1600);
        if (!hiCrop.isNull())
            return hiCrop;
    }
    if (pdfImg.image.isNull())
        return {};
    const QRect cropPx = QRectF(normRect.left() * pdfImg.image.width(),
                                normRect.top() * pdfImg.image.height(),
                                normRect.width() * pdfImg.image.width(),
                                normRect.height() * pdfImg.image.height())
                             .toAlignedRect()
                             .intersected(pdfImg.image.rect());
    return (cropPx.width() >= 2 && cropPx.height() >= 2) ? pdfImg.image.copy(cropPx) : QImage();
}

void CanvasWidget::copyPdfRegionCrop() {
    const QRectF region = !m_pdfRegionSelection.isEmpty() ? m_pdfRegionSelection : m_lassoBounds;
    if (region.isEmpty())
        return;
    for (const auto& img : m_doc.images()) {
        if (img.isPdfPage && img.rect.intersects(region)) {
            const QImage crop = renderCroppedPdfRegion(img, region);
            if (!crop.isNull()) {
                QGuiApplication::clipboard()->setImage(crop);
                emit toastRequested(QStringLiteral("Recorte copiado al portapapeles"));
            }
            clearPdfRegionSelection();
            return;
        }
    }
}

void CanvasWidget::createNoteFromPdfRegion() {
    const QRectF region = !m_pdfRegionSelection.isEmpty() ? m_pdfRegionSelection : m_lassoBounds;
    if (region.isEmpty())
        return;

    const ImageItem* pdfImg = nullptr;
    for (const auto& img : m_doc.images()) {
        if (img.isPdfPage && img.rect.width() > 1.0 && img.rect.height() > 1.0
            && img.rect.intersects(region)) {
            pdfImg = &img;
            break;
        }
    }
    if (!pdfImg)
        return;

    const QRectF targetRect = region.intersected(pdfImg->rect);
    if (targetRect.width() < 4.0 || targetRect.height() < 4.0)
        return;

    const QImage snippet = renderCroppedPdfRegion(*pdfImg, targetRect);
    const double pdfRectW = pdfImg->rect.width();
    const double pdfRectH = pdfImg->rect.height();

    const int srcIdx = m_doc.currentPageIndex();
    const QString existingSrcId = m_doc.page(srcIdx).id;
    const QRectF sheetRect(0.0, 0.0, pdfRectW, pdfRectH);

    // Buscar la última hoja de apuntes existente para esta lámina que todavía tenga espacio.
    int notesIdx = -1;
    int existingNotesCount = 0;
    auto computeNextSlotY = [&](const PageData& pg) {
        double y = 36.0;
        for (const auto& im : pg.images)
            y = std::max(y, im.rect.bottom() + 140.0);
        for (const auto& na : pg.noteAnchors)
            y = std::max(y, na.rect.bottom() + 140.0);
        for (const auto& st : pg.strokes)
            y = std::max(y, st.bounds.bottom() + 42.0);
        for (const auto& sh : pg.shapes)
            y = std::max(y, sh.bounds.bottom() + 42.0);
        for (const auto& tx : pg.texts)
            y = std::max(y, tx.bounds.bottom() + 42.0);
        return y;
    };

    if (!existingSrcId.isEmpty()) {
        for (int i = 0; i < m_doc.pageCount(); ++i) {
            if (m_doc.page(i).notesSourcePageId == existingSrcId) {
                ++existingNotesCount;
                if (computeNextSlotY(m_doc.page(i)) + 180.0 <= sheetRect.height())
                    notesIdx = i;
            }
        }
    }
    if (notesIdx >= 0) {
        m_doc.pushPageHistory();
    }
    if (m_doc.mutablePage(srcIdx).id.isEmpty())
        m_doc.mutablePage(srcIdx).id = freshId();
    const QString srcPageId = m_doc.mutablePage(srcIdx).id;

    int nextNum = 1;
    for (const auto& na : m_doc.mutablePage(srcIdx).noteAnchors) {
        if (!na.isReturn)
            nextNum = std::max(nextNum, na.number + 1);
    }

    if (notesIdx < 0) {
        PageData notesPage;
        notesPage.id = freshId();
        notesPage.notesSourcePageId = srcPageId;
        notesPage.notesSheetRect = sheetRect;
        notesPage.title = (existingNotesCount == 0)
            ? QStringLiteral("Apuntes · Pág. %1").arg(srcIdx + 1)
            : QStringLiteral("Apuntes · Pág. %1 (%2)").arg(srcIdx + 1).arg(existingNotesCount + 1);
        notesPage.background = BackgroundTemplate::Dots;
        PageBackdrop whiteBg;
        whiteBg.solidColor = QColor("#FFFFFF");
        notesPage.backdrop = whiteBg;
        // Insertar al final (sección Anexos) para no desplazar la numeración original del PDF.
        notesIdx = m_doc.pageCount();
        m_doc.insertPages(notesIdx, {notesPage});
    } else if (m_doc.mutablePage(notesIdx).notesSheetRect.isEmpty()) {
        m_doc.mutablePage(notesIdx).notesSheetRect = sheetRect;
    }
    const QString notesPageId = m_doc.mutablePage(notesIdx).id;

    // Calcular la siguiente posición vertical limpia dentro de la hoja delimitada.
    const double nextY = std::min(computeNextSlotY(m_doc.mutablePage(notesIdx)),
                                  std::max(36.0, sheetRect.height() - 180.0));

    const QColor accent("#2563EB");
    const QString srcAnchorId = freshId();
    const QString dstAnchorId = freshId();

    NoteAnchor srcAnchor;
    srcAnchor.id = srcAnchorId;
    srcAnchor.number = nextNum;
    srcAnchor.rect = targetRect;
    srcAnchor.targetPageId = notesPageId;
    srcAnchor.targetAnchorId = dstAnchorId;
    srcAnchor.color = accent;
    srcAnchor.isReturn = false;
    m_doc.mutablePage(srcIdx).noteAnchors.append(srcAnchor);

    NoteAnchor dstAnchor;
    dstAnchor.id = dstAnchorId;
    dstAnchor.number = nextNum;
    dstAnchor.rect = QRectF(36.0, nextY, 196.0, 28.0);
    dstAnchor.targetPageId = srcPageId;
    dstAnchor.targetAnchorId = srcAnchorId;
    dstAnchor.color = accent;
    dstAnchor.isReturn = true;
    dstAnchor.label = QStringLiteral("↩ Volver a pág. %1").arg(srcIdx + 1);
    m_doc.mutablePage(notesIdx).noteAnchors.append(dstAnchor);

    if (!snippet.isNull()) {
        // Mantener tamaño proporcional y nítido dentro de la hoja, dejando amplio espacio para escribir
        const double maxW = std::clamp(pdfRectW * 0.44, 180.0, pdfRectW - 72.0);
        const double maxH = std::clamp(std::min(pdfRectH * 0.36, sheetRect.height() - nextY - 56.0),
                                       80.0, pdfRectH * 0.45);
        const double aspect = double(snippet.width()) / std::max(1, snippet.height());
        double dispW = std::min(maxW, targetRect.width());
        double dispH = dispW / std::max(0.05, aspect);
        if (dispH > maxH) {
            dispH = maxH;
            dispW = dispH * aspect;
        }
        ImageItem cropItem;
        cropItem.id = freshId();
        cropItem.image = snippet;
        cropItem.rect = QRectF(36.0, nextY + 36.0, std::max(48.0, dispW), std::max(32.0, dispH));
        m_doc.mutablePage(notesIdx).images.append(cropItem);
    }

    clearSelection();
    jumpToPageFromLink(notesIdx);
    // Encuadrar la hoja de apuntes igual que una página del PDF
    m_doc.viewport() = fittedPdfViewport(sheetRect, availableViewportSize());
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Apunte #%1 creado").arg(nextNum));
    update();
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

std::optional<std::pair<QImage, QRectF>> CanvasWidget::selectedPdfRegionCrop() const {
    const QRectF region = !m_pdfRegionSelection.isEmpty() ? m_pdfRegionSelection : QRectF();
    if (region.isEmpty())
        return std::nullopt;
    for (const auto& img : m_doc.images()) {
        if (img.isPdfPage && img.rect.width() > 1.0 && img.rect.height() > 1.0
            && img.rect.intersects(region)) {
            const QRectF clipped = region.intersected(img.rect);
            if (clipped.width() < 4.0 || clipped.height() < 4.0)
                return std::nullopt;
            const QImage crop = renderCroppedPdfRegion(img, clipped);
            if (!crop.isNull())
                return std::make_pair(crop, clipped);
            return std::nullopt;
        }
    }
    return std::nullopt;
}

void CanvasWidget::insertExtractedContent(const QVector<ShapeItem>& shapes,
                                          const QVector<TextItem>& texts,
                                          bool groupSelection,
                                          const QVector<ImageItem>& images,
                                          const QVector<Stroke>& strokes) {
    if (shapes.isEmpty() && texts.isEmpty() && images.isEmpty() && strokes.isEmpty())
        return;
    if (m_polylineActive)
        finishActivePolyline();
    pushUndoSnapshot(currentSnapshot());
    const int totalCount = shapes.size() + texts.size() + images.size() + strokes.size();
    const bool assignGroup = groupSelection && totalCount > 1;
    const QString groupId = assignGroup ? freshId() : QString();
    QSet<QString> strokeIds;
    QSet<QString> shapeIds;
    QSet<QString> textIds;
    QSet<QString> imageIds;
    for (Stroke s : strokes) {
        if (s.id.isEmpty())
            s.id = freshId();
        if (s.bounds.isEmpty())
            s.bounds = computeBounds(s.points, strokeBoundsPadding(s));
        if (assignGroup && s.groupId.isEmpty())
            s.groupId = groupId;
        m_doc.strokes().append(s);
        strokeIds.insert(s.id);
    }
    for (ShapeItem shape : shapes) {
        if (shape.id.isEmpty())
            shape.id = freshId();
        if (shape.bounds.isEmpty())
            shape.bounds = computeShapeBounds(shape);
        if (assignGroup && shape.groupId.isEmpty())
            shape.groupId = groupId;
        m_doc.shapes().append(shape);
        attachNewShape(m_doc.shapes());
        shapeIds.insert(shape.id);
    }
    for (TextItem item : texts) {
        if (item.id.isEmpty())
            item.id = freshId();
        if (item.bounds.isEmpty() && !item.text.isEmpty())
            item.bounds = computeTextWorldBounds(item);
        if (assignGroup && item.groupId.isEmpty())
            item.groupId = groupId;
        m_doc.texts().append(item);
        textIds.insert(item.id);
    }
    for (ImageItem img : images) {
        if (img.id.isEmpty())
            img.id = freshId();
        if (assignGroup && img.groupId.isEmpty())
            img.groupId = groupId;
        m_doc.images().append(img);
        imageIds.insert(img.id);
    }
    clearSelection();
    if (imageIds.size() == 1 && shapeIds.isEmpty() && textIds.isEmpty() && strokeIds.isEmpty()) {
        m_selectedImageId = *imageIds.cbegin();
    } else if (!groupSelection && shapeIds.size() == 1 && textIds.isEmpty() && imageIds.isEmpty() && strokeIds.isEmpty()) {
        m_selectedShapeId = *shapeIds.cbegin();
    } else if (!groupSelection && textIds.size() == 1 && shapeIds.isEmpty() && imageIds.isEmpty() && strokeIds.isEmpty()) {
        m_selectedTextId = *textIds.cbegin();
    } else {
        m_selectedStrokeIds = strokeIds;
        m_selectedShapeIds = shapeIds;
        m_selectedTextIds = textIds;
        m_selectedImageIds = imageIds;
    }
    if (hasLassoSelection())
        m_lassoBounds = lassoSelectionBounds();
    if (m_tool != ToolType::Select)
        m_tool = ToolType::Lasso;
    updateCursorShape();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
}

void CanvasWidget::clearSelection() {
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
    m_lassoBounds = {};
    m_lassoPreviewDelta = QPointF();
    m_lassoHandleIndex = -1;
    m_imageHandleIndex = -1;
    invalidateStaticCache();
    emit stateChanged();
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
                if (ids.contains(item.id) || groups.contains(item.groupId)) {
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
            if (!m_selectedShapeIds.contains(shape.id))
                continue;
            for (auto it = shape.shadeBoundary.keyBegin(); it != shape.shadeBoundary.keyEnd(); ++it) {
                if (std::as_const(*this).findShapeById(*it))
                    ids.insert(*it);
            }
        }
    } while (ids.size() != previous);
    m_lassoBounds = lassoSelectionBounds();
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

void CanvasWidget::deleteSelectedShape() {
    if (!m_selectedShapeId.isEmpty())
        deleteSelection();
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
    m_doc.strokes().removeIf(selected);

    // Recopilar vértices e IDs de figuras eliminadas para limpiar sus ángulos automáticos huérfanos.
    QVector<QPointF> deletedShapeVertices;
    QSet<QString> deletedShapeIds;
    for (const ShapeItem& s : m_doc.shapes()) {
        if (!s.locked && selected(s) && !isAutoVertexAngle(s)) {
            deletedShapeIds.insert(s.id);
            if (s.kind == ShapeKind::Rectangle && s.vertices.size() == 2) {
                const QRectF r = QRectF(s.vertices[0], s.vertices[1]).normalized();
                deletedShapeVertices << r.topLeft() << r.topRight() << r.bottomRight() << r.bottomLeft();
            } else {
                deletedShapeVertices.append(s.vertices);
            }
        }
    }
    const double angleTol = 6.0 / std::max(0.25, m_doc.viewport().zoom);
    m_doc.shapes().removeIf([&](const ShapeItem& s) {
        if (!s.locked && selected(s))
            return true;
        if (!s.locked && isAutoVertexAngle(s)) {
            for (const auto& att : s.attachments) {
                if (deletedShapeIds.contains(att.targetId))
                    return true;
            }
            if (!s.vertices.isEmpty()) {
                for (const QPointF& v : deletedShapeVertices) {
                    if (pointDistance(s.vertices.front(), v) <= angleTol)
                        return true;
                }
            }
        }
        return false;
    });
    m_doc.images().removeIf([&](const ImageItem& image) {
        return !image.isPdfPage && !image.locked && selected(image);
    });
    m_doc.texts().removeIf([&](const TextItem& t) { return !t.locked && selected(t); });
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
        if (ids.contains(s.id))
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
        style.filled = true;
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
        if (!canFillShape(shape))
            continue;
        if (!style.filled)
            style.filled = false;
        for (const auto& region : m_doc.shapes()) {
            if (linkedFillOf(region, shape.id) && !region.locked && region.shadeVisible)
                readFill(region);
        }
    }
    for (const auto& stroke : m_doc.strokes()) {
        if (ids.contains(stroke.id))
            readStroke(stroke);
    }
    for (const auto& item : m_doc.texts()) {
        if (!style.color && !item.locked && ids.contains(item.id))
            style.color = item.color;
    }
    return style;
}

void CanvasWidget::setSelectionStyle(const SelectionStyle& style) {
    if (m_textEditor && style.color) {
        m_textEditor->draft.color = *style.color;
        m_color = *style.color;
        const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
        m_textEditor->applyTextStyle(m_doc.viewport().zoom, *style.color, theme.accent);
        emit inlineTextEditorChanged(true, m_textEditor->geometry());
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
    bool changed = false;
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
            stroke.cachedPath = QPainterPath{};
            stroke.cachedOrigin = QPointF{};
            stroke.cachedShapeHash = 0;
            stroke.bounds = computeBounds(stroke.points, strokeBoundsPadding(stroke));
        }
    }
    for (auto& item : updated.texts) {
        if (!item.locked && ids.contains(item.id))
            assign(item.color, style.color);
    }

    QVector<ShapeItem> newFills;
    QSet<QString> removedFills;
    for (auto& shape : updated.shapes) {
        if (!ids.contains(shape.id) || shape.locked)
            continue;
        if (shape.kind == ShapeKind::ShadedRegion) {
            assign(shape.color, style.fillColor);
            assign(shape.shadePattern, style.fillPattern);
            if (style.filled == false)
                removedFills.insert(shape.id);
            continue;
        }
        setStroke(shape);
        if (supportsLineEnding(shape))
            assign(shape.lineEnding, style.ending);
        if (hasEditableMeasurementLabel(shape))
            assign(shape.label, style.label);
        shape.bounds = computeShapeBounds(shape);
        if (!canFillShape(shape) || !(style.filled || style.fillColor || style.fillPattern))
            continue;

        auto region = std::find_if(updated.shapes.begin(), updated.shapes.end(),
                                   [&](const auto& fill) { return linkedFillOf(fill, shape.id); });
        if (region == updated.shapes.end()) {
            if (style.filled != false) {
                if (auto fill = shadedRegionForShape(shape, style.fillColor.value_or(shape.color),
                                                     style.fillPattern.value_or(ShadePattern::Soft))) {
                    fill->id = freshId();
                    newFills.append(*fill);
                }
            }
        } else if (!region->locked) {
            if (style.filled == false) {
                removedFills.insert(region->id);
            } else {
                assign(region->color, style.fillColor);
                assign(region->shadePattern, style.fillPattern);
            }
        }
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
        }
    }
    if (!changed && newFills.isEmpty() && removedFills.isEmpty())
        return;
    updated.shapes.removeIf([&](const auto& shape) { return removedFills.contains(shape.id); });
    updated.shapes.append(newFills);
    pushUndoSnapshot(currentSnapshot());
    m_doc.strokes() = std::move(updated.strokes);
    m_doc.shapes() = std::move(updated.shapes);
    m_doc.texts() = std::move(updated.texts);
    m_selectedShapeIds.subtract(removedFills);
    if (removedFills.contains(m_selectedShapeId))
        m_selectedShapeId.clear();
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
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
                                bool multiple) {
    if (selection.isEmpty())
        return;
    pushUndoSnapshot(currentSnapshot());
    QHash<QString, QString> copies;
    QHash<QString, QString> groups;
    for (const auto& id : selection)
        copies.insert(id, freshId());
    for (const auto& shape : base.shapes) {
        if (!shape.shadeBoundary.isEmpty()
            && std::all_of(shape.shadeBoundary.keyBegin(), shape.shadeBoundary.keyEnd(),
                           [&](const auto& id) { return copies.contains(id); })) {
            if (!copies.contains(shape.id))
                copies.insert(shape.id, freshId());
        }
    }
    auto identifyCopy = [&](auto& item) {
        item.id = copies.value(item.id);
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

void CanvasWidget::straightenSelection() {
    if (m_mode != InteractionMode::None || m_selectedStrokeIds.isEmpty())
        return;
    auto strokes = m_doc.strokes();
    if (!straightenSelectedStrokes(strokes, m_selectedStrokeIds))
        return;
    pushUndoSnapshot(currentSnapshot());
    m_doc.strokes() = std::move(strokes);
    m_lassoBounds = lassoSelectionBounds();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Escritura embellecida y ordenada ✓"));
}

void CanvasWidget::flipSelectionAxis(bool horizontal) {
    if (m_mode != InteractionMode::None || m_polylineActive || !hasSelection())
        return;
    QSet<QString> shapeIds = m_selectedShapeIds;
    if (!m_selectedShapeId.isEmpty())
        shapeIds.insert(m_selectedShapeId);
    const QRectF bounds = !m_lassoBounds.isEmpty()
        ? m_lassoBounds
        : computeSelectionBounds(m_doc.strokes(), m_doc.shapes(), m_selectedStrokeIds, shapeIds);
    if (bounds.isEmpty())
        return;
    const auto originalShapes = m_doc.shapes();
    pushUndoSnapshot(currentSnapshot());
    flipSelection(m_doc.strokes(), m_doc.shapes(), m_selectedStrokeIds, shapeIds, bounds, horizontal);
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

void CanvasWidget::insertVerticalSpaceAtSelection(double deltaY) {
    if (m_mode != InteractionMode::None || m_polylineActive || !hasSelection())
        return;
    const QRectF screenRect = selectionScreenRect();
    if (screenRect.isEmpty())
        return;
    const double yThreshold = screenToWorld(screenRect.topLeft()).y() - 4.0;
    auto strokes = m_doc.strokes();
    auto shapes = m_doc.shapes();
    auto images = m_doc.images();
    auto texts = m_doc.texts();
    if (!shiftContentVertically(strokes, shapes, images, texts, yThreshold, deltaY))
        return;
    pushUndoSnapshot(currentSnapshot());
    m_doc.strokes() = std::move(strokes);
    m_doc.shapes() = std::move(shapes);
    m_doc.images() = std::move(images);
    m_doc.texts() = std::move(texts);
    if (!m_lassoBounds.isEmpty())
        m_lassoBounds.translate(0.0, deltaY);
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Espacio vertical insertado ✓"));
}

void CanvasWidget::cropSelectionToNewPage() {
    if (m_mode != InteractionMode::None || m_polylineActive || !hasSelection())
        return;
    QRectF worldRect = m_lassoBounds;
    if (worldRect.isEmpty()) {
        if (const auto b = selectedObjectBounds(m_doc, findShapeById(m_selectedShapeId),
                                                m_selectedImageId, m_selectedTextId)) {
            worldRect = *b;
        }
    }
    worldRect = worldRect.normalized().adjusted(-12.0, -12.0, 12.0, 12.0);
    if (worldRect.width() < 8.0 || worldRect.height() < 8.0)
        return;

    constexpr double scale = 2.0;
    const QSize pixelSize(std::clamp(qCeil(worldRect.width() * scale), 16, 4096),
                          std::clamp(qCeil(worldRect.height() * scale), 16, 4096));
    QImage captured(pixelSize, QImage::Format_ARGB32_Premultiplied);
    const auto theme = getThemeConfig(m_doc.themeId());
    const bool hasPdf = std::any_of(m_doc.images().cbegin(), m_doc.images().cend(),
                                    [](const ImageItem& img) {
                                        return img.isPdfPage && !img.rect.isEmpty();
                                    });
    captured.fill(hasPdf ? Qt::white : theme.background);
    {
        QPainter p(&captured);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform
                         | QPainter::TextAntialiasing);
        p.scale(double(pixelSize.width()) / worldRect.width(),
                double(pixelSize.height()) / worldRect.height());
        p.translate(-worldRect.topLeft());
        if (!hasPdf) {
            drawBackgroundTemplate(p, m_doc.currentTemplate(), theme, Viewport{0.0, 0.0, 1.0},
                                   worldRect, templateScale(),
                                   sheetRectForPageFormat(m_doc.pageFormat()));
        }
        for (const bool pdfPass : {true, false}) {
            for (const auto& im : m_doc.images()) {
                if (im.isPdfPage != pdfPass || !im.rect.intersects(worldRect))
                    continue;
                QImage pixels = im.image;
                if (pixels.isNull() && im.isPdfPage && im.pdfPageIndex >= 0
                    && !im.pdfSourcePath.isEmpty() && im.rect.width() > 0.0 && im.rect.height() > 0.0) {
                    const double pxPerWorldX = double(pixelSize.width()) / worldRect.width();
                    const double pxPerWorldY = double(pixelSize.height()) / worldRect.height();
                    const QSize pdfSize(
                        std::clamp(int(std::ceil(im.rect.width() * pxPerWorldX)), 32, 3072),
                        std::clamp(int(std::ceil(im.rect.height() * pxPerWorldY)), 32, 3072));
                    pixels = PdfPageCache::renderSync(im.pdfSourcePath, im.pdfPageIndex, pdfSize);
                }
                if (!pixels.isNull())
                    p.drawImage(im.rect, pixels);
            }
        }
        const bool lightHighlightBg = !theme.isDark || hasPdf;
        for (const auto& s : m_doc.shapes()) {
            if (s.kind == ShapeKind::ShadedRegion && s.bounds.intersects(worldRect))
                drawShape(p, s);
        }
        for (const auto& st : m_doc.strokes()) {
            if (st.tool == ToolType::Highlighter && st.bounds.intersects(worldRect))
                drawStroke(p, st, lightHighlightBg);
        }
        for (const auto& s : m_doc.shapes()) {
            if (s.kind != ShapeKind::ShadedRegion && s.bounds.intersects(worldRect))
                drawShape(p, s);
        }
        for (const auto& st : m_doc.strokes()) {
            if (st.tool != ToolType::Highlighter && st.bounds.intersects(worldRect))
                drawStroke(p, st, lightHighlightBg);
        }
        for (const auto& t : m_doc.texts()) {
            if (t.bounds.intersects(worldRect))
                drawTextItem(p, t);
        }
    }
    captured.setDevicePixelRatio(scale);

    if (!preparePageChange())
        return;
    const PageFormat format = m_doc.pageFormat();
    PageData newPage;
    newPage.viewport = fittedSheetViewport(format, size());
    const QRectF sheet = sheetRectForPageFormat(format);
    const double maxW = sheet.isEmpty() ? 680.0 : sheet.width() * 0.82;
    const double targetW = std::min(worldRect.width(), maxW);
    const double targetH = targetW * (worldRect.height() / std::max(1.0, worldRect.width()));
    const double topY = sheet.isEmpty() ? -260.0 : sheet.top() + 36.0;

    ImageItem snippet;
    snippet.id = freshId();
    snippet.image = captured;
    snippet.rect = QRectF(-targetW / 2.0, topY, targetW, targetH);
    newPage.images.append(snippet);

    insertPages(m_doc.currentPageIndex() + 1, {newPage});
    emit toastRequested(QStringLiteral("Recorte enviado a página nueva ✓"));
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

bool CanvasWidget::insertStickerTemplate(const QString& stickerId, StickerStyle style) {
    if (m_mode != InteractionMode::None)
        return false;
    if (m_polylineActive)
        finishActivePolyline();
    const auto tpl = findStickerTemplate(stickerId);
    if (!tpl)
        return false;
    const QPointF centerWorld = screenToWorld(QPointF(width() * 0.5, height() * 0.5));
    const double scale = std::clamp(1.0 / std::max(0.25, m_doc.viewport().zoom), 0.65, 1.8);
    const InstantiatedSticker inst =
        instantiateSticker(*tpl, centerWorld, getThemeConfig(m_doc.themeId()), style, scale);
    if (inst.shapes.isEmpty() && inst.strokes.isEmpty() && inst.texts.isEmpty())
        return false;

    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    for (const auto& shape : inst.shapes) {
        m_doc.shapes().append(shape);
        m_selectedShapeIds.insert(shape.id);
    }
    for (const auto& stroke : inst.strokes) {
        m_doc.strokes().append(stroke);
        m_selectedStrokeIds.insert(stroke.id);
    }
    for (const auto& text : inst.texts) {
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
    return true;
}

bool CanvasWidget::saveSelectionAsSticker(const QString& title, const QString& category) {
    const QString cleanedTitle = title.trimmed();
    if (cleanedTitle.isEmpty())
        return false;

    QVector<Stroke> selStrokes;
    for (const auto& s : std::as_const(m_doc.strokes())) {
        if (m_selectedStrokeIds.contains(s.id))
            selStrokes.append(s);
    }
    QVector<ShapeItem> selShapes;
    for (const auto& sh : std::as_const(m_doc.shapes())) {
        if (m_selectedShapeIds.contains(sh.id)
            || (!m_selectedShapeId.isEmpty() && sh.id == m_selectedShapeId)) {
            selShapes.append(sh);
        }
    }
    QVector<TextItem> selTexts;
    for (const auto& tx : std::as_const(m_doc.texts())) {
        if (m_selectedTextIds.contains(tx.id)
            || (!m_selectedTextId.isEmpty() && tx.id == m_selectedTextId)) {
            selTexts.append(tx);
        }
    }
    if (selStrokes.isEmpty() && selShapes.isEmpty() && selTexts.isEmpty())
        return false;

    if (!saveCustomSticker(cleanedTitle, category, selStrokes, selShapes, selTexts))
        return false;
    emit toastRequested(QStringLiteral("Sticker guardado: ") + cleanedTitle + QStringLiteral(" ✓"));
    return true;
}

bool CanvasWidget::copySelection() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    const auto ids = selectedItemIds();
    if (ids.isEmpty())
        return false;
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

bool CanvasWidget::pasteFromClipboard() {
    if (m_mode != InteractionMode::None)
        return false;
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime && mime->hasFormat(objectMimeType)) {
        const auto document = QJsonDocument::fromJson(mime->data(objectMimeType));
        if (!document.isObject())
            return false;
        QHash<QString, QVector<ImageItem>> pdfSources;
        const auto items = deserializePage(document.object(), pdfSources);
        const DocumentSnapshot source{items.strokes, items.shapes, items.images, items.texts, {}};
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
        cloneObjects(source, ids, screenToWorld(rect().center()) - bounds.center(), ids.size() > 1);
        return true;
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
    const ImageItem item = makePlacedImage(
        image, screenToWorld(QPointF(width() / 2.0, height() / 2.0)), size(), m_doc.viewport().zoom);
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
    const ImageItem item = makePlacedImage(
        image, screenToWorld(QPointF(width() / 2.0, height() / 2.0)), size(), m_doc.viewport().zoom);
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

bool CanvasWidget::exportToPdf(const QString& path) {
    finishTextEditor(true);
    if (m_polylineActive)
        finishActivePolyline();
    if (m_mode != InteractionMode::None)
        return false;
    const bool saved = m_doc.exportToPdf(path);
    if (saved)
        emit toastRequested(QStringLiteral("PDF exportado ✓"));
    return saved;
}

void CanvasWidget::exportToPdfAsync(const QString& path, std::function<void(bool)> done) {
    finishTextEditor(true);
    if (m_polylineActive)
        finishActivePolyline();
    if (m_mode != InteractionMode::None || path.isEmpty()) {
        if (done)
            done(false);
        return;
    }
    const QVector<PageData> pagesCopy = m_doc.pages();
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const BackgroundTemplate tpl = m_doc.defaultTemplate();
    const PageFormat fmt = m_doc.pageFormat();
    const double tplScale = m_doc.templateScale();

    emit toastRequested(QStringLiteral("Exportando PDF…"));
    QPointer<CanvasWidget> guard(this);
    std::thread([guard, path, pagesCopy = std::move(pagesCopy), theme, tpl, fmt, tplScale,
                 done = std::move(done)]() mutable {
        const bool ok = exportPagesToPdf(path, pagesCopy, theme, tpl, fmt, tplScale);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, ok, done = std::move(done)]() mutable {
                if (!guard)
                    return;
                emit guard->toastRequested(ok ? QStringLiteral("PDF exportado ✓")
                                              : QStringLiteral("No se pudo exportar el PDF"));
                if (done)
                    done(ok);
            },
            Qt::QueuedConnection);
    }).detach();
}

ShapeFamily CanvasWidget::selectedShapeFamily(int* outVariant) const {
    if (outVariant)
        *outVariant = 0;
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* shape = id.isEmpty() ? nullptr : findShapeById(id);
    return shape ? classifyShapeFamily(*shape, outVariant) : ShapeFamily::None;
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
    if (!morphShapeToVariant(updated, family, variant))
        return false;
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
    double savedArm = 42.0 / zoom;
    QSet<QString> oldAngleIds;
    for (const ShapeItem& s : m_doc.shapes()) {
        if (!isAutoVertexAngle(s) || s.vertices.isEmpty())
            continue;
        bool match = false;
        for (const auto& att : s.attachments) {
            if (att.targetId == oldShape.id) {
                match = true;
                break;
            }
        }
        if (!match) {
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
        marker.kind = ShapeKind::AngleMarker;
        marker.label = autoVertexAngleLabel();
        marker.closed = false;
        marker.color = newShape.color;
        marker.size = std::clamp(newShape.size * 0.85, 1.4, 3.2);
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

bool CanvasWidget::setSelectedShapeFillColor(const QColor& color) {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return false;
    if (selectedItemIds().isEmpty())
        return false;
    SelectionStyle style;
    if (!color.isValid() || color.alpha() == 0) {
        style.filled = false;
    } else {
        style.filled = true;
        style.fillColor = color;
        if (!selectionStyle().fillPattern)
            style.fillPattern = m_shadePattern;
    }
    setSelectionStyle(style);
    return true;
}

bool CanvasWidget::selectedShapeIsToolRect() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* base = id.isEmpty() ? nullptr : findShapeById(id);
    return base && base->kind == ShapeKind::Rectangle && base->fromShapeTool;
}

QColor CanvasWidget::selectedRectFillColor() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* base = id.isEmpty() ? nullptr : findShapeById(id);
    if (!base || base->kind != ShapeKind::Rectangle)
        return {};
    return base->fillColor;
}

double CanvasWidget::selectedRectFillOpacity() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* base = id.isEmpty() ? nullptr : findShapeById(id);
    if (!base || base->kind != ShapeKind::Rectangle)
        return m_rectFillOpacity;
    return std::clamp(base->fillOpacity, 0.08, 1.0);
}

void CanvasWidget::setSelectedRectFill(const QColor& color, double opacity, bool recordUndo) {
    const double clampedOp = std::clamp(opacity, 0.08, 1.0);
    m_rectFillColor = color.isValid() ? color : QColor();
    m_rectFillOpacity = clampedOp;
    if (recordUndo) {
        // Solo al confirmar (no en cada movimiento del deslizador).
        writeAppSetting(QStringLiteral("shape/rectFillColor"),
                        m_rectFillColor.isValid() ? m_rectFillColor.name(QColor::HexRgb) : QString());
        writeAppSetting(QStringLiteral("shape/rectFillOpacity"), m_rectFillOpacity);
    }

    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    qsizetype found = -1;
    auto& shapes = m_doc.shapes();
    if (!id.isEmpty()) {
        for (qsizetype i = 0; i < shapes.size(); ++i) {
            if (shapes.at(i).id == id) {
                found = i;
                break;
            }
        }
    }
    if (found < 0 || shapes.at(found).locked || shapes.at(found).kind != ShapeKind::Rectangle) {
        m_rectFillDragPending = false;
        return;
    }
    const QColor nextColor = color.isValid() ? color : QColor();
    const bool unchanged = shapes.at(found).fillColor == nextColor
        && std::abs(shapes.at(found).fillOpacity - clampedOp) < 1e-4;

    if (!recordUndo) {
        // Vista previa en vivo: recordar el estado anterior una sola vez para poder deshacer al soltar.
        if (unchanged)
            return;
        if (!m_rectFillDragPending) {
            m_snapshotBeforeRectFillDrag = currentSnapshot();
            m_rectFillDragPending = true;
        }
    } else {
        const bool hadPreview = m_rectFillDragPending;
        m_rectFillDragPending = false;
        if (unchanged && !hadPreview)
            return;
        pushUndoSnapshot(hadPreview ? m_snapshotBeforeRectFillDrag : currentSnapshot());
        m_snapshotBeforeRectFillDrag = {};
    }
    shapes[found].fillColor = nextColor;
    shapes[found].fillOpacity = clampedOp;
    invalidateStaticCache();
    if (recordUndo)
        saveAutosave();
    emit stateChanged();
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

double CanvasWidget::selectedShapeAnglesRadius() const {
    const QString id = singleSelectedShapeId(m_selectedShapeId, m_selectedShapeIds);
    const ShapeItem* base = id.isEmpty() ? nullptr : findShapeById(id);
    if (!base)
        return 42.0;
    QVector<QPointF> poly = base->vertices;
    if (base->kind == ShapeKind::Rectangle && poly.size() == 2) {
        const QRectF r = QRectF(poly[0], poly[1]).normalized();
        poly = {r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    }
    if (poly.size() < 3)
        return 42.0;
    const double zoom = std::max(0.25, m_doc.viewport().zoom);
    const double tol = 6.0 / zoom;
    for (const ShapeItem& s : m_doc.shapes()) {
        if (!isAutoVertexAngle(s) || s.vertices.size() < 3)
            continue;
        for (const QPointF& v : poly) {
            if (pointDistance(s.vertices[0], v) <= tol)
                return std::clamp(pointDistance(s.vertices[0], s.vertices[1]) * zoom, 14.0, 160.0);
        }
    }
    return 42.0;
}

bool CanvasWidget::setSelectedShapeAnglesRadius(double armPx) {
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
    const double zoom = std::max(0.25, m_doc.viewport().zoom);
    const double tol = 6.0 / zoom;
    const double targetArm = std::clamp(armPx, 14.0, 160.0) / zoom;
    bool changed = false;
    for (ShapeItem& s : m_doc.shapes()) {
        if (!isAutoVertexAngle(s) || s.vertices.size() < 3)
            continue;
        for (qsizetype i = 0; i < poly.size(); ++i) {
            if (pointDistance(s.vertices[0], poly[i]) <= tol) {
                const QPointF d1 = s.vertices[1] - s.vertices[0];
                const QPointF d2 = s.vertices[2] - s.vertices[0];
                const double l1 = vecLength(d1);
                const double l2 = vecLength(d2);
                if (l1 > 1e-4 && l2 > 1e-4) {
                    const QPointF prev = poly[(i - 1 + poly.size()) % poly.size()];
                    const QPointF next = poly[(i + 1) % poly.size()];
                    const double maxArm = std::min(pointDistance(poly[i], prev), pointDistance(poly[i], next)) * 0.48;
                    const double arm = std::min(targetArm, std::max(4.0 / zoom, maxArm));
                    s.vertices[1] = s.vertices[0] + (d1 / l1) * arm;
                    s.vertices[2] = s.vertices[0] + (d2 / l2) * arm;
                    s.bounds = computeShapeBounds(s);
                    changed = true;
                }
                break;
            }
        }
    }
    if (!changed)
        return false;
    invalidateStaticCache();
    saveAutosave();
    update();
    return true;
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
        bool match = std::any_of(s.attachments.cbegin(), s.attachments.cend(),
                                 [&](const ShapeAttachment& att) { return att.targetId == base->id; });
        if (!match) {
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
        const double arm = std::min({42.0 / std::max(0.25, m_doc.viewport().zoom), l1 * 0.45, l2 * 0.45});
        ShapeItem marker;
        marker.id = freshId();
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

double CanvasWidget::selectedImageOpacity() const {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return 1.0;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == targetId)
            return std::clamp(img.opacity, 0.1, 1.0);
    }
    return 1.0;
}

bool CanvasWidget::setSelectedImageOpacity(double opacity) {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    const double clamped = std::clamp(opacity, 0.1, 1.0);
    for (ImageItem& img : m_doc.images()) {
        if (img.id == targetId && !img.isPdfPage) {
            if (img.locked)
                return false;
            if (std::abs(img.opacity - clamped) < 1e-3)
                return true;
            pushUndoSnapshot(currentSnapshot());
            img.opacity = clamped;
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            return true;
        }
    }
    return false;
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

bool CanvasWidget::selectedImageIsLocked() const {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id == targetId)
            return img.locked;
    }
    return false;
}

void CanvasWidget::flipSelectedImageHorizontal() {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return;
    for (ImageItem& img : m_doc.images()) {
        if (img.id == targetId && !img.isPdfPage && !img.locked) {
            pushUndoSnapshot(currentSnapshot());
            img.flippedH = !img.flippedH;
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            return;
        }
    }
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

bool CanvasWidget::cropSelectedImageToRect(const QRectF& normalizedRect) {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    const QRectF norm = normalizedRect.normalized().intersected(QRectF(0.0, 0.0, 1.0, 1.0));
    if (norm.width() < 0.02 || norm.height() < 0.02)
        return false;
    for (ImageItem& img : m_doc.images()) {
        if (img.id == targetId && !img.isPdfPage) {
            if (img.locked || img.image.isNull())
                return false;
            const int iw = img.image.width();
            const int ih = img.image.height();
            const int x = std::clamp(int(std::floor(norm.left() * iw)), 0, std::max(0, iw - 2));
            const int y = std::clamp(int(std::floor(norm.top() * ih)), 0, std::max(0, ih - 2));
            const int cw = std::clamp(int(std::lround(norm.width() * iw)), 2, iw - x);
            const int ch = std::clamp(int(std::lround(norm.height() * ih)), 2, ih - y);
            const QRect pxRect(x, y, cw, ch);
            QImage cropped = img.image.copy(pxRect);
            if (cropped.isNull())
                return false;
            const QRectF newRect(
                img.rect.left() + (double(x) / std::max(1, iw)) * img.rect.width(),
                img.rect.top() + (double(y) / std::max(1, ih)) * img.rect.height(),
                (double(cw) / std::max(1, iw)) * img.rect.width(),
                (double(ch) / std::max(1, ih)) * img.rect.height());
            pushUndoSnapshot(currentSnapshot());
            img.image = std::move(cropped);
            img.rect = newRect;
            // Qt no puede reescribir GIF/WebP: al recortar, la imagen queda estática con el recorte aplicado.
            img.animatedBytes.clear();
            img.animatedPaused = false;
            m_lassoBounds = lassoSelectionBounds();
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            return true;
        }
    }
    return false;
}

bool CanvasWidget::cropSelectedImageInteractiveOrRatio(double aspectRatio) {
    const QString targetId = !m_selectedImageId.isEmpty()
        ? m_selectedImageId
        : (m_selectedImageIds.size() == 1 ? *m_selectedImageIds.cbegin() : QString());
    if (targetId.isEmpty())
        return false;
    for (const ImageItem& img : m_doc.images()) {
        if (img.id != targetId || img.isPdfPage || img.locked || img.image.isNull())
            continue;
        if (aspectRatio <= 0.0)
            return cropSelectedImageToRect(QRectF(0.08, 0.08, 0.84, 0.84));
        const double curAspect = double(img.image.width()) / std::max(1, img.image.height());
        if (curAspect > aspectRatio) {
            const double nw = std::clamp(aspectRatio / curAspect, 0.05, 1.0);
            return cropSelectedImageToRect(QRectF((1.0 - nw) * 0.5, 0.0, nw, 1.0));
        }
        const double nh = std::clamp(curAspect / aspectRatio, 0.05, 1.0);
        return cropSelectedImageToRect(QRectF(0.0, (1.0 - nh) * 0.5, 1.0, nh));
    }
    return false;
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
    const int fam = std::clamp(familyIdx, 0, 9);
    const double sz = std::clamp(fontSize, 10.0, 180.0);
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
            const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
            m_textEditor->applyTextStyle(m_doc.viewport().zoom, m_textEditor->draft.color, theme.accent);
        }
        emit inlineTextEditorChanged(true, m_textEditor->geometry());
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

void CanvasWidget::convertSelectionToLatex() {
    if (m_mode != InteractionMode::None || m_selectedStrokeIds.isEmpty())
        return;
    if (m_mathOcrBusy) {
        emit toastRequested(QStringLiteral("Ya hay un reconocimiento en curso…"));
        return;
    }

    QString err;
    auto& ocr = MathOcrEngine::instance();
    if (!ocr.isRuntimeAvailable(&err)) {
        emit toastRequested(QStringLiteral("Falta runtime ONNX: ") + err);
        return;
    }
    if (!ocr.isModelReady()) {
        m_pendingMathOcrAfterDownload = true;
        auto& downloader = OcrModelDownloader::instance();
        if (downloader.isDownloading(OcrModelPack::Math)) {
            emit toastRequested(QStringLiteral("Descargando modelo matemático…"));
        } else {
            downloader.ensureModelDownloaded(OcrModelPack::Math);
        }
        return;
    }

    QVector<Stroke> selectedStrokes;
    QColor inkColor = m_color;
    bool gotColor = false;
    for (const Stroke& s : m_doc.strokes()) {
        if (m_selectedStrokeIds.contains(s.id)) {
            selectedStrokes.append(s);
            if (!gotColor && s.tool != ToolType::Highlighter && s.tool != ToolType::Laser) {
                inkColor = s.color;
                gotColor = true;
            }
        }
    }
    if (selectedStrokes.isEmpty())
        return;

    const QRectF bounds =
        computeSelectionBounds(m_doc.strokes(), m_doc.shapes(), m_selectedStrokeIds, {});
    if (bounds.isEmpty())
        return;

    const QSet<QString> idsToReplace = m_selectedStrokeIds;
    const uint64_t expectedEpoch = m_doc.sessionEpoch();
    const int expectedPage = m_doc.currentPageIndex();

    m_mathOcrBusy = true;
    emit toastRequested(QStringLiteral("Reconociendo fórmula…"));

    QPointer<CanvasWidget> guard(this);
    std::thread([guard,
                 selectedStrokes = std::move(selectedStrokes),
                 idsToReplace,
                 bounds,
                 inkColor,
                 expectedEpoch,
                 expectedPage]() mutable {
        const MathOcrResult res =
            MathOcrEngine::instance().recognizeStrokes(selectedStrokes, idsToReplace);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, res, idsToReplace, bounds, inkColor, expectedEpoch, expectedPage]() {
                if (!guard)
                    return;
                guard->m_mathOcrBusy = false;
                guard->touchOcrIdleTimer();
                if (guard->m_doc.sessionEpoch() != expectedEpoch
                    || guard->m_doc.currentPageIndex() != expectedPage) {
                    return;
                }
                if (!res.ok || res.latex.trimmed().isEmpty()) {
                    emit guard->toastRequested(
                        res.error.isEmpty()
                            ? QStringLiteral("No se pudo reconocer la fórmula")
                            : res.error);
                    return;
                }
                // Confirmar que los trazos siguen presentes en la página antes de reemplazar.
                bool anyPresent = false;
                for (const Stroke& s : guard->m_doc.strokes()) {
                    if (idsToReplace.contains(s.id)) {
                        anyPresent = true;
                        break;
                    }
                }
                if (!anyPresent)
                    return;

                guard->finishTextEditor(true);
                const QString latex = res.latex.trimmed();
                const QSizeF refSz = measureLatexFormula(latex, 32.0, true);
                double fittedFontSize = 32.0;
                if (refSz.isValid() && refSz.height() > 4.0) {
                    const double byH = 32.0 * (bounds.height() / refSz.height());
                    const double byW = (refSz.width() > 4.0)
                        ? 32.0 * (bounds.width() / refSz.width())
                        : byH;
                    fittedFontSize = std::clamp(std::min(byH, byW * 1.35), 20.0, 96.0);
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

                guard->pushUndoSnapshot(guard->currentSnapshot());
                guard->m_doc.strokes().removeIf([&](const Stroke& s) {
                    return idsToReplace.contains(s.id);
                });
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

                guard->clearSelection();
                guard->m_selectedTextId = formula.id;
                guard->invalidateStaticCache();
                guard->saveAutosave();
                emit guard->stateChanged();
                guard->update();
                emit guard->toastRequested(
                    QStringLiteral("Fórmula LaTeX lista (%1 ms) ✓").arg(res.elapsedMs));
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
    for (TextItem& item : m_doc.texts()) {
        if (item.id != m_selectedTextId)
            continue;
        if (!item.isLatex)
            return;
        if (item.locked) {
            emit toastRequested(QStringLiteral("Fórmula bloqueada · desbloquéala con el candado"));
            return;
        }
        if (item.text.trimmed() == cleaned)
            return;

        MathOcrEngine::recordUserCorrection(item.text, cleaned);

        pushUndoSnapshot(currentSnapshot());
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

void CanvasWidget::convertSelectionToText() {
    if (m_mode != InteractionMode::None || m_selectedStrokeIds.isEmpty())
        return;
    if (m_textOcrBusy) {
        emit toastRequested(QStringLiteral("Ya hay un reconocimiento en curso…"));
        return;
    }

    QString err;
    auto& ocr = HandwritingOcrEngine::instance();
    if (!ocr.isRuntimeAvailable(&err)) {
        emit toastRequested(QStringLiteral("Falta runtime ONNX: ") + err);
        return;
    }
    if (!ocr.isModelReady()) {
        m_pendingTextOcrAfterDownload = true;
        auto& downloader = OcrModelDownloader::instance();
        if (downloader.isDownloading(OcrModelPack::Handwriting)) {
            emit toastRequested(QStringLiteral("Descargando modelo de escritura…"));
        } else {
            downloader.ensureModelDownloaded(OcrModelPack::Handwriting);
        }
        return;
    }

    QVector<Stroke> selectedStrokes;
    QColor inkColor = m_color;
    bool gotColor = false;
    for (const Stroke& s : m_doc.strokes()) {
        if (m_selectedStrokeIds.contains(s.id)) {
            selectedStrokes.append(s);
            if (!gotColor && s.tool != ToolType::Highlighter && s.tool != ToolType::Laser) {
                inkColor = s.color;
                gotColor = true;
            }
        }
    }
    if (selectedStrokes.isEmpty())
        return;

    const QRectF bounds =
        computeSelectionBounds(m_doc.strokes(), m_doc.shapes(), m_selectedStrokeIds, {});
    if (bounds.isEmpty())
        return;

    const QSet<QString> idsToReplace = m_selectedStrokeIds;
    const uint64_t expectedEpoch = m_doc.sessionEpoch();
    const int expectedPage = m_doc.currentPageIndex();
    const int preferredFontFamily =
        std::clamp(readAppSetting(QStringLiteral("text/fontFamily"), 0).toInt(), 0, 9);

    m_textOcrBusy = true;
    emit toastRequested(QStringLiteral("Reconociendo escritura…"));

    QPointer<CanvasWidget> guard(this);
    std::thread([guard,
                 selectedStrokes = std::move(selectedStrokes),
                 idsToReplace,
                 bounds,
                 inkColor,
                 expectedEpoch,
                 expectedPage,
                 preferredFontFamily]() mutable {
        const HandwritingOcrResult res =
            HandwritingOcrEngine::instance().recognizeStrokes(selectedStrokes, idsToReplace);
        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard,
             res,
             idsToReplace,
             bounds,
             inkColor,
             expectedEpoch,
             expectedPage,
             preferredFontFamily]() {
                if (!guard)
                    return;
                guard->m_textOcrBusy = false;
                guard->touchOcrIdleTimer();
                if (guard->m_doc.sessionEpoch() != expectedEpoch
                    || guard->m_doc.currentPageIndex() != expectedPage) {
                    return;
                }
                if (!res.ok || res.text.trimmed().isEmpty()) {
                    emit guard->toastRequested(
                        res.error.isEmpty()
                            ? QStringLiteral("No se pudo reconocer la escritura")
                            : res.error);
                    return;
                }
                // Confirmar que los trazos siguen presentes en la página antes de reemplazar.
                bool anyPresent = false;
                for (const Stroke& s : guard->m_doc.strokes()) {
                    if (idsToReplace.contains(s.id)) {
                        anyPresent = true;
                        break;
                    }
                }
                if (!anyPresent)
                    return;

                guard->finishTextEditor(true);
                const QString recognized = res.text.trimmed();
                const int lineCount = std::max<int>(1, recognized.split(QLatin1Char('\n')).size());
                const double targetH = (res.estimatedLineHeight > 4.0)
                    ? res.estimatedLineHeight
                    : (bounds.height() / double(lineCount));
                const QFontMetricsF fm(textFont(32.0, preferredFontFamily, false, false));
                const double refH = (fm.capHeight() > 4.0) ? fm.capHeight() : fm.ascent();
                double fittedFontSize = 32.0;
                if (refH > 1.0)
                    fittedFontSize = 32.0 * (targetH / refH);
                double maxRefLineW = 0.0;
                for (const QString& ln : recognized.split(QLatin1Char('\n')))
                    maxRefLineW = std::max(maxRefLineW, fm.horizontalAdvance(ln));
                if (maxRefLineW > 4.0 && bounds.width() > 4.0) {
                    const double byW = 32.0 * (bounds.width() / maxRefLineW);
                    fittedFontSize = std::min(fittedFontSize, byW * 1.25);
                }
                fittedFontSize = std::clamp(fittedFontSize, 16.0, 96.0);

                TextItem item;
                item.id = freshId();
                item.text = recognized;
                item.color = inkColor;
                item.fontSize = fittedFontSize;
                item.isLatex = false;
                item.fontFamilyIndex = preferredFontFamily;
                item.wrapWidth = 0.0;
                item.pos = bounds.topLeft();
                const QRectF rawBounds = computeTextWorldBounds(item);
                if (!rawBounds.isEmpty())
                    item.pos.ry() += (bounds.center().y() - rawBounds.center().y());
                item.bounds = computeTextWorldBounds(item);

                guard->pushUndoSnapshot(guard->currentSnapshot());
                guard->m_doc.strokes().removeIf([&](const Stroke& s) {
                    return idsToReplace.contains(s.id);
                });
                guard->m_doc.texts().append(item);

                // Guardar alternativas OCR (únicas, máximo 4) y texto original para aprendizaje.
                QStringList alts;
                auto appendUnique = [&alts](const QString& raw) {
                    const QString cleaned = raw.trimmed();
                    if (cleaned.isEmpty() || alts.size() >= 4)
                        return;
                    if (!alts.contains(cleaned))
                        alts.append(cleaned);
                };
                appendUnique(recognized);
                for (const QString& cand : res.candidates)
                    appendUnique(cand);

                if (guard->m_textOcrAltEpoch != guard->m_doc.sessionEpoch()) {
                    guard->m_textOcrAlternatives.clear();
                    guard->m_textOcrOriginals.clear();
                    guard->m_textOcrAltOrder.clear();
                    guard->m_textOcrAltEpoch = guard->m_doc.sessionEpoch();
                }
                if (alts.size() > 1)
                    guard->m_textOcrAlternatives.insert(item.id, alts);
                guard->m_textOcrOriginals.insert(item.id, item.text);
                guard->m_textOcrAltOrder.removeAll(item.id);
                guard->m_textOcrAltOrder.append(item.id);
                while (guard->m_textOcrAltOrder.size() > 24) {
                    const QString evicted = guard->m_textOcrAltOrder.takeFirst();
                    guard->m_textOcrAlternatives.remove(evicted);
                    guard->m_textOcrOriginals.remove(evicted);
                }

                guard->clearSelection();
                guard->m_selectedTextId = item.id;
                guard->invalidateStaticCache();
                guard->saveAutosave();
                emit guard->stateChanged();
                guard->update();
                emit guard->toastRequested(
                    QStringLiteral("Texto reconocido (%1 ms) ✓").arg(res.elapsedMs));
            },
            Qt::QueuedConnection);
    }).detach();
}

QStringList CanvasWidget::selectedTextOcrAlternatives() const {
    if (m_selectedTextId.isEmpty() || m_doc.sessionEpoch() != m_textOcrAltEpoch)
        return {};
    const auto it = m_textOcrAlternatives.constFind(m_selectedTextId);
    if (it == m_textOcrAlternatives.cend() || it.value().size() <= 1)
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId) {
            if (item.isLatex)
                return {};
            if (!it.value().contains(item.text.trimmed()))
                return {};
            return it.value();
        }
    }
    return {};
}

QString CanvasWidget::selectedPlainText() const {
    if (m_selectedTextId.isEmpty())
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? QString() : item.text;
    }
    return {};
}

void CanvasWidget::applySelectedTextOcrAlternative(const QString& newText) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    const QString cleaned = newText.trimmed();
    if (cleaned.isEmpty())
        return;
    finishTextEditor(true);
    for (TextItem& item : m_doc.texts()) {
        if (item.id != m_selectedTextId)
            continue;
        if (item.isLatex)
            return;
        if (item.locked) {
            emit toastRequested(QStringLiteral("Texto bloqueado · desbloquéalo con el candado"));
            return;
        }
        if (item.text.trimmed() == cleaned)
            return;

        HandwritingOcrEngine::recordUserCorrection(item.text, cleaned);

        pushUndoSnapshot(currentSnapshot());
        const QRectF oldBounds = item.bounds.isEmpty() ? computeTextWorldBounds(item) : item.bounds;
        const QPointF oldCenter = oldBounds.center();
        item.text = cleaned;
        const QRectF nextBounds = computeTextWorldBounds(item);
        if (!nextBounds.isEmpty())
            item.pos.ry() += (oldCenter.y() - nextBounds.center().y());
        item.bounds = computeTextWorldBounds(item);

        if (m_textOcrAltEpoch != m_doc.sessionEpoch()) {
            m_textOcrAlternatives.clear();
            m_textOcrOriginals.clear();
            m_textOcrAltOrder.clear();
            m_textOcrAltEpoch = m_doc.sessionEpoch();
        }
        m_textOcrOriginals.insert(item.id, cleaned);
        auto& alts = m_textOcrAlternatives[item.id];
        if (!alts.contains(cleaned)) {
            if (alts.size() < 4)
                alts.append(cleaned);
            else if (!alts.isEmpty())
                alts.last() = cleaned;
        }
        m_textOcrAltOrder.removeAll(item.id);
        m_textOcrAltOrder.append(item.id);
        while (m_textOcrAltOrder.size() > 24) {
            const QString evicted = m_textOcrAltOrder.takeFirst();
            m_textOcrAlternatives.remove(evicted);
            m_textOcrOriginals.remove(evicted);
        }

        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

QVector<SpellIssue> CanvasWidget::selectedTextSpellIssues() const {
    if (m_selectedTextId.isEmpty())
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? QVector<SpellIssue>{}
                                : SpellChecker::instance().analyzeText(item.text);
    }
    return {};
}

void CanvasWidget::autocorrectSelectedText() {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    finishTextEditor(true);
    for (TextItem& item : m_doc.texts()) {
        if (item.id != m_selectedTextId)
            continue;
        if (item.isLatex)
            return;
        if (item.locked) {
            emit toastRequested(QStringLiteral("Texto bloqueado"));
            return;
        }
        int changes = 0;
        const QString fixed = SpellChecker::instance().autocorrectText(item.text, &changes);
        if (changes == 0 || fixed == item.text) {
            emit toastRequested(QStringLiteral("Sin errores de ortografía"));
            return;
        }
        if (m_textOcrAltEpoch == m_doc.sessionEpoch() && m_textOcrOriginals.contains(item.id)) {
            HandwritingOcrEngine::recordUserCorrection(item.text, fixed);
            m_textOcrOriginals[item.id] = fixed;
        }
        pushUndoSnapshot(currentSnapshot());
        item.text = fixed;
        item.bounds = computeTextWorldBounds(item);
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        emit toastRequested(changes == 1
                                ? QStringLiteral("1 corrección aplicada ✓")
                                : QStringLiteral("%1 correcciones aplicadas ✓").arg(changes));
        return;
    }
}

void CanvasWidget::applySpellFixToSelectedText(int start, int length, const QString& replacement) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    finishTextEditor(true);
    for (TextItem& item : m_doc.texts()) {
        if (item.id != m_selectedTextId)
            continue;
        if (item.isLatex)
            return;
        if (item.locked) {
            emit toastRequested(QStringLiteral("Texto bloqueado"));
            return;
        }
        if (start < 0 || length <= 0 || start + length > item.text.size())
            return;
        QString fixed = item.text;
        fixed.replace(start, length, replacement);
        if (fixed == item.text)
            return;
        if (m_textOcrAltEpoch == m_doc.sessionEpoch() && m_textOcrOriginals.contains(item.id)) {
            HandwritingOcrEngine::recordUserCorrection(item.text, fixed);
            m_textOcrOriginals[item.id] = fixed;
        }
        pushUndoSnapshot(currentSnapshot());
        item.text = fixed;
        item.bounds = computeTextWorldBounds(item);
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

void CanvasWidget::ignoreSpellWordOnSelectedText(const QString& word) {
    const QString cleaned = word.trimmed();
    if (cleaned.isEmpty())
        return;
    SpellChecker::ignoreWord(cleaned);
    emit stateChanged();
    update();
    emit toastRequested(QStringLiteral("«%1» añadida a tu diccionario").arg(cleaned));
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

    const QVector<Stroke>& strokes = m_doc.strokes();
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

        // Si el resultado greedy rápido ya evalúa limpio, terminamos al instante.
        // Solo si falla hacemos un segundo intento con encuadre ajustado y trazo más lleno.
        MathOcrResult altRes;
        bool needRetry = !res.ok || res.latex.trimmed().isEmpty();
        if (!needRetry) {
            const MathEvalResult firstTry = evaluateLatex(res.latex);
            needRetry = !firstTry.ok;
        }
        if (needRetry) {
            const QImage tightImg =
                MathOcrEngine::rasterizeStrokesForOcrTight(job.exprStrokes, job.groupIds);
            if (!tightImg.isNull())
                altRes = ocr.recognizeImageFast(tightImg);
        }

        if (!guard)
            return;
        QMetaObject::invokeMethod(
            guard,
            [guard, res, altRes, job = std::move(job)]() {
                if (!guard)
                    return;
                guard->m_mathOcrBusy = false;
                guard->touchOcrIdleTimer();
                auto finish = [&]() {
                    guard->startNextPendingSmartCalc();
                };
                if (guard->m_doc.sessionEpoch() != job.expectedEpoch
                    || guard->m_doc.currentPageIndex() != job.expectedPage) {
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

                // 1) Primer candidato de la pasada estándar
                if (res.ok && !tryCandidate(res.latex)) {
                    // 2) Candidatos de la pasada con encuadre ajustado (por orden de confianza)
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

                if (!eval.ok) {
                    qInfo() << "SmartCalc: no evaluable. pass1:" << res.latex
                            << "pass2:" << altRes.latex << "err:" << eval.error;
                    finish();
                    return; // silencio para el usuario
                }
                qInfo() << "SmartCalc: evaluación" << chosenLatex << "->" << eval.value;

                // El "=" y al menos un trazo de la expresión deben seguir ahí.
                bool topPresent = false, bottomPresent = false, anyGroupStroke = false;
                for (const Stroke& s : guard->m_doc.strokes()) {
                    if (s.id == job.topId)
                        topPresent = true;
                    if (s.id == job.bottomId)
                        bottomPresent = true;
                    if (job.groupIds.contains(s.id))
                        anyGroupStroke = true;
                }
                if (!topPresent || !bottomPresent || !anyGroupStroke) {
                    finish();
                    return;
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
                guard->m_doc.texts().append(result);
                guard->invalidateStaticCache();
                guard->saveAutosave();
                guard->update();
                emit guard->stateChanged();
                finish();
            },
            Qt::QueuedConnection);
    }).detach();
}

bool CanvasWidget::setInlineTextExtendedStyle(TextAlign align, TextListKind listKind,
                                              TextEffect effect, const QColor& effectColor) {
    const TextAlign safeAlign = TextAlign(clampedEnumValue(int(align), 2));
    const TextListKind safeList = TextListKind(clampedEnumValue(int(listKind), 2));
    const TextEffect safeEffect = TextEffect(clampedEnumValue(int(effect), 5));
    writeAppSetting(QStringLiteral("text/align"), int(safeAlign));
    writeAppSetting(QStringLiteral("text/list"), int(safeList));
    writeAppSetting(QStringLiteral("text/fx"), int(safeEffect));
    if (effectColor.isValid())
        writeAppSetting(QStringLiteral("text/fxColor"), effectColor.name(QColor::HexArgb));
    else
        removeAppSetting(QStringLiteral("text/fxColor"));

    if (m_textEditor) {
        m_textEditor->draft.align = safeAlign;
        m_textEditor->draft.listKind = safeList;
        m_textEditor->draft.effect = safeEffect;
        m_textEditor->draft.effectColor = effectColor;
        const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
        m_textEditor->applyTextStyle(m_doc.viewport().zoom, m_textEditor->draft.color, theme.accent);
        emit inlineTextEditorChanged(true, m_textEditor->geometry());
        emit stateChanged();
        return true;
    }
    QSet<QString> ids = m_selectedTextIds;
    if (!m_selectedTextId.isEmpty())
        ids.insert(m_selectedTextId);
    if (ids.isEmpty())
        return false;
    DocumentSnapshot before = currentSnapshot();
    bool touched = false;
    for (TextItem& item : m_doc.texts()) {
        if (!ids.contains(item.id) || item.locked)
            continue;
        item.align = safeAlign;
        item.listKind = safeList;
        item.effect = safeEffect;
        item.effectColor = effectColor;
        item.bounds = computeTextWorldBounds(item);
        touched = true;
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

bool CanvasWidget::isSelectionBaseLayer() const {
    const QSet<QString> ids = selectedItemIds();
    if (ids.isEmpty())
        return false;
    bool found = false;
    auto inspect = [&](const auto& items) {
        for (const auto& item : items) {
            if (!ids.contains(item.id))
                continue;
            found = true;
            if (!item.baseLayer)
                return false;
        }
        return true;
    };
    return inspect(m_doc.shapes()) && inspect(m_doc.texts()) && inspect(m_doc.images()) && found;
}

void CanvasWidget::toggleSelectionBaseLayer() {
    const QSet<QString> ids = selectedItemIds();
    if (ids.isEmpty())
        return;
    const bool makeBase = !isSelectionBaseLayer();
    DocumentSnapshot before = currentSnapshot();
    auto apply = [&](auto& items) {
        for (auto& item : items) {
            if (ids.contains(item.id))
                item.baseLayer = makeBase;
        }
    };
    apply(m_doc.shapes());
    apply(m_doc.texts());
    apply(m_doc.images());
    pushUndoSnapshot(before);
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

bool CanvasWidget::isPresentationDocument() const {
    return m_doc.documentKind() == DocumentKind::Presentation
        || m_doc.pageFormat() == PageFormat::Slide16x9;
}

void CanvasWidget::addSlideWithLayout(int slideLayoutKind) {
    if (m_mode != InteractionMode::None)
        return;
    finishTextEditor(true);
    const auto kind = static_cast<SlideLayoutKind>(std::clamp(slideLayoutKind, 0, 5));
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const std::optional<PageBackdrop> backdrop = m_doc.currentPage().backdrop;
    PageData page = buildSlidePage(kind, theme, m_doc.pageCount() + 1,
                                   QStringLiteral("CLASE"), QString(), backdrop);
    page.viewport = fittedSheetViewport(m_doc.pageFormat(), size());
    insertPages(m_doc.currentPageIndex() + 1, {page});
    resetViewport();
    emit toastRequested(tr("Diapositiva añadida ✓"));
}

void CanvasWidget::insertSlideBlock(int slideBlockKind) {
    if (m_mode != InteractionMode::None)
        return;
    finishTextEditor(true);
    const auto kind = static_cast<SlideBlockKind>(std::clamp(slideBlockKind, 0, 2));
    const QPointF center = screenToWorld(rect().center());
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const int ordinal = nextProblemOrdinal(m_doc.pages());
    const GeneratedSlideBlock block = buildSlideBlock(kind, center, theme, ordinal);
    insertExtractedContent(block.shapes, block.texts, false);
}

} // namespace finily
