#include "ui/MainWindow.h"

#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/LibraryStore.h"
#include "engine/NotebookDocument.h"
#include "engine/PdfImport.h"
#include "engine/PdfPageCache.h"
#include "ui/CanvasWidget.h"
#include "ui/FloatingToolbar.h"
#include "ui/SplitReferencePane.h"
#include "ui/editor/EditorPagesPopover.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QStackedWidget>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace finily {
namespace {

SplitReferencePane::ExternalDocStyle styleOf(const NotebookSession& s) {
    return {s.themeId, s.customBackground, s.tpl, s.templateScale, s.pageFormat};
}

QString pdfPathOf(const QVector<PageData>& pages) {
    for (const auto& page : pages)
        for (const auto& img : page.images)
            if (img.isPdfPage && !img.pdfSourcePath.isEmpty())
                return img.pdfSourcePath;
    return {};
}

} // namespace

// ---------------- Montaje ----------------

void MainWindow::setupSplitView() {
    m_splitHandle = new SplitDividerHandle(m_container);
    m_splitHandle->hide();
    m_splitPane = new SplitReferencePane(m_canvas, m_container);
    m_splitPane->hide();
    for (SplitSideHeader*& header : m_splitHeaders) {
        header = new SplitSideHeader(m_container);
        header->hide();
    }
    m_splitOverlay = new SplitOverlay(m_container);

    m_splitPane->setActivateHandler([this] { return moveCanvasToOtherSide(); });
    connect(m_splitPane, &SplitReferencePane::pressed, this, [this] { m_toolbar->closeTransientPopovers(); });
    connect(m_splitPane, &SplitReferencePane::pageChanged, this, [this](int delta) {
        updateSplitHeaders();
        if (m_splitSync && !m_splitMirroring) {
            m_canvas->goToPage(std::clamp(m_canvas->currentPageIndex() + delta, 0, m_canvas->pageCount() - 1));
            rememberCanvasView();
        }
    });
    connect(m_splitPane, &SplitReferencePane::movedByUser, this, [this](double dy) {
        if (!m_splitSync || m_splitMirroring)
            return;
        // Con la rueda el lienzo solo repinta la franja nueva; los decimales se guardan para la siguiente.
        m_splitCarry += dy;
        const int whole = int(m_splitCarry);
        if (whole == 0)
            return;
        m_splitCarry -= whole;
        const QPointF at(m_canvas->width() * 0.5, m_canvas->height() * 0.5);
        QWheelEvent wheel(at, m_canvas->mapToGlobal(at), QPoint(0, whole), QPoint(), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(m_canvas, &wheel);
        rememberCanvasView();
    });

    connect(m_splitPane, &SplitReferencePane::noteTapped, this, [this](int page, const QString& anchorId) {
        m_canvas->goToPage(page);
        const PageData* data = m_canvas->pageDataAt(page);
        for (const NoteAnchor& note : data ? data->noteAnchors : QVector<NoteAnchor>{}) {
            if (note.id != anchorId)
                continue;
            // Solo se mueve la hoja si el apunte no está ya a la vista.
            Viewport vp = m_canvas->currentViewport();
            const double y = note.rect.center().y() * vp.zoom + vp.y;
            if (y < m_toolbar->topBarHeight() + 20.0 || y > m_canvas->height() - 60.0) {
                vp.y += m_canvas->height() * 0.35 - y;
                m_canvas->setViewport(vp);
            }
        }
    });

    connect(m_splitHandle, &SplitDividerHandle::draggedToParentX, this, &MainWindow::dragSplitHandle);
    connect(m_splitHandle, &SplitDividerHandle::released, this, [this] {
        m_splitOverlay->showClosing({});
        if (const int side = std::exchange(m_splitClosingSide, -1); side >= 0)
            closeSplitSide(side);
    });
    connect(m_splitHandle, &SplitDividerHandle::swapRequested, this, &MainWindow::swapSplitSides);
    connect(m_splitHandle, &SplitDividerHandle::resetRatioRequested, this, [this] {
        m_splitClosingSide = -1;
        m_splitOverlay->showClosing({});
        m_splitRatio = 0.5;
        layoutChildren();
    });

    for (int side = 0; side < 2; ++side) {
        SplitSideHeader* header = m_splitHeaders[size_t(side)];
        connect(header, &SplitSideHeader::documentRequested, this,
                [this, side](const QRect& anchor) { pickSplitDocument(side, anchor); });
        connect(header, &SplitSideHeader::pagesRequested, this,
                [this, side](const QRect& anchor) { openSplitPages(side, anchor); });
        connect(header, &SplitSideHeader::mapRequested, this,
                [this, side](const QRect& anchor) { openSplitMap(side, anchor); });
        connect(header, &SplitSideHeader::moreRequested, this,
                [this, side](const QRect& anchor) { openSplitMoreMenu(side, anchor); });
        connect(header, &SplitSideHeader::closeRequested, this, [this, side] {
            m_toolbar->closeTransientPopovers();
            closeSplitSide(side);
        });
        connect(header, &SplitSideHeader::stepRequested, this, [this, side](int delta) {
            m_toolbar->closeTransientPopovers();
            goToSplitPage(side, splitPage(side) + delta);
        });
    }

    m_canvas->setNotesPageInSplitHandler([this](int notesIdx) {
        if (!m_splitActive)
            return false;
        openPageInSplitView(notesIdx);
        return true;
    });
    m_canvas->installEventFilter(this); // para mover los dos lados a la vez

    m_tabSaveTimer = new QTimer(this);
    m_tabSaveTimer->setSingleShot(true);
    connect(m_tabSaveTimer, &QTimer::timeout, this, &MainWindow::saveNextLeftTab);
}

void MainWindow::layoutSplit(const QRect& area) {
    constexpr int handleW = SplitDividerHandle::kLine;
    const int availW = std::max(1, area.width() - handleW);
    const int minSide = std::min(280, availW / 2);
    const int leftW = std::clamp(int(std::lround(availW * m_splitRatio)), minSide, std::max(minSide, availW - minSide));
    const int rightX = leftW + handleW, rightW = std::max(0, area.width() - rightX);
    m_toolbar->setGeometry(area);
    // Los dos lados llegan de borde a borde; la barra y las cápsulas flotan encima.
    const QRect left(0, 0, leftW, area.height()), right(rightX, 0, rightW, area.height());
    m_canvas->setGeometry(m_splitCanvasOnRight ? right : left);
    m_splitPane->setGeometry(m_splitCanvasOnRight ? left : right);
    m_splitHandle->setGeometry(leftW - (SplitDividerHandle::kWidth - handleW) / 2, 0, SplitDividerHandle::kWidth, area.height());
    m_splitHandle->stackUnder(m_toolbar);
    m_splitOverlay->setGeometry(area);
    m_toolbar->setSplitBounds(m_splitCanvasOnRight ? rightX : 0, m_splitCanvasOnRight ? 0 : rightW + handleW);
    placeSplitHeaders();
}

// La cápsula de cada lado, abajo y centrada, sin tocar las piezas de abajo ni el zoom.
void MainWindow::placeSplitHeaders() {
    const int bottom = m_toolbar->bottomFreeY();
    for (int side = 0; side < 2; ++side) {
        SplitSideHeader* header = m_splitHeaders[size_t(side)];
        const QRect lane = splitSideRect(side);
        const int limit = std::min(lane.right() - 10, m_toolbar->zoomCapsuleLeft() - 10);
        const int w = header->fitWidth(std::max(140, limit - lane.left() - 10));
        const int x = std::max(lane.left() + 10, std::min(lane.center().x() - w / 2, limit - w));
        header->setGeometry(x, bottom - SplitSideHeader::kHeight, w, SplitSideHeader::kHeight);
        header->stackUnder(m_toolbar);
    }
}

QRect MainWindow::splitSideRect(int side) const {
    if (m_splitActive)
        return side == (m_splitCanvasOnRight ? 1 : 0) ? m_canvas->geometry() : m_splitPane->geometry();
    const QRect area = m_container->rect();
    const int half = area.width() / 2;
    return side == 0 ? area.adjusted(0, 0, -half, 0) : area.adjusted(half, 0, 0, 0);
}

void MainWindow::setSplitOpen(bool open) {
    if (m_splitActive == open)
        return;
    QRectF seen = m_canvas->visibleWorldRect();
    seen.adjust(-seen.width() * 0.15, 0.0, seen.width() * 0.15, 0.0); // lo que asoma por los lados
    m_splitActive = open;
    m_toolbar->closeTransientPopovers();
    m_toolbar->setSplitViewOpen(open);
    if (open) {
        m_canvas->setCropToOtherSideHandler([this] { sendCropToOtherSide(); });
    } else {
        m_splitCanvasOnRight = false;
        m_splitTabId.clear();
        m_splitClosingSide = -1;
        m_splitOverlay->clear();
        m_canvas->setCropToOtherSideHandler({});
        dropHiddenHistories();
    }
    for (QWidget* w : std::initializer_list<QWidget*>{m_splitHandle, m_splitPane, m_splitHeaders[0], m_splitHeaders[1]})
        w->setVisible(open);
    layoutChildren();
    m_toolbar->raise();
    if (open) {
        m_canvas->fitDrawing(seen);
    } else {
        m_splitPane->showSameDocumentPage(0); // suelta las páginas del otro documento
    }
    refreshSplit();
}

// Encabezados, colores y pestañas unidas, según lo que hay ahora en cada lado.
void MainWindow::refreshSplit() {
    m_lastTabBarSig.clear();
    syncTabBarUi();
    if (!m_splitActive)
        return;
    updateSplitHeaders();
    rememberCanvasView();
}

void MainWindow::updateSplitHeaders() {
    if (!m_splitActive)
        return;
    m_splitHandle->applyEditorTheme(m_toolbar->isDarkUi());
    m_splitOverlay->applyEditorTheme(m_toolbar->isDarkUi());
    for (int side = 0; side < 2; ++side) {
        SplitSideHeader* header = m_splitHeaders[size_t(side)];
        const bool canvasSide = isCanvasSide(side);
        header->applyEditorTheme(m_toolbar->isDarkUi());
        const int tab = splitTabIndex(side);
        QString title = tab >= 0 ? tabTitle(tab) : tr("Sin título");
        const PageData* page = canvasSide ? m_canvas->pageDataAt(m_canvas->currentPageIndex())
                                          : m_splitPane->pageAt(m_splitPane->pageIndex());
        if (page && !page->notesSourcePageId.isEmpty()) // hoja de apuntes del mismo documento
            title = page->title.isEmpty() ? tr("Apuntes") : page->title;
        const bool board = canvasSide ? m_canvas->isBoardPage()
            : page && m_splitPane->look().format == PageFormat::Infinite && page->notesSheetRect.isEmpty()
                && std::none_of(page->images.cbegin(), page->images.cend(), [](const ImageItem& i) { return i.isPdfPage; });
        header->setInfo(title, splitPage(side), canvasSide ? m_canvas->pageCount() : m_splitPane->pageCount(), canvasSide, board);
    }
    placeSplitHeaders();
}

// ---------------- Qué hay en cada lado ----------------

int MainWindow::splitTabIndex(int side) const {
    if (isCanvasSide(side) || m_splitTabId.isEmpty())
        return std::clamp(m_activeTab, 0, std::max(0, int(m_tabs.size()) - 1));
    return tabIndexById(m_splitTabId);
}

int MainWindow::splitPage(int side) const {
    return isCanvasSide(side) ? m_canvas->currentPageIndex() : m_splitPane->pageIndex();
}

void MainWindow::goToSplitPage(int side, int page) {
    if (isCanvasSide(side))
        m_canvas->goToPage(std::clamp(page, 0, m_canvas->pageCount() - 1));
    else
        m_splitPane->goToPage(page);
}

// ---------------- Abrir y cerrar ----------------

void MainWindow::toggleSplitView() {
    if (m_splitActive) {
        setSplitOpen(false);
        return;
    }
    pickSplitDocument(-1, m_toolbar->splitButtonRect());
}

// Elegir qué se ve en un lado (-1: al abrir la vista, en el lado de referencia).
void MainWindow::pickSplitDocument(int side, const QRect& anchor) {
    const bool canvasSide = side >= 0 && isCanvasSide(side);
    // Si ese lado ya enseña este mismo documento, lo que falta por elegir es la página.
    if (side >= 0 && !canvasSide && m_splitTabId.isEmpty() && m_canvas->pageCount() > 1)
        openSplitPages(side, anchor);
    else
        pickOtherSplitDocument(side, anchor);
}

void MainWindow::pickOtherSplitDocument(int side, const QRect& anchor) {
    const bool canvasSide = side >= 0 && isCanvasSide(side);
    const bool sameNow = m_splitActive && m_splitTabId.isEmpty();
    const QString same = canvasSide || sameNow ? QString()
                       : m_canvas->pageCount() > 1 ? tr("Otra página de este mismo") : tr("Otra parte de esta pizarra");
    m_toolbar->openDocPicker(anchor, canvasSide ? tr("¿Qué quieres ver aquí?") : tr("¿Qué quieres ver al lado?"), same,
                             m_canvas->currentFilePath(), [this, side](const QString& path) {
        if (path.isEmpty()) {
            const int here = m_canvas->currentPageIndex(), notes = m_canvas->notesPageIndexForPage(here);
            openPageInSplitView(notes >= 0 ? notes : std::min(here + 1, m_canvas->pageCount() - 1));
            if (m_canvas->pageCount() > 1) {
                const int other = m_splitCanvasOnRight ? 0 : 1;
                openSplitPages(other, m_splitHeaders[size_t(other)]->geometry());
            }
            return;
        }
        m_splitPickSide = side;
        openDocumentInSplit(path);
    });
}

void MainWindow::openPageInSplitView(int pageIndex) {
    const bool samePart = !m_splitActive && m_canvas->isBoardPage() && pageIndex == m_canvas->currentPageIndex();
    Viewport before = m_canvas->currentViewport();
    before.x -= m_canvas->width() * 0.5;
    setSplitOpen(true);
    m_splitTabId.clear();
    dropHiddenHistories();
    m_splitPane->showSameDocumentPage(pageIndex);
    if (samePart) { // la misma pizarra: aquí sigue lo que se veía, con su zoom
        before.x += m_splitPane->width() * 0.5;
        m_splitPane->setViewport(before);
    }
    refreshSplit();
}

// Pone una pestaña en el lado de referencia (sin copiarla: comparte sus páginas).
void MainWindow::showTabInSplit(int index, int page) {
    if (index < 0 || index >= m_tabs.size())
        return;
    if (index == m_activeTab) {
        openPageInSplitView(page >= 0 ? page : m_canvas->currentPageIndex());
        return;
    }
    setSplitOpen(true);
    const NotebookSession& tab = m_tabs.at(index);
    m_splitTabId = tab.id;
    dropHiddenHistories();
    m_splitPane->setExternalPages(tab.pages, page >= 0 ? page : tab.currentPageIndex, styleOf(tab));
    refreshSplit();
}

void MainWindow::closeSplitSide(int side) {
    if (!m_splitActive)
        return;
    // Si se cierra el lado del lienzo, antes se traslada al que se queda.
    if (isCanvasSide(side) && !moveCanvasToOtherSide())
        return;
    setSplitOpen(false);
    m_canvas->setFocus();
}

void MainWindow::dragSplitHandle(int x) {
    const int width = m_container->width();
    if (width <= 60)
        return;
    x += (SplitDividerHandle::kWidth - SplitDividerHandle::kLine) / 2;
    double ratio = double(x) / double(width - SplitDividerHandle::kLine);
    m_splitClosingSide = ratio < 0.14 ? 0 : (ratio > 0.86 ? 1 : -1);
    for (const double stop : {1.0 / 3.0, 0.5, 2.0 / 3.0})
        if (std::abs(ratio - stop) < 0.018)
            ratio = stop;
    ratio = std::clamp(ratio, 0.22, 0.78);
    if (std::abs(ratio - m_splitRatio) > 1e-6) {
        m_splitRatio = ratio;
        layoutChildren();
    }
    m_splitOverlay->showClosing(m_splitClosingSide >= 0 ? QRectF(splitSideRect(m_splitClosingSide)) : QRectF());
}

// ---------------- Traslado del lienzo ----------------

// Un documento sin archivo solo existe en el lienzo: antes de sacarlo de ahí se guarda en la biblioteca.
bool MainWindow::giveFileToActiveTab() {
    if (!m_canvas->currentFilePath().isEmpty() || !m_canvas->hasUnsavedChanges() || !m_canvas->hasAnyContent()
        || m_tabs.isEmpty())
        return true;
    NotebookSession& tab = m_tabs[std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1)];
    if (tab.pendingTitle.isEmpty())
        if (const PageData* first = m_canvas->pageDataAt(0))
            tab.pendingTitle = QFileInfo(pdfPathOf({*first})).completeBaseName();
    tab.ephemeralIfEmpty = true;
    materializeEphemeralTabIfNeeded();
    tab.ephemeralIfEmpty = false;
    return !m_canvas->currentFilePath().isEmpty();
}

