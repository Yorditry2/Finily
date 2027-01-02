#pragma once

#include "core/Types.h"
#include "engine/LibraryStore.h"
#include "ui/home/HomeSidebar.h"
#include "ui/home/LibraryViews.h"

#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QSet>
#include <QStringList>
#include <QVector>
#include <QWidget>

#include <atomic>
#include <future>
#include <memory>
#include <tuple>

class QLabel;
class QPropertyAnimation;
class QScrollArea;
class QSequentialAnimationGroup;

namespace finily {

class SegControl;
class StoreCard;
class StorePackView;

class ConfirmDialog;
class DragGhostOverlay;
class DropZoneOverlay;
class FolderCard;
class GlassSheet;
class HomeHeader;
class HomeMenu;
struct HomeMenuItem;
class Toast;
class ImportingCard;
class MarqueeSelectionOverlay;
class MoveToSheet;
class NewBoardSheet;
class NewFolderSheet;
class NewNoteCard;
class NewNotebookSheet;
class NotebookCard;
class ObjectCard;
class TagSheet;
class TrashCard;
class UpdateBanner;

class HomeScreen : public QWidget {
    Q_OBJECT

public:
    bool isDark() const { return m_dark; }
    void setDarkMode(bool dark);
    explicit HomeScreen(QWidget* parent = nullptr);
    ~HomeScreen() override;

    void refreshLibrary();
    // Foto y lugar (en esta pantalla) de la tarjeta de un documento; foto vacía si no está a la vista.
    void startPdfImport(const QString& pdfPath, const QString& folderRelativePath, const QString& name = {},
                        const QStringList& tagIds = {});
    void openPdfSheet(const QString& folder, const QString& pdfPath = {});
#ifdef Q_OS_ANDROID
    void recoverNotebooks(); // los de una instalación anterior, que Android dejó de mostrar
#endif
    void showErrorToast(const QString& text);
    void showInfoToast(const QString& text, const QString& icon = QStringLiteral("check"));

    void showUpdateBanner(const QString& version, bool canInstallInApp, const QString& summary = {});
    void setUpdateDownloadProgress(int percent);
    void showUpdateReadyToInstall(const QString& version);
    void showUpdateError(const QString& message);
    void resetUpdateBannerState();
    void hideUpdateBanner();

    enum StoreTab { StoreTemplates, StoreCovers, StorePalettes, StorePointers, StoreElements };
    void openStore(StoreTab tab);

signals:
    void createDocumentRequested(const finily::NewDocumentSpec& spec);
    void openNotebookRequested(const QString& filePath);
    void importNotebookRequested();
    void openNotebookInNewTabRequested(const QString& filePath);
    void notebookRenamed(const QString& oldPath, const QString& newPath);
    void notebookMoved(const QString& oldPath, const QString& newPath);
    void notebookDeleted(const QString& filePath);
    void folderRenamed(const QString& oldAbsDir, const QString& newAbsDir);
    void folderDeleted(const QString& absDir);
    void boardStyleChanged(const QString& filePath);
    void continueDraftRequested();
    void settingsRequested();
    void updateInstallRequested();
    void updateCancelRequested();
    void updateReleaseNotesRequested();
    void updateDismissed();
    void updateRestartRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class ViewMode {
        Todos = 0,
        Favoritos = 1,
        FoldersRoot = 2,
        Folder = 3,
        Tag = 4,
        Trash = 5,
        Store = 6
    };

    struct PendingMoveTarget {
        QStringList docPaths;
        QStringList folderRels;
    };

    void buildLayout();
    void buildOverlays();
    void installShortcuts();
    void openCreateMenu();
    QRect newButtonRect() const;
    void launchQuickNote();
    void selectFilter(int index);
    void openFolder(const QString& relativePath, bool animated = true);
    void openTag(const QString& tagId);
    void applySearchFilter(const QString& text);
    void runAnimatedFolderTransition(const std::function<void()>& applyState);

    // Menús contextuales propios (mockup 07) y acciones de la biblioteca.
    void showNotebookMenu(NotebookCard* card, const QPoint& globalPos);
    void showFolderMenu(const FolderMeta& meta, const QPoint& globalPos, ObjectCard* card);
    void showTrashMenu(TrashCard* card, const QPoint& globalPos);
    void showMultiSelectMenu(const QPoint& globalPos);
    void cardMenu(ObjectCard* card, const QPoint& globalPos); // el suyo, o el de varios si está elegida con otras
    QVector<HomeMenuItem> sortItems();
    void showSortMenu(const QPoint& globalPos);
    void showTagMenu(const TagInfo& tag, const QPoint& globalPos);

