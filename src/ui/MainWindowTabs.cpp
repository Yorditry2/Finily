#include "ui/MainWindow.h"

#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/LibraryStore.h"
#include "ui/CanvasWidget.h"
#include "ui/FloatingToolbar.h"
#include "ui/SplitReferencePane.h"

#include <QDir>
#include <QFileInfo>
#include <QTimer>

#include <algorithm>
#include <utility>

namespace finily {
namespace {

QString normalizedFilePath(const QString& path) {
    if (path.isEmpty())
        return {};
    const QFileInfo info(path);
    const QString canon = info.canonicalFilePath();
    return canon.isEmpty() ? info.absoluteFilePath() : canon;
}

} // namespace

namespace {

bool hasUserWork(const QVector<PageData>& pages) {
    return std::any_of(pages.cbegin(), pages.cend(), [](const PageData& page) {
        return !page.strokes.isEmpty() || !page.shapes.isEmpty() || !page.texts.isEmpty()
            || std::any_of(page.images.cbegin(), page.images.cend(), [](const ImageItem& i) { return !i.isPdfPage; });
    });
}

QString newLibraryPath(const QString& title) {
    const QString clean = LibraryStore::sanitizeBaseName(title);
    const QString base = clean.isEmpty() ? LibraryStore::sanitizeBaseName(LibraryStore::defaultQuickNoteTitle()) : clean;
    for (const QString& directory : LibraryStore::libraryDirectories())
        if (QDir().mkpath(directory))
            return LibraryStore::uniqueNotebookPath(directory, base);
    return {};
}

} // namespace

QStringList MainWindow::saveAllDirtyTabsBeforeExit() {
    QStringList failed;
    m_tabSaveTimer->stop();
    finishTabSave();
    // Al suspender Android el editor puede seguir abierto, incluso con texto
    // del IME sin confirmar. Primero incorpóralo antes de mirar qué cambió.
    if (m_canvas)
        m_canvas->prepareToLeave();
    if (m_splitActive && !m_splitTabId.isEmpty())
        giveFileToActiveTab();
    materializeEphemeralTabIfNeeded();
    const bool skipFlush = isActiveTabEmptyEphemeral();
    syncActiveTabFromCanvas();
    releaseActiveTabDuplicatePages();
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (i == m_activeTab)
            continue;
        NotebookSession& tab = m_tabs[i];
        // Sin archivo todavía pero con algo hecho por el usuario: se le da uno en la biblioteca. Un PDF
        // solo abierto no crea nada.
        const bool newFile = tab.filePath.isEmpty() && tab.dirty && hasUserWork(tab.pages);
        if (newFile)
            tab.filePath = newLibraryPath(tab.pendingTitle);
        if (newFile && tab.filePath.isEmpty())
            failed.append(tab.pendingTitle.isEmpty() ? tr("Sin título") : tab.pendingTitle);
        if (!tab.filePath.isEmpty() && tab.dirty && !tab.pages.isEmpty()) {
            const int cur = std::clamp(tab.currentPageIndex, 0, int(tab.pages.size()) - 1);
            const Viewport vp = tab.pages.at(cur).viewport;
            const auto settings = documentSettings(ShapeKind::Triangle, true, true, false,
                                                   PressureProfile::Light, tab.themeId, tab.tpl,
                                                   vp, tab.pageFormat, tab.templateScale,
                                                   tab.cover.colorIndex, tab.cover.iconIndex,
                                                   tab.customBackground, tab.docKind, {},
                                                   tab.cover.designId);
            if (serializeDocumentToFile(tab.filePath, tab.pages, cur, settings, newFile)) {
                tab.dirty = false;
                updateCoverThumbnailForPages(tab.filePath, tab.pages, tab.themeId, tab.tpl,
                                             tab.pageFormat, tab.templateScale,
                                             tab.customBackground);
            } else {
                failed.append(QFileInfo(tab.filePath).completeBaseName());
                if (newFile)
                    tab.filePath.clear();
            }
        }
    }
    if (m_canvas) {
        m_canvas->waitForAutosave();
        if (!m_canvas->currentFilePath().isEmpty() && m_canvas->hasUnsavedChanges()
            && !m_canvas->saveToFile(m_canvas->currentFilePath()))
            failed.append(QFileInfo(m_canvas->currentFilePath()).completeBaseName());
        if (skipFlush)
            m_canvas->cancelPendingAutosave();
        else
            m_canvas->flushAutosave();
    }
    m_lastTabBarSig.clear();
    syncTabBarUi();
    return failed;
}