// Lleva el lienzo al otro lado. Cada documento se queda en su sitio de la pantalla con su encuadre; cambia
// dónde se escribe. No toca el disco: lo que queda sin guardar viaja en su pestaña y se guarda enseguida.
bool MainWindow::moveCanvasToOtherSide() {
    if (!m_splitActive || !m_canvas->prepareToLeave())
        return false;
    const Viewport canvasVp = m_canvas->currentViewport(), paneVp = m_splitPane->currentViewport();
    const int canvasPage = m_canvas->currentPageIndex(), panePage = m_splitPane->pageIndex();

    if (m_splitTabId.isEmpty()) { // dos páginas del mismo documento
        m_splitMirroring = true;
        m_splitCanvasOnRight = !m_splitCanvasOnRight;
        layoutChildren();
        m_canvas->goToPage(panePage);
        m_canvas->setViewport(paneVp);
        m_splitPane->showSameDocumentPage(canvasPage);
        m_splitPane->setViewport(canvasVp);
        m_splitMirroring = false;
    } else {
        const int target = tabIndexById(m_splitTabId);
        if (target < 0 || target == m_activeTab)
            return false;
        if (!giveFileToActiveTab()) {
            m_toolbar->showToast(tr("No se pudo guardar este documento. El lápiz sigue en su lado."));
            return false;
        }
        finishTabSave(); // nadie más puede estar escribiendo el archivo que va a entrar en el lienzo
        const QString leaving = m_tabs.at(m_activeTab).id;
        syncActiveTabFromCanvas(true);
        m_splitCanvasOnRight = !m_splitCanvasOnRight;
        layoutChildren();
        m_activeTab = target;
        NotebookSession& next = m_tabs[target];
        next.currentPageIndex = std::clamp(panePage, 0, std::max(0, int(next.pages.size()) - 1));
        if (!next.pages.isEmpty())
            next.pages[next.currentPageIndex].viewport = paneVp;
        m_canvas->importSession(next);
        releaseActiveTabDuplicatePages();
        m_canvas->setViewport(paneVp);
        m_splitTabId = leaving;
        const NotebookSession& left = m_tabs.at(tabIndexById(leaving));
        m_splitPane->setExternalPages(left.pages, canvasPage, styleOf(left));
        m_splitPane->setViewport(canvasVp);
        scheduleTabSave();
    }
    m_toolbar->refreshFromCanvas();
    updateWindowTitle();
    refreshSplit();
    m_canvas->setFocus();
    return true;
}

