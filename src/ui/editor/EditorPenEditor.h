#pragma once

#include "ui/CanvasWidget.h"
#include "ui/editor/EditorTheme.h"

namespace finily {

class EditorColorPopover;

// Hacer un lápiz o un resaltador nuevo para el estuche: qué punta, qué grosor y qué color, viéndolo escribir.
class EditorPenEditor : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorPenEditor(QWidget* parent = nullptr);

    void configure(const InkPreset& start, bool darkSheet, const QColor& sheet);
    void setColor(const QColor& color); // el del gotero
    void applyEditorTheme(bool dark) override;

signals:
    void accepted(const InkPreset& preset);
    void dropperRequested();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    InkPreset m_pen;
    bool m_darkSheet = false;
    QColor m_sheet;
    EditorSegControl* m_tip = nullptr;
    EditorSlider* m_width = nullptr;
    EditorSlider* m_opacity = nullptr;
    EditorColorPopover* m_color = nullptr;
    EditorChipButton* m_add = nullptr;
};

} // namespace finily