// Si algo no llegó al disco, no se cierra sin decirlo: la app sigue abierta con los cambios.

bool MainWindow::openInReusableOrNewTab(const std::function<bool()>& loader) {
    if (!m_canvas || !loader)
        return false;
    const bool reuseCurrent = !m_tabs.isEmpty()
        && m_canvas->currentFilePath().isEmpty()
        && !m_canvas->currentPageHasContent()
        && !m_canvas->hasAnyContent()
        && m_canvas->pageCount() == 1
        && !m_canvas->hasUnsavedChanges();
    const int prevActive = m_activeTab;
    const QString prevId = m_tabs.value(prevActive).id;
    const int prevPage = m_splitPane->pageIndex(); // la que se está viendo al lado
    if (!reuseCurrent) {
        if (m_splitActive && !giveFileToActiveTab())
            return false;
        if (isActiveTabEmptyEphemeral())
            m_canvas->cancelPendingAutosave();
        else
            m_canvas->flushAutosave();
        finishTabSave();
        syncActiveTabFromCanvas(true);
        NotebookSession slot;
        slot.id = freshId();
        m_tabs.append(slot);
        m_activeTab = int(m_tabs.size()) - 1;
    }
    if (!loader()) {
        if (!reuseCurrent && !m_tabs.isEmpty()) {
            m_tabs.removeLast();
            m_activeTab = std::clamp(prevActive, 0, std::max(0, int(m_tabs.size()) - 1));
            if (!m_tabs.isEmpty()) {
                m_canvas->importSession(m_tabs.at(m_activeTab));
                releaseActiveTabDuplicatePages();
            }
            m_lastTabBarSig.clear();
            syncTabBarUi();
        }
        return false;
    }
    if (!m_tabs.isEmpty()) {
        m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
        m_tabs[m_activeTab].ephemeralIfEmpty = false;
        m_tabs[m_activeTab].pendingTitle.clear();
    }
    m_lastTabBarSig.clear();
    syncActiveTabFromCanvas();
    if (!reuseCurrent)
        keepDocumentInSplit(prevId, prevPage);
    dropHiddenHistories();
    if (m_splitActive)
        refreshSplit();
    return true;
}


void MainWindow::updateOpenTabsForPathMapping(
    const std::function<QString(const QString&)>& mapper) {
    bool matched = false;
    for (int i = 0; i < m_tabs.size(); ++i) {
        const QString tabPath = (i == m_activeTab && m_canvas)
            ? m_canvas->currentFilePath()
            : m_tabs.at(i).filePath;
        if (tabPath.isEmpty())
            continue;
        const QString mapped = mapper(tabPath);
        if (mapped.isEmpty())
            continue;
        m_tabs[i].filePath = mapped;
        if (i == m_activeTab && m_canvas) {
            m_canvas->setCurrentFilePath(mapped);
            m_canvas->saveAutosave();
        }
        matched = true;
    }
    if (!matched)
        return;
    m_lastTabBarSig.clear();
    updateWindowTitle();
    syncTabBarUi();
}

void MainWindow::closeOpenTabsMatching(const std::function<bool(const QString&)>& predicate) {
    bool resetSplit = false;
    QVector<int> matchingIndices;
    for (int i = 0; i < m_tabs.size(); ++i) {
        const QString tabPath = (i == m_activeTab && m_canvas)
            ? m_canvas->currentFilePath()
            : m_tabs.at(i).filePath;
        if (!tabPath.isEmpty() && predicate(tabPath)) {
            matchingIndices.append(i);
            if (m_splitActive && (i == m_activeTab || m_tabs.at(i).id == m_splitTabId))
                resetSplit = true;
        }
    }
    if (resetSplit)
        setSplitOpen(false);
    if (matchingIndices.isEmpty())
        return;

    if (matchingIndices.size() >= m_tabs.size()) {
        m_tabs.clear();
        m_activeTab = 0;
        if (m_canvas) {
            m_canvas->newDocument();
            syncActiveTabFromCanvas();
        }
        if (m_toolbar)
            m_toolbar->refreshFromCanvas();
        m_lastTabBarSig.clear();
        updateWindowTitle();
        syncTabBarUi();
        return;
    }

    bool activeRemoved = false;
    int newActive = m_activeTab;
    for (int k = int(matchingIndices.size()) - 1; k >= 0; --k) {
        const int idx = matchingIndices.at(k);
        if (idx == m_activeTab)
            activeRemoved = true;
        else if (idx < newActive)
            --newActive;
        m_tabs.removeAt(idx);
    }
    m_activeTab = std::clamp(newActive, 0, int(m_tabs.size()) - 1);
    m_lastTabBarSig.clear();
    if (activeRemoved && m_canvas) {
        m_canvas->importSession(m_tabs.at(m_activeTab));
        releaseActiveTabDuplicatePages();
        if (m_toolbar)
            m_toolbar->refreshFromCanvas();
    }
    updateWindowTitle();
    syncTabBarUi();
}

