#include "ui/HomeScreen.h"
#include "ui/Notices.h"

#include "core/Utils.h"
#include "ui/DesignTokens.h"
#include "ui/home/FolderCards.h"
#include "ui/home/HomeHeader.h"
#include "ui/home/HomeMenu.h"
#include "ui/home/HomeMotion.h"
#include "ui/home/HomeSidebar.h"
#include "ui/home/HomeTheme.h"
#include "ui/home/LibraryViews.h"
#include "ui/home/MoveToSheet.h"
#include "ui/home/NewBoardSheet.h"
#include "ui/home/NewFolderSheet.h"
#include "ui/home/NewNotebookSheet.h"
#include "ui/home/NotebookCards.h"
#include "ui/home/SheetWidgets.h"
#include "engine/StoreCatalog.h"
#include "ui/home/StoreCards.h"
#include "ui/home/TrashCards.h"
#include "ui/home/UpdateBanner.h"

#include <QEnterEvent>
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QParallelAnimationGroup>
#include <QPauseAnimation>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSequentialAnimationGroup>
#include <QShortcut>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace finily {

// Recuadro translúcido para seleccionar varios elementos arrastrando en espacio vacío.
class MarqueeSelectionOverlay : public QWidget {
public:
    explicit MarqueeSelectionOverlay(QWidget* parent)
        : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_StyledBackground, false);
        hide();
    }
    void setSelectionRect(const QRect& r, bool dark) {
        m_rect = r.normalized();
        m_dark = dark;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (m_rect.width() < 2 || m_rect.height() < 2)
            return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const tokens::Palette tk = tokens::paletteFor(m_dark);
        QColor fill = tk.accent;
        fill.setAlpha(24);
        QColor border = tk.accent;
        border.setAlpha(150);
        p.setPen(QPen(border, 1.2));
        p.setBrush(fill);
        p.drawRoundedRect(QRectF(m_rect).adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
    }

private:
    QRect m_rect;
    bool m_dark = false;
};

namespace {

bool isSupportedDropFile(const QString& path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    return ext == QLatin1String("pdf") || ext == QLatin1String("finily")
        || ext == QLatin1String("png") || ext == QLatin1String("jpg")
        || ext == QLatin1String("jpeg") || ext == QLatin1String("webp");
}

QStringList droppedLocalFiles(const QMimeData* mime) {
    QStringList out;
    if (!mime || !mime->hasUrls())
        return out;
    for (const QUrl& url : mime->urls()) {
        if (!url.isLocalFile())
            continue;
        const QString p = url.toLocalFile();
        if (QFileInfo(p).isFile() && isSupportedDropFile(p))
            out.append(p);
    }
    return out;
}

} // namespace