// Los dos documentos cambian de sitio en la pantalla; el lienzo sigue con el suyo.
void MainWindow::swapSplitSides() {
    if (!m_splitActive)
        return;
    m_splitCanvasOnRight = !m_splitCanvasOnRight;
    layoutChildren();
    refreshSplit();
}

void MainWindow::keepDocumentInSplit(const QString& tabId, int page) {
    const int index = tabIndexById(tabId);
    if (m_splitActive && m_splitTabId.isEmpty() && index >= 0 && index != m_activeTab)
        showTabInSplit(index, page);
}

// El historial completo solo lo conservan los dos lados visibles.
void MainWindow::dropHiddenHistories() {
    for (NotebookSession& tab : m_tabs)
        if (tab.id != m_splitTabId)
            tab.history.reset();
}

// ---------------- Guardar lo que quedó en el otro lado ----------------

void MainWindow::scheduleTabSave() {
    m_tabSaveFailed = false;
    m_tabSaveTimer->start(900);
}

// Guarda, en otro hilo y de una en una, las pestañas que salieron del lienzo con cambios. Mientras se
// escribe no se empieza nada: el guardado puede esperar a que se levante el lápiz.
void MainWindow::saveNextLeftTab() {
    if (m_tabSave.valid() || m_tabSaveFailed)
        return;
    if (m_canvas->isActivelyDragging()) {
        m_tabSaveTimer->start(300);
        return;
    }
    if (m_splitActive && !m_splitTabId.isEmpty())
        giveFileToActiveTab();
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (i == m_activeTab || !m_tabs.at(i).dirty || m_tabs.at(i).filePath.isEmpty() || m_tabs.at(i).pages.isEmpty())
            continue;
        NotebookSession copy = m_tabs.at(i);
        copy.history.reset();
        NotebookDocument doc;
        doc.importSession(copy);
        NotebookDocument::DocumentToolSettings tools;
        tools.shapeKind = m_canvas->shapeKind();
        tools.holdToShapeEnabled = m_canvas->holdToShapeEnabled();
        tools.smartGuidesEnabled = m_canvas->smartGuidesEnabled();
        tools.swapPenButtons = m_canvas->swapPenButtons();
        tools.pressureProfile = m_canvas->pressureProfile();
        tools.pressureCurve = m_canvas->pressureCurve();
        NotebookDocument::AutosaveJob job = doc.prepareAutosave(tools, std::nullopt, true, /*deferCoverRender=*/true,
                                                                /*forceNotebook=*/true);
        job.autosaveFile.clear(); // la copia de recuperación es del documento que está en el lienzo
        m_tabSaveId = copy.id;
        QPointer<MainWindow> guard(this);
        m_tabSave = std::async(std::launch::async, [guard, job = std::move(job)]() mutable {
            const bool ok = NotebookDocument::executeAutosaveJob(std::move(job));
            if (!guard)
                return ok;
            QMetaObject::invokeMethod(guard.data(), [guard] {
                if (!guard)
                    return;
                if (guard->m_tabSave.valid() && guard->m_tabSave.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    guard->finishTabSave();
                guard->saveNextLeftTab();
            }, Qt::QueuedConnection);
            return ok;
        });
        return;
    }
}

