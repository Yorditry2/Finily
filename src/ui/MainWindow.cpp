#include "ui/MainWindow.h"
#include "ui/FileDialogs.h"
#ifdef Q_OS_ANDROID
#include "platform/AndroidPlatform.h"
#include "ui/Motion.h"
#include "ui/TouchInput.h"
#include "ui/WelcomeScreen.h"
#include <QRegularExpression>
#include <QKeyEvent>
#include <QWindow>
#else
#include "ui/welcome/WelcomeWidget.h"
#endif

#include "ui/ToolShortcuts.h"

#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/LibraryStore.h"
#include "ui/CanvasWidget.h"
#include "ui/FloatingToolbar.h"
#include "ui/HomeScreen.h"
#include "ui/editor/EditorModals.h"
#include "ui/editor/EditorSheet.h"
#include "ui/home/GlassSheet.h"
#include "ui/home/HomeTheme.h"
#include "ui/home/HomeMotion.h"
#include "ui/home/NewBoardSheet.h"
#include "ui/home/NewNotebookSheet.h"
#include "ui/SplitReferencePane.h"
#include "ui/WacomPadListener.h"
#include "ui/Notices.h"
#include "ui/editor/EditorSidePanels.h"

#include <QPainter>
#include <QTransform>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QDirIterator>
#include <QScopeGuard>
#include <QEvent>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QInputMethod>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeySequence>
#include <QLineEdit>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <utility>


