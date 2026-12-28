#pragma once

#include "ui/editor/EditorTheme.h"

#include <QPointer>

namespace finily {

class CanvasWidget;
class EditorIconButton;
class EditorPillButton;

// El orden de la clase: una miniatura por paso, de lo primero a lo último. Preparando se arrastran
// para cambiarlas de sitio; con los alumnos mirando, tocar una la muestra.
class EditorStepsPanel : public EditorGlassCard {
    Q_OBJECT

public:
    static constexpr int kWidth = 264;

    explicit EditorStepsPanel(CanvasWidget* canvas, QWidget* parent = nullptr);

    void syncFromCanvas();
    void applyEditorTheme(bool dark) override;

signals:
    void closeRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    class StepList;

    QPointer<CanvasWidget> m_canvas;
    StepList* m_list = nullptr;
    EditorIconButton* m_close = nullptr;
    EditorPillButton* m_order = nullptr; // solo con la lista vacía
};

} // namespace finily
