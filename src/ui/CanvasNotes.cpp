#include "CanvasWidget.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/TextEngine.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QPainter>
#include <QRectF>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

QImage renderCroppedPdfRegion(const ImageItem& pdfImg, const QRectF& worldRect) {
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

QImage renderAnnotatedPdfRegion(const PageData& page, const ImageItem& pdfImg,
                                const QRectF& worldRect, bool hlBehindInk) {
    const QRectF targetRect = worldRect.intersected(pdfImg.rect);
    if (targetRect.width() < 2.0 || targetRect.height() < 2.0)
        return {};
    QImage out = renderCroppedPdfRegion(pdfImg, targetRect);
    if (out.isNull())
        return out;

    const double sx = out.width() / targetRect.width();
    const double sy = out.height() / targetRect.height();
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.scale(sx, sy);
    p.translate(-targetRect.topLeft());

    for (const auto& img : page.images) {
        if (img.isPdfPage || !img.rect.intersects(targetRect) || img.image.isNull())
            continue;
        drawImageItem(p, img, img.image);
    }
    for (const auto& sh : page.shapes) {
        if (sh.kind == ShapeKind::ShadedRegion && sh.bounds.intersects(targetRect))
            drawShape(p, sh);
    }
    auto drawStrokes = [&](bool highlights) {
        for (const auto& s : page.strokes) {
            if ((s.tool == ToolType::Highlighter) != highlights)
                continue;
            const double pad = std::max(16.0, s.size * 5.0);
            if (s.bounds.adjusted(-pad, -pad, pad, pad).intersects(targetRect))
                drawStroke(p, s, true);
        }
    };
    auto drawNonShadedShapes = [&]() {
        for (const auto& sh : page.shapes) {
            if (sh.kind != ShapeKind::ShadedRegion && sh.bounds.intersects(targetRect))
                drawShape(p, sh);
        }
    };
    if (hlBehindInk) {
        drawStrokes(true);
        drawNonShadedShapes();
        drawStrokes(false);
    } else {
        drawNonShadedShapes();
        drawStrokes(false);
        drawStrokes(true);
    }
    for (const auto& tx : page.texts) {
        if (tx.bounds.isEmpty() || tx.bounds.intersects(targetRect))
            drawRichTextItem(p, tx, false);
    }
    return out;
}

} // namespace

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
    if (dstIdx < 0) {
        emit toastRequested(tr("La página de destino ya no existe"));
        return false;
    }
    if (m_notesPageInSplit && m_notesPageInSplit(dstIdx))
        return true; // en dos lados se ve al costado, sin perder esta página
    jumpToPageFromLink(dstIdx);
    // Centrar la vista en el marcador destino si existe
    const auto& dstAnchors = m_doc.noteAnchors();
    for (const auto& da : dstAnchors) {
        if ((!anchor.targetAnchorId.isEmpty() && da.id == anchor.targetAnchorId)
            || (da.number == anchor.number && da.isReturn != anchor.isReturn)) {
            const Viewport& vp = m_doc.viewport();
            const QRectF seen(-vp.x / vp.zoom, -vp.y / vp.zoom, width() / vp.zoom, height() / vp.zoom);
            if (seen.contains(da.rect))
                break; // ya se ve: la hoja no se mueve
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

int CanvasWidget::noteSourcePage(int page) const {
    const QString& source = m_doc.page(page).notesSourcePageId;
    return source.isEmpty() ? -1 : m_doc.pageIndexById(source);
}

// De una hoja de apuntes a la página de donde salió, por su marcador si aún está.
void CanvasWidget::returnFromNote() {
    const QPointF middle((width() * 0.5 - m_doc.viewport().x) / m_doc.viewport().zoom,
                         (height() * 0.5 - m_doc.viewport().y) / m_doc.viewport().zoom);
    const NoteAnchor* nearest = nullptr;
    for (const auto& na : m_doc.noteAnchors())
        if (na.isReturn && (!nearest || std::abs(na.rect.center().y() - middle.y()) < std::abs(nearest->rect.center().y() - middle.y())))
            nearest = &na;
    if (nearest) {
        const NoteAnchor copy = *nearest;
        if (activateNoteAnchor(copy))
            return;
    }
    jumpToPageFromLink(noteSourcePage(m_doc.currentPageIndex()));
}

const NoteAnchor* CanvasWidget::noteAnchorById(const QString& id) const {
    for (const auto& na : m_doc.noteAnchors())
        if (na.id == id)
            return &na;
    return nullptr;
}

bool CanvasWidget::goToNoteAnchorTarget(const QString& anchorId) {
    const NoteAnchor* na = noteAnchorById(anchorId);
    if (!na)
        return false;
    const NoteAnchor copy = *na; // activateNoteAnchor cambia de página
    return activateNoteAnchor(copy);
}

int CanvasWidget::noteAnchorTargetPage(const QString& anchorId) const {
    const NoteAnchor* na = noteAnchorById(anchorId);
    return na ? m_doc.pageIndexById(na->targetPageId) : -1;
}

bool CanvasWidget::noteAnchorIsReturn(const QString& anchorId) const {
    const NoteAnchor* na = noteAnchorById(anchorId);
    return na && na->isReturn;
}

// Borra el marcador y su pareja en la otra página (① ↔ ↩) en un solo paso deshacible.
// El recorte copiado en la hoja de apuntes se conserva.
void CanvasWidget::deleteNoteAnchorPair(const QString& anchorId) {
    const NoteAnchor* found = noteAnchorById(anchorId);
    if (!found)
        return;
    const NoteAnchor anchor = *found;
    m_doc.pushPageHistory();
    auto& here = m_doc.mutablePage(m_doc.currentPageIndex()).noteAnchors;
    here.erase(std::remove_if(here.begin(), here.end(),
                              [&](const NoteAnchor& na) { return na.id == anchor.id; }),
               here.end());
    const int dstIdx = m_doc.pageIndexById(anchor.targetPageId);
    if (dstIdx >= 0 && dstIdx != m_doc.currentPageIndex()) {
        auto& there = m_doc.mutablePage(dstIdx).noteAnchors;
        there.erase(std::remove_if(there.begin(), there.end(), [&](const NoteAnchor& na) {
                        return (!anchor.targetAnchorId.isEmpty() && na.id == anchor.targetAnchorId)
                            || na.targetAnchorId == anchor.id
                            || (na.number == anchor.number && na.isReturn != anchor.isReturn);
                    }),
                    there.end());
    }
    m_hoveredNoteAnchorId.clear();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Marcador #%1 eliminado").arg(anchor.number));
    update();
}

CanvasWidget::PdfCrop CanvasWidget::pdfRegionCrop() const {
    const QRectF region = !m_pdfRegionSelection.isEmpty()
        ? m_pdfRegionSelection
        : (!m_lastPdfLassoRegion.isEmpty() ? m_lastPdfLassoRegion : m_lassoBounds);
    for (const auto& img : m_doc.images())
        if (!region.isEmpty() && img.isPdfPage && img.rect.intersects(region))
            return {renderAnnotatedPdfRegion(m_doc.currentPage(), img, region, m_hlDrawBehindInk),
                    region.intersected(img.rect)};
    return {};
}

void CanvasWidget::copyPdfRegionCrop() {
    const PdfCrop crop = pdfRegionCrop();
    if (!crop.image.isNull()) {
        QGuiApplication::clipboard()->setImage(crop.image);
        emit toastRequested(QStringLiteral("Recorte copiado al portapapeles"));
    }
    clearPdfRegionSelection();
}

// Pone el recorte en esta hoja y lo deja elegido, listo para moverlo.
bool CanvasWidget::insertPdfCrop(const QImage& image, const QRectF& world) {
    if (image.isNull() || world.isEmpty() || !preparePageChange())
        return false;
    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    m_tool = ToolType::Select;
    ImageItem item;
    item.id = freshId();
    // Cuatro píxeles por unidad de hoja: nítido hasta con mucho zoom y sin engordar el archivo.
    const QSize enough = (world.size() * 4.0).toSize();
    item.image = image.width() > enough.width() && !enough.isEmpty()
        ? image.scaled(enough, Qt::IgnoreAspectRatio, Qt::SmoothTransformation) : image;
    item.rect = world;
    m_doc.images().append(item);
    m_selectedImageId = item.id;
    invalidateStaticCache();
    saveAutosave();
    updateCursorShape();
    emit stateChanged();
    update();
    return true;
}

bool CanvasWidget::prepareToLeave() {
    return preparePageChange();
}

NotebookSession CanvasWidget::leaveSession() {
    waitForAutosave(); // lo que ya se estaba guardando es de este documento, no del que entra
    return m_doc.leaveSession();
}

NotePlacement CanvasWidget::notePlacement() {
    return NotePlacement(std::clamp(readAppSetting(QStringLiteral("notes/placement"), 0).toInt(), 0, 2));
}

void CanvasWidget::setNotePlacement(NotePlacement placement) {
    writeAppSetting(QStringLiteral("notes/placement"), int(placement));
}

void CanvasWidget::createNoteFromPdfRegion() {
    if (!preparePageChange())
        return;
    const QRectF region = !m_pdfRegionSelection.isEmpty()
        ? m_pdfRegionSelection
        : (!m_lastPdfLassoRegion.isEmpty() ? m_lastPdfLassoRegion : m_lassoBounds);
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

    const QImage snippet = renderAnnotatedPdfRegion(m_doc.currentPage(), *pdfImg, targetRect, m_hlDrawBehindInk);
    const double pdfRectW = pdfImg->rect.width();
    const double pdfRectH = pdfImg->rect.height();

    const int srcIdx = m_doc.currentPageIndex();
    const QString existingSrcId = m_doc.page(srcIdx).id;
    const QRectF sheetRect(0.0, 0.0, pdfRectW, pdfRectH);

    // El recorte, a su tamaño y con aire para escribir al lado.
    const double maxW = std::clamp(pdfRectW * 0.44, 180.0, std::max(180.0, pdfRectW - 72.0));
    const double maxH = std::max(80.0, pdfRectH * 0.36);
    QSizeF cropSize;
    if (!snippet.isNull())
        cropSize = QSizeF(snippet.size()).scaled(std::min(maxW, targetRect.width()), maxH, Qt::KeepAspectRatio)
                       .expandedTo(QSizeF(48.0, 32.0));
    // Lo que tiene que quedar libre para compartir hoja: el apunte entero y sitio para escribir debajo.
    const NotePlacement placement = notePlacement();
    const double needed = placement == NotePlacement::Together ? 180.0
                                                                : 36.0 + cropSize.height() + std::max(110.0, pdfRectH * 0.2);

    // Buscar la última hoja de apuntes de esta página donde quepa.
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
                if (placement != NotePlacement::OwnPage && computeNextSlotY(m_doc.page(i)) + needed <= sheetRect.height())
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

    const QColor accent = kMarkBlue;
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
        const double room = std::max(80.0, sheetRect.height() - nextY - 56.0);
        if (cropSize.height() > room)
            cropSize.scale(cropSize.width(), room, Qt::KeepAspectRatio);
        ImageItem cropItem;
        cropItem.id = freshId();
        cropItem.image = snippet;
        cropItem.rect = QRectF(QPointF(36.0, nextY + 36.0), cropSize);
        m_doc.mutablePage(notesIdx).images.append(cropItem);
    }

    clearSelection();
    m_doc.goToPage(srcIdx); // añadir la hoja de apuntes deja el documento en ella: se vuelve a la que se leía
    // Con vista dividida abierta el apunte se muestra en el panel vecino y el lienzo
    // se queda en la página que se estaba leyendo.
    if (!m_notesPageInSplit || !m_notesPageInSplit(notesIdx)) {
        jumpToPageFromLink(notesIdx);
        // Encuadrar la hoja de apuntes igual que una página del PDF
        m_doc.viewport() = fittedPdfViewport(sheetRect, availableViewportSize());
        rememberFit();
        emit viewportChanged(m_doc.viewport().zoom);
    }
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
    emit toastRequested(QStringLiteral("Apunte #%1 creado").arg(nextNum));
    update();
}

} // namespace finily