HomeScreen::HomeScreen(QWidget* parent)
    : QWidget(parent)
    , m_pdfCancelFlag(std::make_shared<std::atomic_bool>(false)) {
    setObjectName(QStringLiteral("finilyHome"));
    setAttribute(Qt::WA_StyledBackground, false);
    setAutoFillBackground(false);
    setAcceptDrops(true);

    m_filter.sort = LibraryFilter::loadSavedSort();

    m_dark = savedThemeMode() == ThemeDark;
    // La papelera conserva N días configurados en Ajustes; lo vencido se borra al abrir.
    LibraryStore::purgeExpiredTrash();

    buildLayout();
    buildOverlays();
    installShortcuts();
    applyTheme();

    auto& store = StoreCatalog::instance();
    connect(&store, &StoreCatalog::catalogLoadingChanged, this, [this] {
        if (m_viewMode == ViewMode::Store)
            refreshLibrary();
    });
    connect(&store, &StoreCatalog::catalogUpdated, this, [this] {
        if (m_viewMode == ViewMode::Store)
            refreshLibrary();
    });
    connect(&store, &StoreCatalog::catalogError, this, [this](const QString&) {
        if (m_viewMode == ViewMode::Store)
            refreshLibrary();
    });
    connect(&store, &StoreCatalog::packDownloadProgress, this, [this](const QString& packId, int pct) {
        for (StoreCard* card : std::as_const(m_storeCards)) {
            if (card && card->packId() == packId)
                card->setStatus(StoreCatalog::instance().isInstalled(packId), true, pct);
        }
    });
    connect(&store, &StoreCatalog::packInstalled, this, [this](const QString& packId) {
        syncStoreCardsStatus();
        if (const auto pack = StoreCatalog::instance().findPack(packId); pack && m_toast) {
            m_toast->showMessage(pack->kind == StorePackKind::Template
                ? QStringLiteral("«%1» instalado · úsalo en Papel o al crear un cuaderno").arg(pack->name)
                : QStringLiteral("«%1» instalado · ya aparece en Elementos > Fórmulas").arg(pack->name));
        }
    });
    connect(&store, &StoreCatalog::packRemoved, this, [this](const QString& packId) {
        syncStoreCardsStatus();
        if (const auto pack = StoreCatalog::instance().findPack(packId); pack && m_toast)
            m_toast->showMessage(QStringLiteral("«%1» quitado").arg(pack->name));
    });
    connect(&store, &StoreCatalog::packError, this, [this](const QString&, const QString& message) {
        syncStoreCardsStatus();
        if (m_toast)
            m_toast->showMessage(message);
    });

    refreshLibrary();

#ifdef FINILY_DEV_SNAPSHOTS
    // Solo desarrollo: con FINILY_SNAPSHOT, FINILY_SNAPSHOT_FOLDER abre esa carpeta.
    const QString snapFolder = qEnvironmentVariable("FINILY_SNAPSHOT_FOLDER");
    if (!snapFolder.isEmpty())
        QTimer::singleShot(200, this, [this, snapFolder] { openFolder(snapFolder, false); });

    // Solo desarrollo: FINILY_SNAPSHOT_CLICKS="ms,x,y;ms,x,y" toca la ventana de verdad en esos puntos.
    for (const QString& step : qEnvironmentVariable("FINILY_SNAPSHOT_CLICKS").split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QStringList v = step.split(QLatin1Char(','));
        QTimer::singleShot(v.value(0).toInt(), this, [this, v] {
            const QPoint at(v.value(1).toInt(), v.value(2).toInt());
            QWidget* w = childAt(at) ? childAt(at) : this;
            const QPointF local = w->mapFrom(this, at), global = mapToGlobal(at);
            const QPointer<QWidget> guard(w);
            for (const QEvent::Type type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                const bool move = type == QEvent::MouseMove, up = type == QEvent::MouseButtonRelease;
                QMouseEvent e(type, local, global, move ? Qt::NoButton : Qt::LeftButton,
                              move || up ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                if (guard)
                    QCoreApplication::sendEvent(guard, &e);
            }
        });
    }

    // Solo desarrollo: FINILY_SNAPSHOT_SHEET abre la vista/superficie solicitada.
    const QString snapSheet = qEnvironmentVariable("FINILY_SNAPSHOT_SHEET");
    if (!snapSheet.isEmpty()) {
        QTimer::singleShot(380, this, [this, snapSheet] {
            const HomePalette pal = homePaletteFor(m_dark);
    window()->setProperty("finilyDark", m_dark);
            if (snapSheet == QLatin1String("hover") && m_cards.size() > 1) {
                QWidget* card = m_cards.at(1);
                const QPointF c(60, 60);
                QEnterEvent in(c, c, c);
                QCoreApplication::sendEvent(card, &in);
                QTimer::singleShot(600, card, [card] { QEvent out(QEvent::Leave); QCoreApplication::sendEvent(card, &out); });
            }
            else if (snapSheet == QLatin1String("menu")) openCreateMenu();
            else if (snapSheet == QLatin1String("board")) m_boardSheet->openCreate({}, pal, m_dark);
            else if (snapSheet == QLatin1String("board-color")) {
                m_boardSheet->openCreate({}, pal, m_dark);
                QTimer::singleShot(260, this, [this] {
                    if (m_boardSheet && m_boardSheet->isVisible())
                        m_boardSheet->openColorPopover();
                });
            }
            else if (snapSheet == QLatin1String("notebook") || snapSheet == QLatin1String("covers")) {
                m_notebookSheet->openCreate({}, pal, m_dark);
                if (snapSheet == QLatin1String("covers"))
                    QTimer::singleShot(500, this, [this] {
                        if (m_notebookSheet)
                            m_notebookSheet->showCoverGallery(true);
                    });
            }
            else if (snapSheet.startsWith(QLatin1String("notebook-page"))) {
                // notebook-page: ya abierto en Hoja; notebook-page-anim: la tapa se abre a los 700 ms.
                m_notebookSheet->setFolders(m_allFolders);
                m_notebookSheet->setTags(m_allTags);
                m_notebookSheet->openCreate({}, pal, m_dark);
                const bool anim = snapSheet.endsWith(QLatin1String("anim"));
                const auto tab = [this, anim](int t) {
                    QMetaObject::invokeMethod(m_notebookSheet, "showTab", Q_ARG(int, t), Q_ARG(bool, anim));
                };
                QTimer::singleShot(anim ? 700 : 0, this, [tab] { tab(1); });
                if (anim) // y luego se cierra
                    QTimer::singleShot(1900, this, [tab] { tab(0); });
            }
            else if (snapSheet.startsWith(QLatin1String("notebook-row"))) {
                m_notebookSheet->setFolders(m_allFolders);
                m_notebookSheet->setTags(m_allTags);
                m_notebookSheet->openCreate({}, pal, m_dark);
                QMetaObject::invokeMethod(m_notebookSheet, "openRow", Qt::QueuedConnection,
                                          Q_ARG(int, snapSheet.right(1).toInt()));
            }
            else if (snapSheet == QLatin1String("cover") && !m_cards.isEmpty()) {
                NotebookMeta meta = m_cards.first()->meta();
                meta.pageFormat = PageFormat::A4;
                meta.coverIconIndex = 3;
                meta.coverColorIndex = 4;
                m_notebookSheet->openEditCover(meta, pal, m_dark);
            }
            else if (snapSheet == QLatin1String("notebook-land")) {
                m_notebookSheet->openCreate({}, pal, m_dark);
                QMetaObject::invokeMethod(m_notebookSheet, "setLandscapeOrientation", Q_ARG(bool, true));
            }
            else if (snapSheet == QLatin1String("pdf")) openPdfSheet({});
            else if (snapSheet == QLatin1String("folder")) m_folderSheet->openCreate({}, pal, m_dark);
            else if (snapSheet == QLatin1String("move") && !m_cards.isEmpty()) {
                openMoveSheetFor({m_cards.first()->filePath()}, {});
            } else if (snapSheet == QLatin1String("ctxdoc") && !m_cards.isEmpty())
                showNotebookMenu(m_cards.first(), m_cards.first()->mapToGlobal(QPoint(120, 60)));
            else if (snapSheet == QLatin1String("newtag")) promptNewTag();
            else if (snapSheet == QLatin1String("edittag") && !m_allTags.isEmpty()) editTag(m_allTags.first());
            else if (snapSheet == QLatin1String("ctxlast") && m_cards.size() > 3)
                showNotebookMenu(m_cards.at(3), {});
            else if (snapSheet == QLatin1String("store")) selectFilter(HomeSidebar::NavStore);
            else if (snapSheet == QLatin1String("ctxtrash")) {
                selectFilter(HomeSidebar::NavTrash);
                showTrashMenu(m_trashCards.value(1), {});
            }
            else if (snapSheet == QLatin1String("sort")) showSortMenu(mapToGlobal(QPoint(1300, 230)));
            else if (snapSheet == QLatin1String("ctxfolder")) {
                if (m_folderCards.isEmpty())
                    selectFilter(HomeSidebar::NavFolders);
                if (!m_folderCards.isEmpty()) {
                    showFolderMenu(m_folderCards.first()->meta(),
                                   m_folderCards.first()->mapToGlobal(QPoint(120, 60)), m_folderCards.first());
                }
            }
            else if (snapSheet == QLatin1String("multi") && m_cards.size() >= 2) {
                m_selectedKeys.insert(keyForDoc(m_cards[0]->filePath()));
                m_selectedKeys.insert(keyForDoc(m_cards[1]->filePath()));
                setSelecting(true);
                showMultiSelectMenu(m_cards[1]->mapToGlobal(QPoint(120, 80)));
            } else if (snapSheet.startsWith(QLatin1String("select")) && m_cards.size() >= 3) {
                if (snapSheet.endsWith(QLatin1String("trash")))
                    selectFilter(HomeSidebar::NavTrash);
                const auto all = orderedCards();
                for (int i : {0, 2})
                    handleCardSelectionClick(all.value(i), Qt::ControlModifier);
            } else if (snapSheet.startsWith(QLatin1String("drag:")) && !m_cards.isEmpty()) { // drag:x,y del destino
                const QStringList at = snapSheet.mid(5).split(QLatin1Char(','));
                startInternalDrag(m_cards.at(1), mapToGlobal(QPoint(at.value(0).toInt(), at.value(1).toInt())));
            } else if (snapSheet == QLatin1String("scrolled")) {
                m_scroll->verticalScrollBar()->setValue(260);
            } else if (snapSheet.startsWith(QLatin1String("undo:")) && !m_cards.isEmpty()) { // suelta y deshace
                const QStringList at = snapSheet.mid(5).split(QLatin1Char(','));
                const QPoint to = mapToGlobal(QPoint(at.value(0).toInt(), at.value(1).toInt()));
                startInternalDrag(m_cards.at(1), to);
                finishInternalDrag(to, false);
                QTimer::singleShot(100, this, [this] { m_toast->triggerAction(); });
            } else if (snapSheet.startsWith(QLatin1String("drop:")) && !m_cards.isEmpty()) {
                const QStringList at = snapSheet.mid(5).split(QLatin1Char(','));
                const QPoint to = mapToGlobal(QPoint(at.value(0).toInt(), at.value(1).toInt()));
                startInternalDrag(m_cards.at(1), to);
                finishInternalDrag(to, false);
            } else if (snapSheet == QLatin1String("rename") && !m_cards.isEmpty()) m_cards.first()->beginRename();
            else if (snapSheet == QLatin1String("toast"))
                m_toast->showMessage(QStringLiteral("«Física» se movió a la papelera"),
                                     QStringLiteral("Deshacer"), [] {},
                                     QStringLiteral("trash"));
            else if (snapSheet == QLatin1String("trash")) selectFilter(HomeSidebar::NavTrash);
            else if (snapSheet.startsWith(QLatin1String("trash:"))) { // trash:N, con N días de limpieza (0 = nunca)
                LibraryStore::setTrashRetentionDays(snapSheet.mid(6).toInt());
                selectFilter(HomeSidebar::NavTrash);
            }
            else if (snapSheet == QLatin1String("favs")) selectFilter(HomeSidebar::NavFavs);
            else if (snapSheet == QLatin1String("folders")) selectFilter(HomeSidebar::NavFolders);
            else if (snapSheet == QLatin1String("tag") && !m_allTags.isEmpty()) openTag(m_allTags.first().id);
            else if (snapSheet == QLatin1String("update-card"))
                showUpdateBanner(QStringLiteral("0.3.0"), false, QStringLiteral("Mejoras en el borrador y la tinta."));
            else if (snapSheet.startsWith(QLatin1String("search:"))) {
                m_header->openSearch();
                m_header->top()->edit()->setText(snapSheet.mid(7));
            } else if (snapSheet == QLatin1String("filter")) openFilterPanel();
            else if (snapSheet == QLatin1String("filtered")) {
                LibraryFilter f; f.kind = LibraryFilter::Notebooks; f.date = LibraryFilter::LastWeek;
                setLibraryFilter(f);
            } else if (snapSheet == QLatin1String("confirm")) {
                selectFilter(HomeSidebar::NavTrash);
                QTimer::singleShot(260, this, [this] { askEmptyTrash(); });
            } else if (snapSheet == QLatin1String("dropzone") && m_dropZone) {
                m_dropZone->setTargetName(QStringLiteral("Documentos"));
                m_dropZone->setDark(m_dark);
                placeDropZone();
                m_dropZone->show();
                m_dropZone->raise();
            }
        });
    }
#endif
}

HomeScreen::~HomeScreen() {
    m_alive->store(false);
    if (m_pdfCancelFlag)
        m_pdfCancelFlag->store(true);
    if (m_pdfImportFuture.valid())
        m_pdfImportFuture.wait();
}

void HomeScreen::buildLayout() {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    m_sidebar = new HomeSidebar(this);
    m_updateBanner = m_sidebar->updateBanner();
    connect(m_sidebar, &HomeSidebar::filterSelected, this, &HomeScreen::selectFilter);
    connect(m_sidebar, &HomeSidebar::folderSelected, this,
            [this](const QString& rel) { openFolder(rel, true); });
    connect(m_sidebar, &HomeSidebar::folderMenuRequested, this,
            [this](const FolderMeta& meta, const QPoint& pos) { showFolderMenu(meta, pos, nullptr); });
    connect(m_sidebar, &HomeSidebar::tagSelected, this, &HomeScreen::openTag);
    connect(m_sidebar, &HomeSidebar::tagMenuRequested, this, &HomeScreen::showTagMenu);
    connect(m_sidebar, &HomeSidebar::newFolderRequested, this, [this] {
        m_folderSheet->setFolders(m_allFolders);
        m_folderSheet->openCreate({}, homePaletteFor(m_dark), m_dark);
    });
    connect(m_sidebar, &HomeSidebar::newTagRequested, this, [this] { promptNewTag(); });
    connect(m_sidebar, &HomeSidebar::continueDraftRequested, this,
            &HomeScreen::continueDraftRequested);
    connect(m_sidebar, &HomeSidebar::settingsRequested, this, &HomeScreen::settingsRequested);
    // Un clic cambia entre claro y oscuro.
    connect(m_sidebar, &HomeSidebar::themeToggleRequested, this, [this] {
        const bool dark = !m_dark;
        saveThemeMode(dark ? ThemeDark : ThemeLight);
        setDarkMode(dark);
    });
    connect(m_sidebar, &HomeSidebar::updateActionRequested, this, [this] {
        m_updateDismissed = false;
        if (m_updateBanner && !m_updateVersion.isEmpty() && !m_updateBanner->isVisible())
            m_updateBanner->showUpdate(m_updateVersion, m_updateCanInstall, m_updateSummary);
        emit updateInstallRequested();
    });
    connect(m_sidebar, &HomeSidebar::updateRestartActionRequested, this,
            &HomeScreen::updateRestartRequested);
    if (m_updateBanner) {
        connect(m_updateBanner, &UpdateBanner::installRequested, this, &HomeScreen::updateInstallRequested);
        connect(m_updateBanner, &UpdateBanner::cancelRequested, this, &HomeScreen::updateCancelRequested);
        connect(m_updateBanner, &UpdateBanner::releaseNotesRequested, this, &HomeScreen::updateReleaseNotesRequested);
        connect(m_updateBanner, &UpdateBanner::dismissed, this, &HomeScreen::updateDismissed);
        connect(m_updateBanner, &UpdateBanner::restartNowRequested, this, &HomeScreen::updateRestartRequested);
        connect(m_updateBanner, &UpdateBanner::laterRequested, this, &HomeScreen::hideUpdateBanner);
    }
    root->addWidget(m_sidebar);

    auto* mainPane = new QWidget(this);
    mainPane->setAttribute(Qt::WA_StyledBackground, false);
    auto* mainCol = new QVBoxLayout(mainPane);
    mainCol->setContentsMargins(0, 0, 0, 0);
    mainCol->setSpacing(0);

    m_header = new HomeHeader(mainPane);
    connect(m_header, &HomeHeader::searchTextChanged, this, &HomeScreen::onSearchTextChanged);
    connect(m_header, &HomeHeader::searchSubmitted, this, &HomeScreen::openFirstResult);
    connect(m_header, &HomeHeader::searchScopeCleared, this, [this] {
        m_searchWhole = true;
        refreshLibrary();
    });
    connect(m_header, &HomeHeader::breadcrumbClicked, this, [this](const QString& rel) {
        if (rel.isEmpty())
            selectFilter(HomeSidebar::NavFolders);
        else
            openFolder(rel, true);
    });
    connect(m_header, &HomeHeader::newRequested, this, &HomeScreen::openCreateMenu);
    connect(m_header, &HomeHeader::emptyTrashRequested, this, &HomeScreen::askEmptyTrash);
    connect(m_header, &HomeHeader::editTagRequested, this, [this] {
        if (m_viewMode == ViewMode::Folder) {
            for (const FolderMeta& f : std::as_const(m_allFolders))
                if (f.relativePath == m_currentFolder) {
                    m_folderSheet->openEdit(f, homePaletteFor(m_dark), m_dark);
                    return;
                }
            return;
        }
        for (const TagInfo& t : std::as_const(m_allTags))
            if (t.id == m_currentTagId) {
                editTag(t);
                return;
            }
    });
    connect(m_header, &HomeHeader::selectRequested, this, [this] { setSelecting(true); });
    connect(m_header, &HomeHeader::selectDoneRequested, this, [this] { setSelecting(false); });
    connect(m_header, &HomeHeader::selectAllRequested, this, [this] {
        if (m_selectedKeys.size() == orderedCards().size()) {
            m_selectedKeys.clear();
            syncCardSelectionVisuals();
        } else {
            selectAllVisible();
        }
    });
    connect(m_header->top(), &LibraryTop::kindPicked, this, [this](int kind) {
        LibraryFilter f = m_filter;
        f.kind = kind;
        setLibraryFilter(f);
    });
    connect(m_header->top(), &LibraryTop::sortRequested, this, &HomeScreen::showSortMenu);
    mainCol->addWidget(m_header);

    auto* body = new QVBoxLayout();
    body->setContentsMargins(20, 0, 8, 0);
    body->setSpacing(0);
    mainCol->addLayout(body, 1);

    m_scroll = new QScrollArea(mainPane);
    m_scroll->verticalScrollBar()->setSingleStep(kScrollStep);
    m_scroll->setObjectName(QStringLiteral("finilyHomeScroll"));
    m_scroll->installEventFilter(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->viewport()->setAutoFillBackground(false);
    m_scroll->viewport()->setAttribute(Qt::WA_StyledBackground, false);

    m_gridContent = new QWidget;
    m_gridContent->setObjectName(QStringLiteral("finilyHomeGrid"));
    m_gridContent->setAutoFillBackground(false);
    m_gridContent->setAttribute(Qt::WA_StyledBackground, false);
    m_gridContent->installEventFilter(this);
    m_scroll->setWidget(m_gridContent);
    m_gridContent->setAutoFillBackground(false);
    body->addWidget(m_scroll, 1);
    connect(m_scroll->verticalScrollBar(), &QScrollBar::valueChanged, m_header, &HomeHeader::setScroll);

    // Título, buscador y filtros viajan con la rejilla.
    m_chipsBar = new FilterChipsBar(m_gridContent);
    connect(m_chipsBar, &FilterChipsBar::filterChanged, this, &HomeScreen::setLibraryFilter);
    m_chipsBar->hide();

    m_newNote = new NewNoteCard(m_gridContent);
    m_newNote->hide();
    connect(m_newNote, &NewNoteCard::clicked, this, &HomeScreen::launchQuickNote);

    m_emptyState = new EmptyStateView(m_gridContent);
    m_emptyState->hide();
    m_firstRunHint = new FirstRunHint(this);
    m_firstRunHint->hide();
    m_header->newButton()->installEventFilter(this);
    m_filterPanel = new FilterPanel(this);
    connect(m_filterPanel, &FilterPanel::filterChanged, this, &HomeScreen::setLibraryFilter);


    m_marquee = new MarqueeSelectionOverlay(m_gridContent);

    root->addWidget(mainPane, 1);
}

void HomeScreen::buildOverlays() {
    m_folderSheet = new NewFolderSheet(this);
    connect(m_folderSheet, &NewFolderSheet::createSubmitted, this,
            [this](const QString& parentRel, const QString& name, int colorIdx, int iconIdx) {
                QString newRel, err;
                if (!LibraryStore::createFolder(parentRel, name, colorIdx, iconIdx, &newRel, &err)) {
                    showError(err.isEmpty() ? QStringLiteral("No se pudo crear la carpeta.") : err);
                    return;
                }
                if (m_moveIntoNewFolder) {
                    m_moveIntoNewFolder = false;
                    setSelecting(false);
                    refreshLibrary();
                    executeMoveTarget(m_pendingMove, newRel, true);
                    m_pendingMove = PendingMoveTarget{};
                    return;
                }
                m_justCreatedFolderRel = newRel;
                if (m_viewMode != ViewMode::Folder && m_viewMode != ViewMode::FoldersRoot) {
                    if (parentRel.isEmpty()) {
                        m_viewMode = ViewMode::FoldersRoot;
                        m_currentFolder.clear();
                    } else {
                        m_viewMode = ViewMode::Folder;
                        m_currentFolder = parentRel;
                    }
                }
                refreshLibrary();
            });
    connect(m_folderSheet, &NewFolderSheet::editSubmitted, this,
            [this](const QString& relPath, const QString& newName, int colorIdx, int iconIdx) {
                LibraryStore::updateFolderStyle(relPath, colorIdx, iconIdx);
                QString newRel, oldAbs, newAbs, err;
                if (LibraryStore::renameFolder(relPath, newName, &newRel, &oldAbs, &newAbs, &err)
                    && newRel != relPath) {
                    if (m_currentFolder == relPath)
                        m_currentFolder = newRel;
                    else if (m_currentFolder.startsWith(relPath + QLatin1Char('/')))
                        m_currentFolder = newRel + m_currentFolder.mid(relPath.size());
                    emit folderRenamed(oldAbs, newAbs);
                }
                refreshLibrary();
            });

    m_boardSheet = new NewBoardSheet(this);
    connect(m_boardSheet, &NewBoardSheet::boardSubmitted, this, &HomeScreen::createDocumentRequested);
    connect(m_boardSheet, &NewBoardSheet::styleEditSubmitted, this,
            [this](const QString& path, ThemeId theme, const QColor& customBg,
                   BackgroundTemplate tpl, double scale) {
                if (!LibraryStore::setBoardStyle(path, theme, customBg, tpl, scale)) {
                    showError(QStringLiteral("No se pudo actualizar el estilo de la pizarra."));
                    return;
                }
                emit boardStyleChanged(path);
                refreshLibrary();
            });
    connect(m_boardSheet, &NewBoardSheet::tagCreateRequested, this, [this](const QString& name) {
        const TagInfo created = LibraryStore::createTag(name);
        if (!created.id.isEmpty()) {
            refreshLibrary();
            m_boardSheet->setTags(m_allTags);
        }
    });

    m_notebookSheet = new NewNotebookSheet(this);
    connect(m_notebookSheet, &NewNotebookSheet::notebookSubmitted, this, &HomeScreen::createDocumentRequested);
    connect(m_notebookSheet, &NewNotebookSheet::coverEditSubmitted, this,
            [this](const QString& filePath, CoverStyle style) {
                LibraryStore::setCoverStyle(filePath, style);
                refreshLibrary();
            });
    connect(m_notebookSheet, &NewNotebookSheet::tagCreateRequested, this, [this](const QString& name) {
        const TagInfo created = LibraryStore::createTag(name);
        if (!created.id.isEmpty()) {
            refreshLibrary();
            m_notebookSheet->setTags(m_allTags);
        }
    });

    m_moveSheet = new MoveToSheet(this);
    connect(m_moveSheet, &MoveToSheet::newFolderRequested, this, [this] {
        m_moveIntoNewFolder = true; // al crearla, lo pendiente se mueve ahí
        m_folderSheet->setFolders(m_allFolders);
        m_folderSheet->openCreate({}, homePaletteFor(m_dark), m_dark);
    });
    connect(m_folderSheet, &NewFolderSheet::cancelled, this, [this] { m_moveIntoNewFolder = false; });
    connect(m_moveSheet, &MoveToSheet::moveSubmitted, this, [this](const QString& targetRel) {
        setSelecting(false);
        executeMoveTarget(m_pendingMove, targetRel, true);
        m_pendingMove = PendingMoveTarget{};
    });

    m_selectionBar = new SelectionBar(this);
    connect(m_selectionBar, &SelectionBar::picked, this, &HomeScreen::runSelectionAction);

    m_menu = new HomeMenu(this);
    connect(m_menu, &HomeMenu::visibilityChanged, this, [this](bool visible) {
        if (visible)
            m_selectionBar->hide();
        else if (isVisible())
            syncCardSelectionVisuals();
    });
    m_toast = new Toast(this);
    m_confirm = new ConfirmDialog(this);
    m_dropZone = new DropZoneOverlay(this);
    m_dragGhost = new DragGhostOverlay(this);
}

void HomeScreen::installShortcuts() {
    auto addShortcut = [this](const QKeySequence& seq, const std::function<void()>& fn) {
        auto* sc = new QShortcut(seq, this);
        sc->setContext(Qt::WidgetWithChildrenShortcut);
        connect(sc, &QShortcut::activated, this, fn);
    };

    addShortcut(QKeySequence::Find, [this] {
        if (m_header)
            m_header->openSearch();
    });
    addShortcut(QKeySequence(QStringLiteral("Ctrl+N")), [this] {
        launchQuickNote();
    });
    addShortcut(QKeySequence(QStringLiteral("Ctrl+A")), [this] {
        if (m_header && !m_header->searchText().isEmpty())
            return;
        if (QWidget* fw = QApplication::focusWidget()) {
            if (qobject_cast<QLineEdit*>(fw))
                return;
        }
        selectAllVisible();
    });
    addShortcut(QKeySequence(QStringLiteral("Ctrl+B")), [this] {
        if (m_viewMode == ViewMode::Trash)
            return;
        if (!m_selectedKeys.isEmpty())
            toggleFavoriteForSelection();
        else if (ObjectCard* card = hoveredCard())
            toggleFavoriteForCard(card);
    });
    addShortcut(QKeySequence(QStringLiteral("Ctrl+D")), [this] {
        if (m_viewMode == ViewMode::Trash)
            return;
        QStringList paths;
        for (NotebookCard* nc : m_cards) {
            if (nc && m_selectedKeys.contains(keyForDoc(nc->filePath())))
                paths.append(nc->filePath());
        }
        if (paths.isEmpty()) {
            if (auto* nc = qobject_cast<NotebookCard*>(hoveredCard()))
                paths.append(nc->filePath());
        }
        if (!paths.isEmpty())
            duplicateNotebooks(paths);
    });
    addShortcut(QKeySequence(QStringLiteral("Ctrl+Z")), [this] {
        if (m_toast && m_toast->isVisible() && m_toast->hasAction())
            m_toast->triggerAction();
    });
    addShortcut(QKeySequence(Qt::Key_F2), [this] {
        if (m_viewMode == ViewMode::Trash)
            return;
        if (m_selectedKeys.size() == 1) {
            for (ObjectCard* c : orderedCards()) {
                if (m_selectedKeys.contains(keyForCard(c))) {
                    c->beginRename();
                    return;
                }
            }
        }
        if (ObjectCard* card = hoveredCard())
            card->beginRename();
    });
    addShortcut(QKeySequence(QKeySequence::Delete), [this] {
        if (ObjectCard* h = hoveredCard()) {
            if (h->isRenaming())
                return;
        }
        if (m_viewMode == ViewMode::Trash)
            return;
        if (!m_selectedKeys.isEmpty()) {
            runSelectionAction(SelectionBar::Trash);
            return;
        }
        ObjectCard* card = hoveredCard();
        if (!card || card->isRenaming())
            return;
        if (auto* fc = qobject_cast<FolderCard*>(card))
            moveToTrash(LibraryStore::resolveDirectory(fc->meta().relativePath), fc->meta().name, true);
        else if (auto* nc = qobject_cast<NotebookCard*>(card))
            moveToTrash(nc->filePath(), nc->title(), false);
    });
}

void HomeScreen::applyTheme() {
    const HomePalette pal = homePaletteFor(m_dark);
    setStyleSheet(homeScreenStylesheet(pal, m_dark));
    if (m_scroll)
        m_scroll->viewport()->setAutoFillBackground(false);
    if (m_sidebar)
        m_sidebar->applyTheme(pal, m_dark);
    if (m_header)
        m_header->applyTheme(pal, m_dark);
    if (m_menu)
        m_menu->applyTheme(m_dark);
    if (m_confirm)
        m_confirm->applyTheme(m_dark);
    if (m_toast)
        m_toast->applyTheme(m_dark);
    if (m_selectionBar)
        m_selectionBar->setDark(m_dark);
    if (m_emptyState)
        m_emptyState->applyTheme(pal, m_dark);
    if (m_firstRunHint)
        m_firstRunHint->applyTheme(pal);
    if (m_chipsBar)
        m_chipsBar->applyTheme(pal, m_dark);
    if (m_filterPanel)
        m_filterPanel->applyTheme(pal, m_dark);
    if (m_dropZone)
        m_dropZone->setDark(m_dark);
    if (m_storeCategories) {
        m_storeCategories->setUnder(pal.bg);
        m_storeCategories->setDark(m_dark);
    }
    for (StoreCard* card : m_storeCards)
        card->setPalette(pal, m_dark);
    m_newNote->setDark(m_dark);
    for (const auto& labels : {m_groupLabels, m_dateLabels})
        for (ResultGroupLabel* gl : labels)
            gl->applyTheme(pal);
    for (TrashCard* tc : m_trashCards) {
        if (tc)
            tc->setPalette(pal, m_dark);
    }
    for (FolderCard* fc : m_folderCards) {
        if (fc)
            fc->setPalette(pal, m_dark);
    }
    for (NotebookCard* card : m_cards) {
        if (card)
            card->setPalette(pal, m_dark);
    }
    for (ImportingCard* ic : m_importingCards) {
        if (ic)
            ic->setDark(m_dark);
    }
    update();
}

void HomeScreen::setDarkMode(bool dark) {
    if (m_dark == dark)
        return;
    m_dark = dark;
    writeAppSetting(QStringLiteral("home/darkMode"), dark);
    applyTheme();
}

void HomeScreen::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), homePaletteFor(m_dark).bg);
}