namespace finily {
namespace {

bool documentPathExists(const QString& path) {
    return QFileInfo::exists(path);
}

QString normalizedFilePath(const QString& path) {
    if (path.isEmpty())
        return {};
    const QFileInfo info(path);
    const QString canon = info.canonicalFilePath();
    return canon.isEmpty() ? info.absoluteFilePath() : canon;
}

} // namespace

MainWindow::MainWindow() {
    setWindowTitle(tr("Finily"));
#ifdef Q_OS_WIN
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    qApp->installEventFilter(this);
#endif
    resize(1360, 840);
#ifndef Q_OS_ANDROID // ahí la ventana es siempre la pantalla entera
    setMinimumSize(tabletUi() ? QSize(560, 480) : QSize(960, 640)); // de pie o en media pantalla
#endif

    setupEditorPage();
    setupHomeConnections();
    setupToolbarConnections();
    installShortcuts();
    reloadPadActions();
    m_padListener = new WacomPadListener(this);
    connect(m_padListener, &WacomPadListener::buttonPressed, this, &MainWindow::onWacomPadButton);
    m_padListener->start();
    setupUpdateCallbacks();

    // La sesión anterior ya la restauró el constructor de CanvasWidget.
    m_toolbar->refreshFromCanvas();
    syncActiveTabFromCanvas();
    applyStartupPreference();
}

void MainWindow::setupEditorPage() {
    // Dos páginas: 0 = biblioteca (HomeScreen), 1 = editor. El editor vive en
    // un contenedor plano donde el lienzo y la barra son HERMANOS (la barra NO
    // es hija del lienzo). Así, los QTabletEvent ignorados por la barra se
    // propagan al contenedor sin ser aceptados por CanvasWidget::tabletEvent()
    // y Qt genera los clics de mouse sintéticos que hacen funcionales los
    // botones con lápiz.
    m_stack = new QStackedWidget(this);
    setCentralWidget(m_stack);

    m_homeScreen = new HomeScreen(m_stack);
    m_stack->addWidget(m_homeScreen); // página 0

    m_container = new QWidget(m_stack);
    m_stack->addWidget(m_container); // página 1

    m_canvas = new CanvasWidget(m_container);
    setupSplitView();
    m_toolbar = new FloatingToolbar(m_canvas, m_container);
    m_container->installEventFilter(this);

    connect(m_toolbar, &FloatingToolbar::tabDragged, this, &MainWindow::dragTab);
    connect(m_toolbar, &FloatingToolbar::pagesMenuRequested, this, [this](const QRect& anchor) {
        openSplitPages(m_splitCanvasOnRight ? 1 : 0, anchor);
    });
    connect(m_toolbar, &FloatingToolbar::topBarHeightChanged, this, [this] {
        if (m_splitActive)
            layoutChildren();
    });

    layoutChildren();
    m_toolbar->raise();
    m_toolbar->refreshFromCanvas();

    // Título de ventana y barra de pestañas sincronizados con el cuaderno actual.
    connect(m_canvas, &CanvasWidget::stateChanged, this, [this] {
        materializeEphemeralTabIfNeeded();
        updateWindowTitle();
        syncTabBarUi();
        if (m_splitActive) {
            m_splitPane->syncFromCanvas();
            updateSplitHeaders();
            mirrorCanvasMove();
            if (!m_splitTabId.isEmpty() && m_canvas->currentFilePath().isEmpty() && m_canvas->hasUnsavedChanges()
                && !m_tabSaveFailed)
                m_tabSaveTimer->start(900); // en cuanto se escribe, este lado tiene su propio archivo
        }
    });
    updateWindowTitle();
}

void MainWindow::setupHomeConnections() {
    if (!m_homeScreen)
        return;

    connect(m_homeScreen, &HomeScreen::createDocumentRequested, this, &MainWindow::launchNewDocument);
    connect(m_homeScreen, &HomeScreen::settingsRequested, this, &MainWindow::openHomeSettings);

    connect(m_homeScreen, &HomeScreen::openNotebookRequested, this, [this](const QString& path) {
        if (!openNotebookInTab(path, false))
            m_homeScreen->showErrorToast(tr("No se pudo abrir el cuaderno."));
    });

    connect(m_homeScreen, &HomeScreen::importNotebookRequested, this,
            [this] { importNotebook(files::pick(this, tr("Importar cuaderno"))); });

    connect(m_homeScreen, &HomeScreen::openNotebookInNewTabRequested, this, [this](const QString& path) {
        if (!openNotebookInTab(path, true) && m_homeScreen)
            m_homeScreen->showErrorToast(tr("No se pudo abrir el cuaderno en una nueva pestaña."));
    });

    connect(m_homeScreen, &HomeScreen::openNotebooksInTabsRequested, this, [this](const QStringList& paths) {
        int failed = 0;
        for (const QString& p : paths) {
            if (!openNotebookInTab(p, true))
                ++failed;
        }
        if (failed > 0 && m_homeScreen)
            m_homeScreen->showErrorToast(tr("Algunos cuadernos no se pudieron abrir."));
    });

    connect(m_homeScreen, &HomeScreen::boardStyleChanged, this, [this](const QString& path) {
        const QString norm = normalizedFilePath(path);
        if (norm.isEmpty() || !m_canvas)
            return;
        for (int i = 0; i < m_tabs.size(); ++i) {
            const QString tabPath = (i == m_activeTab) ? m_canvas->currentFilePath()
                                                       : m_tabs.at(i).filePath;
            if (tabPath.isEmpty() || normalizedFilePath(tabPath) != norm)
                continue;
            if (i == m_activeTab) {
                if (!m_canvas->hasUnsavedChanges())
                    m_canvas->loadFromFile(path);
                if (m_toolbar)
                    m_toolbar->refreshFromCanvas();
            } else {
                const NotebookFileMeta meta = readNotebookMetadata(path);
                if (meta.found) {
                    m_tabs[i].themeId = meta.themeId;
                    m_tabs[i].tpl = meta.tpl;
                    m_tabs[i].pageFormat = meta.pageFormat;
                    m_tabs[i].templateScale = meta.templateScale;
                    m_tabs[i].customBackground = meta.customBackground;
                }
            }
            syncTabBarUi();
            break;
        }
    });

    connect(m_homeScreen, &HomeScreen::continueDraftRequested, this, [this] {
        if (!m_canvas)
            return;
        if (!m_tabs.isEmpty()) {
            m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
            m_tabs[m_activeTab].ephemeralIfEmpty = false;
            m_tabs[m_activeTab].pendingTitle.clear();
        }
        m_canvas->loadAutosave();
        syncActiveTabFromCanvas();
        showEditorPage();
        if (m_toolbar)
            m_toolbar->refreshFromCanvas();
        m_canvas->setFocus();
    });

    auto onSingleFileRelocated = [this](const QString& oldPath, const QString& newPath) {
        const QString oldNorm = normalizedFilePath(oldPath);
        if (oldNorm.isEmpty())
            return;
        updateOpenTabsForPathMapping([&oldNorm, &newPath](const QString& tabPath) -> QString {
            return (normalizedFilePath(tabPath) == oldNorm) ? newPath : QString();
        });
    };
    connect(m_homeScreen, &HomeScreen::notebookRenamed, this, onSingleFileRelocated);
    connect(m_homeScreen, &HomeScreen::notebookMoved, this, onSingleFileRelocated);

    connect(m_homeScreen, &HomeScreen::folderRenamed, this,
            [this](const QString& oldAbsDir, const QString& newAbsDir) {
                const QString oldClean = QDir::cleanPath(oldAbsDir);
                const QString newClean = QDir::cleanPath(newAbsDir);
                if (oldClean.isEmpty() || newClean.isEmpty())
                    return;
                const QDir oldDir(oldClean);
                const QDir newDir(newClean);
                const QString prefix = oldClean + QLatin1Char('/');
                updateOpenTabsForPathMapping([&](const QString& tabPath) -> QString {
                    const QString cleanTab = QDir::cleanPath(tabPath);
                    if (!cleanTab.startsWith(prefix))
                        return {};
                    return newDir.filePath(oldDir.relativeFilePath(cleanTab));
                });
            });

    connect(m_homeScreen, &HomeScreen::notebookDeleted, this, [this](const QString& filePath) {
        const QString targetNorm = normalizedFilePath(filePath);
        if (targetNorm.isEmpty())
            return;
        closeOpenTabsMatching([&targetNorm](const QString& tabPath) {
            return normalizedFilePath(tabPath) == targetNorm;
        });
    });

    connect(m_homeScreen, &HomeScreen::folderDeleted, this, [this](const QString& absDir) {
        const QString clean = QDir::cleanPath(absDir);
        if (clean.isEmpty())
            return;
        const QString prefix = clean + QLatin1Char('/');
        closeOpenTabsMatching([&prefix](const QString& tabPath) {
            return QDir::cleanPath(tabPath).startsWith(prefix);
        });
    });
}

void MainWindow::setupToolbarConnections() {
    if (!m_toolbar)
        return;

    connect(m_toolbar, &FloatingToolbar::openNotebookInNewTabRequested, this, [this](const QString& path) {
        if (!openNotebookInTab(path, true) && m_toolbar)
            m_toolbar->showToast(tr("No se pudo abrir el cuaderno"));
    });
    connect(m_toolbar, &FloatingToolbar::newDocumentRequested, this, &MainWindow::createFromEditor);
    connect(m_toolbar, &FloatingToolbar::switchTabRequested, this, &MainWindow::switchToTab);
    connect(m_toolbar, &FloatingToolbar::closeTabRequested, this, &MainWindow::closeTab);
    connect(m_toolbar, &FloatingToolbar::splitViewToggled, this, &MainWindow::toggleSplitView);
    connect(m_toolbar, &FloatingToolbar::openPageInSplitRequested, this, &MainWindow::openPageInSplitView);
    connect(m_toolbar, &FloatingToolbar::selectionToOtherSideRequested, this, &MainWindow::sendSelectionToOtherSide);
    connect(m_toolbar, &FloatingToolbar::exportPageImageRequested, this, &MainWindow::exportCurrentPageImage);
    connect(m_toolbar, &FloatingToolbar::welcomeRequested, this, [this] {
        if (saveAndShowHome())
            showWelcome();
    });
#ifdef Q_OS_ANDROID
    connect(m_toolbar, &FloatingToolbar::recoverRequested, this, [this] {
        if (saveAndShowHome())
            m_homeScreen->recoverNotebooks();
    });
#endif
    connect(m_toolbar, &FloatingToolbar::padActionsChanged, this, &MainWindow::reloadPadActions);
    if (m_canvas) {
        connect(m_canvas, &CanvasWidget::tabletActionTriggered, this, &MainWindow::executeTabletAction);
    }

    connect(m_toolbar, &FloatingToolbar::homeRequested, this, &MainWindow::saveAndShowHome);

    connect(m_toolbar, &FloatingToolbar::renameRequested, this, [this](const QString& rawName) {
        if (!m_canvas || !m_toolbar)
            return;
        const QString clean = LibraryStore::sanitizeBaseName(rawName);
        if (clean.isEmpty())
            return;
        const QString oldPath = m_canvas->currentFilePath();
        const QString oldKey = normalizedFilePath(oldPath);
        const QStringList directories = oldPath.isEmpty()
            ? LibraryStore::libraryDirectories()
            : QStringList{QFileInfo(oldPath).absolutePath()};
        for (const QString& directory : directories) {
            const QString target = QDir(directory).filePath(clean + QStringLiteral(".finily"));
            const QString targetKey = normalizedFilePath(target);
            if (!oldPath.isEmpty() && (target == oldPath || targetKey == oldKey)) {
                updateWindowTitle();
                return;
            }
            for (int i = 0; i < m_tabs.size(); ++i) {
                if (i == m_activeTab)
                    continue;
                if (!m_tabs.at(i).filePath.isEmpty()
                    && normalizedFilePath(m_tabs.at(i).filePath) == targetKey) {
                    m_toolbar->showToast(tr("Ya hay otra pestaña abierta con ese nombre"));
                    updateWindowTitle();
                    return;
                }
            }
            const bool caseOnlyRename = !oldPath.isEmpty()
                && oldPath.compare(target, Qt::CaseInsensitive) == 0 && oldPath != target;
            if (!caseOnlyRename && QFile::exists(target)) {
                m_toolbar->showToast(tr("Ya existe un cuaderno con ese nombre"));
                updateWindowTitle();
                return;
            }
            if (oldPath.isEmpty()) {
                if (!QDir().mkpath(directory) || !m_canvas->saveToFile(target, true))
                    continue;
                if (!m_tabs.isEmpty()) {
                    const int idx = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
                    m_tabs[idx].ephemeralIfEmpty = false;
                    m_tabs[idx].pendingTitle.clear();
                }
            } else {
                if (!m_canvas->saveToFile(oldPath))
                    break;
                m_canvas->flushAutosave();
                bool renamed = QFile::rename(oldPath, target);
#ifdef Q_OS_WIN
                if (!renamed && caseOnlyRename) {
                    const QString tmp = QDir(directory).filePath(QStringLiteral(".rename_%1.tmp").arg(freshId()));
                    if (QFile::rename(oldPath, tmp)) {
                        renamed = QFile::rename(tmp, target);
                        if (!renamed)
                            QFile::rename(tmp, oldPath);
                    }
                }
#endif
                if (!renamed)
                    break;
                moveCoverThumbnail(oldPath, target);
                LibraryStore::migrateCoverSettings(oldPath, target);
                LibraryStore::migrateMetadataForDocument(oldPath, target);
                LibraryStore::invalidateCache(oldPath);
                LibraryStore::invalidateCache(target);
                m_canvas->setCurrentFilePath(target);
                m_canvas->saveAutosave();
            }
            m_lastTabBarSig.clear();
            syncTabBarUi();
            updateWindowTitle();
            m_toolbar->showToast(tr("Cuaderno %1").arg(clean));
            return;
        }
        m_toolbar->showToast(oldPath.isEmpty() ? tr("No se pudo guardar el cuaderno")
                                               : tr("No se pudo renombrar el cuaderno"));
        updateWindowTitle();
    });
}

void MainWindow::setupUpdateCallbacks() {
    m_updater = new UpdateManager(this);
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID)
    constexpr bool kCanInstallInApp = true;
#else
    constexpr bool kCanInstallInApp = false;
#endif

    connect(m_updater, &UpdateManager::updateAvailable, this,
            [this](const UpdateInfo& info, bool manual) {
                m_availableUpdate = info;
                m_pendingInstallerPath.clear();
                const bool canDirect =
                    kCanInstallInApp && !info.installerUrl.isEmpty() && !info.installerSha256.isEmpty();
                const bool onHome = (m_stack && m_stack->currentWidget() == m_homeScreen);
                if (m_toolbar)
                    m_toolbar->setUpdateAvailable(info.version);
                if (m_homeScreen)
                    m_homeScreen->showUpdateBanner(info.version, canDirect);
                if (manual && onHome && m_homeScreen) {
                    m_homeScreen->showInfoToast(
                        tr("Nueva versión Finily v%1 disponible").arg(info.version),
                        QStringLiteral("info"));
                } else if (manual && !onHome && m_toolbar) {
                    m_toolbar->showToast(
                        tr("Nueva versión Finily v%1 disponible").arg(info.version));
                }
            });