// Espera el guardado en marcha y anota el resultado. Una pestaña fuera del lienzo no cambia, y nada
// entra en él sin pasar antes por aquí: lo que llegó al disco es exactamente lo que tiene la pestaña.
void MainWindow::finishTabSave() {
    if (!m_tabSave.valid())
        return;
    const bool ok = m_tabSave.get();
    const int index = tabIndexById(m_tabSaveId);
    m_tabSaveId.clear();
    if (index < 0)
        return;
    if (ok) {
        m_tabs[index].dirty = false;
        syncTabBarUi();
    } else {
        m_tabSaveFailed = true; // sigue marcada con cambios; se reintenta al próximo traslado y al cerrar
        m_toolbar->showToast(tr("No se pudo guardar «%1»").arg(tabTitle(index)));
    }
}

void MainWindow::flushLeftTabs() {
    m_tabSaveTimer->stop();
    finishTabSave();
    m_tabSaveFailed = false;
    for (saveNextLeftTab(); m_tabSave.valid(); saveNextLeftTab())
        finishTabSave();
}

// ---------------- Elegir documento ----------------

// Un cuaderno o un PDF en el lado de referencia. Si ya es una pestaña se usa esa; si no, se crea
// la pestaña sin pasar por el lienzo, que sigue con lo suyo.
void MainWindow::openDocumentInSplit(const QString& path) {
    if (path.isEmpty())
        return;
    int index = tabIndexForDocumentPath(path);
    if (index < 0) {
        NotebookDocument doc;
        NotebookSession tab;
        if (path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
            const auto pages = importPdfPages(path, 0.0);
            if (pages.isEmpty()) {
                m_toolbar->showToast(tr("No se pudo abrir el PDF"));
                return;
            }
            doc.configureBlank(m_canvas->themeId(), m_canvas->defaultBackgroundTemplate(), m_canvas->pageFormat(),
                               m_canvas->templateScale(), m_canvas->coverStyle(), {}, m_canvas->customBackground());
            doc.insertPdfPages(pages, true);
            tab = doc.exportSession();
            tab.pendingTitle = QFileInfo(path).completeBaseName();
            tab.dirty = false; // solo leerlo no crea ningún cuaderno; al escribir encima, sí
        } else {
            QString error;
            if (!doc.loadFromFile(path, nullptr, false, &error)) {
                m_toolbar->showToast(error.isEmpty() ? tr("No se pudo abrir el documento") : error);
                return;
            }
            doc.resetPdfPageViewports();
            tab = doc.exportSession();
        }
        tab.id = freshId();
        m_tabs.append(std::move(tab));
        index = int(m_tabs.size()) - 1;
    }
    const int side = std::exchange(m_splitPickSide, -1);
    if (m_splitActive && side >= 0)
        putTabOnSide(index, side);
    else
        showTabInSplit(index);
}

