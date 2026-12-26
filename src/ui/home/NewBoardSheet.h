#pragma once

#include "core/Types.h"
#include "engine/LibraryStore.h"
#include "ui/home/GlassSheet.h"

class QLineEdit;

namespace finily {

class BoardColorPopover;
class BoardPreview;
class ColorDots;
class FormGroup;
class LocationPopover;
class TagPickPopover;
class TemplateTiles;

// «Nueva pizarra» y «Fondo y plantilla»: la pizarra arriba, en vivo, y las opciones debajo.
class NewBoardSheet : public GlassSheet {
    Q_OBJECT

public:
    explicit NewBoardSheet(QWidget* parent = nullptr);

    void setFolders(const QVector<FolderMeta>& folders);
    void setTags(const QVector<TagInfo>& tags);
    void openCreate(const QString& folderRelativePath, const HomePalette& pal, bool dark);
    void openEditStyle(const NotebookMeta& meta, const HomePalette& pal, bool dark);
    void openColorPopover();

signals:
    void boardSubmitted(const finily::NewDocumentSpec& spec);
    void styleEditSubmitted(const QString& path, finily::ThemeId theme, const QColor& customBg,
                            finily::BackgroundTemplate tpl, double scale);
    void tagCreateRequested(const QString& name);

protected:
    void onConfirmed() override;
    void onClosing() override;
    void hideEvent(QHideEvent* event) override;

private:
    void applyBackgroundColor(const QColor& color);
    void closePopovers(bool immediate = false);
    void openRow(int row);
    void present(const HomePalette& pal, bool dark);
    void refreshState();

    bool m_editStyleOnly = false;
    QString m_editFilePath;
    NewDocumentSpec m_spec;
    QVector<FolderMeta> m_folders;
    QVector<TagInfo> m_tags;

    BoardPreview* m_preview = nullptr;
    QLineEdit* m_nameEdit = nullptr;
    ColorDots* m_dots = nullptr;
    TemplateTiles* m_templates = nullptr;
    FormGroup* m_rows = nullptr; // Carpeta, Etiqueta

    BoardColorPopover* m_colorPop = nullptr;
    LocationPopover* m_locPop = nullptr;
    TagPickPopover* m_tagPop = nullptr;
};

} // namespace finily
