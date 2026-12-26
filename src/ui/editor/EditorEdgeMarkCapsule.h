#pragma once

#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QPointF>
#include <QPointer>
#include <QVector>

namespace finily {

class CanvasWidget;

// Cápsula de marcas geométricas en arista + «Resaltar tramo» con el color activo.
class EditorEdgeMarkCapsule : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorEdgeMarkCapsule(CanvasWidget* canvas, QWidget* parent = nullptr);

    void showAtWorldPoint(const QPointF& worldPos, const QColor& activeColor);
    void applyEditorTheme(bool dark) override;

signals:
    void visibilityChanged();

private:
    QPointer<CanvasWidget> m_canvas;
    QPointF m_worldPos;
    QColor m_activeColor{"#FACC15"};
    QVector<EditorIconButton*> m_markBtns;
    EditorChipButton* m_highlightBtn = nullptr;
};

} // namespace finily
