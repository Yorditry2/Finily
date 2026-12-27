#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QPointer>
#include <QVector>

namespace finily {

class CanvasWidget;
class EditorLineEdit;
class EditorPillButton;
class EditorSlider;

// Panel Apple limpio para gestionar capas por página (solo UI tableta).
// Permite crear, activar, ocultar, bloquear, ajustar opacidad, renombrar,
// reordenar (mantener presionado y arrastrar), combinar hacia abajo y eliminar.
class EditorLayersPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorLayersPopover(CanvasWidget* canvas, QWidget* parent = nullptr);

    void syncFromCanvas();
    void applyEditorTheme(bool dark) override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    class LayerList;

    void layoutControls();
    void startRename();
    void finishRename(bool commit);
    int activeLayerIndex() const;

    QPointer<CanvasWidget> m_canvas;
    QVector<PageLayer> m_layers;
    QString m_activeId;
    bool m_renaming = false;
    QString m_renamingId;

    EditorPillButton* m_addBtn = nullptr;
    LayerList* m_list = nullptr;
    EditorSlider* m_opacitySlider = nullptr;
    EditorLineEdit* m_renameEdit = nullptr;
    EditorPillButton* m_renameBtn = nullptr;
    EditorPillButton* m_mergeBtn = nullptr;
    EditorPillButton* m_deleteBtn = nullptr;
};

} // namespace finily