// Deja esa pestaña en ese lado, venga de la barra, del menú o de la biblioteca.
void MainWindow::putTabOnSide(int index, int side) {
    if (index < 0 || index >= m_tabs.size())
        return;
    const bool isRef = !m_splitTabId.isEmpty() && m_tabs.at(index).id == m_splitTabId;
    if (!m_splitActive) {
        if (index == m_activeTab)
            return;
        m_splitCanvasOnRight = side == 0;
        showTabInSplit(index);
        return;
    }
    if (index == m_activeTab) {
        if (isCanvasSide(side))
            return;
        if (m_splitTabId.isEmpty())
            return; // el mismo documento ya está en los dos lados
        swapSplitSides();
    } else if (isRef) {
        if (isCanvasSide(side))
            swapSplitSides();
    } else if (isCanvasSide(side)) {
        switchToTab(index);
    } else {
        showTabInSplit(index);
    }
}

void MainWindow::openSplitMoreMenu(int side, const QRect& anchor) {
    QVector<EditorDropdownItem> items(3);
    items[0].id = 0;
    items[0].label = tr("Cambiar de lado");
    items[0].iconName = QStringLiteral("refresh");
    items[1].id = 1;
    items[1].label = tr("Mover los dos a la vez");
    items[1].iconName = QStringLiteral("layers");
    items[1].checked = m_splitSync;
    items[2].id = 2;
    items[2].label = tr("Cerrar este lado");
    items[2].iconName = QStringLiteral("x");
    items[2].separatorBefore = true;
    m_toolbar->openMenuAt(anchor, items, [this, side](int id) {
        if (id == 0) {
            swapSplitSides();
        } else if (id == 1) {
            m_splitSync = !m_splitSync;
            m_splitCarry = 0.0;
            rememberCanvasView();
        } else {
            closeSplitSide(side);
        }
    });
}

