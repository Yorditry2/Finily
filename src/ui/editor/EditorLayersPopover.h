#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QPointer>
#include <QStringList>
#include <QVector>

#include <functional>

namespace finily {

class CanvasWidget;
class EditorLineEdit;
class EditorPillButton;
class EditorSlider;

// Panel Apple limpio para gestionar capas por página (solo UI tableta).
// Cada fila muestra su capa y lleva ojo, candado y ⋯ (nombre, unir y eliminar); se ordenan manteniéndolas pulsadas.
class EditorLayersPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorLayersPopover(CanvasWidget* canvas, QWidget* parent = nullptr);

    void syncFromCanvas();
    void applyEditorTheme(bool dark) override;

    // Lo pone la barra: el menú va encima de esta tarjeta, en coordenadas de su padre.
    std::function<void(const QRect& anchor, const QVector<EditorDropdownItem>& items, std::function<void(int)> picked)> openMenu;

protected:
    void paintEvent(QPaintEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    static constexpr int kWidth = 340;
    class LayerList;

    void layoutControls();
    void openLayerMenu(int index, const QRectF& button);
    void startRename(const QString& id);
    int listHeight() const;
    void finishRename(bool commit);
    int activeLayerIndex() const;

    QPointer<CanvasWidget> m_canvas;
    QVector<PageLayer> m_layers;
    QString m_activeId;
    QStringList m_thumbKey; // de qué hoja y capas son las miniaturas
    QString m_renamingId;

    EditorPillButton* m_addBtn = nullptr;
    LayerList* m_list = nullptr;
    EditorSlider* m_opacitySlider = nullptr;
    EditorLineEdit* m_renameEdit = nullptr;
};

} // namespace finily