    connect(m_updater, &UpdateManager::upToDate, this, [this](bool manual) {
        if (!manual)
            return;
        const QString msg = tr("Finily v%1 está actualizado ✓").arg(QApplication::applicationVersion());
        const bool onHome = (m_stack && m_stack->currentWidget() == m_homeScreen);
        if (onHome && m_homeScreen)
            m_homeScreen->showInfoToast(msg, QStringLiteral("check"));
        else if (m_toolbar)
            m_toolbar->showToast(msg);
    });

    connect(m_updater, &UpdateManager::checkFailed, this, [this](const QString& error, bool manual) {
        if (!manual)
            return;
        const bool onHome = (m_stack && m_stack->currentWidget() == m_homeScreen);
        if (onHome && m_homeScreen)
            m_homeScreen->showErrorToast(tr("No se pudo comprobar actualizaciones"));
        else if (m_toolbar)
            m_toolbar->showToast(tr("No se pudo comprobar actualizaciones: %1").arg(error));
    });

    if (m_homeScreen) {
        connect(m_homeScreen, &HomeScreen::updateInstallRequested, this,
                &MainWindow::startUpdateInstall);
        connect(m_homeScreen, &HomeScreen::updateCancelRequested, this, [this] {
            if (m_updater)
                m_updater->cancelDownload();
        });
        connect(m_homeScreen, &HomeScreen::updateReleaseNotesRequested, this, [this] {
            if (!m_availableUpdate.releaseUrl.isEmpty())
                QDesktopServices::openUrl(QUrl(m_availableUpdate.releaseUrl));
        });
        connect(m_homeScreen, &HomeScreen::updateDismissed, this, [this] {
            if (m_updater && m_availableUpdate.valid)
                m_updater->skipVersion(m_availableUpdate.version);
            if (m_homeScreen)
                m_homeScreen->hideUpdateBanner();
        });
        connect(m_homeScreen, &HomeScreen::updateRestartRequested, this, [this] {
            if (!m_pendingInstallerPath.isEmpty()) {
                if (!readyToExit())
                    return;
                if (launchInstaller(m_pendingInstallerPath))
                    return;
                if (m_homeScreen) {
                    m_homeScreen->showUpdateError(
                        tr("No se pudo iniciar el instalador descargado"));
                }
                return;
            }
            startUpdateInstall();
        });
    }

    connect(m_updater, &UpdateManager::downloadProgress, this, [this](qint64 received, qint64 total) {
        const int percent = total > 0 ? int((received * 100) / total) : 0;
        if (m_homeScreen)
            m_homeScreen->setUpdateDownloadProgress(percent);
    });

    connect(m_updater, &UpdateManager::downloadCancelled, this, [this] {
        m_pendingInstallerPath.clear();
        if (m_homeScreen)
            m_homeScreen->resetUpdateBannerState();
    });

    connect(m_updater, &UpdateManager::downloadFailed, this, [this](const QString& error) {
        m_pendingInstallerPath.clear();
        const bool onHome = (m_stack && m_stack->currentWidget() == m_homeScreen);
        if (onHome && m_homeScreen) {
            m_homeScreen->showUpdateError(error);
        } else {
            if (m_homeScreen)
                m_homeScreen->resetUpdateBannerState();
            if (m_toolbar)
                m_toolbar->showToast(tr("Error al descargar actualización: %1").arg(error));
        }
    });

    connect(m_updater, &UpdateManager::installerReady, this,
            [this](const QString& installerPath, const UpdateInfo& info) {
                Q_UNUSED(info);
                const bool onHome = (m_stack && m_stack->currentWidget() == m_homeScreen);
                if (onHome && m_homeScreen) {
                    m_pendingInstallerPath = installerPath;
                    m_homeScreen->showUpdateReadyToInstall(info.version);
                    return;
                }
                if (m_homeScreen)
                    m_homeScreen->resetUpdateBannerState();
                if (!readyToExit())
                    return;
                if (!launchInstaller(installerPath) && m_toolbar) {
                    m_toolbar->showToast(tr("Instalador guardado en: %1").arg(installerPath));
                }
            });

    QTimer::singleShot(3000, this, [this] {
        if (m_updater)
            m_updater->checkForUpdates(false);
    });
    // En una tableta la app sigue viva días enteros: también se mira al volver a ella.
    connect(qApp, &QGuiApplication::applicationStateChanged, m_updater, [this](Qt::ApplicationState state) {
        if (tabletUi() && state == Qt::ApplicationActive && !m_availableUpdate.valid)
            m_updater->checkForUpdates(false);
    });
}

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
bool MainWindow::readyToExit() {
    if (m_closeWithoutSaving)
        return true;
    const QStringList failed = saveAllDirtyTabsBeforeExit();
    if (failed.isEmpty())
        return true;
    confirmDialog()->ask(tr("No se pudo guardar «%1»").arg(failed.first()),
                       failed.size() > 1
                           ? tr("Y otros %1 más. Si cierras ahora perderás los últimos cambios.").arg(failed.size() - 1)
                           : tr("Si cierras ahora perderás los últimos cambios. Revisa que haya espacio en el disco."),
                       tr("Cerrar igual"), [this] {
                           m_closeWithoutSaving = true;
                           close();
                       });
    return false;
}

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

void MainWindow::createFromEditor(DocumentKind kind) {
    // Hijas de la ventana, no del editor: así sus atajos (P, Supr, Ctrl+Z…) no llegan a la clase de debajo.
    const auto prepare = [this](auto* sheet) {
        connect(sheet, &GlassSheet::closed, this, [this] {
            if (m_stack->currentWidget() == m_container)
                m_canvas->setFocus();
        });
        using Sheet = std::remove_pointer_t<decltype(sheet)>;
        connect(sheet, &Sheet::tagCreateRequested, this, [sheet](const QString& name) {
            if (!LibraryStore::createTag(name).id.isEmpty())
                sheet->setTags(LibraryStore::listTags());
        });
    };
    const auto open = [](auto* sheet) {
        const bool dark = savedThemeMode() == ThemeDark;
        sheet->setFolders(LibraryStore::listAllFoldersTree());
        sheet->setTags(LibraryStore::listTags());
        sheet->openCreate({}, homePaletteFor(dark), dark);
        sheet->setFocus();
    };
    if (kind == DocumentKind::Board) {
        if (!m_boardSheet) {
            m_boardSheet = new NewBoardSheet(this);
            prepare(m_boardSheet);
            connect(m_boardSheet, &NewBoardSheet::boardSubmitted, this, &MainWindow::launchNewDocument);
        }
        open(m_boardSheet);
        return;
    }
    if (!m_notebookSheet) {
        m_notebookSheet = new NewNotebookSheet(this);
        prepare(m_notebookSheet);
        connect(m_notebookSheet, &NewNotebookSheet::notebookSubmitted, this, &MainWindow::launchNewDocument);
    }
    open(m_notebookSheet);
}

void MainWindow::openHomeSettings() {
    if (!m_homeSettings) {
        m_homeSettings = new EditorSettingsModal(m_homeScreen);
        m_homeSettings->hide();
        m_homeSettings->syncFromCanvas(m_canvas);
        m_toolbar->linkSettings(m_homeSettings);
        connect(m_homeSettings, &EditorSettingsModal::themeModeChanged, this, [this](int mode) {
            m_homeScreen->setDarkMode(mode == ThemeDark);
            m_homeSettings->applyEditorTheme(mode == ThemeDark);
        });
        connect(m_homeSettings, &EditorSettingsModal::message, m_homeScreen,
                [this](const QString& text) { m_homeScreen->showInfoToast(text); });
        m_homeScreen->installEventFilter(this);
    }
    m_homeSettings->setGeometry(m_homeScreen->rect());
    m_homeSettings->applyEditorTheme(savedThemeMode() == ThemeDark);
    m_homeSettings->openSection(QStringLiteral("rapida"));
}

