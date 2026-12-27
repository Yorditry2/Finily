#pragma once

#include "engine/LibraryStore.h"
#include "ui/home/HomeTheme.h"

#include <QHash>
#include <QPoint>
#include <QString>
#include <QVector>
#include <QWidget>

class QScrollArea;
class QVBoxLayout;

namespace finily {

class SidebarBrandBadge;
class SidebarNavRow;
class SidebarSection;
class SidebarUpdateButton;
class UpdateBanner;

// Sitio de la barra lateral donde se puede soltar lo que se arrastra.
struct SidebarDrop {
    enum Kind { None, Folder, Tag, Favorites, Trash };
    Kind kind = None;
    QString id;   // ruta de la carpeta o id de la etiqueta
    QString name;
    bool operator==(const SidebarDrop& o) const { return kind == o.kind && id == o.id; }
};

// Barra lateral del Inicio: tarjeta con Documentos, Favoritos, Carpetas, Etiquetas y Papelera.
class HomeSidebar : public QWidget {
    Q_OBJECT
    Q_PROPERTY(int panelWidth READ panelWidth WRITE setPanelWidth)

public:
    enum NavSection { NavDocs = 0, NavFavs = 1, NavFolders = 2, NavTrash = 3, NavBoards, NavNotebooks, NavPdfs, NavStore };
    static constexpr int kTrashFilter = NavTrash; // compatibilidad con la vista Papelera

    static constexpr int kInset = 12;  // margen de la tarjeta con la ventana
    static constexpr int kWidth = 252; // ancho de la barra en la maqueta

    explicit HomeSidebar(QWidget* parent = nullptr);

    UpdateBanner* updateBanner() const { return m_updateBanner; }
    void setUpdateAvailable(const QString& version, bool canInstallInApp);
    void setUpdateDownloadProgress(int percent);
    void setUpdateReadyToInstall(const QString& version);
    void resetUpdateButtonState();

    void setSelectedFilter(int filterIndex);
    void setSelectedFolder(const QString& relativePath);
    void setSelectedTag(const QString& tagId);
    void setFolders(const QVector<FolderMeta>& folders);
    void setTags(const QVector<TagInfo>& tags);
    void setDraftVisible(bool visible);
    void setTrashCount(int count);
    void setCounts(int documents, int favorites, int boards, int notebooks, int pdfs, const QHash<QString, int>& byTag, const QHash<QString, int>& byFolder); // etiqueta → documentos
    SidebarDrop dropAt(const QPoint& globalPos) const;
    QPoint trashIconCenter() const;
    void setTrashOpen(bool open);
    void setDropHighlight(const SidebarDrop& drop);

    int panelWidth() const { return m_panelWidth; }
    void setPanelWidth(int width);


    void applyTheme(const HomePalette& pal, bool dark);

signals:
    void filterSelected(int filterIndex);
    void folderSelected(const QString& relativePath);
    void folderMenuRequested(const finily::FolderMeta& meta, const QPoint& globalPos);
    void tagSelected(const QString& tagId);
    void tagMenuRequested(const finily::TagInfo& tag, const QPoint& globalPos);
    void newFolderRequested();
    void newTagRequested();
    void continueDraftRequested();
    void themeToggleRequested();
    void settingsRequested();
    void updateActionRequested();
    void updateRestartActionRequested();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    void setTreeOpen(bool open);
    void setTagsOpen(bool open);
    void refreshActive();

    HomePalette m_pal = homePaletteFor(false);
    bool m_dark = false;
    bool m_treeOpen = true;
    bool m_tagsOpen = true;
    int m_selectedFilter = NavDocs;
    QString m_selectedFolder;
    QString m_selectedTag;
    int m_panelWidth = kWidth;

    SidebarBrandBadge* m_brandBadge = nullptr;
    QScrollArea* m_scroll = nullptr;
    QVBoxLayout* m_listLayout = nullptr;
    SidebarNavRow* m_boardsRow = nullptr;
    SidebarNavRow* m_notebooksRow = nullptr;
    SidebarNavRow* m_pdfsRow = nullptr;
    SidebarNavRow* m_docsRow = nullptr;
    SidebarNavRow* m_favsRow = nullptr;
    SidebarNavRow* m_storeRow = nullptr;
    SidebarSection* m_foldersHead = nullptr;
    SidebarNavRow* m_foldersRow = nullptr;
    QVBoxLayout* m_treeLayout = nullptr;
    QVector<SidebarNavRow*> m_folderRows;
    SidebarSection* m_tagsHead = nullptr;
    QVBoxLayout* m_tagsLayout = nullptr;
    QVector<SidebarNavRow*> m_tagRows;

    UpdateBanner* m_updateBanner = nullptr;
    SidebarNavRow* m_draftRow = nullptr;
    SidebarNavRow* m_themeRow = nullptr;
    SidebarNavRow* m_trashRow = nullptr;
    SidebarNavRow* m_settingsRow = nullptr;
    SidebarUpdateButton* m_updateBtn = nullptr;
};

} // namespace finily
