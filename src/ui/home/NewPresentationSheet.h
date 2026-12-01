#pragma once

#include "core/Types.h"
#include "engine/LibraryStore.h"
#include "ui/home/GlassSheet.h"

class QLineEdit;
class QPushButton;

namespace finily {

class BoardColorPopover;
class InfoChip;
class LocationPopover;
class PresentationPaletteRow;
class PresentationPreview;
class SlideLayoutPicker;
class SlideTemplateRow;
class TagPickPopover;

// Modal centrado «Nueva presentación» (860×540), con vista previa 16:9,
// ambientes curados, diapositivas iniciales y trama neutra de pizarra.
class NewPresentationSheet : public GlassSheet {
    Q_OBJECT

public:
    explicit NewPresentationSheet(QWidget* parent = nullptr);

    void setFolders(const QVector<FolderMeta>& folders);
    void setTags(const QVector<TagInfo>& tags);
    void openCreate(const QString& folderRelativePath, const HomePalette& pal, bool dark);

signals:
    void createRequested(const finily::NewDocumentSpec& spec);
    void tagCreateRequested(const QString& name);

protected:
    void onConfirmed() override;
    void onClosing() override;
    void hideEvent(QHideEvent* event) override;

private:
    void applyStyle(int index);
    void applyCustomColor(const QColor& color);
    void selectLayout(int index);
    void openColorPopover();
    void closePopovers(bool immediate = false);
    void applyDark(bool dark);
    void refreshState();
    QString tagChipLabel() const;

    NewDocumentSpec m_spec;
    QVector<FolderMeta> m_folders;
    QVector<TagInfo> m_tags;
    int m_styleIndex = 0;
    int m_layoutIndex = 0;

    PresentationPreview* m_preview = nullptr;
    QLineEdit* m_nameEdit = nullptr;
    PresentationPaletteRow* m_paletteRow = nullptr;
    SlideLayoutPicker* m_layoutPicker = nullptr;
    SlideTemplateRow* m_templates = nullptr;
    InfoChip* m_folderChip = nullptr;
    InfoChip* m_tagChip = nullptr;
    QPushButton* m_cta = nullptr;
    QPushButton* m_closeBtn = nullptr;
    QWidget* m_left = nullptr;
    QWidget* m_right = nullptr;
    QWidget* m_divider = nullptr;

    BoardColorPopover* m_colorPop = nullptr;
    LocationPopover* m_locPop = nullptr;
    TagPickPopover* m_tagPop = nullptr;
};

} // namespace finily
