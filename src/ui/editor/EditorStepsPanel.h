#pragma once

#include "ui/editor/EditorTheme.h"

#include <QPointer>

namespace finily {

class CanvasWidget;
class EditorIconButton;
class EditorPillButton;
class EditorSegControl;

// El orden de la clase: una miniatura por paso, de lo primero a lo último. Preparando se arrastran
// para cambiarlas de sitio; con los alumnos mirando, tocar una la muestra. En la otra pestaña, las escenas: las partes
// de la hoja por las que va la clase.
class EditorStepsPanel : public EditorGlassCard {
    Q_OBJECT

public:
    static int panelWidth() { return tabletUi() ? 304 : 264; }

    explicit EditorStepsPanel(CanvasWidget* canvas, QWidget* parent = nullptr);

    void syncFromCanvas();
    void applyEditorTheme(bool dark) override;

signals:
    void closeRequested();
    void playRequested(); // solo en la tableta

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    class OrderList;
    class StepList;
    class SceneList;

    bool onScenes() const;
    void applyTab(); // dice al lienzo qué se está preparando

    QPointer<CanvasWidget> m_canvas;
    EditorSegControl* m_tabs = nullptr;
    StepList* m_list = nullptr;
    SceneList* m_scenes = nullptr;
    EditorIconButton* m_close = nullptr;
    EditorPillButton* m_order = nullptr; // solo con la lista vacía
    EditorPillButton* m_keep = nullptr;  // guarda como escena lo que se está viendo
    EditorPillButton* m_play = nullptr;  // en la tableta, donde la clase se ve en la misma hoja
};

} // namespace finily
