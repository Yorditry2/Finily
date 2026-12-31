#pragma once

#include "ui/editor/EditorBar.h"

#include <QPointer>

namespace finily {

class CanvasWidget;

// Las herramientas. La elegida lleva de fondo el color con que escribe; lo demás de cada una está en EditorOptionsBar.
class EditorToolsBar : public EditorBar {
    Q_OBJECT

public:
    explicit EditorToolsBar(CanvasWidget* canvas, QWidget* parent = nullptr);

    void syncFromCanvas(ToolbarDockMode side) { rebuild(side); }
    void setElementsOpen(bool open);
    static QString toolKeyName(ToolType tool); // cómo se llama su pieza: la usan las pruebas
    static constexpr int kElementsId = -2;
    static QVector<EditorDropdownItem> toolMenu(ToolType now, bool inClass); // las mismas, en lista

signals:
    void toolSelected(ToolType tool);
    void elementsToggled();

protected:
    QVector<Item> build(bool roomy) override;

private:
    QPointer<CanvasWidget> m_canvas;
    bool m_elementsOpen = false;
};

} // namespace finily