void MainWindow::launchNewDocument(const NewDocumentSpec& spec) {
    if (!m_canvas)
        return;
    if (spec.kind == DocumentKind::Board || spec.kind == DocumentKind::Notebook)
        LibraryStore::saveLastUsedSpec(spec);

    if (spec.ephemeralIfEmpty) {
        auto loader = [this, &spec] {
            m_canvas->startEphemeralDocument(spec.theme, spec.tpl, spec.format,
                                             spec.templateScale, spec.cover,
                                             spec.customBackground);
            return true;
        };
        if (openInReusableOrNewTab(loader)) {
            if (!m_tabs.isEmpty()) {
                m_activeTab = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
                m_tabs[m_activeTab].ephemeralIfEmpty = true;
                m_tabs[m_activeTab].pendingTitle = spec.title;
            }
            m_lastTabBarSig.clear();
            showEditorPage();
            if (spec.format != PageFormat::Infinite)
                m_canvas->resetViewport();
            if (m_toolbar)
                m_toolbar->refreshFromCanvas();
            syncTabBarUi();
            updateWindowTitle();
            m_canvas->setFocus();
        }
        return;
    }

    const QString base = LibraryStore::sanitizeBaseName(spec.title);
    const QString safeName = base.isEmpty() ? tr("Sin título") : base;
    QStringList targetDirs;
    if (!spec.folderRelativePath.isEmpty()) {
        const QString resolved = LibraryStore::resolveDirectory(spec.folderRelativePath);
        if (!resolved.isEmpty())
            targetDirs.append(resolved);
    }
    targetDirs.append(LibraryStore::libraryDirectories());

    for (const QString& directory : targetDirs) {
        if (!QDir().mkpath(directory))
            continue;
        const QString path = LibraryStore::uniqueNotebookPath(directory, safeName);
        auto loader = [this, &path, &spec] {
            return m_canvas->createNotebook(path, spec.theme, spec.tpl, spec.format,
                                            spec.templateScale, spec.cover,
                                            spec.customBackground);
        };
        if (openInReusableOrNewTab(loader)) {
            for (const QString& tagId : spec.tagIds)
                LibraryStore::setDocumentTag(path, tagId, true);
            showEditorPage();
            m_canvas->resetViewport();
            if (m_toolbar)
                m_toolbar->refreshFromCanvas();
            m_canvas->setFocus();
            return;
        }
    }
    const QString err = tr("No se pudo guardar el documento nuevo. Revisa el nombre, "
                           "el espacio libre y los permisos de la carpeta.");
    if (m_stack && m_stack->currentWidget() == m_homeScreen && m_homeScreen)
        m_homeScreen->showErrorToast(err);
    else if (m_toolbar)
        m_toolbar->showToast(err);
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

bool MainWindow::launchInstaller(const QString& path) {
#ifdef Q_OS_ANDROID // el sistema pide permiso y cierra la app por su cuenta al instalar
    return android::installPackage(path);
#else
    if (!QProcess::startDetached(path, {}))
        return false;
    QApplication::quit();
    return true;
#endif
}

void MainWindow::startUpdateInstall() {
    if (!m_availableUpdate.valid)
        return;
#if defined(Q_OS_WIN) || defined(Q_OS_ANDROID)
    if (m_updater && !m_availableUpdate.installerUrl.isEmpty()
        && !m_availableUpdate.installerSha256.isEmpty()) {
        if (m_updater->isDownloading())
            return;
        const bool onHome = (m_stack && m_stack->currentWidget() == m_homeScreen);
        if (onHome && m_homeScreen) {
            m_homeScreen->setUpdateDownloadProgress(0);
        } else if (m_toolbar) {
            m_toolbar->showToast(tr("Descargando Finily v%1…").arg(m_availableUpdate.version));
        }
        m_updater->downloadUpdate(m_availableUpdate);
        return;
    }
#endif
    QDesktopServices::openUrl(QUrl(m_availableUpdate.releaseUrl));
}

MainWindow::~MainWindow() = default;

void MainWindow::applyStartupPreference() {
#ifdef FINILY_DEV_SNAPSHOTS
    const QString edScene = qEnvironmentVariable("FINILY_SNAPSHOT_EDITOR");
    if (!edScene.isEmpty()) {
        const ThemeId th = qEnvironmentVariableIntValue("FINILY_SNAPSHOT_DARK") == 1
            ? ThemeId::DarkBoard
            : ThemeId::PaperLight;
        const bool isPageDoc = (edScene == QLatin1String("paper")
                                || edScene == QLatin1String("pages")
                                || edScene == QLatin1String("elements"));
        NewDocumentSpec spec;
        spec.kind = isPageDoc ? DocumentKind::Notebook : DocumentKind::Board;
        spec.title = QStringLiteral("Clase de Física");
        spec.theme = th;
        spec.tpl = BackgroundTemplate::Grid;
        spec.format = isPageDoc ? PageFormat::A4 : PageFormat::Infinite;
        spec.ephemeralIfEmpty = true;
        launchNewDocument(spec);
        if (edScene == QLatin1String("top") || edScene == QLatin1String("left")
            || edScene == QLatin1String("float")) {
            NotebookSession tab2;
            tab2.id = freshId();
            tab2.pages = {PageData{}};
            tab2.themeId = th;
            tab2.tpl = BackgroundTemplate::Blank;
            tab2.pageFormat = PageFormat::A4;
            tab2.ephemeralIfEmpty = true;
            tab2.pendingTitle = QStringLiteral("Guía de Problemas");
            m_tabs.append(std::move(tab2));
            m_lastTabBarSig.clear();
            syncTabBarUi();
        } else if (edScene == QLatin1String("capsule") && m_canvas) {
            m_canvas->createTableShape(3, 3);
            m_canvas->setTool(ToolType::Select);
        }
        showEditorPage();
        QTimer::singleShot(150, this, [this, edScene] {
            if (m_toolbar) {
                m_toolbar->refreshFromCanvas();
                m_toolbar->applySnapshotScene(edScene);
            }
        });
        return;
    }
    if (!qEnvironmentVariableIsEmpty("FINILY_SNAPSHOT")
        || !qEnvironmentVariableIsEmpty("FINILY_SNAPSHOT_SHEET")
        || !qEnvironmentVariableIsEmpty("FINILY_SNAPSHOT_FOLDER")) {
        return;
    }
#endif
    const QStringList args = QApplication::arguments();
    if (args.size() > 1 && documentPathExists(args.value(1)))
        return;

    const int behavior = std::clamp(readAppSetting(QStringLiteral("home/startupBehavior"), 0).toInt(), 0, 2);
    if (behavior == 1) {
        const QVector<NotebookMeta> docs = LibraryStore::listAllNotebooksRecursive();
        if (!docs.isEmpty()) {
            const auto newest = std::max_element(docs.cbegin(), docs.cend(),
                                                 [](const NotebookMeta& a, const NotebookMeta& b) {
                                                     return a.modified < b.modified;
                                                 });
            openNotebookInTab(newest->path, false);
        }
    } else if (behavior == 2) {
        launchNewDocument(LibraryStore::quickNoteSpec());
    }
}

void MainWindow::openInitialFile(const QString& path) {
    if (!m_canvas)
        return;
    const QFileInfo info(path);
    if (!documentPathExists(path))
        return; // sin archivo válido: arranca limpio en la pantalla de inicio
    const QString suffix = info.suffix().toLower();
    if (suffix == QLatin1String("pdf")) {
        if (!m_canvas->importPdfFile(info.absoluteFilePath(), true)) {
            if (m_homeScreen)
                m_homeScreen->showErrorToast(tr("No se pudo importar el PDF."));
            return;
        }
        syncActiveTabFromCanvas();
        updateWindowTitle();
        showEditorPage();
        m_canvas->resetViewport();
        m_canvas->setFocus();
    } else if (suffix == QLatin1String("finily")) {
        if (!openNotebookInTab(info.absoluteFilePath())) {
            if (m_homeScreen)
                m_homeScreen->showErrorToast(tr("No se pudo abrir el cuaderno."));
            return;
        }
    }
}

ConfirmDialog* MainWindow::confirmDialog() {
    if (!m_confirm)
        m_confirm = new ConfirmDialog(this);
    m_confirm->applyTheme(m_homeScreen && m_homeScreen->isDark());
    return m_confirm;
}

void MainWindow::importNotebook(const QString& source) {
    if (source.isEmpty())
        return;
    const auto fail = [this](const QString& text) {
        if (m_stack->currentWidget() == m_homeScreen)
            m_homeScreen->showErrorToast(text);
        else
            m_toolbar->showToast(text);
    };
    // Algunas apps (WhatsApp, Android SAF) entregan URIs content:// con %2F/%3A o sin extensión.
    auto extractBase = [](const QString& src) {
        QString raw = src;
        if (raw.startsWith(QLatin1String("content:"), Qt::CaseInsensitive)) {
            const QString decoded = QUrl::fromPercentEncoding(raw.toUtf8());
            raw = decoded.section(QLatin1Char('/'), -1);
            if (raw.contains(QLatin1Char(':')))
                raw = raw.section(QLatin1Char(':'), -1);
            static const QRegularExpression digitsOnly(QStringLiteral("^\\d+$"));
            if (digitsOnly.match(raw).hasMatch())
                return QString();
        } else {
            raw = QFileInfo(src).fileName();
        }
        return raw;
    };
    auto copyStream = [](const QString& from, const QString& to) {
        QFile in(from), out(to);
        if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly))
            return false;
        while (!in.atEnd()) {
            const QByteArray chunk = in.read(1 << 20);
            if (chunk.isEmpty())
                break;
            if (out.write(chunk) != chunk.size())
                return false;
        }
        return in.error() == QFile::NoError && out.flush();
    };
    const QLatin1String ext(".finily");
    QString base = extractBase(source);
    const qsizetype cut = base.lastIndexOf(ext, -1, Qt::CaseInsensitive);
    const bool hadExt = cut >= 0;
    if (hadExt) {
        base.truncate(cut);
    } else {
        static const QRegularExpression other(QStringLiteral("\\.(json|bin|txt)$"), QRegularExpression::CaseInsensitiveOption);
        base.remove(other);
    }
    base = LibraryStore::sanitizeBaseName(base);
    if (base.isEmpty())
        base = tr("Cuaderno importado");
    const QDir library(LibraryStore::resolveDirectory({}));
    QDir().mkpath(library.path());
    const QString arrived = library.filePath(QStringLiteral(".importando.part"));
    const auto cleanup = qScopeGuard([&] { QFile::remove(arrived); });
    QFile::remove(arrived);
    if (!copyStream(source, arrived)) {
        fail(tr("No se pudo leer el cuaderno"));
        return;
    }
    if (!hadExt) {
        const QJsonObject inside = loadDocumentFromFile(arrived, nullptr);
        if (!inside.contains(QLatin1String("pages")) && !inside.contains(QLatin1String("strokes"))) {
            fail(tr("Ese archivo no es un cuaderno de Finily"));
            return;
        }
    }
    QString error;
    if (!NotebookDocument().loadFromFile(arrived, nullptr, false, &error)) {
        fail(error.isEmpty() ? tr("No se pudo leer el cuaderno") : error);
        return;
    }
    saveAllDirtyTabsBeforeExit(); // se compara, y se guarda en la papelera, lo último que se escribió

    QString mine;
    for (QDirIterator it(library.path(), {QStringLiteral("*.finily")}, QDir::Files, QDirIterator::Subdirectories);
         it.hasNext() && mine.isEmpty();) {
        const QFileInfo info(it.next());
        if (info.completeBaseName().compare(base, Qt::CaseInsensitive) == 0)
            mine = info.absoluteFilePath();
    }
    const auto freePath = [](const QDir& dir, const QString& name) {
        QString path = dir.filePath(name + QStringLiteral(".finily"));
        for (int n = 2; QFileInfo::exists(path); ++n)
            path = dir.filePath(QStringLiteral("%1 (%2).finily").arg(name).arg(n));
        return path;
    };
    const auto content = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    QString target = mine;
    if (mine.isEmpty() || content(mine) != content(arrived)) {
        auto answer = ConfirmDialog::Confirmed;
        if (!mine.isEmpty())
            answer = confirmDialog()->exec(tr("Ya tienes «%1»").arg(base),
                                           tr("Si lo reemplazas, el de aquí va a la papelera."), tr("Guardar los dos"),
                                           false, tr("Reemplazar"));
        if (answer == ConfirmDialog::Cancelled)
            return;
        QString old;
        if (answer == ConfirmDialog::Alternative) {
            // Mismo sitio y nombre: conserva carpeta, etiquetas y favorito.
            closeOpenTabsMatching([&](const QString& path) { return normalizedFilePath(path) == normalizedFilePath(mine); });
            m_canvas->waitForAutosave();
            old = freePath(QFileInfo(mine).absoluteDir(), tr("%1 (antes de importar)").arg(base));
            if (!QFile::rename(mine, old)) {
                fail(tr("No se pudo reemplazar el cuaderno"));
                return;
            }
        } else {
            target = freePath(library, base);
        }
        if (!QFile::rename(arrived, target)) {
            if (!old.isEmpty())
                QFile::rename(old, mine);
            fail(tr("No se pudo guardar el cuaderno"));
            return;
        }
        if (!old.isEmpty())
            LibraryStore::moveToTrash(old);
    }
    m_homeScreen->refreshLibrary();
    if (!openNotebookInTab(target))
        fail(tr("No se pudo abrir el cuaderno."));
}

