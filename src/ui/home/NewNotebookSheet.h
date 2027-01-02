#pragma once

#include "core/Types.h"
#include "engine/LibraryStore.h"
#include "ui/home/GlassSheet.h"

class QGridLayout;
class QLineEdit;

namespace finily {

class BoardColorPopover;
class ColorDots;
class FormGroup;
class FormatPopover;
class GalleryHeader;
class GalleryTile;
class HomeMenu;
class LocationPopover;
class NotebookStage;
class SegControl;
class SymbolDots;
class TagPickPopover;
class TemplateTiles;
class Toast;

// «Nuevo cuaderno»: el cuaderno en grande y en vivo a la izquierda; a la derecha,
// Portada | Hoja en grupos. Al pasar a Hoja la tapa se abre. También edita la portada.
class NewNotebookSheet : public GlassSheet {
    Q_OBJECT

public:
    explicit NewNotebookSheet(QWidget* parent = nullptr);

    Q_INVOKABLE void showCoverGallery(bool open);
    Q_INVOKABLE void showTemplateGallery(bool open);
    void setFolders(const QVector<FolderMeta>& folders);
    void setTags(const QVector<TagInfo>& tags);
    void openCreate(const QString& folderRelativePath, const HomePalette& pal, bool dark);
    void openEditCover(const NotebookMeta& meta, const HomePalette& pal, bool dark);

signals:
    void notebookSubmitted(const finily::NewDocumentSpec& spec);
    void coverEditSubmitted(const QString& filePath, finily::CoverStyle style);
    void tagCreateRequested(const QString& name);

protected:
    void onConfirmed() override;
    void onClosing() override;
    void hideEvent(QHideEvent* event) override;

private:
    void closePopovers(bool immediate = false);
    void present(const HomePalette& pal, bool dark);
    void refreshState();
    void applyDark(bool dark);
    void applyPaperColor(const QColor& color);
    void selectBaseFormat(int baseIndex);
    void rebuildOwnTemplates();
    void syncCoverTiles();
    void addOwnTemplate();
    void selectOwnTemplate(BackgroundTemplate tpl);
    void removeOwnTemplate(BackgroundTemplate tpl);
    Q_INVOKABLE void openRow(int row);
    Q_INVOKABLE void showTab(int tab, bool animated);
    Q_INVOKABLE void setLandscapeOrientation(bool landscape);

    bool m_editCoverOnly = false;
    bool m_landscape = false;
    bool m_isDark = false;
    QString m_editFilePath;
    NewDocumentSpec m_spec;
    QVector<FolderMeta> m_folders;
    QVector<TagInfo> m_tags;

    NotebookStage* m_stage = nullptr;
    QLineEdit* m_nameEdit = nullptr;
    SegControl* m_tabs = nullptr;
    QWidget* m_gallery = nullptr;
    GalleryHeader* m_galleryHead = nullptr;
    FormGroup* m_galleryRow = nullptr;
    QGridLayout* m_coverGrid = nullptr;
    QVector<GalleryTile*> m_coverTiles;
    QWidget* m_tplGallery = nullptr;
    GalleryHeader* m_tplGalleryHead = nullptr;
    FormGroup* m_tplRow = nullptr;
    QVector<GalleryTile*> m_tplTiles;
    QGridLayout* m_mineGrid = nullptr;
    QVector<std::pair<BackgroundTemplate, GalleryTile*>> m_mineTiles;
    HomeMenu* m_menu = nullptr;
    Toast* m_toast = nullptr;
    QWidget* m_coverBlock = nullptr;
    ColorDots* m_coverDots = nullptr;
    SymbolDots* m_symbols = nullptr;
    QWidget* m_pageBlock = nullptr;
    ColorDots* m_paperDots = nullptr;
    TemplateTiles* m_templates = nullptr;
    SegControl* m_spacing = nullptr;
    FormGroup* m_rows = nullptr; // Tamaño y Orientación; m_place: Carpeta y Etiqueta
    FormGroup* m_place = nullptr;
    QWidget* m_rowsBlock = nullptr;
    SegControl* m_orient = nullptr;

    FormatPopover* m_formatPop = nullptr;
    BoardColorPopover* m_colorPop = nullptr;
    LocationPopover* m_locPop = nullptr;
    TagPickPopover* m_tagPop = nullptr;
};

} // namespace finily