bool MainWindow::isActiveTabEmptyEphemeral() const {
    if (!m_canvas || m_tabs.isEmpty())
        return false;
    const int idx = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
    return m_tabs.at(idx).ephemeralIfEmpty
        && m_canvas->currentFilePath().isEmpty()
        && !m_canvas->hasAnyContent();
}

void MainWindow::materializeEphemeralTabIfNeeded() {
    if (m_materializingEphemeral || !m_canvas || m_tabs.isEmpty())
        return;
    m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
    NotebookSession& tab = m_tabs[m_activeTab];
    if (!tab.ephemeralIfEmpty || !m_canvas->currentFilePath().isEmpty() || !m_canvas->hasAnyContent())
        return;

    m_materializingEphemeral = true;
    const QString rawTitle =
        tab.pendingTitle.isEmpty() ? LibraryStore::defaultQuickNoteTitle() : tab.pendingTitle;
    const QString safeBase = LibraryStore::sanitizeBaseName(rawTitle);
    const QString base = safeBase.isEmpty() ? QStringLiteral("Nota rápida") : safeBase;
    for (const QString& directory : LibraryStore::libraryDirectories()) {
        if (!QDir().mkpath(directory))
            continue;
        const QString path = LibraryStore::uniqueNotebookPath(directory, base);
        if (m_canvas->saveToFile(path, /*newFile=*/true, /*silent=*/true)) {
            tab.ephemeralIfEmpty = false;
            tab.pendingTitle.clear();
            tab.filePath = path;
            m_lastTabBarSig.clear();
            break;
        }
    }
    m_materializingEphemeral = false;
}

void MainWindow::discardActiveEphemeralTab() {
    if (!m_canvas)
        return;
    m_canvas->cancelPendingAutosave();
    if (m_tabs.size() > 1) {
        m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
        m_tabs.removeAt(m_activeTab);
        m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
        m_lastTabBarSig.clear();
        m_canvas->importSession(m_tabs.at(m_activeTab));
        releaseActiveTabDuplicatePages();
    } else {
        if (!m_tabs.isEmpty()) {
            m_tabs[0].ephemeralIfEmpty = false;
            m_tabs[0].pendingTitle.clear();
        }
        m_canvas->newDocument();
        m_canvas->cancelPendingAutosave();
        releaseActiveTabDuplicatePages();
        syncTabBarUi();
    }
    if (m_toolbar)
        m_toolbar->refreshFromCanvas();
    updateWindowTitle();
    syncTabBarUi();
}


int MainWindow::tabIndexById(const QString& id) const {
    if (id.isEmpty())
        return -1;
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs.at(i).id == id)
            return i;
    }
    return -1;
}

int MainWindow::tabIndexForDocumentPath(const QString& path) const {
    const QString target = canonicalPathKey(path);
    if (target.isEmpty())
        return -1;
    for (int i = 0; i < m_tabs.size(); ++i) {
        const QString tabPath = (i == m_activeTab && m_canvas) ? m_canvas->currentFilePath()
                                                               : m_tabs.at(i).filePath;
        if (!tabPath.isEmpty() && canonicalPathKey(tabPath) == target)
            return i;
        if (i == m_activeTab && m_canvas) {
            if (const PageData* first = m_canvas->pageDataAt(0)) {
                for (const auto& img : first->images) {
                    if (img.isPdfPage && !img.pdfSourcePath.isEmpty()
                        && canonicalPathKey(img.pdfSourcePath) == target)
                        return i;
                }
            }
            continue;
        }
        const auto& pages = m_tabs.at(i).pages;
        if (!pages.isEmpty()) {
            for (const auto& img : pages.first().images) {
                if (img.isPdfPage && !img.pdfSourcePath.isEmpty()
                    && canonicalPathKey(img.pdfSourcePath) == target)
                    return i;
            }
        }
    }
    return -1;
}