// Escape, o Atrás en la tableta. No es un atajo: se lo quitaría a los menús y ventanas de encima.
void HomeScreen::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape && m_internalDragging)
        finishInternalDrag(QCursor::pos(), true);
    else if (event->key() == Qt::Key_Escape && (m_selecting || !m_selectedKeys.isEmpty()))
        setSelecting(false);
    else
        QWidget::keyPressEvent(event);
}

void HomeScreen::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    for (auto* sheet : {static_cast<GlassSheet*>(m_folderSheet),
                        static_cast<GlassSheet*>(m_boardSheet),
                        static_cast<GlassSheet*>(m_notebookSheet),
                        static_cast<GlassSheet*>(m_moveSheet), tagSheet(), m_pdfSheet}) {
        if (sheet && sheet->isVisible())
            sheet->repositionOnResize();
    }
    if (m_dropZone && m_dropZone->isVisible() && m_scroll)
        placeDropZone();
    syncToastArea();
}

// Su marco rodea las tarjetas sin tocarlas.
void HomeScreen::placeDropZone() {
    m_dropZone->setGeometry(QRect(m_scroll->mapTo(this, QPoint(0, 0)), m_scroll->size()).adjusted(-26, -22, 0, 0));
}

void HomeScreen::syncToastArea() {
    if (!m_toast || !m_scroll)
        return;
    const QPoint tl = m_scroll->mapTo(this, QPoint(0, 0));
    const QRect area(tl.x(), 0, std::max(260, m_scroll->width()), height());
    m_toast->setArea(area);
    if (m_selectionBar && m_selectionBar->isVisible())
        syncCardSelectionVisuals();
}