void MainWindow::openSplitPages(int side, const QRect& anchor) {
    if (!m_pagesPopover) {
        m_pagesPopover = new EditorPagesPopover(m_toolbar);
        connect(m_pagesPopover, &EditorPagesPopover::picked, this, [this](int page) {
            if (!tabletUi()) // en la tableta la tira sigue abierta
                m_toolbar->closeTransientPopovers();
            goToSplitPage(m_pagesSide, page);
        });
        connect(m_pagesPopover, &EditorPagesPopover::addRequested, this, [this](int count) {
            if (!tabletUi())
                m_toolbar->closeTransientPopovers();
            const int at = tabletUi() ? m_canvas->pageCount() : m_canvas->currentPageIndex() + 1;
            m_canvas->insertBlankPages(at, count);
            m_canvas->goToPage(at);
            m_toolbar->showToast(count == 1 ? tr("Página agregada") : tr("%1 páginas agregadas").arg(count), true);
        });
        connect(m_pagesPopover, &EditorPagesPopover::deleteRequested, this, &MainWindow::deletePagesFromPopover);
        connect(m_pagesPopover, &EditorPagesPopover::moveRequested, this, [this](int from, int before) {
            if (!isCanvasSide(m_pagesSide) || from < 0 || from >= m_canvas->pageCount())
                return;
            if (m_canvas->movePages({from}, before)) {
                loadPagesPopover(true);
                m_toolbar->showToast(tr("Página movida"), true);
            }
        });
        connect(m_pagesPopover, &EditorPagesPopover::markToggled, this, [this](int page) {
            if (!isCanvasSide(m_pagesSide) || page < 0 || page >= m_canvas->pageCount())
                return;
            m_canvas->setPageMarked(page, !m_canvas->pageMarked(page));
            loadPagesPopover(true);
        });
        connect(m_pagesPopover, &EditorPagesPopover::renameRequested, this, [this](int page, const QString& title) {
            if (!isCanvasSide(m_pagesSide) || page < 0 || page >= m_canvas->pageCount())
                return;
            m_canvas->setPageTitle(page, title);
            loadPagesPopover(true);
        });
        connect(m_pagesPopover, &EditorPagesPopover::menuRequested, this, &MainWindow::openPopoverPageMenu);
        // Eliminar, duplicar o deshacer con el panel abierto: se pone al día sin moverse de donde estabas.
        connect(m_canvas, &CanvasWidget::pageStructureChanged, m_pagesPopover, [this] {
            if (m_pagesPopover->isVisible() && isCanvasSide(m_pagesSide)) {
                loadPagesPopover(true);
                m_toolbar->placeOpenCard();
            }
        });
        if (tabletUi()) {
            connect(m_canvas, &CanvasWidget::stateChanged, m_pagesPopover, [this] { // se cambió de hoja deslizando
                if (m_pagesPopover->isVisible() && splitPage(m_pagesSide) != m_pagesShown)
                    loadPagesPopover(true);
            });
        }
        connect(m_pagesPopover, &EditorPagesPopover::expandRequested, m_toolbar, &FloatingToolbar::openPagesViewer);
        connect(m_pagesPopover, &EditorPagesPopover::otherDocumentRequested, this, [this] {
            pickOtherSplitDocument(m_pagesSide, m_splitHeaders[size_t(m_pagesSide)]->geometry());
        });
    } else if (m_pagesPopover->isVisible() && m_pagesSide == side) {
        m_toolbar->closeTransientPopovers();
        return;
    }
    m_toolbar->closeTransientPopovers();
    m_pagesSide = side;
    m_pagesPopover->applyEditorTheme(m_toolbar->isDarkUi());
    loadPagesPopover(false);
    m_toolbar->openCardAt(anchor, m_pagesPopover);
}