void MainWindow::showEditorPage() {
    LibraryStore::trimPreviewCache();
    if (m_stack)
        m_stack->setCurrentWidget(m_container);
    layoutChildren();
    if (m_toolbar) {
        m_toolbar->raise();
        m_toolbar->refreshFromCanvas();
        m_toolbar->setAudienceAway(false);
        if (std::exchange(m_audiencePending, false))
            m_toolbar->setAudienceVisible(true);
    }
    updateWindowTitle();
}

void MainWindow::setClassMode(bool on) {
    m_classMode = on;
    m_audiencePending = false;
    if (!m_toolbar || !m_stack)
        return;
    if (on && m_stack->currentWidget() != m_container)
        m_audiencePending = true;
    else
        m_toolbar->setAudienceVisible(on);
}

bool MainWindow::saveAndShowHome() {
    if (!m_canvas)
        return false;
    materializeEphemeralTabIfNeeded();
    bool needsLibraryRefresh = true;
    if (isActiveTabEmptyEphemeral()) {
        discardActiveEphemeralTab();
    } else if (!m_canvas->currentFilePath().isEmpty()) {
        if (m_canvas->hasUnsavedChanges()) {
            if (!m_canvas->saveToFile(m_canvas->currentFilePath()))
                return false;
        } else {
            needsLibraryRefresh = false;
        }
    } else {
        m_canvas->saveAutosave();  // programa el autoguardado
        m_canvas->flushAutosave(); // y lo escribe ya antes de salir
    }
    if (needsLibraryRefresh && m_homeScreen)
        m_homeScreen->refreshLibrary();
    showHomePage();
    return true;
}

#ifdef Q_OS_ANDROID
void MainWindow::showWelcome() {
    m_welcome = new WelcomeScreen(savedThemeMode() == ThemeDark, this);
    connect(m_welcome, &WelcomeScreen::themeChosen, this, [this](bool dark) {
        saveThemeMode(dark ? ThemeDark : ThemeLight);
        m_homeScreen->setDarkMode(dark);
    });
    connect(m_welcome, &WelcomeScreen::finished, this, [this] {
        playExit(m_welcome);
        m_welcome->hide();
        m_welcome->deleteLater();
    });
    m_welcome->show();
    m_welcome->raise();
}
#else
void MainWindow::showWelcome() {
    if (qobject_cast<welcome::WelcomeWidget*>(m_stack->currentWidget()))
        return;
    const Qt::WindowStates previous = windowState();
    auto* tour = new welcome::WelcomeWidget(m_stack);
    connect(tour, &welcome::WelcomeWidget::finished, this, [this, tour, previous] {
        showHomePage();
        m_stack->removeWidget(tour);
        tour->deleteLater();
        setWindowState(previous);
    });
    m_stack->addWidget(tour);
    m_stack->setCurrentWidget(tour);
    showFullScreen();
    tour->start();
}
#endif

void MainWindow::showHomePage() {
    if (m_canvas)
        flushLeftTabs();
    if (m_canvas)
        m_canvas->waitForAutosave(); // en la biblioteca se renombra y mueve: nada debe quedar escribiéndose
    if (m_toolbar) {
        m_toolbar->closeTransientPopovers();
        m_toolbar->setPlaying(false);
        if (m_classMode)
            m_toolbar->setAudienceAway(true);
        else
            m_toolbar->setAudienceVisible(false);
    }
    if (m_stack) {
        m_homeScreen->setDarkMode(savedThemeMode() == ThemeDark); // pudo cambiar en los Ajustes del editor
        m_homeScreen->refreshLibrary(); // el autoguardado cambia miniaturas y fechas mientras se escribe
        m_stack->setCurrentWidget(m_homeScreen);
    }
    setWindowTitle(tr("Finily — Biblioteca"));
}