void HomeScreen::refreshLibrary() {
    for (FolderCard* fc : m_folderCards) {
        if (fc) { fc->hide(); fc->deleteLater(); }
    }
    m_folderCards.clear();
    for (NotebookCard* card : m_cards) {
        if (card) { card->hide(); card->deleteLater(); }
    }
    m_cards.clear();
    for (TrashCard* tc : m_trashCards) {
        if (tc) { tc->hide(); tc->deleteLater(); }
    }
    m_trashCards.clear();

    m_allFolders = LibraryStore::listAllFoldersTree();
    m_allTags = LibraryStore::listTags();

    if (m_viewMode == ViewMode::Folder) {
        const bool exists = std::any_of(m_allFolders.cbegin(), m_allFolders.cend(),
                                        [this](const FolderMeta& f) { return f.relativePath == m_currentFolder; });
        if (!exists) {
            m_viewMode = ViewMode::Todos;
            m_currentFolder.clear();
        }
    }
    if (m_viewMode == ViewMode::Tag) {
        const bool tagExists = std::any_of(m_allTags.cbegin(), m_allTags.cend(),
                                           [this](const TagInfo& t) { return t.id == m_currentTagId; });
        if (!tagExists) {
            m_viewMode = ViewMode::Todos;
            m_currentTagId.clear();
        }
    }

    if (m_sidebar) {
        m_sidebar->setFolders(m_allFolders);
        m_sidebar->setTags(m_allTags);
        if (m_folderSheet) m_folderSheet->setFolders(m_allFolders);
        if (m_boardSheet) {
            m_boardSheet->setFolders(m_allFolders);
            m_boardSheet->setTags(m_allTags);
        }
        if (m_notebookSheet) {
            m_notebookSheet->setFolders(m_allFolders);
            m_notebookSheet->setTags(m_allTags);
        }
        if (m_viewMode == ViewMode::Folder) {
            m_sidebar->setSelectedFolder(m_currentFolder);
        } else if (m_viewMode == ViewMode::Tag) {
            m_sidebar->setSelectedTag(m_currentTagId);
        } else {
            const int navIdx = (m_viewMode == ViewMode::Favoritos) ? HomeSidebar::NavFavs
                             : (m_viewMode == ViewMode::FoldersRoot) ? HomeSidebar::NavFolders
                             : (m_viewMode == ViewMode::Trash) ? HomeSidebar::NavTrash
                             : (m_viewMode == ViewMode::Store) ? HomeSidebar::NavStore
                             : m_filter.kind == LibraryFilter::Boards ? HomeSidebar::NavBoards
                             : m_filter.kind == LibraryFilter::Notebooks ? HomeSidebar::NavNotebooks
                             : m_filter.kind == LibraryFilter::Pdfs ? HomeSidebar::NavPdfs
                             : HomeSidebar::NavDocs;
            m_sidebar->setSelectedFilter(navIdx);
        }
        m_sidebar->setDraftVisible(LibraryStore::hasRecoverableDraft());
    }
    const QVector<NotebookMeta> allDocs = LibraryStore::listAllNotebooksRecursive();
    if (m_sidebar) {
        QHash<QString, int> byTag, byFolder;
        int boards = 0, notebooks = 0, pdfs = 0, favorites = 0;
        for (const NotebookMeta& d : allDocs) {
            ++byFolder[d.folderRelativePath];
            favorites += LibraryStore::isDocumentFavorite(d.path);
            if (d.hasPdf) ++pdfs;
            else if (d.pageFormat == PageFormat::Infinite) ++boards;
            else ++notebooks;
            for (const QString& id : d.tagIds)
                ++byTag[id];
        }
        favorites += int(std::count_if(m_allFolders.cbegin(), m_allFolders.cend(),
                                       [](const FolderMeta& f) { return f.isFavorite; }));
        m_sidebar->setCounts(int(allDocs.size()), favorites, boards, notebooks, pdfs, byTag, byFolder);
    }
    if (m_filterPanel)
        m_filterPanel->setTags(m_allTags);
    if (m_chipsBar)
        m_chipsBar->setTags(m_allTags);

    const HomePalette pal = homePaletteFor(m_dark);
    const bool showDates = readAppSetting(QStringLiteral("home/showDates"), true).toBool();
    const QVector<TrashEntry> trash = LibraryStore::listTrash();
    if (m_sidebar)
        m_sidebar->setTrashCount(int(trash.size()));

    clearGroupLabels();
    filterStore();
    if (m_viewMode == ViewMode::Store) {
        m_selectedKeys.clear();
        updateHeaderAndEmptyState();
        relayoutGrid();
        return;
    }

    if (m_viewMode == ViewMode::Trash) {
        QVector<TrashEntry> sortedTrash = trash;
        if (m_filter.sort == LibraryFilter::Name) {
            std::stable_sort(sortedTrash.begin(), sortedTrash.end(), [](const TrashEntry& a, const TrashEntry& b) {
                return QString::localeAwareCompare(a.name, b.name) < 0;
            });
        }
        // Precargar metadatos de papelera en O(N) por directorio contenedor en vez de O(N²).
        QStringList docHolders;
        QStringList folderHolders;
        QSet<QString> seenDocHolders;
        QSet<QString> seenFolderHolders;
        for (const TrashEntry& entry : sortedTrash) {
            const QString holder = QDir::cleanPath(QFileInfo(entry.itemPath).absolutePath());
            if (holder.isEmpty())
                continue;
            if (entry.isFolder) {
                if (!seenFolderHolders.contains(holder)) {
                    seenFolderHolders.insert(holder);
                    folderHolders.append(holder);
                }
            } else if (!seenDocHolders.contains(holder)) {
                seenDocHolders.insert(holder);
                docHolders.append(holder);
            }
        }
        QHash<QString, NotebookMeta> docByPath;
        if (!docHolders.isEmpty()) {
            const QVector<NotebookMeta> metas = LibraryStore::listNotebooksInDirectories(docHolders, QString());
            docByPath.reserve(metas.size());
            for (const NotebookMeta& m : metas)
                docByPath.insert(QDir::cleanPath(QFileInfo(m.path).absoluteFilePath()), m);
        }
        QHash<QString, FolderMeta> folderByPath;
        if (!folderHolders.isEmpty()) {
            const QVector<FolderMeta> folders = LibraryStore::listFoldersInDirectories(folderHolders, QString());
            folderByPath.reserve(folders.size());
            for (const FolderMeta& f : folders)
                folderByPath.insert(QDir::cleanPath(QFileInfo(f.absolutePath).absoluteFilePath()), f);
        }

        QSet<QString> validTrash;
        m_trashCards.reserve(sortedTrash.size());
        for (const TrashEntry& entry : sortedTrash) {
            const QString cleanItem = QDir::cleanPath(QFileInfo(entry.itemPath).absoluteFilePath());
            std::optional<NotebookMeta> preDoc;
            std::optional<FolderMeta> preFolder;
            if (entry.isFolder) {
                if (auto it = folderByPath.constFind(cleanItem); it != folderByPath.constEnd())
                    preFolder = *it;
            } else {
                if (auto it = docByPath.constFind(cleanItem); it != docByPath.constEnd())
                    preDoc = *it;
            }
            auto* tc = new TrashCard(entry, preDoc, preFolder, m_gridContent);
            tc->setPalette(pal, m_dark);
            tc->setShowDetail(showDates);
            tc->setPicking(m_selecting);
            const QString tkey = keyForCard(tc);
            validTrash.insert(tkey);
            tc->setSelected(m_selectedKeys.contains(tkey));
            connect(tc, &ObjectCard::selectionClicked, this, &HomeScreen::handleCardSelectionClick);
            const QPointer<TrashCard> guard(tc);
            connect(tc, &ObjectCard::menuRequested, this, [this, guard](const QPoint& pos) {
                if (guard) showTrashMenu(guard.data(), pos);
            });
            connect(tc, &TrashCard::restoreRequested, this, &HomeScreen::restoreFromTrash);
            connect(tc, &TrashCard::restorePromptRequested, this, &HomeScreen::promptRestoreFromTrash);
            connect(tc, &TrashCard::deleteForeverRequested, this, &HomeScreen::deleteForever);
            m_trashCards.append(tc);
        }
        m_selectedKeys.intersect(validTrash);
        applySearchFilter(m_header ? m_header->searchText() : QString());
        syncCardSelectionVisuals();
        return;
    }

    const bool searching = isSearching();
    const QString needle = searching ? m_header->searchText().trimmed() : QString();
    const bool scoped = searchIsScoped();
    const QString scopePrefix = m_currentFolder + QLatin1Char('/');
    auto inScope = [&](const QString& rel) {
        return !scoped || rel == m_currentFolder || rel.startsWith(scopePrefix);
    };
    auto pathLabel = [](const QString& rel) {
        return rel.isEmpty() ? QStringLiteral("Documentos")
                             : QString(rel).replace(QLatin1Char('/'), QStringLiteral(" › "));
    };
    m_noDocuments = allDocs.isEmpty();
    m_libraryEmpty = m_noDocuments && m_allFolders.isEmpty();

    QVector<FolderMeta> folders;
    QVector<NotebookMeta> visibleDocs;

    if (searching) {
        if (m_filter.acceptsFolders()) {
            for (const FolderMeta& fm : m_allFolders) {
                if (fm.relativePath != m_currentFolder && inScope(fm.relativePath) &&
                    fm.name.contains(needle, Qt::CaseInsensitive))
                    folders.append(fm);
            }
        }
        for (const NotebookMeta& meta : allDocs) {
            if (inScope(meta.folderRelativePath) && meta.title.contains(needle, Qt::CaseInsensitive))
                visibleDocs.append(meta);
        }
    } else if (m_viewMode == ViewMode::Favoritos) {
        const QStringList favKeys = LibraryStore::favoriteKeys();
        QHash<QString, FolderMeta> folderByRel;
        for (const FolderMeta& fm : m_allFolders)
            folderByRel.insert(fm.relativePath, fm);
        QHash<QString, NotebookMeta> docByKey;
        for (const NotebookMeta& nm : allDocs)
            docByKey.insert(keyForDoc(nm.path), nm);

        for (const QString& k : favKeys) {
            if (k.startsWith(QLatin1String("folder:"))) {
                const QString rel = k.mid(7);
                if (folderByRel.contains(rel) && m_filter.acceptsFolders())
                    folders.append(folderByRel.value(rel));
            } else if (k.startsWith(QLatin1String("doc:"))) {
                const QString relDoc = k.mid(4);
                for (const NotebookMeta& nm : allDocs) {
                    const QString expectedRel = nm.folderRelativePath.isEmpty()
                        ? QFileInfo(nm.path).fileName()
                        : (nm.folderRelativePath + QLatin1Char('/') + QFileInfo(nm.path).fileName());
                    if (expectedRel == relDoc) {
                        visibleDocs.append(nm);
                        break;
                    }
                }
            }
        }
    } else if (m_viewMode == ViewMode::FoldersRoot) {
        if (m_filter.acceptsFolders())
            folders = LibraryStore::listFolders(QString());
    } else if (m_viewMode == ViewMode::Folder) {
        if (m_filter.acceptsFolders())
            folders = LibraryStore::listFolders(m_currentFolder);
        visibleDocs = LibraryStore::listNotebooks(m_currentFolder);
    } else if (m_viewMode == ViewMode::Tag) {
        for (const NotebookMeta& nm : allDocs) {
            if (nm.tagIds.contains(m_currentTagId))
                visibleDocs.append(nm);
        }
    } else {
        // ViewMode::Todos (Propuesta 1 aprobada: Documentos muestra archivos;
        // si el usuario activa filtro "Solo carpetas", muestra todas las carpetas).
        if (m_filter.kind == LibraryFilter::Folders && m_filter.acceptsFolders())
            folders = m_allFolders;
        visibleDocs = allDocs;
    }

    if (m_viewMode != ViewMode::Favoritos && m_filter.sort == LibraryFilter::Name) {
        std::stable_sort(folders.begin(), folders.end(), [](const FolderMeta& a, const FolderMeta& b) {
            return QString::localeAwareCompare(a.name, b.name) < 0;
        });
    }

    visibleDocs.erase(std::remove_if(visibleDocs.begin(), visibleDocs.end(),
                                     [this](const NotebookMeta& m) { return !m_filter.acceptsDocument(m); }),
                      visibleDocs.end());
    if (m_viewMode != ViewMode::Favoritos || m_filter.sort != LibraryFilter::Recent)
        sortDocuments(visibleDocs, m_filter.sort);

    // Las tres primeras hojas de cada carpeta visible.
    QHash<QString, QVector<QImage>> sheets;
    if (!folders.isEmpty())
        sheets = folderSheets(allDocs, folders);

    QSet<QString> validKeys;
    for (const FolderMeta& fm : folders) {
        auto* fc = new FolderCard(fm, m_gridContent);
        fc->setPalette(pal, m_dark);
        fc->setShowDetail(showDates);
        fc->setFavoriteBadge(m_viewMode == ViewMode::Favoritos || fm.isFavorite);
        fc->setFavoriteButton(true);
        fc->setSheets(sheets.value(fm.relativePath));
        fc->setPicking(m_selecting);
        connect(fc, &ObjectCard::favoriteToggled, this, &HomeScreen::toggleFavoriteForCard);
        fc->setHidden(false);
        const QString fkey = keyForFolder(fm.relativePath);
        validKeys.insert(fkey);
        if (m_selectedKeys.contains(fkey))
            fc->setSelected(true);
        if (searching) {
            fc->setHighlight(needle);
            const QString parentRel = QFileInfo(fm.relativePath).path();
            fc->setDetailOverride(pathLabel(parentRel == QLatin1String(".") ? QString() : parentRel));
        } else if (m_viewMode == ViewMode::Favoritos) {
            const QString parentRel = QFileInfo(fm.relativePath).path();
            fc->setDetailOverride(pathLabel(parentRel == QLatin1String(".") ? QString() : parentRel));
        }
        connect(fc, &FolderCard::openRequested, this, [this](const QString& rel) {
            if (m_header)
                m_header->closeSearch();
            openFolder(rel, true);
        });
        const QPointer<FolderCard> guard(fc);
        connect(fc, &ObjectCard::menuRequested, this, [this, guard](const QPoint& pos) {
            if (guard) cardMenu(guard.data(), pos);
        });
        connect(fc, &ObjectCard::selectionClicked, this, &HomeScreen::handleCardSelectionClick);
        connect(fc, &ObjectCard::dragStarted, this, &HomeScreen::startInternalDrag);
        connect(fc, &ObjectCard::renameCommitted, this, [this, guard, rel = fm.relativePath](const QString& name) {
            QTimer::singleShot(0, this, [this, guard, rel, name] { renameFolderTo(rel, name, guard.data()); });
        });
        m_folderCards.append(fc);
        if (!m_justCreatedFolderRel.isEmpty() && fm.relativePath == m_justCreatedFolderRel) {
            m_justCreatedFolderRel.clear();
            QTimer::singleShot(0, fc, [guard] {
                if (guard)
                    guard->playPopIn();
            });
        }
    }

    for (const NotebookMeta& meta : visibleDocs) {
        auto* card = new NotebookCard(meta, m_gridContent);
        card->setPalette(pal, m_dark);
        card->setShowDetail(showDates);
        card->setFavoriteBadge(m_viewMode == ViewMode::Favoritos || meta.isFavorite);
        card->setFavoriteButton(true);
        card->setPicking(m_selecting);
        QVector<QColor> dots;
        for (const TagInfo& t : std::as_const(m_allTags))
            if (meta.tagIds.contains(t.id))
                dots.append(tokens::folderColor(t.colorIndex).body2);
        card->setDots(dots);
        connect(card, &ObjectCard::favoriteToggled, this, &HomeScreen::toggleFavoriteForCard);
        const QString dkey = keyForDoc(meta.path);
        validKeys.insert(dkey);
        if (m_selectedKeys.contains(dkey))
            card->setSelected(true);
        if (searching || m_viewMode == ViewMode::Favoritos || m_viewMode == ViewMode::Tag)
            card->setDetailOverride(pathLabel(meta.folderRelativePath));
        if (searching)
            card->setHighlight(needle);
        connect(card, &NotebookCard::openRequested, this, [this](const QString& path) {
            emit openNotebookRequested(path);
        });
        const QPointer<NotebookCard> guard(card);
        connect(card, &ObjectCard::menuRequested, this, [this, guard](const QPoint& pos) {
            if (guard) cardMenu(guard.data(), pos);
        });
        connect(card, &ObjectCard::selectionClicked, this, &HomeScreen::handleCardSelectionClick);
        connect(card, &ObjectCard::dragStarted, this, &HomeScreen::startInternalDrag);
        connect(card, &ObjectCard::renameCommitted, this, [this, guard, path = meta.path](const QString& name) {
            QTimer::singleShot(0, this, [this, guard, path, name] { renameNotebookTo(path, name, guard.data()); });
        });
        m_cards.append(card);
    }
    m_selectedKeys.intersect(validKeys);

    if (searching) {
        if (!m_folderCards.isEmpty())
            m_groupLabels.append(new ResultGroupLabel(QStringLiteral("Carpetas"), m_gridContent));
        if (!m_cards.isEmpty())
            m_groupLabels.append(new ResultGroupLabel(QStringLiteral("Documentos"), m_gridContent));
    } else if (m_viewMode == ViewMode::Folder && !m_folderCards.isEmpty() && !m_cards.isEmpty()) {
        m_groupLabels.append(new ResultGroupLabel(QStringLiteral("Carpetas"), m_gridContent));
        m_groupLabels.append(new ResultGroupLabel(QStringLiteral("Documentos"), m_gridContent));
    }
    for (ResultGroupLabel* gl : m_groupLabels) {
        gl->applyTheme(pal);
        gl->show();
    }

    applySearchFilter(m_header ? m_header->searchText() : QString());
    syncCardSelectionVisuals();
}