void MainWindow::deletePagesFromPopover(const QVector<int>& pages) {
    if (pages.isEmpty() || pages.size() >= m_canvas->pageCount())
        return;
    QVector<PageData> all;
    for (int i = 0; i < m_canvas->pageCount(); ++i)
        all.append(*m_canvas->pageDataAt(i));
    const bool broken = leavesBrokenNoteLinks(all, pages);
    all.clear();
    m_canvas->deletePages(pages);
    QString text = pages.size() == 1 ? tr("Página %1 eliminada").arg(pages.first() + 1)
                                     : tr("%1 páginas eliminadas").arg(pages.size());
    if (broken)
        text += tr(". Tenía apuntes enlazados");
    m_toolbar->showToast(text, true);
}

void MainWindow::openPopoverPageMenu(int page, const QPoint& globalPos) {
    const bool several = m_canvas->pageCount() > 1;
    const bool marked = m_canvas->pageMarked(page);
    QVector<EditorDropdownItem> items = {
        {10, tr("Etiquetar página"), {}, QStringLiteral("tag")},
        {11, marked ? tr("Quitar marcador") : tr("Marcar página"), {}, QStringLiteral( "star-on")},
        {1, tr("Nueva página debajo"), {}, QStringLiteral("plus"), QStringLiteral("ui"), true},
        {2, tr("Duplicar"), {}, QStringLiteral("copy")},
        {3, tr("Elegir varias"), {}, QStringLiteral("pages"), QStringLiteral("ui"), false, false, false, several},
        {4, tr("Eliminar página %1").arg(page + 1), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true, false, several}};
    items[1].iconName = marked ? QStringLiteral("star-on") : QStringLiteral("star");
    m_toolbar->openMenuOver(QRect(m_toolbar->mapFromGlobal(globalPos), QSize(1, 1)), items, [this, page, marked](int id) {
        if (page >= m_canvas->pageCount())
            return;
        if (id == 10) {
            m_pagesPopover->editTag(page);
            return;
        }
        if (id == 11) {
            m_canvas->setPageMarked(page, !marked);
            loadPagesPopover(true);
            return;
        }
        if (id == 3) {
            m_pagesPopover->choosePages(page);
            return;
        }
        if (id == 4) {
            deletePagesFromPopover({page});
            return;
        }
        // Se sigue en la página que se estaba viendo.
        const int reading = m_canvas->currentPageIndex();
        if (id == 1)
            m_canvas->insertBlankPages(page + 1, 1);
        else
            m_canvas->insertPages(page + 1, independentPageCopies({*m_canvas->pageDataAt(page)}));
        m_canvas->goToPage(reading > page ? reading + 1 : reading);
        loadPagesPopover(true);
        m_toolbar->showToast(id == 1 ? tr("Página agregada") : tr("Página duplicada"), true);
    });
}

void MainWindow::loadPagesPopover(bool keep) {
    const int side = m_pagesSide;
    const bool canvasSide = isCanvasSide(side);
    EditorPagesPopover::Source src;
    src.count = canvasSide ? m_canvas->pageCount() : m_splitPane->pageCount();
    src.current = splitPage(side);
    src.look = canvasSide ? pageLookOf(*m_canvas) : m_splitPane->look();
    src.page = [this, canvasSide](int i) { return canvasSide ? m_canvas->pageDataAt(i) : m_splitPane->pageAt(i); };
    src.canExpand = canvasSide;
    src.canAdd = canvasSide;
    src.canChangeDocument = !canvasSide;
    QString pdf;
    QStringList titles;
    QHash<int, int> pageOfPdf;
    for (int i = 0; i < src.count; ++i) {
        const PageData* page = src.page(i);
        titles.append(page ? page->title.trimmed() : QString());
        if (!page)
            continue;
        for (const ImageItem& image : page->images) {
            if (!image.isPdfPage)
                continue;
            if (pdf.isEmpty())
                pdf = image.pdfSourcePath;
            if (image.pdfSourcePath == pdf && !pageOfPdf.contains(image.pdfPageIndex))
                pageOfPdf.insert(image.pdfPageIndex, i);
        }
    }
    QVector<PageBookmark> marks;
    if (!pdf.isEmpty())
        for (const auto& mark : PdfPageCache::bookmarksFor(pdf))
            if (pageOfPdf.contains(mark.page))
                marks.append({pageOfPdf.value(mark.page), mark.level, mark.title});
    src.topics = pageTopics(titles, marks);
    m_pagesShown = src.current;
    m_pagesPopover->load(std::move(src), tabletUi() ? m_container->height() - m_toolbar->topBarHeight() : m_container->height() - 24, keep);
}

// Plano de la pizarra de ese lado, para llevar la vista a otra parte.
void MainWindow::openSplitMap(int side, const QRect& anchor) {
    const bool same = m_splitMap && m_splitMap->isVisible() && m_splitMapSide == side;
    m_toolbar->closeTransientPopovers();
    const bool canvasSide = isCanvasSide(side);
    const PageData* page = canvasSide ? m_canvas->pageDataAt(m_canvas->currentPageIndex())
                                      : m_splitPane->pageAt(m_splitPane->pageIndex());
    if (same || !page)
        return;
    if (!m_splitMap) {
        m_splitMap = new SplitMapPopover(m_toolbar);
        connect(m_splitMap, &SplitMapPopover::moved, this, [this](const Viewport& view) {
            if (isCanvasSide(m_splitMapSide))
                m_canvas->setViewport(view);
            else
                m_splitPane->setViewport(view);
        });
    }
    m_splitMapSide = side;
    m_splitMap->applyEditorTheme(m_toolbar->isDarkUi());
    m_splitMap->load(*page, canvasSide ? pageLookOf(*m_canvas) : m_splitPane->look(),
                     canvasSide ? m_canvas->currentViewport() : m_splitPane->currentViewport(),
                     splitSideRect(side).size(), m_container->height() * 46 / 100);
    m_toolbar->openCardAt(anchor, m_splitMap);
}