void MainWindow::onWacomPadButton(int buttonNumber) {
    // Solo actúa en la página del editor (la biblioteca ignora el pad).
    if (!m_stack || m_stack->currentWidget() != m_container)
        return;
    // Solo actuar cuando la ventana de Finily está enfocada y no hay ningún modal abierto
    if ((!isActiveWindow() && !(m_canvas && m_canvas->hasFocus()))
        || !m_canvas || !m_toolbar || m_toolbar->hasModalOpen())
        return;
    if (buttonNumber >= 0 && buttonNumber < int(m_padActions.size()))
        executeTabletAction(m_padActions[buttonNumber]);
}

void MainWindow::reloadPadActions() {
    constexpr TabletAction defaults[4] = {
        TabletAction::Undo,
        TabletAction::Redo,
        TabletAction::Lasso,
        TabletAction::LastWriteTool,
    };
    for (int i = 0; i < 4; ++i) {
        m_padActions[i] = tabletActionFrom(readAppSetting(QStringLiteral("tablet/padButton%1").arg(i)), defaults[i]);
    }
}

void MainWindow::executeTabletAction(TabletAction action, const QPointF& screenPos) {
    if (!m_canvas || !m_toolbar)
        return;
    switch (action) {
    case TabletAction::None:
        return;
    case TabletAction::Undo:
        m_canvas->undo();
        m_toolbar->refreshFromCanvas();
        return;
    case TabletAction::Redo:
        m_canvas->redo();
        m_toolbar->refreshFromCanvas();
        return;
    case TabletAction::Pen:
        m_toolbar->selectTool(ToolType::Pen);
        return;
    case TabletAction::Highlighter:
        m_toolbar->selectTool(ToolType::Highlighter);
        return;
    case TabletAction::Eraser:
    case TabletAction::HoldEraser:
        m_toolbar->selectTool(ToolType::Eraser);
        return;
    case TabletAction::LastWriteTool:
        m_toolbar->selectTool(m_canvas->lastWriteTool() == ToolType::Ballpoint
                                  ? ToolType::Ballpoint
                                  : ToolType::Pen);
        return;
    case TabletAction::RightClickMenu:
        m_canvas->openContextMenu(screenPos.isNull() ? m_canvas->lastHoverScreenPos() : screenPos);
        return;
    case TabletAction::Lasso:
        m_toolbar->selectTool(ToolType::Lasso);
        return;
    case TabletAction::Select:
        m_toolbar->selectTool(ToolType::Select);
        return;
    case TabletAction::Shapes:
        m_toolbar->selectTool(ToolType::Shape);
        return;
    case TabletAction::Polyline:
        m_toolbar->selectTool(ToolType::Polyline);
        return;
    case TabletAction::Hand:
        m_toolbar->selectTool(ToolType::Hand);
        return;
    case TabletAction::Laser:
        m_toolbar->selectTool(ToolType::Laser);
        return;
    case TabletAction::NextPage:
        m_canvas->nextPage();
        m_toolbar->refreshFromCanvas();
        return;
    case TabletAction::PrevPage:
        m_canvas->prevPage();
        m_toolbar->refreshFromCanvas();
        return;
    }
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

void MainWindow::layoutChildren() {
    if (!m_container)
        return;
    const QRect area = m_container->rect();
    if (m_splitActive && m_toolbar) {
        layoutSplit(area);
    } else {
        if (m_canvas)
            m_canvas->setGeometry(area);
        if (m_toolbar) {
            m_toolbar->setGeometry(area);
            m_toolbar->setSplitBounds(0, 0);
        }
    }
}

void MainWindow::updateWindowTitle() {
    const QString path = m_canvas ? m_canvas->currentFilePath() : QString();
    QString pending;
    if (path.isEmpty() && !m_tabs.isEmpty()) {
        const int idx = std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1);
        pending = m_tabs.at(idx).pendingTitle;
    }
    const QString name = !path.isEmpty() ? QFileInfo(path).fileName()
        : (!pending.isEmpty() ? pending : tr("Sin título"));
    const QString shortName = !path.isEmpty() ? QFileInfo(path).completeBaseName() : name;
    const bool unsaved = m_canvas && m_canvas->hasUnsavedChanges();
    // "•" marca cambios que aún no están en ningún .finily (Ctrl+S).
    const QString fullTitle = tr("%1%2 — Finily").arg(unsaved ? QStringLiteral("• ") : QString(), name);
    if (fullTitle != m_lastWindowTitle) {
        m_lastWindowTitle = fullTitle;
        setWindowTitle(fullTitle);
    }
    if (m_toolbar)
        m_toolbar->setDocumentTitle(shortName, unsaved);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    // Cerrar es seguro: guardamos cualquier pestaña con archivo .finily modificado y el autoguardado activo.
    if (!readyToExit()) {
        event->ignore();
        return;
    }
    if (m_toolbar)
        m_toolbar->setAudienceVisible(false);
    QMainWindow::closeEvent(event);
    event->accept();
}

void MainWindow::applyImeBottomInset(int logicalPx) {
    m_imeLogicalInset = std::max(0, logicalPx);
    QWidget* fw = QApplication::focusWidget();
    if (m_imeShiftedPopover && (m_imeLogicalInset == 0 || !fw || !m_imeShiftedPopover->isAncestorOf(fw))) {
        m_imeShiftedPopover->move(m_imePopoverOrigPos);
        m_imeShiftedPopover.clear();
    }
    for (GlassSheet* sheet : findChildren<GlassSheet*>()) {
        if (sheet)
            sheet->setImeBottomInset(sheet->isVisible() ? m_imeLogicalInset : 0);
    }
    for (EditorSheet* sheet : findChildren<EditorSheet*>()) {
        if (sheet)
            sheet->setImeBottomInset(sheet->isVisible() ? m_imeLogicalInset : 0);
    }
    if (m_toolbar)
        m_toolbar->setImeBottomInset(m_imeLogicalInset);
    if (m_canvas && m_canvas->isInlineTextEditing())
        m_canvas->keepTextEditorInView();

    if (m_imeLogicalInset <= 0 || !fw || (m_canvas && m_canvas->isAncestorOf(fw)))
        return;
    if (!qobject_cast<QLineEdit*>(fw) && !qobject_cast<QPlainTextEdit*>(fw))
        return;

    const int safeBottom = height() - m_imeLogicalInset - 16;
    for (QWidget* w = fw->parentWidget(); w && w != this; w = w->parentWidget()) {
        if (auto* sa = qobject_cast<QScrollArea*>(w)) {
            sa->ensureWidgetVisible(fw, 12, 24);
            const int bottomAfter = fw->mapTo(this, QPoint(0, fw->height())).y();
            if (bottomAfter > safeBottom && sa->verticalScrollBar())
                sa->verticalScrollBar()->setValue(sa->verticalScrollBar()->value() + (bottomAfter - safeBottom));
            break;
        }
    }

    const int fwBottom = fw->mapTo(this, QPoint(0, fw->height())).y();
    if (fwBottom <= safeBottom)
        return;
    for (QWidget* w = fw->parentWidget(); w && w != this; w = w->parentWidget()) {
        QWidget* p = w->parentWidget();
        if (p != this && p != m_homeScreen)
            continue;
        if (qobject_cast<GlassSheet*>(w) || qobject_cast<EditorSheet*>(w)
            || w == m_stack || w == m_container || w == m_toolbar || w == m_homeScreen)
            break;
        if (m_imeShiftedPopover != w) {
            if (m_imeShiftedPopover)
                m_imeShiftedPopover->move(m_imePopoverOrigPos);
            m_imeShiftedPopover = w;
            m_imePopoverOrigPos = w->pos();
        }
        w->move(w->x(), std::max(12, w->y() - (fwBottom - safeBottom)));
        break;
    }
}