void HomeScreen::selectFilter(int index) {
    setSelecting(false);
    m_currentFolder.clear();
    m_currentTagId.clear();
    m_searchWhole = false;
    if (index == HomeSidebar::NavTrash)
        m_viewMode = ViewMode::Trash;
    else if (index == HomeSidebar::NavFavs)
        m_viewMode = ViewMode::Favoritos;
    else if (index == HomeSidebar::NavFolders)
        m_viewMode = ViewMode::FoldersRoot;
    else if (index == HomeSidebar::NavStore) {
        m_viewMode = ViewMode::Store;
        StoreCatalog::instance().refreshCatalog();
    }
    else
        m_viewMode = ViewMode::Todos;
    m_filter.kind = index == HomeSidebar::NavBoards ? LibraryFilter::Boards
                  : index == HomeSidebar::NavNotebooks ? LibraryFilter::Notebooks
                  : index == HomeSidebar::NavPdfs ? LibraryFilter::Pdfs : LibraryFilter::AllKinds;
    refreshLibrary();
}

void HomeScreen::runAnimatedFolderTransition(const std::function<void()>& applyState) {
    if (!m_scroll || !m_scroll->viewport()->isVisible()) {
        applyState();
        return;
    }
    QWidget* vp = m_scroll->viewport();
    const QPixmap oldGrid = vp->grab();
    applyState();
    m_gridContent->resize(vp->width(), std::max(vp->height(), m_gridContent->minimumHeight()));
    relayoutGrid();
    const QPixmap newGrid = vp->grab();

    const QRect gridRect(vp->mapTo(this, QPoint(0, 0)), vp->size());
    FolderZoomOverlay::play(this, oldGrid, newGrid, gridRect, homePaletteFor(m_dark).bg);
}

void HomeScreen::openFolder(const QString& relativePath, bool animated) {
    setSelecting(false);
    const QString norm = LibraryStore::normalizeRelativeFolder(relativePath);
    if (norm.isEmpty()) {
        if (animated && m_viewMode == ViewMode::Folder) {
            runAnimatedFolderTransition([this] {
                m_viewMode = ViewMode::FoldersRoot;
                m_currentFolder.clear();
                m_currentTagId.clear();
                m_searchWhole = false;
                refreshLibrary();
            });
            return;
        }
        selectFilter(HomeSidebar::NavDocs);
        return;
    }

    auto apply = [this, norm] {
        m_viewMode = ViewMode::Folder;
        m_filter.kind = LibraryFilter::AllKinds;
        m_currentFolder = norm;
        m_currentTagId.clear();
        m_searchWhole = false;
        refreshLibrary();
    };
    if (animated && isVisible())
        runAnimatedFolderTransition(apply);
    else
        apply();
}

void HomeScreen::openTag(const QString& tagId) {
    setSelecting(false);
    m_viewMode = ViewMode::Tag;
    m_filter.kind = LibraryFilter::AllKinds;
    m_currentTagId = tagId;
    m_currentFolder.clear();
    m_searchWhole = false;
    refreshLibrary();
}

bool HomeScreen::isSearching() const {
    return m_header && m_viewMode != ViewMode::Trash && m_viewMode != ViewMode::Store && !m_header->searchText().trimmed().isEmpty();
}

bool HomeScreen::searchIsScoped() const {
    return m_viewMode == ViewMode::Folder && !m_searchWhole;
}

void HomeScreen::onSearchTextChanged(const QString& text) {
    if (m_viewMode == ViewMode::Trash) {
        applySearchFilter(text);
        return;
    }
    if (text.trimmed().isEmpty())
        m_searchWhole = false;
    refreshLibrary();
}

void HomeScreen::setLibraryFilter(const LibraryFilter& filter) {
    if (filter.sort != m_filter.sort)
        LibraryFilter::saveSort(filter.sort);
    m_filter = filter;
    refreshLibrary();
}

void HomeScreen::syncStoreCardsStatus() {
    auto& store = StoreCatalog::instance();
    for (StoreCard* card : std::as_const(m_storeCards)) {
        if (!card)
            continue;
        const QString id = card->packId();
        card->setStatus(store.isInstalled(id), store.isDownloading(id), store.downloadProgress(id));
    }
}

// Muestra la Tienda conectada a GitHub según la categoría y lo que se busca.
void HomeScreen::filterStore() {
    const bool open = m_viewMode == ViewMode::Store;
    if (!open) {
        if (m_storeCategories)
            m_storeCategories->hide();
        for (StoreCard* card : std::as_const(m_storeCards))
            if (card) card->hide();
        return;
    }

    auto& store = StoreCatalog::instance();
    const QVector<StorePackInfo>& packs = store.packs();
    QStringList ids;
    ids.reserve(packs.size());
    for (const StorePackInfo& p : packs)
        ids.append(p.id);
    const QString catalogKey = ids.join(QLatin1Char(','));

    if (catalogKey != m_storeCatalogKey || (open && !packs.isEmpty() && !m_storeCategories)) {
        m_storeCatalogKey = catalogKey;
        if (m_storeCategories) {
            m_storeCategories->hide();
            m_storeCategories->deleteLater();
            m_storeCategories = nullptr;
        }
        for (StoreCard* old : std::as_const(m_storeCards)) {
            if (old) {
                old->hide();
                old->deleteLater();
            }
        }
        m_storeCards.clear();
        m_storeCategoryNames.clear();

        if (!packs.isEmpty()) {
            const HomePalette pal = homePaletteFor(m_dark);
            for (const StorePackInfo& p : packs) {
                if (!m_storeCategoryNames.contains(p.category))
                    m_storeCategoryNames.append(p.category);
            }
            QStringList tabNames{QStringLiteral("Todas")};
            tabNames.append(m_storeCategoryNames);
            m_storeCategories = new SegControl(tabNames, m_gridContent);
            m_storeCategories->setUnder(pal.bg);
            m_storeCategories->setDark(m_dark);
            connect(m_storeCategories, &SegControl::picked, this, &HomeScreen::refreshLibrary);

            for (const StorePackInfo& pack : packs) {
                auto* card = new StoreCard(pack, m_gridContent);
                card->setPalette(pal, m_dark);
                card->setStatus(store.isInstalled(pack.id), store.isDownloading(pack.id), store.downloadProgress(pack.id));
                connect(card, &StoreCard::picked, this, [this](const QString& packId) {
                    auto& cat = StoreCatalog::instance();
                    if (cat.isDownloading(packId))
                        return;
                    if (!cat.isInstalled(packId)) {
                        cat.downloadPack(packId);
                        return;
                    }
                    const auto info = cat.findPack(packId);
                    const QString title = info ? info->name : packId;
                    m_confirm->ask(QStringLiteral("¿Quitar «%1»?").arg(title),
                                   QStringLiteral("Se eliminará de este equipo. Puedes volver a descargarlo cuando quieras."),
                                   QStringLiteral("Quitar"),
                                   [packId] { StoreCatalog::instance().removePack(packId); },
                                   true);
                });
                m_storeCards.append(card);
            }
        }
    } else {
        syncStoreCardsStatus();
    }

    if (!m_storeCategories)
        return;
    m_storeCategories->setVisible(open);
    const int picked = m_storeCategories->current() - 1;
    const QString category = (picked >= 0 && picked < m_storeCategoryNames.size()) ? m_storeCategoryNames.at(picked) : QString();
    const QString needle = m_header ? m_header->searchText().trimmed() : QString();
    for (StoreCard* card : std::as_const(m_storeCards)) {
        if (!card)
            continue;
        card->setVisible(open && (category.isEmpty() || card->category() == category)
                         && card->displayName().contains(needle, Qt::CaseInsensitive));
    }
}

void HomeScreen::openFilterPanel() {
    if (!m_filterPanel || !m_header)
        return;
    if (m_filterPanel->isVisible()) {
        m_filterPanel->closePanel();
        return;
    }
    m_filterPanel->setTags(m_allTags);
    const QRect r = m_header->top()->sortButton();
    m_filterPanel->popup(QRect(m_header->top()->mapTo(this, r.topLeft()), r.size()), m_filter, m_viewMode == ViewMode::Todos);
}

void HomeScreen::openFirstResult() {
    if (!m_folderCards.isEmpty())
        m_folderCards.first()->open();
    else if (!m_cards.isEmpty())
        m_cards.first()->open();
}