    HomeMenuItem moveMenuItem(const PendingMoveTarget& target);
    void openMoveSheetFor(const QStringList& docPaths, const QStringList& folderRels);
    void executeMoveTarget(const PendingMoveTarget& target, const QString& destRel,
                           bool showUndoToast = true);
    void renameNotebookTo(const QString& filePath, const QString& newName,
                          NotebookCard* card = nullptr);
    void renameFolderTo(const QString& relativePath, const QString& newName,
                        FolderCard* card = nullptr);
    void duplicateNotebooks(const QStringList& paths);
    void toggleFavoriteForCard(ObjectCard* card);
    void toggleFavoriteForSelection();
    void exportNotebooksToPdf(const QStringList& paths);
    void flyToTrash(const QPixmap& shot, const QRect& from);
    void moveToTrash(const QString& absolutePath, const QString& displayName, bool isFolder);
    // Cada una avisa con «Deshacer» y solo toca lo que de verdad cambia.
    void trashWithUndo(const QStringList& docPaths, const QStringList& folderRels);
    void addTagWithUndo(const QStringList& docPaths, const QString& tagId, const QString& tagName);
    void setFavoritesWithUndo(const QStringList& docPaths, const QStringList& folderRels, bool on);
    void runSelectionAction(SelectionBar::Action action);
    void selectedItems(QStringList* docPaths, QStringList* folderRels) const;
    void restoreFromTrash(const QString& id);
    void promptRestoreFromTrash(const TrashEntry& entry);
    void deleteForever(const TrashEntry& entry);
    void askEmptyTrash();
    GlassSheet* tagSheet() const; // la hoja de etiqueta se crea la primera vez que hace falta
    void promptNewTag(const QStringList& attachDocPaths = {});
    void editTag(const TagInfo& tag);
    void popupForCard(ObjectCard* card, const QPoint& globalPos, const QVector<HomeMenuItem>& items);
    void deleteTagWithUndo(const TagInfo& tag);
    void importExternalImageFile(const QString& imgPath, const QString& folderRelativePath);
    void showError(const QString& text);

    // Selección múltiple y arrastre interno.
    static QString keyForDoc(const QString& absPath);
    static QString keyForFolder(const QString& relPath);
    QString keyForCard(const ObjectCard* card) const;
    QVector<ObjectCard*> orderedCards() const;
    void handleCardSelectionClick(ObjectCard* card, Qt::KeyboardModifiers mods);
    void selectAllVisible();
    void setSelecting(bool on); // modo «Seleccionar»; al apagarlo se suelta lo elegido
    void syncCardSelectionVisuals();
    void startInternalDrag(ObjectCard* sourceCard, const QPoint& globalPos);
    void updateInternalDrag(const QPoint& globalPos);
    void finishInternalDrag(const QPoint& globalPos, bool cancelled);
    SidebarDrop updateDropTarget(const QPoint& globalPos);
    SidebarDrop clearDropTarget();

    // Utilidades de grilla.
    static QHash<QString, QVector<QImage>> folderSheets(const QVector<NotebookMeta>& docs,
                                                        const QVector<FolderMeta>& folders);
    ObjectCard* hoveredCard() const;
    NotebookCard* notebookCardFor(const QString& filePath) const;

    void applyTheme();
    void updateHeaderAndEmptyState();
    void relayoutGrid();
    void placeFirstRunHint();
    void syncToastArea();
    void placeDropZone();

    // Búsqueda, filtro y estados vacíos.
    bool isSearching() const;
    bool searchIsScoped() const;
    void onSearchTextChanged(const QString& text);
    void setLibraryFilter(const LibraryFilter& filter);
    void openFilterPanel();
    void openFirstResult();
    void configureEmptyState(int totalVisible);
    void clearGroupLabels();

