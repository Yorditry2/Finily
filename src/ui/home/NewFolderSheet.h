#pragma once

#include "engine/LibraryStore.h"
#include "ui/home/GlassSheet.h"

class QLineEdit;

namespace finily {

class ColorDots;
class FolderPreview;
class FormGroup;
class LocationPopover;
class SymbolDots;

// «Nueva carpeta» y «Editar carpeta»: la carpeta cambia frente a ti al elegir color e icono.
class NewFolderSheet : public GlassSheet {
    Q_OBJECT

public:
    explicit NewFolderSheet(QWidget* parent = nullptr);

    void setFolders(const QVector<FolderMeta>& folders);
    void openCreate(const QString& parentRelativePath, const HomePalette& pal, bool dark);
    void openEdit(const FolderMeta& folder, const HomePalette& pal, bool dark);

signals:
    void createSubmitted(const QString& parentRelativePath, const QString& name,
                         int colorIndex, int iconIndex);
    void editSubmitted(const QString& relativePath, const QString& newName,
                       int colorIndex, int iconIndex);

protected:
    void onConfirmed() override;
    void onClosing() override;
    void hideEvent(QHideEvent* event) override;

private:
    void present(const HomePalette& pal, bool dark);
    void refreshState();

    bool m_editMode = false;
    QString m_parentRelPath;
    QString m_editRelPath;
    int m_colorIndex = 0;
    int m_iconIndex = 0;
    QVector<FolderMeta> m_folders;

    FolderPreview* m_preview = nullptr;
    QLineEdit* m_nameEdit = nullptr;
    ColorDots* m_dots = nullptr;
    SymbolDots* m_icons = nullptr;
    FormGroup* m_rows = nullptr; // Dentro de
    LocationPopover* m_locPop = nullptr;
};

} // namespace finily