void MainWindow::syncActiveTabFromCanvas(bool leaving) {
    if (!m_canvas)
        return;
    NotebookSession exported = leaving ? m_canvas->leaveSession() : m_canvas->exportSession();
    if (m_tabs.isEmpty()) {
        exported.id = freshId();
        m_tabs.append(std::move(exported));
        m_activeTab = 0;
    } else {
        m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
        const QString existingId =
            m_tabs[m_activeTab].id.isEmpty() ? freshId() : m_tabs[m_activeTab].id;
        const bool wasEphemeral = m_tabs[m_activeTab].ephemeralIfEmpty;
        const QString prevPending = m_tabs[m_activeTab].pendingTitle;
        exported.id = existingId;
        if (exported.filePath.isEmpty()) {
            exported.ephemeralIfEmpty = wasEphemeral;
            exported.pendingTitle = prevPending;
        }
        m_tabs[m_activeTab] = std::move(exported);
    }
    syncTabBarUi();
}

void MainWindow::releaseActiveTabDuplicatePages() {
    if (m_tabs.isEmpty())
        return;
    m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
    auto& active = m_tabs[m_activeTab];
    active.pages.clear();
    active.history.reset();
}

void MainWindow::syncTabBarUi() {
    if (!m_toolbar || !m_canvas)
        return;
    if (m_tabs.isEmpty()) {
        NotebookSession slot;
        slot.id = freshId();
        m_tabs.append(std::move(slot));
        m_activeTab = 0;
    }
    m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
    m_tabs[m_activeTab].filePath = m_canvas->currentFilePath();
    m_tabs[m_activeTab].dirty = m_canvas->hasUnsavedChanges();
    m_tabs[m_activeTab].themeId = m_canvas->themeId();
    m_tabs[m_activeTab].customBackground = m_canvas->customBackground();
    m_tabs[m_activeTab].tpl = m_canvas->defaultBackgroundTemplate();
    m_tabs[m_activeTab].pageFormat = m_canvas->pageFormat();
    m_tabs[m_activeTab].templateScale = m_canvas->templateScale();
    m_tabs[m_activeTab].cover = m_canvas->coverStyle();

    QVector<FloatingToolbar::TabEntry> entries;
    entries.reserve(m_tabs.size());
    QString sig = QString::number(m_activeTab);
    for (int i = 0; i < m_tabs.size(); ++i) {
        const NotebookSession& s = m_tabs.at(i);
        const QString title = tabTitle(i);
        const bool dirty = (i == m_activeTab) ? m_canvas->hasUnsavedChanges() : s.dirty;
        const PageFormat fmt = (i == m_activeTab) ? m_canvas->pageFormat() : s.pageFormat;
        const bool isBoard = (fmt == PageFormat::Infinite);
        const bool isPdf = tabHasPdf(i);
        const int side = !m_splitActive || m_splitTabId.isEmpty() ? -1
            : (i == m_activeTab ? int(m_splitCanvasOnRight)
                                : (s.id == m_splitTabId ? int(!m_splitCanvasOnRight) : -1));
        const QString tabPath = (i == m_activeTab) ? m_canvas->currentFilePath() : s.filePath;
        entries.append({title, dirty, i == m_activeTab, isBoard, isPdf, tabPath, side});
        sig += QStringLiteral("|%1:%2:%3:%4:%5:%6")
                   .arg(title)
                   .arg(dirty ? 1 : 0)
                   .arg(isBoard ? 1 : 0)
                   .arg(isPdf ? 1 : 0)
                   .arg(tabPath)
                   .arg(side);
    }
    if (sig != m_lastTabBarSig) {
        m_lastTabBarSig = sig;
        m_toolbar->setNotebookTabs(entries);
    }
}