void HomeScreen::clearGroupLabels() {
    for (ResultGroupLabel* gl : m_groupLabels) {
        if (gl) { gl->hide(); gl->deleteLater(); }
    }
    m_groupLabels.clear();
}

void HomeScreen::applySearchFilter(const QString& text) {
    const QString needle = m_viewMode == ViewMode::Trash ? text.trimmed() : QString();
    for (TrashCard* tc : m_trashCards) {
        if (tc)
            tc->setHidden(!tc->matchesSearch(needle));
    }
    for (NotebookCard* card : m_cards) {
        if (card)
            card->setHidden(false);
    }
    updateHeaderAndEmptyState();
    relayoutGrid();
}

void HomeScreen::updateHeaderAndEmptyState() {
    int visibleFolders = 0;
    for (const FolderCard* fc : m_folderCards) {
        if (fc && !fc->isHidden()) ++visibleFolders;
    }
    int visibleDocs = 0;
    for (const NotebookCard* card : m_cards) {
        if (card && !card->isHidden()) ++visibleDocs;
    }
    for (const TrashCard* tc : m_trashCards) {
        if (tc && !tc->isHidden()) ++visibleDocs;
    }
    visibleDocs += int(m_importingCards.size());
    for (const StoreCard* card : m_storeCards)
        visibleDocs += !card->isHidden();
    const int totalVisible = visibleFolders + visibleDocs;
    if (m_header) {
        if (m_viewMode == ViewMode::Folder) {
            m_header->setFolderBreadcrumb(m_currentFolder);
        } else if (m_viewMode == ViewMode::Tag) {
            for (const TagInfo& t : std::as_const(m_allTags))
                if (t.id == m_currentTagId)
                    m_header->setTagTitle(t.name, tokens::folderColor(t.colorIndex).body2);
        } else {
            m_header->setSectionTitle(m_viewMode == ViewMode::Favoritos     ? QStringLiteral("Favoritos")
                                      : m_viewMode == ViewMode::FoldersRoot ? QStringLiteral("Carpetas")
                                      : m_viewMode == ViewMode::Trash       ? QStringLiteral("Papelera")
                                      : m_viewMode == ViewMode::Store       ? QStringLiteral("Tienda")
                                      : m_filter.kind == LibraryFilter::Boards ? QStringLiteral("Pizarras")
                                      : m_filter.kind == LibraryFilter::Notebooks ? QStringLiteral("Cuadernos")
                                      : m_filter.kind == LibraryFilter::Pdfs ? QStringLiteral("PDF")
                                                                            : QStringLiteral("Documentos"));
        }

        const bool docsView = m_viewMode == ViewMode::Todos;
        m_header->setActions(m_viewMode == ViewMode::Trash,
                             m_viewMode == ViewMode::Tag || m_viewMode == ViewMode::Folder,
                             totalVisible > 0, m_selecting);
        m_header->top()->setFiltersVisible(docsView);
        m_header->top()->setSortVisible(m_viewMode != ViewMode::Store);
        m_header->top()->setFilter(m_filter.kind == LibraryFilter::Folders ? -1 : m_filter.kind,
                                   LibraryFilter::sortLabel(m_filter.sort));
        m_header->setSearchScope(isSearching() && searchIsScoped() ? QFileInfo(m_currentFolder).fileName() : QString());
    }
    if (m_chipsBar) {
        m_chipsBar->setFilter(m_filter, m_viewMode == ViewMode::Todos);
        m_chipsBar->setVisible(m_viewMode != ViewMode::Trash && m_viewMode != ViewMode::Store && m_chipsBar->hasChips());
    }
    configureEmptyState(totalVisible);
}

void HomeScreen::configureEmptyState(int totalVisible) {
    if (!m_emptyState)
        return;
    const bool firstRun = totalVisible == 0 && m_libraryEmpty && m_viewMode == ViewMode::Todos && !isSearching();
    if (m_firstRunHint) {
        m_firstRunHint->setVisible(firstRun);
        if (firstRun)
            QTimer::singleShot(0, this, &HomeScreen::placeFirstRunHint);
    }
    m_emptyState->setHidden(totalVisible != 0);
    if (totalVisible != 0)
        return;

    if (m_viewMode == ViewMode::Store) {
        if (isSearching()) {
            m_emptyState->setContent(QStringLiteral("search"),
                                     QStringLiteral("Sin resultados para «%1»").arg(m_header->searchText().trimmed()),
                                     QStringLiteral("Prueba con otra palabra o mira en «Todas»."));
        } else if (StoreCatalog::instance().isLoading()) {
            m_emptyState->setContent(QStringLiteral("search"),
                                     QStringLiteral("Cargando Tienda…"),
                                     QStringLiteral("Conectando con GitHub."));
        } else {
            const QString err = StoreCatalog::instance().lastError();
            m_emptyState->setContent(QStringLiteral("search"),
                                     err.isEmpty() ? QStringLiteral("Tienda vacía por ahora")
                                                   : QStringLiteral("No se pudo cargar la Tienda"),
                                     err.isEmpty() ? QStringLiteral("No hay paquetes publicados en este momento.") : err,
                                     {{QStringLiteral("Reintentar"), [] { StoreCatalog::instance().refreshCatalog(true); }}});
        }
        return;
    }

    const bool filtered = m_filter.activeCount() > 0;
    auto clearFilter = [this] {
        LibraryFilter clean;
        clean.sort = m_filter.sort;
        setLibraryFilter(clean);
    };
    const QString folderName = QFileInfo(m_currentFolder).fileName().toHtmlEscaped();
    // Sin ningún documento, quizá los de antes siguen en la tableta (ver recoverNotebooks).
    QVector<EmptyStateView::Action> recover;
#ifdef Q_OS_ANDROID
    if (m_noDocuments)
        recover.append({QStringLiteral("Recuperar mis cuadernos"), [this] { recoverNotebooks(); }});
#endif
    const QString recoverHint = QStringLiteral("¿Ya usabas Finily? Recupera lo tuyo y toca «Usar esta carpeta».");
    if (isSearching()) {
        const QString q = m_header->searchText().trimmed();
        QStringList limits;
        if (searchIsScoped())
            limits << QStringLiteral("solo en <b>%1</b>").arg(folderName);
        if (m_filter.kind != LibraryFilter::AllKinds)
            limits << QStringLiteral("solo %1").arg(LibraryFilter::kindLabel(m_filter.kind).toLower());
        if (m_filter.date != LibraryFilter::AnyDate)
            limits << LibraryFilter::dateLabel(m_filter.date).toLower();
        if (m_filter.size != LibraryFilter::AnySize)
            limits << LibraryFilter::sizeLabel(m_filter.size);
        if (m_filter.pages != LibraryFilter::AnyPages)
            limits << QStringLiteral("con páginas: %1").arg(LibraryFilter::pagesLabel(m_filter.pages).toLower());
        QVector<EmptyStateView::Action> acts;
        if (searchIsScoped())
            acts.append({QStringLiteral("Buscar en toda la biblioteca"), [this] {
                             m_searchWhole = true;
                             refreshLibrary();
                         }});
        if (filtered)
            acts.append({QStringLiteral("Quitar filtro"), clearFilter});
        m_emptyState->setContent(
            QStringLiteral("search"), QStringLiteral("Sin resultados para «%1»").arg(q),
            limits.isEmpty() ? QStringLiteral("Prueba con otra palabra o revisa cómo está escrita.")
                             : QStringLiteral("Estás buscando %1.").arg(limits.join(QStringLiteral(" y "))),
            acts);
    } else if (m_viewMode == ViewMode::Trash) {
        const int days = LibraryStore::trashRetentionDays();
        const QString msg = days > 0
            ? QStringLiteral("Lo que elimines se queda aquí %1 días.").arg(days)
            : QStringLiteral("Lo que elimines se queda aquí hasta que la vacíes.");
        m_emptyState->setContent(QStringLiteral("trash"), QStringLiteral("La papelera está vacía"), msg);
    } else if (m_viewMode == ViewMode::Favoritos) {
        m_emptyState->setContent(
            QStringLiteral("star"), QStringLiteral("Aún no tienes favoritos"),
            shortcuts::kKeyboard
                ? QStringLiteral("Toca la estrella de una hoja, o pulsa <kbd>Ctrl B</kbd> sobre ella, para tenerla siempre aquí.")
                : QStringLiteral("Toca la estrella de una hoja para tenerla siempre aquí."));
    } else if (m_viewMode == ViewMode::Tag) {
        TagInfo current;
        for (const TagInfo& t : m_allTags) {
            if (t.id == m_currentTagId) {
                current = t;
                break;
            }
        }
        m_emptyState->setContent(
            QStringLiteral("tag"),
            QStringLiteral("Nada con «%1» todavía").arg(current.name.toHtmlEscaped()),
            QStringLiteral("Arrastra una hoja hasta la etiqueta para añadirla, o bórrala si ya no la usas."),
            {{QStringLiteral("Borrar etiqueta"), [this, current] { deleteTagWithUndo(current); },
              QStringLiteral("trash"), true}});
    } else if (filtered) {
        m_emptyState->setContent(QStringLiteral("search"), QStringLiteral("Nada coincide con el filtro"),
                                 QStringLiteral("Ningún elemento de esta vista cumple lo que elegiste."),
                                 {{QStringLiteral("Quitar filtro"), clearFilter}});
    } else if (m_viewMode == ViewMode::Folder) {
        m_emptyState->setContent(
            QStringLiteral("folder"), QStringLiteral("%1 está vacía").arg(QFileInfo(m_currentFolder).fileName()),
            QStringLiteral("Arrastra documentos hasta aquí o usa <b>+&nbsp;Nuevo</b>: lo que crees se guardará en esta carpeta."),
            recover);
    } else if (m_viewMode == ViewMode::FoldersRoot) {
        m_emptyState->setContent(
            QStringLiteral("folder"), QStringLiteral("Aún no tienes carpetas"),
            QStringLiteral("Crea una con <b>+</b>, junto a Carpetas, para ordenar tus pizarras y cuadernos."));
    } else if (firstRun) {
        m_emptyState->setContent(QStringLiteral("library"), QStringLiteral("Tu biblioteca está lista"),
                                 shortcuts::kKeyboard
                                     ? QStringLiteral("Crea tu primera pizarra o cuaderno con <b>+&nbsp;Nuevo</b>, abre una nota "
                                                      "rápida con <kbd>Ctrl&nbsp;N</kbd> o suelta aquí un PDF.")
                                     : QStringLiteral("Crea tu primera pizarra o cuaderno con <b>+&nbsp;Nuevo</b>. ") + recoverHint,
                                 recover);
    } else {
        m_emptyState->setContent(QStringLiteral("library"), QStringLiteral("No hay documentos aquí"),
                                 recover.isEmpty() ? QStringLiteral("Lo que abras o crees con <b>+&nbsp;Nuevo</b> aparecerá en esta vista.")
                                                   : recoverHint,
                                 recover);
    }
}

