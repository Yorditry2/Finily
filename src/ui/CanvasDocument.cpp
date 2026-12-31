#include "CanvasWidget.h"
#include "engine/Watermark.h"
#include "CanvasWidgetInternal.h"
#include "core/Utils.h"

#include <QPainter>
#include <QMetaObject>

#include <algorithm>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <optional>
#include <utility>

namespace finily {
void CanvasWidget::finishTextEditor(bool accept) {
    if (m_textEditor)
        m_textEditor->finish(accept);
}

bool CanvasWidget::isInlineTextEditing() const {
    return m_textEditor != nullptr;
}

void CanvasWidget::focusInlineTextEditor() {
    if (m_textEditor && m_textEditor->isVisible())
        m_textEditor->setFocus(Qt::OtherFocusReason);
}

NotebookDocument::DocumentToolSettings CanvasWidget::toolSettingsForDocument() const {
    NotebookDocument::DocumentToolSettings settings;
    settings.shapeKind = m_shapeKind;
    settings.holdToShapeEnabled = m_holdToShapeEnabled;
    settings.smartGuidesEnabled = m_smartGuidesEnabled;
    settings.swapPenButtons = m_swapPenButtons;
    settings.pressureProfile = m_pressureProfile;
    settings.pressureCurve = m_pressureCurve;
    return settings;
}

void CanvasWidget::applyDocumentToolSettings(const NotebookDocument::DocumentToolSettings& settings) {
    m_shapeKind = settings.shapeKind;
    m_holdToShapeEnabled =
        readAppSetting(QStringLiteral("autoShape/holdToShape"), settings.holdToShapeEnabled).toBool();
    m_smartGuidesEnabled = settings.smartGuidesEnabled;
    m_smartGuideOptions.enabled = m_smartGuidesEnabled;
    m_swapPenButtons = settings.swapPenButtons;
    m_pressureProfile = settings.pressureProfile;
    m_pressureCurve = settings.pressureCurve;
    if (m_pressureProfile == PressureProfile::Light) {
        // Documento sin perfil propio: se aplica la calibración personal del usuario.
        if (const auto custom = readCustomPressureCurve()) {
            m_pressureProfile = PressureProfile::Custom;
            m_pressureCurve = *custom;
        }
    }
}

void CanvasWidget::waitForAutosave() {
    reportSave(m_backgroundSave.finish(m_doc));
    if (m_saveRequested) {
        m_autosaveTimer->stop();
        writeAutosaveNow(false);
    }
}

// Las señales van en cola: esto también corre al cerrar o a mitad de un cambio de documento.
void CanvasWidget::reportSave(const std::optional<BackgroundSave::Result>& result) {
    if (!result)
        return;
    if (!m_idleMemoryTimer->isActive())
        m_idleMemoryTimer->start();
    QMetaObject::invokeMethod(this, [this, r = *result] {
        if (r.requested)
            emit toastRequested(r.ok ? tr("Cuaderno guardado") : tr("No se pudo guardar el cuaderno"));
        else if (!r.ok && r.current && !r.wroteNotebook)
            emit toastRequested(tr("No se pudo guardar la copia de recuperación"));
        if (r.current && (r.wroteNotebook || r.requested))
            emit stateChanged();
        if (r.ok && r.current)
            emit autosaveCompleted();
    }, Qt::QueuedConnection);
}

bool CanvasWidget::preparePageChange() {
    if (m_mode == InteractionMode::LaserTrail)
        m_mode = InteractionMode::None;
    if (m_mode != InteractionMode::None)
        return false;
    finishTextEditor(true);
    if (m_polylineActive)
        finishActivePolyline();
    m_zoomAnimation->stop();
    return true;
}

void CanvasWidget::afterPageLoaded(bool structureChanged) {
    m_zoomAnimation->stop();
    if (m_viewportSettleTimer)
        m_viewportSettleTimer->stop();
    cancelPendingInkPacing();
    stopShapePulse();
    finishHandwritingTransition(false);
    clearPenCursor();
    m_holdTimer->stop();
    clearPendingHandwriting();
    clearPendingFormula();
    m_laserTimer->stop();
    m_laserLines.clear();
    m_lastFillId.clear();
    m_cropImageId.clear();
    m_lastLaserRect = {};
    m_mode = InteractionMode::None;
    m_tabletActive = false;
    m_tabletTipDown = false;
    m_tabletLiftRun = 0;
    m_tabletPendingPress = false;
    m_tabletPendingSamples.clear();
    m_hasActiveStroke = false;
    m_activeStroke = {};
    m_activePdfHighlightRects.clear();
    m_pdfHighlightLatched = false;
    m_lastLiveDirtyRect = {};
    m_liveInkPending = false;
    m_liveInk.reset();
    m_liveInkLayer = QImage();
    m_hasActiveShape = false;
    m_holdSnappedToShape = false;
    m_polylineActive = false;
    m_lastPolylineTapMs = -1;
    m_polylineVertices.clear();
    m_polylineSnapClose = false;
    m_showEraserCursor = false;
    m_eraserCursorRect = {};
    m_linkedPreview = false;
    m_activeGuides.clear();
    m_lassoPolygon.clear();
    m_pdfRegionSelection = {};
    const int stage = m_doc.currentPageIndex();
    const bool newStage = structureChanged || stage != m_stagePage; // deshacer algo no mueve lo que ven
    m_stagePage = stage;
    if (newStage) { // cada página empieza entera y sin nada señalado
        m_audienceZoom = {};
        m_scene = -1;
        m_sceneNext = 0;
        m_sceneFocus = -1;
    } else if (m_scene >= scenes().size()) {
        m_scene = -1;
    }
    m_markingZoom = false;
    m_focusStep = 0;
    m_lastPdfLassoRegion = {};
    m_rightClickPending = false;

    Viewport& vp = m_doc.viewport();
    bool autoFitted = false;
    if (!size().isEmpty() && vp.x == 0.0 && vp.y == 0.0 && vp.zoom == 1.0) {
        autoFitted = true;
        bool fittedPdf = false;
        const QSize avail = availableViewportSize();
        for (const auto& image : m_doc.images()) {
            if (image.isPdfPage && !image.rect.isEmpty()) {
                vp = fittedPdfViewport(image.rect, avail);
                fittedPdf = true;
                break;
            }
        }
        if (!fittedPdf && !m_doc.currentPage().notesSheetRect.isEmpty()) {
            vp = fittedPdfViewport(m_doc.currentPage().notesSheetRect, avail);
            fittedPdf = true;
        }
        if (!fittedPdf && m_doc.pageFormat() != PageFormat::Infinite)
            vp = fittedSheetViewport(m_doc.pageFormat(), avail);
    }

    if (newStage && m_audienceWatching && !scenes().isEmpty())
        vp = wholeViewport(); // pudo quedar acercada al prepararla
    clampFiniteViewport();
    if (autoFitted)
        rememberFit();
    clearSelection();
    updateCursorShape();
    invalidateStaticCache();
    saveAutosave();
    if (structureChanged)
        emit pageStructureChanged();
    emit stateChanged();
    emit viewportChanged(m_doc.viewport().zoom);
}

void CanvasWidget::goToPage(int index) {
    if (index < 0 || index >= m_doc.pageCount() || index == m_doc.currentPageIndex()
        || !preparePageChange())
        return;
    if (m_doc.goToPage(index))
        afterPageLoaded(false);
}

void CanvasWidget::addPage() {
    insertPage(m_doc.currentPageIndex() + 1);
}

void CanvasWidget::nextPage() {
    goToPage(m_doc.currentPageIndex() + 1);
}

void CanvasWidget::prevPage() {
    goToPage(m_doc.currentPageIndex() - 1);
}

void CanvasWidget::insertPage(int index, std::optional<BackgroundTemplate> background) {
    PageData page;
    page.viewport = fittedSheetViewport(m_doc.pageFormat(), size());
    page.background = background;
    insertPages(index, {page});
}

void CanvasWidget::insertBlankPages(int index, int count) {
    count = std::clamp(count, 1, 100);
    index = std::clamp(index, 0, m_doc.pageCount());
    QVector<PageData> pages;
    pages.reserve(count);
    const Viewport vp = fittedSheetViewport(m_doc.pageFormat(), size());
    for (int i = 0; i < count; ++i) {
        PageData page;
        page.viewport = vp;
        pages.append(page);
    }
    insertPages(index, pages);
}

void CanvasWidget::setPageTitle(int index, const QString& title) {
    if (!m_doc.setPageTitle(index, title))
        return;
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::setPageMarked(int index, bool marked) {
    if (!m_doc.setPageMarked(index, marked))
        return;
    saveAutosave();
    emit stateChanged();
}

CanvasWidget::PdfPageRef CanvasWidget::pdfPageRef(int notebookPageIndex) const {
    if (notebookPageIndex < 0 || notebookPageIndex >= m_doc.pageCount())
        return {};
    const auto& page = m_doc.page(notebookPageIndex);
    for (const auto& img : page.images) {
        if (img.isPdfPage && img.pdfPageIndex >= 0 && !img.pdfSourcePath.isEmpty()) {
            const double ar = (img.rect.height() > 1e-3 && img.rect.width() > 1e-3)
                ? (img.rect.width() / img.rect.height())
                : 0.78;
            return {img.pdfSourcePath, img.pdfPageIndex, ar};
        }
    }
    const QRectF sheet = !page.notesSheetRect.isEmpty()
        ? page.notesSheetRect
        : sheetRectForPageFormat(m_doc.pageFormat());
    const double ar = (!sheet.isEmpty() && sheet.height() > 1e-3)
        ? (sheet.width() / sheet.height())
        : (isPresentationDocument() ? (16.0 / 9.0) : 0.78);
    return {{}, -1, ar};
}

int CanvasWidget::notebookPageIndexForPdfPage(const QString& pdfPath, int pdfPageIndex) const {
    if (pdfPageIndex < 0)
        return -1;
    const auto& pages = m_doc.pages();
    for (int i = 0; i < pages.size(); ++i) {
        for (const auto& img : pages[i].images) {
            if (img.isPdfPage && img.pdfPageIndex == pdfPageIndex
                && (pdfPath.isEmpty() || img.pdfSourcePath == pdfPath)) {
                return i;
            }
        }
    }
    return -1;
}

QVector<PdfBookmarkItem> CanvasWidget::pdfBookmarks() const {
    QVector<PdfBookmarkItem> result;
    QSet<QString> seenPaths;
    for (const auto& page : m_doc.pages()) {
        for (const auto& img : page.images) {
            if (!img.isPdfPage || img.pdfSourcePath.isEmpty() || seenPaths.contains(img.pdfSourcePath))
                continue;
            seenPaths.insert(img.pdfSourcePath);
            const auto raw = PdfPageCache::bookmarksFor(img.pdfSourcePath);
            for (const auto& bm : raw) {
                const int nbIdx = notebookPageIndexForPdfPage(img.pdfSourcePath, bm.page);
                if (nbIdx >= 0)
                    result.append(PdfBookmarkItem{bm.title, nbIdx, bm.level});
            }
        }
    }
    return result;
}

void CanvasWidget::jumpToPageFromLink(int notebookPageIndex, std::optional<QPointF> targetLocNorm) {
    if (notebookPageIndex < 0 || notebookPageIndex >= m_doc.pageCount())
        return;
    const int prevIdx = m_doc.currentPageIndex();
    m_hoveredPdfLink = {};
    if (notebookPageIndex != prevIdx) {
        goToPage(notebookPageIndex);
        emit pdfLinkJumped(prevIdx, notebookPageIndex);
    }
    if (targetLocNorm.has_value()) {
        for (const auto& img : m_doc.images()) {
            if (img.isPdfPage && !img.rect.isEmpty()) {
                const double wy = img.rect.top() + std::clamp(targetLocNorm->y(), 0.0, 1.0) * img.rect.height();
                auto& vp = m_doc.viewport();
                // Centrar verticalmente la zona destino en el tercio superior si el PDF está ampliado
                const double targetScreenY = height() * 0.22;
                const double desiredY = targetScreenY - wy * vp.zoom;
                if (std::abs(desiredY - vp.y) > 24.0 && img.rect.height() * vp.zoom > height() * 0.95) {
                    vp.y = desiredY;
                    invalidateStaticCache();
                    update();
                }
                break;
            }
        }
    }
}

void CanvasWidget::insertPages(int index, const QVector<PageData>& pages) {
    if (pages.isEmpty() || index < 0 || index > m_doc.pageCount() || !preparePageChange())
        return;
    if (m_doc.insertPages(index, pages))
        afterPageLoaded(true);
}

bool CanvasWidget::movePages(QVector<int> indices, int destination) {
    indices = validPageIndices(std::move(indices), m_doc.pageCount());
    if (indices.isEmpty() || destination < 0 || destination > m_doc.pageCount())
        return false;
    const int before = int(std::lower_bound(indices.cbegin(), indices.cend(), destination)
                           - indices.cbegin());
    const int target = destination - before;
    if (indices.last() - indices.first() + 1 == indices.size() && target == indices.first())
        return false;
    if (!preparePageChange())
        return false;
    if (!m_doc.movePages(std::move(indices), destination))
        return false;
    afterPageLoaded(true);
    return true;
}

void CanvasWidget::duplicatePages(QVector<int> indices) {
    indices = validPageIndices(std::move(indices), m_doc.pageCount());
    if (indices.isEmpty() || !preparePageChange())
        return;
    if (m_doc.duplicatePages(std::move(indices)))
        afterPageLoaded(true);
}

bool CanvasWidget::copyPages(QVector<int> indices) {
    indices = validPageIndices(std::move(indices), m_doc.pageCount());
    if (indices.isEmpty() || !preparePageChange())
        return false;
    m_copiedPages = m_doc.copyPages(indices);
    if (m_copiedPages.isEmpty())
        return false;
    emit toastRequested(tr("Páginas copiadas · %1").arg(m_copiedPages.size()));
    return true;
}

void CanvasWidget::deletePages(QVector<int> indices) {
    indices = validPageIndices(std::move(indices), m_doc.pageCount());
    if (indices.isEmpty() || !preparePageChange())
        return;
    if (m_doc.deletePages(std::move(indices), fittedSheetViewport(m_doc.pageFormat(), size())))
        afterPageLoaded(true);
}

void CanvasWidget::pushUndoSnapshot(const DocumentSnapshot& snapshot) {
    m_doc.pushUndoSnapshot(snapshot);
}

void CanvasWidget::pushPageHistory() {
    m_doc.pushPageHistory();
}

void CanvasWidget::undo() {
    if (m_mode != InteractionMode::None)
        return;
    finishTextEditor(true);
    if (m_polylineActive) {
        cancelActivePolyline();
        return;
    }
    const QVector<QString> savedHwIds = m_hwPendingStrokeIds;
    const QRectF savedHwBounds = m_hwPendingBounds;
    const uint64_t savedHwEpoch = m_hwPendingEpoch;
    const int savedHwPage = m_hwPendingPage;
    const QVector<QString> savedFormulaIds = m_formulaPendingStrokeIds;
    const QRectF savedFormulaBounds = m_formulaPendingBounds;
    const uint64_t savedFormulaEpoch = m_formulaPendingEpoch;
    const int savedFormulaPage = m_formulaPendingPage;
    const auto res = m_doc.undo();
    if (res.applied) {
        afterPageLoaded(res.structureChanged);
        if (!res.structureChanged && (!savedHwIds.isEmpty() || !savedFormulaIds.isEmpty())) {
            m_hwPendingStrokeIds = savedHwIds;
            m_hwPendingBounds = savedHwBounds;
            m_hwPendingEpoch = savedHwEpoch;
            m_hwPendingPage = savedHwPage;
            m_formulaPendingStrokeIds = savedFormulaIds;
            m_formulaPendingBounds = savedFormulaBounds;
            m_formulaPendingEpoch = savedFormulaEpoch;
            m_formulaPendingPage = savedFormulaPage;
            reconcilePendingAutoInk(nullptr, /*restartTimers=*/(m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint));
        }
    }
}

void CanvasWidget::redo() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return;
    finishTextEditor(true);
    const auto res = m_doc.redo();
    if (res.applied)
        afterPageLoaded(res.structureChanged);
}

void CanvasWidget::clearBoard() {
    if (m_mode != InteractionMode::None)
        return;
    finishTextEditor(true);
    clearPendingHandwriting();
    clearPendingFormula();
    finishHandwritingTransition(false);
    if (m_polylineActive)
        cancelActivePolyline();
    const DocumentSnapshot before = currentSnapshot();
    const bool hasAnnotations = !before.strokes.isEmpty()
        || std::any_of(before.shapes.cbegin(), before.shapes.cend(),
                       [](const ShapeItem& s) { return !s.baseLayer; })
        || std::any_of(before.texts.cbegin(), before.texts.cend(),
                       [](const TextItem& t) { return !t.baseLayer; })
        || std::any_of(before.images.cbegin(), before.images.cend(),
                       [](const ImageItem& i) { return !i.baseLayer && !i.isPdfPage; });
    if (!hasAnnotations)
        return;
    if (!m_doc.clearCurrentPage())
        return;
    // "Borrar anotaciones de la página" deja intacta la capa base de la diapo.
    for (const auto& shape : before.shapes) {
        if (shape.baseLayer)
            m_doc.shapes().append(shape);
    }
    for (const auto& text : before.texts) {
        if (text.baseLayer)
            m_doc.texts().append(text);
    }
    for (const auto& image : before.images) {
        if (image.baseLayer || image.isPdfPage)
            m_doc.images().append(image);
    }
    clearSelection();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::newDocument() {
    m_autosaveTimer->stop();
    waitForAutosave();
    finishTextEditor(false);
    if (m_polylineActive)
        cancelActivePolyline();
    m_doc.resetNew(fittedSheetViewport(m_doc.pageFormat(), size()));
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
}

bool CanvasWidget::createNotebook(const QString& path, ThemeId theme, BackgroundTemplate background,
                                  PageFormat format, double templateScale, CoverStyle cover,
                                  const QColor& customBackground) {
    if (m_mode != InteractionMode::None || path.isEmpty())
        return false;
    const bool hadPendingAutosave = m_autosaveTimer->isActive();
    m_autosaveTimer->stop();
    waitForAutosave();
    if (!m_doc.createNotebook(path, theme, background, format,
                              fittedSheetViewport(format, size()), toolSettingsForDocument(),
                              templateScale, cover, customBackground)) {
        if (hadPendingAutosave)
            saveAutosave();
        return false;
    }
    finishTextEditor(false);
    if (m_polylineActive)
        cancelActivePolyline();
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
    return true;
}

void CanvasWidget::startEphemeralDocument(ThemeId theme, BackgroundTemplate background,
                                          PageFormat format, double templateScale,
                                          CoverStyle cover, const QColor& customBackground) {
    m_autosaveTimer->stop();
    waitForAutosave();
    finishTextEditor(false);
    if (m_polylineActive)
        cancelActivePolyline();
    m_doc.configureBlank(theme, background, format, templateScale, cover,
                         fittedSheetViewport(format, size()), customBackground);
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
    m_autosaveTimer->stop();
}

bool CanvasWidget::saveToFile(const QString& path, bool newFile, bool silent) {
    if (path.isEmpty() || !preparePageChange())
        return false;
    m_autosaveTimer->stop();
    if (path == m_doc.filePath())
        m_saveRequested = false; // este guardado ya lo cumple
    waitForAutosave();
    if (!m_doc.saveToFile(path, toolSettingsForDocument(), newFile)) {
        saveAutosave(); // que al menos quede la copia de recuperación
        emit toastRequested(tr("No se pudo guardar el cuaderno"));
        return false;
    }
    saveAutosave();
    emit stateChanged();
    if (!silent)
        emit toastRequested(tr("Guardado ✓"));
    return true;
}

bool CanvasWidget::saveInBackground() {
    if (m_doc.filePath().isEmpty())
        return false;
    m_saveRequested = true;
    if (!preparePageChange()) {
        m_autosaveTimer->start(200); // a mitad de un trazo: en cuanto termine
        return true;
    }
    m_autosaveTimer->stop();
    writeAutosaveNow();
    return true;
}

int CanvasWidget::autosaveDelay() const {
    constexpr qint64 kPauseMs = 3500;
    constexpr qint64 kMaxWaitMs = 30000;
    return int(std::clamp<qint64>(kMaxWaitMs - m_unsavedSince.elapsed(), 0, kPauseMs));
}

void CanvasWidget::saveAutosave() {
    if (!m_autosaveTimer->isActive())
        m_unsavedSince.start();
    m_autosaveTimer->start(autosaveDelay());
}

void CanvasWidget::cancelPendingAutosave() {
    m_autosaveTimer->stop();
}

void CanvasWidget::flushAutosave() {
    waitForAutosave();
    if (m_autosaveTimer->isActive()) {
        m_autosaveTimer->stop();
        writeAutosaveNow(false);
    }
}

void CanvasWidget::writeAutosaveNow(bool async) {
    if (async && m_backgroundSave.isRunning()) {
        m_autosaveTimer->start(m_saveRequested ? 40 : 400);
        return;
    }
    const bool requested = std::exchange(m_saveRequested, false);
    waitForAutosave();

    std::optional<DocumentSnapshot> overrideSnap;
    switch (m_mode) {
    case InteractionMode::Erase:
        overrideSnap = m_snapshotBeforeErase;
        break;
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeScale:
    case InteractionMode::ShapeTurn:
        overrideSnap = m_snapshotBeforeShapeEdit;
        break;
    case InteractionMode::LassoMove:
    case InteractionMode::LassoScale:
    case InteractionMode::LassoRotate:
        overrideSnap = m_snapshotBeforeLassoTransform;
        break;
    case InteractionMode::ImageMove:
    case InteractionMode::ImageResize:
        overrideSnap = m_snapshotBeforeImageEdit;
        break;
    case InteractionMode::TextMove:
        overrideSnap = m_snapshotBeforeTextEdit;
        break;
    default:
        break;
    }

    const bool wantCover = m_doc.isCoverThumbDirty();
    NotebookDocument::AutosaveJob job =
        m_doc.prepareAutosave(toolSettingsForDocument(), overrideSnap, wantCover, /*deferCoverRender=*/true,
                              /*forceNotebook=*/requested);
    if (async) {
        // El destructor espera al otro hilo, así que `this` sigue vivo cuando avisa.
        m_backgroundSave.start(std::move(job), requested, [this](quint64 id) {
            QMetaObject::invokeMethod(this, [this, id] { reportSave(m_backgroundSave.finish(m_doc, id)); },
                                      Qt::QueuedConnection);
        });
    } else {
        const bool ok = NotebookDocument::executeAutosaveJob(job);
        reportSave(BackgroundSave::apply(m_doc, job, requested, ok));
    }
}

void CanvasWidget::loadAutosave() {
    const bool hadPendingAutosave = m_autosaveTimer->isActive();
    m_autosaveTimer->stop();
    waitForAutosave();
    NotebookDocument::DocumentToolSettings ts = toolSettingsForDocument();
    if (!m_doc.loadAutosave(&ts)) {
        if (hadPendingAutosave)
            saveAutosave();
        return;
    }
    finishTextEditor(false);
    if (m_polylineActive)
        cancelActivePolyline();
    applyDocumentToolSettings(ts);
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
    m_autosaveTimer->stop();
}

bool CanvasWidget::loadFromFile(const QString& path) {
    if (m_mode != InteractionMode::None)
        return false;
    const bool hadPendingAutosave = m_autosaveTimer->isActive();
    m_autosaveTimer->stop();
    waitForAutosave();
    NotebookDocument::DocumentToolSettings ts = toolSettingsForDocument();
    QString loadErr;
    if (!m_doc.loadFromFile(path, &ts, false, &loadErr)) {
        if (hadPendingAutosave)
            saveAutosave();
        if (!loadErr.isEmpty())
            emit toastRequested(loadErr);
        return false;
    }
#ifdef __GLIBC__
    malloc_trim(0); // devuelve lo que ocupaban el documento anterior y la lectura; si no, se queda reservado
#endif
    finishTextEditor(false);
    if (m_polylineActive)
        cancelActivePolyline();
    applyDocumentToolSettings(ts);
    refreshActiveColorFromTheme();
    m_doc.resetPdfPageViewports();
    afterPageLoaded(true);
    return true;
}

NotebookSession CanvasWidget::exportSession() const {
    return m_doc.exportSession();
}

void CanvasWidget::importSession(const NotebookSession& session) {
    m_autosaveTimer->stop();
    waitForAutosave();
    finishTextEditor(false);
    if (m_polylineActive)
        cancelActivePolyline();
    m_doc.importSession(session);
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
    update();
}

QImage CanvasWidget::pageThumbnail(int index, const QSize& size) const {
    return m_doc.pageThumbnail(index, size, templateScale());
}

const PageData* CanvasWidget::pageDataAt(int index) const {
    if (index < 0 || index >= m_doc.pageCount())
        return nullptr;
    return &m_doc.page(index);
}

int CanvasWidget::notesPageIndexForPage(int sourceIndex) const {
    if (sourceIndex < 0 || sourceIndex >= m_doc.pageCount())
        return -1;
    const QString& srcId = m_doc.page(sourceIndex).id;
    if (srcId.isEmpty())
        return -1;
    for (int i = 0; i < m_doc.pageCount(); ++i) {
        if (m_doc.page(i).notesSourcePageId == srcId)
            return i;
    }
    return -1;
}

QImage CanvasWidget::renderCurrentPageImage(const QSize& targetSize) const {
    const PageFormat fmt = m_doc.pageFormat();
    const bool landscape = (fmt == PageFormat::A4Landscape || fmt == PageFormat::Slide16x9
                            || fmt == PageFormat::A5Landscape || fmt == PageFormat::LetterLandscape
                            || fmt == PageFormat::LegalLandscape || fmt == PageFormat::Tablet);
    const QSize sz = targetSize.isEmpty() ? (landscape ? QSize(2260, 1600) : QSize(1600, 2260)) : targetSize;
    return pageThumbnail(m_doc.currentPageIndex(), sz);
}

bool CanvasWidget::exportCurrentPageToPng(const QString& filePath, const QSize& targetSize) const {
    if (filePath.isEmpty())
        return false;
    QImage img = renderCurrentPageImage(targetSize);
    if (!img.isNull()) {
        QPainter p(&img);
        drawWatermark(p, QRectF(QPointF(), img.deviceIndependentSize()), isCurrentSheetDark(), watermark());
    }
    return !img.isNull() && img.save(filePath, "PNG");
}

} // namespace finily