// ---------------- Mover los dos a la vez ----------------

void MainWindow::rememberCanvasView() {
    m_splitSeenPage = m_canvas->currentPageIndex();
    m_splitSeenView = m_canvas->currentViewport();
    m_splitSeenEpoch = m_canvas->documentSessionEpoch();
}

// El lienzo no avisa de cada desplazamiento: se compara con lo último visto tras cada gesto.
void MainWindow::mirrorCanvasMove() {
    if (!m_splitActive || !m_splitSync || m_splitMirroring)
        return;
    if (m_canvas->documentSessionEpoch() != m_splitSeenEpoch) { // es otro documento, no un movimiento
        rememberCanvasView();
        return;
    }
    const int pages = m_canvas->currentPageIndex() - m_splitSeenPage;
    const Viewport now = m_canvas->currentViewport();
    m_splitMirroring = true;
    if (pages != 0)
        m_splitPane->goToPage(m_splitPane->pageIndex() + pages);
    else if (std::abs(now.zoom - m_splitSeenView.zoom) < 1e-9 && now.y != m_splitSeenView.y)
        m_splitPane->moveBy(now.y - m_splitSeenView.y);
    m_splitMirroring = false;
    rememberCanvasView();
}

// ---------------- Arrastrar una pestaña a un lado ----------------

void MainWindow::dragTab(int index, const QPoint& globalPos, bool dropped) {
    const QPoint at = m_container->mapFromGlobal(globalPos);
    int side = -1;
    for (int s = 0; s < 2; ++s)
        if (splitSideRect(s).contains(at))
            side = s;
    // Solo se ilumina un sitio donde de verdad cambia algo.
    const bool other = m_splitActive ? splitTabIndex(side) != index : index != m_activeTab;
    if (side >= 0 && (!other || index < 0 || index >= m_tabs.size()))
        side = -1;
    if (!dropped) {
        m_splitOverlay->setGeometry(m_container->rect());
        m_splitOverlay->applyEditorTheme(m_toolbar->isDarkUi());
        m_splitOverlay->showTab(tabTitle(index), at, side >= 0 ? QRectF(splitSideRect(side)) : QRectF());
        return;
    }
    m_splitOverlay->clear();
    if (side >= 0)
        putTabOnSide(index, side);
}

// ---------------- Recorte ----------------

void MainWindow::sendSelectionToOtherSide() {
    if (!m_splitActive || !m_canvas->copySelection())
        return;
    m_canvas->deleteSelection();
    if (moveCanvasToOtherSide())
        m_canvas->pasteFromClipboard();
    else
        m_canvas->undo();
}

void MainWindow::sendCropToOtherSide() {
    const CanvasWidget::PdfCrop crop = m_canvas->pdfRegionCrop();
    if (!m_splitActive || crop.image.isNull())
        return;
    const auto onScreen = [this](const Viewport& vp, const QRectF& world) {
        return QRectF(world.topLeft() * vp.zoom + QPointF(vp.x, vp.y), world.size() * vp.zoom)
            .translated(m_canvas->mapTo(m_container, QPoint(0, 0)));
    };
    const QRectF from = onScreen(m_canvas->currentViewport(), crop.world);
    m_canvas->clearPdfRegionSelection();
    if (!moveCanvasToOtherSide())
        return;
    // Al centro de lo que se ve de la hoja, sin pasar de su ancho.
    const Viewport vp = m_canvas->currentViewport();
    const int top = m_toolbar->topBarHeight();
    const QRectF view(QPointF(-vp.x / vp.zoom, (top - vp.y) / vp.zoom),
                      QSizeF(m_canvas->width() / vp.zoom, (m_canvas->height() - top) / vp.zoom));
    QRectF sheet;
    if (const PageData* page = m_canvas->pageDataAt(m_canvas->currentPageIndex())) {
        sheet = !page->notesSheetRect.isEmpty() ? page->notesSheetRect : sheetRectForPageFormat(m_canvas->pageFormat());
        for (const ImageItem& image : page->images)
            if (image.isPdfPage)
                sheet = image.rect;
    }
    const QRectF room = sheet.intersects(view) ? sheet.intersected(view) : view;
    const QSizeF size = crop.world.size() * std::min({1.0, room.width() * 0.9 / crop.world.width(),
                                                      room.height() * 0.9 / crop.world.height()});
    const QRectF place(room.center() - QPointF(size.width(), size.height()) * 0.5, size);
    // El recorte ya queda puesto; el vuelo es solo para que se vea de dónde salió.
    if (m_canvas->insertPdfCrop(crop.image, place))
        m_splitOverlay->fly(crop.image, from, onScreen(vp, place), {});
}

#ifdef FINILY_DEV_SNAPSHOTS
void MainWindow::snapshotSplit(const QString& path) {
    if (path == QLatin1String("misma"))
        openPageInSplitView(m_canvas->currentPageIndex());
    else
        openDocumentInSplit(path);
}
#endif

} // namespace finily
