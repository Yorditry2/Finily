#pragma once

#include "ui/editor/EditorSheet.h"
#include "ui/editor/MediaPacks.h"

#include <memory>

class QTemporaryDir;

namespace finily {

class PackGrid;

// Crear o editar un paquete de stickers o una sección de Imágenes: su nombre y sus imágenes.
class EditorPackSheet : public EditorSheet {
    Q_OBJECT

public:
    explicit EditorPackSheet(QWidget* parent = nullptr);
    ~EditorPackSheet() override;

    void openPack(PackKind kind, const MediaPack& pack = {}); // sin nombre: uno nuevo
    void addFiles(const QStringList& picked);
    void setPackName(const QString& name);
    void applyEditorTheme(bool dark) override;

signals:
    void saved(PackKind kind, const QString& name);
    void removed();
    void message(const QString& text);

protected:
    void layoutBody(const QRect& body) override;
    void hideEvent(QHideEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void refresh();
    void save();

    PackKind m_kind = PackKind::Stickers;
    QString m_before; // nombre que tenía; vacío si es nuevo
    QStringList m_files;
    std::unique_ptr<QTemporaryDir> m_unpacked; // paquetes de WhatsApp abiertos
    EditorSearchField* m_name = nullptr;
    EditorIconButton* m_remove = nullptr;
    PackGrid* m_grid = nullptr;
};

} // namespace finily