#ifdef Q_OS_ANDROID
void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (m_touchInput)
        return;
    m_touchInput = new TouchInput(this);
    m_touchInput->onSheetTouched = [this] { m_toolbar->closeTransientPopovers(); };
    m_touchInput->onFingersTap = [this](int fingers) {
        executeTabletAction(fingers == 2 ? TabletAction::Undo : TabletAction::Redo);
    };
    windowHandle()->installEventFilter(this); // el gesto Atrás
    android::setFileArrivedCallback([this](const QString& uri) { importNotebook(uri); });
    android::installPen(windowHandle());
    android::setImeInsetCallback([this](int bottomPx) {
        const int logical = bottomPx > 0
            ? int(std::ceil(bottomPx / std::max(1.0, devicePixelRatioF())))
            : 0;
        applyImeBottomInset(logical);
    });
    // Qt solo saca el teclado al tocar un campo que ya tenía el foco; aquí muchos se abren con el mismo toque.
    connect(qApp, &QGuiApplication::focusObjectChanged, this, [this](QObject* focus) {
        if (focus && QInputMethod::queryFocusObject(Qt::ImEnabled, {}).toBool())
            QTimer::singleShot(0, focus, [] { QGuiApplication::inputMethod()->show(); });
        QTimer::singleShot(0, this, [this] {
            const int px = m_imeLogicalInset > 0
                ? m_imeLogicalInset
                : int(std::ceil(android::imeBottomInsetPx() / std::max(1.0, devicePixelRatioF())));
            if (px > 0)
                applyImeBottomInset(px);
        });
    });
    if (QInputMethod* im = QGuiApplication::inputMethod()) {
        connect(im, &QInputMethod::visibleChanged, this, [this, im] {
            if (!im->isVisible() && android::imeBottomInsetPx() == 0) {
                applyImeBottomInset(0);
            } else if (im->isVisible()) {
                const int px = m_imeLogicalInset > 0
                    ? m_imeLogicalInset
                    : int(std::ceil(android::imeBottomInsetPx() / std::max(1.0, devicePixelRatioF())));
                if (px > 0)
                    applyImeBottomInset(px);
            }
        });
    }
    // Android puede cerrar la app en cualquier momento cuando no se ve, y sin avisar: se guarda al salir de ella.
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationSuspended || state == Qt::ApplicationHidden)
            saveAllDirtyTabsBeforeExit();
        else if (state == Qt::ApplicationInactive)
            m_canvas->flushAutosave();
    });
}

// Atrás cierra lo que esté abierto; si no hay nada, vuelve a la biblioteca, y desde ahí deja la app.
void MainWindow::goBack() {
    if (m_welcome && m_welcome->isVisible()) {
        if (!m_welcome->goBack())
            android::moveToBack();
        return;
    }
    if (m_stack->currentWidget() == m_container) {
        if (!m_canvas->commitTextEditor() && !m_toolbar->handleEscape())
            saveAndShowHome();
        return;
    }
    QWidget* const focus = QApplication::focusWidget();
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(focus && m_homeScreen->isAncestorOf(focus) ? focus : m_homeScreen, &escape);
    if (!escape.isAccepted()) // nadie la usó
        android::moveToBack();
}
#endif

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
#ifdef Q_OS_ANDROID
    if (watched == windowHandle() && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease)
        && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Back) {
        event->accept();
        if (event->type() == QEvent::KeyRelease)
            goBack();
        return true;
    }
#endif
    if (watched == m_container && (event->type() == QEvent::Resize || event->type() == QEvent::Show)) {
        layoutChildren();
        for (GlassSheet* sheet : {static_cast<GlassSheet*>(m_boardSheet), static_cast<GlassSheet*>(m_notebookSheet)})
            if (sheet)
                sheet->repositionOnResize();
    }
    if (watched == m_homeScreen && m_homeSettings && event->type() == QEvent::Resize)
        m_homeSettings->setGeometry(m_homeScreen->rect());
    if (watched == m_canvas && m_splitSync && m_splitActive && !m_splitMirrorQueued
        && (event->type() == QEvent::Wheel || event->type() == QEvent::MouseMove || event->type() == QEvent::TabletMove)) {
        m_splitMirrorQueued = true;
        QMetaObject::invokeMethod(this, [this] {
            m_splitMirrorQueued = false;
            mirrorCanvasMove();
        }, Qt::QueuedConnection);
    }
#ifdef Q_OS_WIN
    if (!isMaximized() && !isFullScreen()
        && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseMove)) {
        auto* w = qobject_cast<QWidget*>(watched);
        if (w && w->window() == this) {
            const auto* me = static_cast<QMouseEvent*>(event);
            const QPoint gp = me->globalPosition().toPoint();
            const QRect fg = frameGeometry();
            constexpr int margin = 6;
            Qt::Edges edges;
            if (gp.x() <= fg.left() + margin) edges |= Qt::LeftEdge;
            if (gp.x() >= fg.right() - margin) edges |= Qt::RightEdge;
            if (gp.y() <= fg.top() + margin) edges |= Qt::TopEdge;
            if (gp.y() >= fg.bottom() - margin) edges |= Qt::BottomEdge;
            if (event->type() == QEvent::MouseButtonPress && me->button() == Qt::LeftButton && edges) {
                if (QWindow* wh = windowHandle()) {
                    if (wh->startSystemResize(edges))
                        return true;
                }
            } else if (event->type() == QEvent::MouseMove && edges) {
                if ((edges == (Qt::LeftEdge | Qt::TopEdge)) || (edges == (Qt::RightEdge | Qt::BottomEdge)))
                    setCursor(Qt::SizeFDiagCursor);
                else if ((edges == (Qt::RightEdge | Qt::TopEdge)) || (edges == (Qt::LeftEdge | Qt::BottomEdge)))
                    setCursor(Qt::SizeBDiagCursor);
                else if (edges & (Qt::LeftEdge | Qt::RightEdge))
                    setCursor(Qt::SizeHorCursor);
                else if (edges & (Qt::TopEdge | Qt::BottomEdge))
                    setCursor(Qt::SizeVerCursor);
                m_winResizeCursorActive = true;
            } else if (event->type() == QEvent::MouseMove && !edges && m_winResizeCursorActive) {
                unsetCursor();
                m_winResizeCursorActive = false;
            }
        }
    }