void HomeScreen::relayoutGrid() {
    if (!m_gridContent || !m_scroll)
        return;
    constexpr int gap = 20;
    constexpr int rowGap = 26;
    const int contentWidth = m_scroll->width() - 24; // hueco fijo para la barra de desplazamiento
    const int count = std::max(1, (contentWidth + gap) / 234);
    const int tileW = (contentWidth - (count - 1) * gap) / count;
    const int tileH = qRound(tileW * 11.0 / 16) + 51;
    int top = 10;
    if (m_viewMode == ViewMode::Store && m_storeCategories && !m_storeCategories->isHidden()) {
        m_storeCategories->setGeometry(0, top, std::min(contentWidth, 720), m_storeCategories->height());
        top += m_storeCategories->height() + 20;
    }
    if (!m_chipsBar->isHidden()) {
        m_chipsBar->setGeometry(0, top, std::max(0, contentWidth), m_chipsBar->height());
        top += m_chipsBar->height() + 10;
    }

    struct Section {
        ResultGroupLabel* label = nullptr;
        QList<QWidget*> items;
    };
    QVector<Section> sections;
    Section folders, docs;
    for (ImportingCard* ic : m_importingCards) {
        if (ic)
            docs.items.append(ic);
    }
    for (FolderCard* fc : m_folderCards) {
        if (fc && !fc->isHidden())
            folders.items.append(fc);
    }
    for (NotebookCard* card : m_cards) {
        if (card && !card->isHidden())
            docs.items.append(card);
    }
    for (TrashCard* tc : m_trashCards) {
        if (tc && !tc->isHidden())
            docs.items.append(tc);
    }

    const bool foldersFirst = readAppSetting(QStringLiteral("home/foldersFirst"), true).toBool();
    if (!m_groupLabels.isEmpty()) {
        int gi = 0;
        if (!folders.items.isEmpty()) folders.label = m_groupLabels.value(gi++);
        if (!docs.items.isEmpty()) docs.label = m_groupLabels.value(gi++);
        if (foldersFirst || isSearching())
            sections << folders << docs;
        else
            sections << docs << folders;
    } else {
        Section unified;
        if (foldersFirst) {
            unified.items = folders.items;
            unified.items.append(docs.items);
        } else {
            unified.items = docs.items;
            unified.items.append(folders.items);
        }
        sections << unified;
    }
    int y = top;
    qDeleteAll(m_dateLabels);
    m_dateLabels.clear();
    const auto heading = [&](const QString& title) {
        if (y > top)
            y += 9;
        auto* label = new ResultGroupLabel(title, m_gridContent);
        label->applyTheme(homePaletteFor(m_dark));
        label->setGeometry(0, y, contentWidth, label->height());
        label->show();
        m_dateLabels.append(label);
        y += 40;
    };
    if (m_viewMode == ViewMode::Store) {
        for (const QString& category : std::as_const(m_storeCategoryNames)) {
            int i = 0;
            for (StoreCard* card : std::as_const(m_storeCards)) {
                if (!card || card->isHidden() || card->category() != category)
                    continue;
                if (i == 0)
                    heading(category);
                card->setGeometry((i % count) * (tileW + gap), y + (i / count) * (tileH + rowGap), tileW, tileH);
                ++i;
            }
            if (i > 0)
                y += (i + count - 1) / count * (tileH + rowGap);
        }
        sections.clear();
    }
    const bool groupDates = folders.items.isEmpty() && m_importingCards.isEmpty()
        && m_viewMode != ViewMode::Trash && !isSearching() && m_filter.sort != LibraryFilter::Name
        && m_filter.sort != LibraryFilter::Largest;
    bool newNote = false;
    if (groupDates && !m_cards.isEmpty()) {
        QList<QWidget*>& cards = sections.first().items;
        if (m_viewMode == ViewMode::Todos && !m_selecting && m_filter.kind == LibraryFilter::AllKinds
            && m_filter.sort == LibraryFilter::Recent) {
            heading(QStringLiteral("Recientes"));
            const int recent = std::min(int(cards.size()), 2 * count - 1);
            const auto place = [&](QWidget* item, int i) {
                item->setGeometry((i % count) * (tileW + gap), y + (i / count) * (tileH + rowGap), tileW, tileH);
            };
            place(m_newNote, 0);
            for (int i = 1; i <= recent; ++i)
                place(cards.takeFirst(), i);
            y += (recent + count) / count * (tileH + rowGap);
            newNote = true;
        }
        const QLocale spanish(QLocale::Spanish);
        QDate previous;
        int column = 0;
        for (QWidget* item : std::as_const(cards)) {
            const auto* notebook = static_cast<NotebookCard*>(item);
            const QDate date = notebook->meta().modified.date();
            const QDate month(date.year(), date.month(), 1);
            if (!previous.isValid() || previous != month) {
                if (column)
                    y += tileH + rowGap;
                column = 0;
                QString title = spanish.standaloneMonthName(date.month(), QLocale::LongFormat);
                if (!title.isEmpty())
                    title[0] = title[0].toUpper();
                else
                    title = QStringLiteral("Sin fecha");
                if (date.isValid() && date.year() != QDate::currentDate().year())
                    title += QStringLiteral(" %1").arg(date.year());
                heading(title);
                previous = month;
            }
            item->setGeometry(column * (tileW + gap), y, tileW, tileH);
            if (++column == count) {
                column = 0;
                y += tileH + rowGap;
            }
        }
        if (column)
            y += tileH + rowGap;
        sections.clear();
    }
    for (const Section& sec : sections) {
        if (sec.items.isEmpty())
            continue;
        if (sec.label) {
            sec.label->setGeometry(0, y, contentWidth, sec.label->height());
            y += 40;
        }
        for (int i = 0; i < sec.items.size(); ++i) {
            sec.items.at(i)->setGeometry((i % count) * (tileW + gap), y + (i / count) * (tileH + rowGap), tileW, tileH);
            sec.items.at(i)->show();
        }
        y += int((sec.items.size() + count - 1) / count) * (tileH + rowGap) + 9;
    }

    m_newNote->setVisible(newNote);
    m_gridContent->setMinimumHeight(y + 24);
    placeFirstRunHint();
    if (m_emptyState && !m_emptyState->isHidden()) {
        const int h = m_emptyState->preferredHeight();
        // Al girar la tableta, la vista interior aún puede tener el alto anterior.
        const int avail = tabletUi() ? m_scroll->height() : m_scroll->viewport()->height();
        m_emptyState->setGeometry(0, std::max(top + 40, (avail - h) / 2), std::max(0, contentWidth), h);
        m_gridContent->setMinimumHeight(m_emptyState->geometry().bottom() + 24);
    }
}

// La flecha sigue al botón «Nuevo», que se coloca después que la lista.
void HomeScreen::placeFirstRunHint() {
    if (!m_firstRunHint || m_firstRunHint->isHidden())
        return;
    const QRect a = newButtonRect();
    m_firstRunHint->move(a.center().x() - m_firstRunHint->width() + 4, a.bottom() + 6);
    m_firstRunHint->raise();
}

// ------------------------------------------------------------ selección y arrastre

QString HomeScreen::keyForDoc(const QString& absPath) {
    return QStringLiteral("doc:") + absPath;
}

QString HomeScreen::keyForFolder(const QString& relPath) {
    return QStringLiteral("folder:") + relPath;
}

QString HomeScreen::keyForCard(const ObjectCard* card) const {
    if (const auto* fc = qobject_cast<const FolderCard*>(card))
        return keyForFolder(fc->meta().relativePath);
    if (const auto* nc = qobject_cast<const NotebookCard*>(card))
        return keyForDoc(nc->filePath());
    if (const auto* tc = qobject_cast<const TrashCard*>(card))
        return QStringLiteral("trash:") + tc->entry().id;
    return {};
}

QVector<ObjectCard*> HomeScreen::orderedCards() const {
    QVector<ObjectCard*> all;
    for (FolderCard* fc : m_folderCards) {
        if (fc && !fc->isHidden())
            all.append(fc);
    }
    for (NotebookCard* nc : m_cards) {
        if (nc && !nc->isHidden())
            all.append(nc);
    }
    for (TrashCard* tc : m_trashCards) {
        if (tc && !tc->isHidden())
            all.append(tc);
    }
    std::sort(all.begin(), all.end(), [](const ObjectCard* a, const ObjectCard* b) {
        if (a->y() != b->y())
            return a->y() < b->y();
        return a->x() < b->x();
    });
    return all;
}

void HomeScreen::handleCardSelectionClick(ObjectCard* card, Qt::KeyboardModifiers mods) {
    const QString key = keyForCard(card);
    if (key.isEmpty())
        return;
    if (mods & Qt::ShiftModifier) {
        const auto all = orderedCards();
        int fromIdx = -1, toIdx = -1;
        for (int i = 0; i < all.size(); ++i) {
            const QString k = keyForCard(all.at(i));
            if (k == m_lastClickedKey) fromIdx = i;
            if (k == key) toIdx = i;
        }
        if (fromIdx >= 0 && toIdx >= 0) {
            if (fromIdx > toIdx)
                std::swap(fromIdx, toIdx);
            if (!(mods & Qt::ControlModifier))
                m_selectedKeys.clear();
            for (int i = fromIdx; i <= toIdx; ++i)
                m_selectedKeys.insert(keyForCard(all.at(i)));
        } else {
            m_selectedKeys.insert(key);
        }
    } else if (mods & Qt::ControlModifier) {
        if (m_selectedKeys.contains(key))
            m_selectedKeys.remove(key);
        else
            m_selectedKeys.insert(key);
        m_lastClickedKey = key;
    } else {
        m_selectedKeys.clear();
        m_selectedKeys.insert(key);
        m_lastClickedKey = key;
    }
    m_selecting = true;
    updateHeaderAndEmptyState();
    relayoutGrid();
    syncCardSelectionVisuals();
}

void HomeScreen::setSelecting(bool on) {
    if (!on)
        m_selectedKeys.clear();
    if (m_selecting == on)
        return;
    m_selecting = on;
    updateHeaderAndEmptyState();
    relayoutGrid();
    syncCardSelectionVisuals();
}

void HomeScreen::selectAllVisible() {
    if (orderedCards().isEmpty())
        return;
    m_selectedKeys.clear();
    for (ObjectCard* card : orderedCards()) {
        const QString k = keyForCard(card);
        if (!k.isEmpty())
            m_selectedKeys.insert(k);
    }
    m_selecting = true;
    updateHeaderAndEmptyState();
    relayoutGrid();
    syncCardSelectionVisuals();
}

void HomeScreen::syncCardSelectionVisuals() {
    const auto sync = [this](ObjectCard* card) {
        if (!card)
            return;
        card->setPicking(m_selecting);
        card->setSelected(m_selectedKeys.contains(keyForCard(card)));
    };
    for (FolderCard* fc : m_folderCards)
        sync(fc);
    for (NotebookCard* nc : m_cards)
        sync(nc);
    for (TrashCard* tc : m_trashCards)
        sync(tc);
    if (!m_selectionBar || !m_scroll)
        return;
    bool overlayOpen = (m_menu && m_menu->isVisible()) || (m_confirm && m_confirm->isVisible());
    if (!overlayOpen) {
        for (auto* sheet : findChildren<GlassSheet*>(QString(), Qt::FindDirectChildrenOnly)) {
            if (sheet->isVisible()) {
                overlayOpen = true;
                break;
            }
        }
    }
    if (m_selecting && !overlayOpen) {
        const QPoint tl = m_scroll->mapTo(this, QPoint(0, 0));
        m_selectionBar->showFor(int(m_selectedKeys.size()), m_viewMode == ViewMode::Trash,
                                QRect(tl.x(), 0, m_scroll->width(), height()));
    } else {
        m_selectionBar->hide();
    }
}

void HomeScreen::startInternalDrag(ObjectCard* sourceCard, const QPoint& globalPos) {
    if (!sourceCard || m_viewMode == ViewMode::Trash)
        return;
    const QString sourceKey = keyForCard(sourceCard);
    if (sourceKey.isEmpty())
        return;

    m_dragDocPaths.clear();
    m_dragFolderRels.clear();
    if (m_selectedKeys.contains(sourceKey)) {
        for (FolderCard* fc : m_folderCards) {
            if (fc && m_selectedKeys.contains(keyForFolder(fc->meta().relativePath)))
                m_dragFolderRels.append(fc->meta().relativePath);
        }
        for (NotebookCard* nc : m_cards) {
            if (nc && m_selectedKeys.contains(keyForDoc(nc->filePath())))
                m_dragDocPaths.append(nc->filePath());
        }
    } else {
        if (auto* fc = qobject_cast<FolderCard*>(sourceCard))
            m_dragFolderRels.append(fc->meta().relativePath);
        else if (auto* nc = qobject_cast<NotebookCard*>(sourceCard))
            m_dragDocPaths.append(nc->filePath());
    }

    if (m_dragDocPaths.isEmpty() && m_dragFolderRels.isEmpty())
        return;

    m_internalDragging = true;
    m_dragSourceCard = sourceCard;
    m_dragSnap = sourceCard->grabVisualPixmap();
    sourceCard->installEventFilter(this);

    for (FolderCard* fc : m_folderCards) {
        if (fc && m_dragFolderRels.contains(fc->meta().relativePath))
            fc->setDimmed(true);
    }
    for (NotebookCard* nc : m_cards) {
        if (nc && m_dragDocPaths.contains(nc->filePath()))
            nc->setDimmed(true);
    }

    updateInternalDrag(globalPos);
}