QString MainWindow::tabTitle(int index) const {
    if (index < 0 || index >= m_tabs.size())
        return {};
    const NotebookSession& s = m_tabs.at(index);
    const QString path = index == m_activeTab ? m_canvas->currentFilePath() : s.filePath;
    if (!path.isEmpty() || !s.pendingTitle.isEmpty())
        return path.isEmpty() ? s.pendingTitle : QFileInfo(path).completeBaseName();
    // Un PDF recién abierto se llama como su archivo.
    const PageData* first = index == m_activeTab ? m_canvas->pageDataAt(0) : (s.pages.isEmpty() ? nullptr : &s.pages.first());
    if (first)
        for (const ImageItem& image : first->images)
            if (image.isPdfPage && !image.pdfSourcePath.isEmpty())
                return QFileInfo(image.pdfSourcePath).completeBaseName();
    return tr("Sin título");
}

bool MainWindow::tabHasPdf(int index) const {
    if (index == m_activeTab)
        return m_canvas->documentPdfPageCount() > 0;
    const auto& pages = m_tabs.at(index).pages;
    return std::any_of(pages.cbegin(), pages.cend(), [](const PageData& page) {
        return std::any_of(page.images.cbegin(), page.images.cend(), [](const ImageItem& img) { return img.isPdfPage; });
    });
}

void MainWindow::switchToTab(int index) {
    if (!m_canvas || index < 0 || index >= m_tabs.size() || index == m_activeTab)
        return;
    if (m_toolbar)
        m_toolbar->closeTransientPopovers();
    // Está al otro lado: se pasa a escribir allí, sin mover ningún documento.
    if (m_splitActive && m_tabs.at(index).id == m_splitTabId) {
        moveCanvasToOtherSide();
        return;
    }
    if (m_splitActive && !giveFileToActiveTab()) {
        m_toolbar->showToast(tr("No se pudo guardar este documento"));
        return;
    }
    materializeEphemeralTabIfNeeded();
    if (!m_canvas->currentFilePath().isEmpty() && m_canvas->hasUnsavedChanges())
        m_canvas->saveToFile(m_canvas->currentFilePath());
    if (isActiveTabEmptyEphemeral())
        m_canvas->cancelPendingAutosave();
    else
        m_canvas->flushAutosave();
    finishTabSave();
    const QString prevId = m_tabs.at(m_activeTab).id;
    const int prevPage = m_splitPane->pageIndex(); // la que se está viendo al lado
    syncActiveTabFromCanvas(true);
    m_activeTab = index;
    m_lastTabBarSig.clear();
    m_canvas->importSession(m_tabs.at(m_activeTab));
    releaseActiveTabDuplicatePages();
    keepDocumentInSplit(prevId, prevPage);
    dropHiddenHistories();
    if (m_splitActive)
        refreshSplit();
    if (m_toolbar)
        m_toolbar->refreshFromCanvas();
    updateWindowTitle();
    syncTabBarUi();
}

void MainWindow::openNewBlankTab() {
    if (!m_canvas)
        return;
    materializeEphemeralTabIfNeeded();
    if (isActiveTabEmptyEphemeral())
        m_canvas->cancelPendingAutosave();
    else
        m_canvas->flushAutosave();
    finishTabSave();
    const QString prevId = m_tabs.value(m_activeTab).id;
    const int prevPage = m_splitPane->pageIndex(); // la que se está viendo al lado
    syncActiveTabFromCanvas(true);
    NotebookSession fresh;
    fresh.id = freshId();
    fresh.pages = {PageData{}};
    fresh.themeId = m_canvas->themeId();
    fresh.customBackground = m_canvas->customBackground();
    fresh.tpl = m_canvas->defaultBackgroundTemplate();
    fresh.pageFormat = m_canvas->pageFormat();
    fresh.templateScale = m_canvas->templateScale();
    fresh.cover = m_canvas->coverStyle();
    m_tabs.append(std::move(fresh));
    m_activeTab = int(m_tabs.size()) - 1;
    m_lastTabBarSig.clear();
    m_canvas->newDocument();
    releaseActiveTabDuplicatePages();
    syncTabBarUi();
    keepDocumentInSplit(prevId, prevPage);
    dropHiddenHistories();
    if (m_splitActive)
        refreshSplit();
    if (m_toolbar) {
        m_toolbar->refreshFromCanvas();
        m_toolbar->showToast(tr("Nueva pestaña ✓"));
    }
    updateWindowTitle();
}