    HomeSidebar* m_sidebar = nullptr;
    HomeHeader* m_header = nullptr;
    NewFolderSheet* m_folderSheet = nullptr;
    NewBoardSheet* m_boardSheet = nullptr;
    NewNotebookSheet* m_notebookSheet = nullptr;
    MoveToSheet* m_moveSheet = nullptr;
    UpdateBanner* m_updateBanner = nullptr;
    HomeMenu* m_menu = nullptr;
    Toast* m_toast = nullptr;
    ConfirmDialog* m_confirm = nullptr;
    TagSheet* m_tagSheet = nullptr;

    QScrollArea* m_scroll = nullptr;
    QWidget* m_gridContent = nullptr;
    EmptyStateView* m_emptyState = nullptr;
    FirstRunHint* m_firstRunHint = nullptr;
    KindTabs* m_kindTabs = nullptr; // solo en el PC
    FilterChipsBar* m_chipsBar = nullptr;
    FilterPanel* m_filterPanel = nullptr;
    SelectionBar* m_selectionBar = nullptr;
    DropZoneOverlay* m_dropZone = nullptr;
    DragGhostOverlay* m_dragGhost = nullptr;
    MarqueeSelectionOverlay* m_marquee = nullptr;

    bool m_updateDismissed = false;
    QString m_updateVersion;
    bool m_updateCanInstall = false;
    QString m_updateSummary;

    QVector<ResultGroupLabel*> m_groupLabels;
    NewNoteCard* m_newNote = nullptr; // «Escribe algo nuevo»
    QVector<ResultGroupLabel*> m_dateLabels;
    GlassSheet* m_pdfSheet = nullptr;
    LibraryFilter m_filter;
    bool m_searchWhole = false;
    bool m_libraryEmpty = false;
    void paintBackdrop(QPainter& painter);
    QPixmap m_backdrop; // la imagen de fondo a la medida de la ventana
    std::tuple<int, bool, QSize, qreal> m_backdropKey;
    int m_photoRevision = 0;
    bool m_noDocuments = false;
    QVector<FolderCard*> m_folderCards;
    QVector<NotebookCard*> m_cards;
    QVector<TrashCard*> m_trashCards;
    QVector<ImportingCard*> m_importingCards;

    QVector<FolderMeta> m_allFolders;
    QVector<TagInfo> m_allTags;
    QSet<QString> m_selectedKeys;
    bool m_selecting = false;
    QSet<QString> m_marqueeBase; // lo elegido antes de empezar el recuadro
    QString m_lastClickedKey;
    QString m_justCreatedFolderRel;
    PendingMoveTarget m_pendingMove;
    bool m_moveIntoNewFolder = false;

    // Estado de arrastre interno y recuadro de selección.
    bool m_internalDragging = false;
    QPointer<ObjectCard> m_dragSourceCard;
    QStringList m_dragDocPaths;
    QStringList m_dragFolderRels;
    QPixmap m_dragSnap;
    bool m_marqueeActive = false;
    QPoint m_marqueeOrigin;

    std::shared_ptr<std::atomic_bool> m_pdfCancelFlag;
    std::future<void> m_pdfImportFuture;
    std::shared_ptr<std::atomic_bool> m_alive = std::make_shared<std::atomic_bool>(true);

    // Tienda: conectada al catálogo remoto en GitHub Releases.
    void filterStore();
    void syncStoreCardsStatus();
    void openStorePack(const QString& packId); // vacío: de vuelta a la Tienda
    bool inStorePack() const;
    void downloadFromPack();
    void syncStoreButton();
    void storePackFailed(const QString& packId, bool wanted);
    StorePackView* m_packView = nullptr;
    bool m_packFailed = false;       // no se pudo traer lo que tiene
    qreal m_packProgress = 0.0;      // hasta dónde llegó el botón
    QVariantAnimation* m_packAdding = nullptr; // las piezas entrando a Elementos
    int m_storeScroll = 0;           // por dónde iba la Tienda
    SegControl* m_storeTabs = nullptr;
    QVector<StoreTab> m_storeShown; // las pestañas que hay: solo las que traen algo
    StoreTab m_storeTab = StoreTemplates;
    QStringList m_storeCategoryNames; // los títulos dentro de cada pestaña
    QString m_storeCatalogKey;        // firma de IDs para reconstruir solo si cambió el catálogo
    QVector<StoreCard*> m_storeCards;

    ViewMode m_viewMode = ViewMode::Todos;
    QString m_currentFolder;
    QString m_currentTagId;
    bool m_dark = false;
};

} // namespace finily