#endif
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::installShortcuts() {
    // Todos los atajos del editor viven en el contenedor del editor con
    // WidgetWithChildrenShortcut: así escribir en la búsqueda de la biblioteca
    // o en el diálogo de nuevo cuaderno NUNCA dispara atajos del lienzo.
    auto isEditingTextField = [this]() -> bool {
        if (m_canvas && m_canvas->isInlineTextEditing())
            return true;
        return qobject_cast<QLineEdit*>(QApplication::focusWidget()) != nullptr;
    };

    auto addShortcut = [this, isEditingTextField](const QKeySequence& sequence, const std::function<void()>& action) {
        auto* shortcut = new QShortcut(sequence, m_container);
        shortcut->setContext(Qt::WidgetWithChildrenShortcut);
        connect(shortcut, &QShortcut::activated, this, [this, action, isEditingTextField] {
            if ((m_toolbar && m_toolbar->hasModalOpen()) || isEditingTextField())
                return;
            action();
        });
        return shortcut;
    };

    addShortcut(QKeySequence("Ctrl+Z"), [this] {
        m_canvas->undo();
        m_toolbar->refreshFromCanvas();
    });
    addShortcut(QKeySequence("Ctrl+Shift+Z"), [this] {
        m_canvas->redo();
        m_toolbar->refreshFromCanvas();
    });
    addShortcut(QKeySequence("Ctrl+Y"), [this] {
        m_canvas->redo();
        m_toolbar->refreshFromCanvas();
    });
    addShortcut(QKeySequence("Ctrl+0"), [this] {
        m_canvas->resetViewport();
        m_toolbar->refreshFromCanvas();
    });
    auto* fullscreenSc = new QShortcut(QKeySequence("F11"), m_container);
    fullscreenSc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(fullscreenSc, &QShortcut::activated, this, [this] {
        if (isFullScreen())
            showNormal();
        else
            showFullScreen();
    });
    addShortcut(QKeySequence("Ctrl+Shift+L"), [this] {
        if (m_toolbar)
            m_toolbar->toggleLayers();
    });

    // Pasos de la clase; es también lo que mandan los controles de diapositivas.
    addShortcut(QKeySequence(Qt::Key_PageDown), [this] {
        if (m_toolbar && m_toolbar->isAudienceVisible()) {
            m_toolbar->stepAudience(true);
        } else {
            m_canvas->nextPage();
            m_toolbar->refreshFromCanvas();
        }
    });
    addShortcut(QKeySequence(Qt::Key_PageUp), [this] {
        if (m_toolbar && m_toolbar->isAudienceVisible()) {
            m_toolbar->stepAudience(false);
        } else {
            m_canvas->prevPage();
            m_toolbar->refreshFromCanvas();
        }
    });

    // 1 a 7: los lápices del estuche, en su orden.
    for (int i = 0; i < 7; ++i) {
        auto* sc = new QShortcut(QKeySequence(Qt::Key_1 + i), m_container);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, [this, i, isEditingTextField] {
            if ((m_toolbar && m_toolbar->hasModalOpen()) || isEditingTextField())
                return;
            m_toolbar->usePen(i);
        });
    }

    // Teclas de las herramientas (Ajustes > Atajos). El orden es el de shortcuts::kTools.
    const std::function<void()> toolActions[] = {
        [this] { m_toolbar->selectTool(ToolType::Select); },
        [this] { m_toolbar->selectTool(ToolType::Hand); },
        [this] { m_toolbar->selectTool(m_canvas->lastWriteTool()); },
        [this] { m_toolbar->selectTool(ToolType::Highlighter); },
        [this] { m_toolbar->selectTool(ToolType::Eraser); },
        [this] { m_toolbar->selectTool(ToolType::Fill); },
        [this] { m_toolbar->selectTool(ToolType::Lasso); },
        [this] { m_toolbar->selectTool(ToolType::Shape); },
        [this] { m_toolbar->selectTool(ToolType::Text); },
        [this] { m_toolbar->openElements(EditorElementsPanel::Stickers); },
        [this] { m_toolbar->openElements(EditorElementsPanel::Formulas); },
        [this] { m_toolbar->selectTool(ToolType::Laser); },
    };
    static_assert(std::size(toolActions) == shortcuts::kToolCount);
    QVector<QShortcut*> toolKeys;
    for (const auto& action : toolActions)
        toolKeys.append(addShortcut({}, action));
    const auto syncToolKeys = [toolKeys] {
        for (int i = 0; i < toolKeys.size(); ++i)
            toolKeys.at(i)->setKey(QKeySequence(shortcuts::toolKey(i)));
    };
    syncToolKeys();
    connect(m_toolbar, &FloatingToolbar::toolKeysChanged, this, syncToolKeys);
    addShortcut(QKeySequence("F2"), [this] {
        if (m_toolbar)
            m_toolbar->startInlineRenameActiveTab();
    });
    auto* escSc = new QShortcut(QKeySequence("Escape"), m_container);
    escSc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escSc, &QShortcut::activated, this, [this] {
        if (m_toolbar && m_toolbar->handleEscape())
            return;
        if (isFullScreen())
            showNormal();
        m_canvas->cancelInteraction();
    });
    // Portapapeles, línea auxiliar y PDF
    addShortcut(QKeySequence("D"), [this] {
        if (m_canvas->linePattern() == LinePattern::Dimension)
            return;
        const LinePattern next =
            (m_canvas->linePattern() == LinePattern::Solid) ? LinePattern::Dashed : LinePattern::Solid;
        m_canvas->setLinePattern(next);
        m_toolbar->refreshFromCanvas();
        m_toolbar->showToast(next == LinePattern::Dashed ? QStringLiteral("Línea discontinua")
                                                         : QStringLiteral("Línea sólida"));
    });
    addShortcut(QKeySequence("Ctrl+V"), [this] {
        m_canvas->pasteFromClipboard();
        m_toolbar->refreshFromCanvas();
    });
    addShortcut(QKeySequence("Ctrl+A"), [this] {
        m_canvas->selectAll();
        m_toolbar->refreshFromCanvas();
    });
    addShortcut(QKeySequence("Ctrl+D"), [this] {
        m_canvas->duplicateSelection();
        m_toolbar->refreshFromCanvas();
    });
    addShortcut(QKeySequence("Ctrl+G"), [this] { m_canvas->groupSelection(); });
    addShortcut(QKeySequence("Ctrl+Shift+G"), [this] { m_canvas->ungroupSelection(); });
    addShortcut(QKeySequence("Ctrl+O"), [this] { m_toolbar->importPdfDialog(); });
    addShortcut(QKeySequence("Ctrl+E"), [this] { m_toolbar->exportPdfDialog(); });
    addShortcut(QKeySequence("Ctrl+K"), [this] { m_toolbar->searchElements(); });
    addShortcut(QKeySequence("Ctrl+Shift+M"), [this] { m_canvas->insertLatexFormulaAtCenter(); });

    // Cuaderno .finily y pestañas (Ctrl+T / Ctrl+W / Ctrl+Tab)
    addShortcut(QKeySequence("Ctrl+N"), [this] { m_toolbar->newDocumentAction(); });
    addShortcut(QKeySequence("Ctrl+T"), [this] { openNewBlankTab(); });
    addShortcut(QKeySequence("Ctrl+W"), [this] {
        if (m_tabs.size() > 1)
            closeTab(m_activeTab);
    });
    addShortcut(QKeySequence("Ctrl+Tab"), [this] {
        if (m_tabs.size() > 1)
            switchToTab((m_activeTab + 1) % int(m_tabs.size()));
    });
    addShortcut(QKeySequence("Ctrl+Shift+Tab"), [this] {
        if (m_tabs.size() > 1)
            switchToTab((m_activeTab - 1 + int(m_tabs.size())) % int(m_tabs.size()));
    });
    addShortcut(QKeySequence("Ctrl+Shift+O"), [this] { m_toolbar->openNotebookDialog(); });
    addShortcut(QKeySequence("Ctrl+S"), [this] { m_toolbar->saveNotebookAction(); });
    addShortcut(QKeySequence("Ctrl+Shift+S"), [this] { m_toolbar->saveNotebookAsDialog(); });

    // Páginas del cuaderno (Atajos Alt+Flecha configurables; PageUp/PageDown unificados arriba)
    auto syncPageNavShortcuts = [this](FloatingToolbar::PageNavDirection dir) {
        const bool vert = (dir == FloatingToolbar::PageNavDirection::Vertical);
        if (m_pagePrevAltShortcut) {
            m_pagePrevAltShortcut->setKey(
                QKeySequence(vert ? QStringLiteral("Alt+Up") : QStringLiteral("Alt+Left")));
        }
        if (m_pageNextAltShortcut) {
            m_pageNextAltShortcut->setKey(
                QKeySequence(vert ? QStringLiteral("Alt+Down") : QStringLiteral("Alt+Right")));
        }
    };
    m_pagePrevAltShortcut = new QShortcut(m_container);
    m_pagePrevAltShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(m_pagePrevAltShortcut, &QShortcut::activated, this, [this] {
        if (m_toolbar && m_toolbar->hasModalOpen())
            return;
        m_canvas->prevPage();
        m_toolbar->refreshFromCanvas();
    });
    m_pageNextAltShortcut = new QShortcut(m_container);
    m_pageNextAltShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(m_pageNextAltShortcut, &QShortcut::activated, this, [this] {
        if (m_toolbar && m_toolbar->hasModalOpen())
            return;
        m_canvas->nextPage();
        m_toolbar->refreshFromCanvas();
    });
    syncPageNavShortcuts(m_toolbar->pageNavDirection());
    connect(m_toolbar, &FloatingToolbar::pageNavDirectionChanged, this, syncPageNavShortcuts);
    addShortcut(QKeySequence("Ctrl+Shift+N"), [this] {
        m_canvas->addPage();
        m_toolbar->refreshFromCanvas();
    });

    auto deleteSelection = [this] {
        if (m_canvas->hasLassoSelection() || m_canvas->hasSelectedShape() ||
            m_canvas->hasSelectedImage() || m_canvas->hasSelectedText()) {
            m_canvas->deleteSelection();
            m_toolbar->refreshFromCanvas();
        }
    };
    addShortcut(QKeySequence("Delete"), deleteSelection);
    addShortcut(QKeySequence("Backspace"), deleteSelection);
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

void MainWindow::exportCurrentPageImage() {
    if (!m_canvas || !m_toolbar)
        return;
    m_canvas->waitForAutosave();
    QString baseName = QFileInfo(m_canvas->currentFilePath()).completeBaseName();
    if (baseName.isEmpty() && !m_tabs.isEmpty())
        baseName = m_tabs.at(std::clamp(m_activeTab, 0, int(m_tabs.size()) - 1)).pendingTitle;
    if (baseName.isEmpty())
        baseName = tr("Finily");
    const QString docsDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString suggested = QDir(docsDir.isEmpty() ? QDir::homePath() : docsDir)
                                  .filePath(QStringLiteral("%1-pag-%2.png")
                                                .arg(baseName)
                                                .arg(m_canvas->currentPageIndex() + 1));
    const QString outPath = files::save(
        this, tr("Exportar página como PNG"), suggested, tr("Imagen PNG (*.png)"));
    if (outPath.isEmpty())
        return;
    if (m_canvas->exportCurrentPageToPng(outPath))
        m_toolbar->showToast(files::savedNotice(tr("Página exportada como PNG ✓")));
    else
        m_toolbar->showToast(tr("No se pudo exportar la imagen PNG"));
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