SidebarDrop HomeScreen::updateDropTarget(const QPoint& globalPos) {
    SidebarDrop drop;
    if (m_sidebar && m_sidebar->isVisible())
        drop = m_sidebar->dropAt(globalPos);
    if (drop.kind == SidebarDrop::None && m_scroll->viewport()->rect().contains(m_scroll->viewport()->mapFromGlobal(globalPos))) {
        for (FolderCard* fc : m_folderCards) {
            if (fc && fc->isVisible() && !m_dragFolderRels.contains(fc->meta().relativePath)
                && fc->rect().contains(fc->mapFromGlobal(globalPos))) {
                drop = {SidebarDrop::Folder, fc->meta().relativePath, fc->meta().name};
                break;
            }
        }
    }

    if (drop.kind == SidebarDrop::Folder) {
        // Ni una carpeta dentro de sí misma, ni algo a la carpeta donde ya está.
        for (const QString& dragged : std::as_const(m_dragFolderRels))
            if (drop.id == dragged || drop.id.startsWith(dragged + QLatin1Char('/')))
                return clearDropTarget();
        const QString destDir = QDir::cleanPath(LibraryStore::resolveDirectory(drop.id));
        const bool allThere = m_dragFolderRels.isEmpty()
            && std::all_of(m_dragDocPaths.cbegin(), m_dragDocPaths.cend(), [&](const QString& path) {
                   return QDir::cleanPath(QFileInfo(path).absolutePath()) == destDir;
               });
        if (allThere)
            return clearDropTarget();
    }
    if (drop.kind == SidebarDrop::Tag && m_dragDocPaths.isEmpty()) // las carpetas no llevan etiquetas
        return clearDropTarget();

    for (FolderCard* fc : m_folderCards)
        if (fc)
            fc->setDropTarget(drop.kind == SidebarDrop::Folder && fc->meta().relativePath == drop.id);
    if (m_sidebar)
        m_sidebar->setDropHighlight(drop);
    return drop;
}

SidebarDrop HomeScreen::clearDropTarget() {
    for (FolderCard* fc : m_folderCards)
        if (fc)
            fc->setDropTarget(false);
    if (m_sidebar)
        m_sidebar->setDropHighlight({});
    return {};
}

void HomeScreen::updateInternalDrag(const QPoint& globalPos) {
    if (!m_internalDragging || !m_dragGhost)
        return;
    updateDropTarget(globalPos);
    const int count = int(m_dragDocPaths.size() + m_dragFolderRels.size());
    m_dragGhost->updateDrag(m_dragSnap, mapFromGlobal(globalPos), count, m_dark);
}

void HomeScreen::finishInternalDrag(const QPoint& globalPos, bool cancelled) {
    if (!m_internalDragging)
        return;
    m_internalDragging = false;
    if (m_dragSourceCard) {
        m_dragSourceCard->removeEventFilter(this);
        m_dragSourceCard = nullptr;
    }

    const SidebarDrop drop = cancelled ? SidebarDrop{} : updateDropTarget(globalPos);
    clearDropTarget();
    for (FolderCard* fc : m_folderCards) {
        if (fc)
            fc->setDimmed(false);
    }
    for (NotebookCard* nc : m_cards) {
        if (nc)
            nc->setDimmed(false);
    }
    if (m_dragGhost)
        m_dragGhost->clear();

    const QStringList docs = m_dragDocPaths;
    const QStringList folders = m_dragFolderRels;
    m_dragDocPaths.clear();
    m_dragFolderRels.clear();
    m_dragSnap = QPixmap();

    if (drop.kind == SidebarDrop::None)
        return;
    setSelecting(false);
    if (drop.kind == SidebarDrop::Folder) {
        PendingMoveTarget t;
        t.docPaths = docs;
        t.folderRels = folders;
        executeMoveTarget(t, drop.id, true);
    } else if (drop.kind == SidebarDrop::Tag) {
        addTagWithUndo(docs, drop.id, drop.name);
    } else if (drop.kind == SidebarDrop::Favorites) {
        setFavoritesWithUndo(docs, folders, true);
    } else {
        trashWithUndo(docs, folders);
    }
}

void HomeScreen::dragEnterEvent(QDragEnterEvent* event) {
    if (m_viewMode == ViewMode::Trash)
        return;
    const QStringList files = droppedLocalFiles(event->mimeData());
    if (files.isEmpty())
        return;
    event->acceptProposedAction();
    if (m_dropZone && m_scroll) {
        const QString target = (m_viewMode == ViewMode::Folder)
            ? QFileInfo(m_currentFolder).fileName()
            : QStringLiteral("Documentos");
        m_dropZone->setTargetName(target);
        m_dropZone->setDark(m_dark);
        placeDropZone();
        m_dropZone->show();
        m_dropZone->raise();
    }
}

void HomeScreen::dragMoveEvent(QDragMoveEvent* event) {
    if (!droppedLocalFiles(event->mimeData()).isEmpty())
        event->acceptProposedAction();
}

void HomeScreen::dragLeaveEvent(QDragLeaveEvent*) {
    if (m_dropZone)
        m_dropZone->hide();
}

void HomeScreen::dropEvent(QDropEvent* event) {
    if (m_dropZone)
        m_dropZone->hide();
    const QStringList files = droppedLocalFiles(event->mimeData());
    if (files.isEmpty())
        return;
    event->acceptProposedAction();
    const QString folder = (m_viewMode == ViewMode::Folder) ? m_currentFolder : QString();
    const QString targetDir = LibraryStore::resolveDirectory(folder);
    for (const QString& file : files) {
        const QString ext = QFileInfo(file).suffix().toLower();
        if (ext == QLatin1String("pdf")) {
            openPdfSheet(folder, file);
        } else if (ext == QLatin1String("finily")) {
            if (!targetDir.isEmpty()) {
                QDir().mkpath(targetDir);
                const QString dst = LibraryStore::uniqueNotebookPath(
                    targetDir, LibraryStore::sanitizeBaseName(QFileInfo(file).completeBaseName()));
                if (QFile::copy(file, dst)) {
                    refreshLibrary();
                    if (m_toast)
                        m_toast->showMessage(QStringLiteral("«%1» importado").arg(QFileInfo(dst).completeBaseName()),
                                             QStringLiteral("Abrir"), [this, dst] { emit openNotebookRequested(dst); });
                }
            }
        } else {
            importExternalImageFile(file, folder);
        }
    }
}

bool HomeScreen::eventFilter(QObject* watched, QEvent* event) {
    if (m_internalDragging && watched == m_dragSourceCard) {
        if (event->type() == QEvent::MouseMove) {
            auto* me = static_cast<QMouseEvent*>(event);
            updateInternalDrag(me->globalPosition().toPoint());
            return true;
        }
        if (event->type() == QEvent::MouseButtonRelease) {
            auto* me = static_cast<QMouseEvent*>(event);
            finishInternalDrag(me->globalPosition().toPoint(), false);
            return true;
        }
        if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
            finishInternalDrag(QCursor::pos(), true);
            return true;
        }
    }

    if (watched == m_header->newButton() && (event->type() == QEvent::Move || event->type() == QEvent::Resize))
        placeFirstRunHint();
    if (watched == m_scroll && event->type() == QEvent::Resize)
        relayoutGrid(); // enseguida: si no, el primer dibujo sale con el ancho anterior

    if (watched == m_gridContent && !m_internalDragging) {
        if (event->type() == QEvent::MouseButtonPress) {
            auto* me = static_cast<QMouseEvent*>(event);
            const QPoint pos = me->pos();
            QWidget* hit = m_gridContent->childAt(pos);
            if (!hit || hit == m_gridContent || hit == m_emptyState) {
                if (me->button() == Qt::LeftButton) {
                    m_marqueeBase = m_selecting ? m_selectedKeys : QSet<QString>{};
                    if (m_viewMode != ViewMode::Trash) {
                        m_marqueeActive = true;
                        m_marqueeOrigin = pos;
                        if (m_marquee) {
                            m_marquee->setGeometry(m_gridContent->rect());
                            m_marquee->setSelectionRect(QRect(pos, pos), m_dark);
                            m_marquee->show();
                            m_marquee->raise();
                        }
                    }
                }
            }
        } else if (event->type() == QEvent::MouseMove && m_marqueeActive) {
            auto* me = static_cast<QMouseEvent*>(event);
            const QRect r = QRect(m_marqueeOrigin, me->pos()).normalized();
            if (m_marquee)
                m_marquee->setSelectionRect(r, m_dark);
            m_selectedKeys = m_marqueeBase; // lo ya elegido se conserva
            for (ObjectCard* card : orderedCards()) {
                if (card->geometry().intersects(r)) {
                    const QString k = keyForCard(card);
                    if (!k.isEmpty())
                        m_selectedKeys.insert(k);
                }
            }
            if (!m_selecting && !m_selectedKeys.isEmpty())
                setSelecting(true);
            else
                syncCardSelectionVisuals();
            return true;
        } else if (event->type() == QEvent::MouseButtonRelease && m_marqueeActive) {
            m_marqueeActive = false;
            if (m_marquee)
                m_marquee->hide();
            if (!m_selectedKeys.isEmpty())
                setSelecting(true);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

QRect HomeScreen::newButtonRect() const {
    const QWidget* button = m_header->newButton();
    return QRect(button->mapTo(this, QPoint(0, 0)), button->size());
}

void HomeScreen::openCreateMenu() {
    constexpr int kWidth = 210;
    const QRect button = newButtonRect();
    const QPoint at(button.right() + 1 - kWidth, button.bottom() + 12);
    const QString folder = (m_viewMode == ViewMode::Folder) ? m_currentFolder : QString();
    QVector<HomeMenuItem> items{
        HomeMenuItem::act(QStringLiteral("board"), QStringLiteral("Pizarra"), [this, folder] {
            m_boardSheet->setFolders(m_allFolders);
            m_boardSheet->setTags(m_allTags);
            m_boardSheet->openCreate(folder, homePaletteFor(m_dark), m_dark);
        }),
        HomeMenuItem::act(QStringLiteral("book"), QStringLiteral("Cuaderno"), [this, folder] {
            m_notebookSheet->setFolders(m_allFolders);
            m_notebookSheet->setTags(m_allTags);
            m_notebookSheet->openCreate(folder, homePaletteFor(m_dark), m_dark);
        }),
        HomeMenuItem::act(QStringLiteral("pdf"), QStringLiteral("Importar PDF"), [this, folder] { openPdfSheet(folder); }),
        HomeMenuItem::act(QStringLiteral("folder"), QStringLiteral("Carpeta"), [this, folder] {
            m_folderSheet->setFolders(m_allFolders);
            m_folderSheet->openCreate(folder, homePaletteFor(m_dark), m_dark);
        }),
    };
    if (tabletUi()) // en el PC se abren desde el explorador
        items.insert(3, HomeMenuItem::act(QStringLiteral("download"), QStringLiteral("Importar cuaderno"),
                                          [this] { emit importNotebookRequested(); }));
    m_menu->popup(at, items, kWidth);
}

void HomeScreen::launchQuickNote() {
    emit createDocumentRequested(LibraryStore::quickNoteSpec());
}

void HomeScreen::showUpdateBanner(const QString& version, bool canInstallInApp, const QString& summary) {
    m_updateVersion = version;
    m_updateCanInstall = canInstallInApp;
    m_updateSummary = summary;
    if (m_sidebar)
        m_sidebar->setUpdateAvailable(version, canInstallInApp);
    if (m_updateDismissed)
        return;
    if (m_updateBanner)
        m_updateBanner->showUpdate(version, canInstallInApp, summary);
    QTimer::singleShot(0, this, &HomeScreen::relayoutGrid);
}

void HomeScreen::setUpdateDownloadProgress(int percent) {
    if (m_sidebar)
        m_sidebar->setUpdateDownloadProgress(percent);
    if (m_updateBanner)
        m_updateBanner->setDownloadProgress(percent);
}

void HomeScreen::showUpdateReadyToInstall(const QString& version) {
    if (m_sidebar)
        m_sidebar->setUpdateReadyToInstall(version);
    if (m_updateBanner)
        m_updateBanner->showReadyToInstall(version);
}

void HomeScreen::showUpdateError(const QString& message) {
    if (m_sidebar)
        m_sidebar->resetUpdateButtonState();
    if (m_updateBanner)
        m_updateBanner->showError(message);
}

void HomeScreen::resetUpdateBannerState() {
    if (m_sidebar)
        m_sidebar->resetUpdateButtonState();
    if (m_updateBanner)
        m_updateBanner->resetState();
}

void HomeScreen::hideUpdateBanner() {
    m_updateDismissed = true;
    if (m_updateBanner)
        m_updateBanner->hideBanner();
    QTimer::singleShot(0, this, &HomeScreen::relayoutGrid);
}

void HomeScreen::showErrorToast(const QString& text) {
    showError(text);
}

void HomeScreen::showInfoToast(const QString& text, const QString& icon) {
    if (m_toast)
        m_toast->showMessage(text, {}, {}, icon);
}

} // namespace finily