void MainWindow::closeTab(int index) {
    if (!m_canvas || !m_toolbar || m_tabs.size() <= 1 || index < 0 || index >= m_tabs.size())
        return;
    // En la vista dividida, cerrar una de las dos pestañas cierra su lado y el otro ocupa todo.
    const QString closing = m_tabs.at(index).id;
    if (m_splitActive && !m_splitTabId.isEmpty() && (index == m_activeTab || closing == m_splitTabId)) {
        closeSplitSide(index == m_activeTab ? int(m_splitCanvasOnRight) : int(!m_splitCanvasOnRight));
        index = tabIndexById(closing);
        if (m_splitActive || index < 0)
            return;
    }
    if (index != m_activeTab && (!m_tabs.at(index).dirty || !m_tabs.at(index).filePath.isEmpty())) {
        // Fuera del lienzo: si le falta guardarse se guarda, y se quita sin mover nada de lo que se ve.
        flushLeftTabs();
        if (m_tabs.at(index).dirty)
            return;
        m_tabs.removeAt(index);
        if (index < m_activeTab)
            --m_activeTab;
        m_lastTabBarSig.clear();
        syncTabBarUi();
        return;
    }
    if (index != m_activeTab)
        switchToTab(index);
    if (m_activeTab != index)
        return;
    materializeEphemeralTabIfNeeded();
    if (isActiveTabEmptyEphemeral()) {
        m_canvas->cancelPendingAutosave();
    } else if (!m_canvas->currentFilePath().isEmpty() && m_canvas->hasUnsavedChanges()) {
        if (!m_canvas->saveToFile(m_canvas->currentFilePath()))
            return;
    } else if (!m_toolbar->confirmDiscardChanges(tr("cerrar esta pestaña"))) {
        return;
    }
    finishTabSave();
    m_tabs.removeAt(m_activeTab);
    if (m_tabs.isEmpty())
        return;
    m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
    m_lastTabBarSig.clear();
    m_canvas->importSession(m_tabs.at(m_activeTab));
    releaseActiveTabDuplicatePages();
    m_toolbar->refreshFromCanvas();
    updateWindowTitle();
    syncTabBarUi();
}

bool MainWindow::openNotebookInTab(const QString& path, bool forceNewTab) {
    if (!m_canvas || path.isEmpty())
        return false;
    const QString targetKey = normalizedFilePath(path);
    if (!targetKey.isEmpty()) {
        for (int i = 0; i < m_tabs.size(); ++i) {
            const QString tabPath = (i == m_activeTab) ? m_canvas->currentFilePath()
                                                       : m_tabs.at(i).filePath;
            if (!tabPath.isEmpty() && normalizedFilePath(tabPath) == targetKey) {
                if (i != m_activeTab)
                    switchToTab(i);
                showEditorPage();
                if (m_toolbar)
                    m_toolbar->refreshFromCanvas();
                m_canvas->setFocus();
                return true;
            }
        }
    }

    const bool openNew = forceNewTab || readAppSetting(QStringLiteral("home/openInNewTab"), true).toBool();
    const bool currentTabDirtyUntitled = m_canvas->currentFilePath().isEmpty()
        && !isActiveTabEmptyEphemeral() && m_canvas->hasAnyContent();
    if (!openNew && !m_tabs.isEmpty() && !currentTabDirtyUntitled) {
        if (!m_canvas->currentFilePath().isEmpty() && m_canvas->hasUnsavedChanges()
            && !m_canvas->saveToFile(m_canvas->currentFilePath()))
            return false; // el otro cuaderno ocuparía su lugar y se perderían los cambios
        if (isActiveTabEmptyEphemeral())
            m_canvas->cancelPendingAutosave();
        else
            m_canvas->flushAutosave();
        if (!m_canvas->loadFromFile(path))
            return false;
        m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
        m_tabs[m_activeTab].ephemeralIfEmpty = false;
        m_tabs[m_activeTab].pendingTitle.clear();
        m_lastTabBarSig.clear();
        syncActiveTabFromCanvas();
    } else {
        if (!openInReusableOrNewTab([this, &path] { return m_canvas->loadFromFile(path); }))
            return false;
    }
    showEditorPage();
    if (m_toolbar)
        m_toolbar->refreshFromCanvas();
    m_canvas->setFocus();
    return true;
}


} // namespace finily
