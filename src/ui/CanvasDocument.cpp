#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "core/Utils.h"
#include "engine/SlideTemplates.h"

#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <chrono>
#include <future>
#include <optional>
#include <utility>

namespace finily {
namespace {

bool isPresentationSpec(const NewDocumentSpec& spec) {
    return spec.kind == DocumentKind::Presentation || !spec.initialSlideLayouts.isEmpty();
}

QVector<PageData> presentationPages(const NewDocumentSpec& spec, const ThemeConfig& theme) {
    QVector<int> layouts = spec.initialSlideLayouts;
    if (layouts.isEmpty())
        layouts = {int(SlideLayoutKind::TitleCover), int(SlideLayoutKind::ProblemHalfBoard)};
    const std::optional<PageBackdrop> backdrop = spec.initialBackdrop.isValid()
        ? std::optional<PageBackdrop>(spec.initialBackdrop) : std::nullopt;
    QVector<PageData> pages;
    pages.reserve(layouts.size());
    for (qsizetype i = 0; i < layouts.size(); ++i) {
        const auto kind = static_cast<SlideLayoutKind>(std::clamp(layouts.at(i), 0, 5));
        pages.append(buildSlidePage(kind, theme, int(i) + 1, QStringLiteral("CLASE"),
                                    spec.title, backdrop));
    }
    return pages;
}

// Sustituye la página en blanco creada por createNotebook/configureBlank por
// las diapositivas generadas, conservando el historial estructural.
void replaceBlankWithSlides(NotebookDocument& doc, const QVector<PageData>& slides) {
    doc.insertPages(0, slides);
    doc.deletePages({int(slides.size())});
    doc.goToPage(0);
}

} // namespace

void CanvasWidget::finishTextEditor(bool accept) {
    if (m_textEditor)
        m_textEditor->finish(accept);
}

bool CanvasWidget::isInlineTextEditing() const {
    return m_textEditor != nullptr;
}

void CanvasWidget::commitActiveInput() {
    if (m_mode != InteractionMode::None)
        endInput(lastHoverScreenPos(), Qt::NoModifier);
    finishTextEditor(true);
    if (m_polylineActive)
        finishActivePolyline(false);
}

void CanvasWidget::cancelPendingBeautify() {
    if (m_beautifyTimer)
        m_beautifyTimer->stop();
    m_pendingBeautifyBox = QRectF();
    m_pendingBeautifyIds.clear();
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
#ifdef Q_OS_ANDROID
    m_holdToShapeEnabled = false;
#else
    m_holdToShapeEnabled =
        readAppSetting(QStringLiteral("autoShape/holdToShape"), settings.holdToShapeEnabled).toBool();
#endif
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
    if (m_autosaveFuture.valid())
        m_autosaveFuture.wait();
}

bool CanvasWidget::preparePageChange() {
    if (m_mode == InteractionMode::LaserTrail)
        m_mode = InteractionMode::None;
    if (m_mode != InteractionMode::None)
        return false;
    finishTextEditor(true);
    if (m_polylineActive)
        finishActivePolyline();
    flushPendingBeautify();
    m_zoomAnimation->stop();
    return true;
}

void CanvasWidget::afterPageLoaded(bool structureChanged) {
    m_zoomAnimation->stop();
    stopShapePulse();
    clearPenCursor();
    m_holdTimer->stop();
    m_laserTimer->stop();
    m_laserTrail.clear();
    m_laserDotFading = false;
    m_laserDotReleaseMs = 0;
    m_lastLaserRect = {};
    m_mode = InteractionMode::None;
    m_tabletActive = false;
    m_hasActiveStroke = false;
    m_activeStroke = {};
    m_lastLiveDirtyRect = {};
    m_liveInkPending = false;
    m_liveInk.reset();
    m_liveInkLayer = QImage();
    m_radialOpen = false;
    m_radialHoveredColor = -1;
    m_radialHoveredTool = -1;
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
    m_rightClickOnSelection = false;

    Viewport& vp = m_doc.viewport();
    bool autoFitted = false;
    if (!size().isEmpty() && vp.x == 0.0 && vp.y == 0.0 && vp.zoom == 1.0) {
        autoFitted = true;
        bool fittedPdf = false;
        for (const auto& image : m_doc.images()) {
            if (image.isPdfPage && !image.rect.isEmpty()) {
                vp = fittedPdfViewport(image.rect, size());
                fittedPdf = true;
                break;
            }
        }
        if (!fittedPdf && m_doc.pageFormat() != PageFormat::Infinite)
            vp = fittedSheetViewport(m_doc.pageFormat(), size());
    }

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

void CanvasWidget::deleteCurrentPage() {
    deletePages({m_doc.currentPageIndex()});
}

void CanvasWidget::insertPage(int index, std::optional<BackgroundTemplate> background) {
    PageData page;
    page.viewport = fittedSheetViewport(m_doc.pageFormat(), size());
    page.background = background;
    insertPages(index, {page});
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

void CanvasWidget::pastePages(int index) {
    insertPages(index, m_copiedPages);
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
    cancelPendingBeautify();
    const auto res = m_doc.undo();
    if (res.applied)
        afterPageLoaded(res.structureChanged);
}

void CanvasWidget::redo() {
    if (m_mode != InteractionMode::None || m_polylineActive)
        return;
    finishTextEditor(true);
    cancelPendingBeautify();
    const auto res = m_doc.redo();
    if (res.applied)
        afterPageLoaded(res.structureChanged);
}

void CanvasWidget::clearBoard() {
    if (m_mode != InteractionMode::None)
        return;
    finishTextEditor(true);
    if (m_polylineActive)
        cancelActivePolyline();
    flushPendingBeautify();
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
    cancelPendingBeautify();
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
    cancelPendingBeautify();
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
    cancelPendingBeautify();
    if (m_polylineActive)
        cancelActivePolyline();
    m_doc.configureBlank(theme, background, format, templateScale, cover,
                         fittedSheetViewport(format, size()), customBackground);
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
    m_autosaveTimer->stop();
}

bool CanvasWidget::createDocumentFromSpec(const QString& path, const NewDocumentSpec& spec) {
    if (!isPresentationSpec(spec) || m_mode != InteractionMode::None || path.isEmpty())
        return false;
    const PageFormat format = PageFormat::Slide16x9;
    const bool hadPendingAutosave = m_autosaveTimer->isActive();
    m_autosaveTimer->stop();
    waitForAutosave();
    if (!m_doc.createNotebook(path, spec.theme, spec.tpl, format,
                              fittedSheetViewport(format, size()), toolSettingsForDocument(),
                              spec.templateScale, spec.cover, spec.customBackground, spec.kind)) {
        if (hadPendingAutosave)
            saveAutosave();
        return false;
    }
    m_doc.setDocumentKind(spec.kind);
    m_doc.setPageFormat(format);
    const ThemeConfig theme = effectiveThemeConfig(spec.theme, spec.customBackground);
    QVector<PageData> slides = presentationPages(spec, theme);
    for (auto& page : slides)
        page.viewport = fittedSheetViewport(format, size());
    replaceBlankWithSlides(m_doc, slides);
    finishTextEditor(false);
    cancelPendingBeautify();
    if (m_polylineActive)
        cancelActivePolyline();
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
    resetViewport();
    return true;
}

void CanvasWidget::startEphemeralDocumentFromSpec(const NewDocumentSpec& spec) {
    if (!isPresentationSpec(spec))
        return;
    const PageFormat format = PageFormat::Slide16x9;
    m_autosaveTimer->stop();
    waitForAutosave();
    finishTextEditor(false);
    cancelPendingBeautify();
    if (m_polylineActive)
        cancelActivePolyline();
    m_doc.configureBlank(spec.theme, spec.tpl, format, spec.templateScale, spec.cover,
                         fittedSheetViewport(format, size()), spec.customBackground);
    m_doc.setDocumentKind(spec.kind);
    m_doc.setPageFormat(format);
    const ThemeConfig theme = effectiveThemeConfig(spec.theme, spec.customBackground);
    QVector<PageData> slides = presentationPages(spec, theme);
    for (auto& page : slides)
        page.viewport = fittedSheetViewport(format, size());
    replaceBlankWithSlides(m_doc, slides);
    refreshActiveColorFromTheme();
    afterPageLoaded(true);
    resetViewport();
    m_autosaveTimer->stop();
}

bool CanvasWidget::saveToFile(const QString& path, bool newFile, bool silent) {
    if (path.isEmpty() || !preparePageChange())
        return false;
    m_autosaveTimer->stop();
    waitForAutosave();
    if (!m_doc.saveToFile(path, toolSettingsForDocument(), newFile)) {
        emit toastRequested(tr("No se pudo guardar el cuaderno"));
        return false;
    }
    saveAutosave();
    emit stateChanged();
    if (!silent)
        emit toastRequested(tr("Guardado ✓"));
    return true;
}

void CanvasWidget::saveAutosave() {
    m_autosaveTimer->start(1500);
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

void CanvasWidget::flushAutosaveAsync() {
    m_autosaveTimer->stop();
    writeAutosaveNow(true);
}

void CanvasWidget::writeAutosaveNow(bool async) {
    if (async && m_autosaveFuture.valid()
        && m_autosaveFuture.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        m_autosaveTimer->start(400);
        return;
    }

    std::optional<DocumentSnapshot> overrideSnap;
    switch (m_mode) {
    case InteractionMode::Erase:
        overrideSnap = m_snapshotBeforeErase;
        break;
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeScale:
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
        m_doc.prepareAutosave(toolSettingsForDocument(), overrideSnap, wantCover, async);
    const uint64_t rev = job.revision;
    const uint64_t epoch = job.sessionEpoch;
    const bool wroteNotebook = job.writeNotebook;
    const bool savedCover = job.saveCoverThumb;

    waitForAutosave();
    if (async) {
        m_autosaveFuture = std::async(
            std::launch::async,
            [guard = QPointer<CanvasWidget>(this),
             job = std::move(job),
             rev,
             epoch,
             wroteNotebook,
             savedCover]() mutable {
                const bool ok = NotebookDocument::executeAutosaveJob(std::move(job));
                if (ok && guard) {
                    QMetaObject::invokeMethod(
                        guard,
                        [guard, rev, epoch, wroteNotebook, savedCover] {
                            if (guard && guard->m_doc.sessionEpoch() == epoch) {
                                if (wroteNotebook) {
                                    guard->m_doc.markSaved(rev);
                                    if (savedCover)
                                        guard->m_doc.markCoverThumbSaved(rev);
                                    emit guard->stateChanged();
                                }
                                emit guard->autosaveCompleted();
                            }
                        },
                        Qt::QueuedConnection);
                }
            });
    } else {
        if (NotebookDocument::executeAutosaveJob(std::move(job)) && wroteNotebook) {
            m_doc.markSaved(rev);
            if (savedCover)
                m_doc.markCoverThumbSaved(rev);
        }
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
    cancelPendingBeautify();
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
    if (!m_doc.loadFromFile(path, &ts, false)) {
        if (hadPendingAutosave)
            saveAutosave();
        return false;
    }
    finishTextEditor(false);
    cancelPendingBeautify();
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
    cancelPendingBeautify();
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

QImage CanvasWidget::renderCurrentPageImage(const QSize& targetSize) const {
    const PageFormat fmt = m_doc.pageFormat();
    const bool landscape = (fmt == PageFormat::A4Landscape || fmt == PageFormat::Slide16x9
                            || fmt == PageFormat::A5Landscape || fmt == PageFormat::LetterLandscape
                            || fmt == PageFormat::LegalLandscape);
    const QSize sz = targetSize.isEmpty() ? (landscape ? QSize(2260, 1600) : QSize(1600, 2260)) : targetSize;
    return pageThumbnail(m_doc.currentPageIndex(), sz);
}

bool CanvasWidget::exportCurrentPageToPng(const QString& filePath, const QSize& targetSize) const {
    if (filePath.isEmpty())
        return false;
    const QImage img = renderCurrentPageImage(targetSize);
    return !img.isNull() && img.save(filePath, "PNG");
}

} // namespace finily
