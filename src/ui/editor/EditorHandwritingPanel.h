#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QPointer>
#include <QRectF>

namespace finily {

class CanvasWidget;

// Panel flotante «Letra bonita» (estilo StarNote, PC y tableta):
// - Modo Fuente bonita: convierte párrafos manuscritos con PP-OCRv5 (7,5 MB, español completo)
//   a cualquiera de las 5 fuentes manuscritas/limpias embebidas.
// - Modo Pulir trazos: mejora geométrica pura en C++ (0 MB IA) conservando la propia letra.
class EditorHandwritingPanel : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorHandwritingPanel(CanvasWidget* canvas, QWidget* parent = nullptr);

    void syncFromCanvas();
    void applyEditorTheme(bool dark) override;

signals:
    void sizeChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    enum class Zone {
        None,
        AutoToggle,
        StyleBase, // StyleBase + [0..11] (todas las fuentes disponibles)
        FollowToggle = StyleBase + 16,
        SizeMinus,
        SizePlus,
        LineMinus,
        LinePlus,
        SnapToggle,
    };

    void updateLayout();
    void setConfig(const HandwritingBeautifyConfig& next);
    void paintSwitchRow(QPainter& p, const QRectF& r, const QString& label, bool on, bool hovered) const;
    void paintStepperRow(QPainter& p, const QRectF& r, const QString& label, const QString& value,
                         const QRectF& minusR, const QRectF& plusR, int hoverSide) const;
    QRectF autoRowRect() const;
    QRectF styleRowRect(int index) const;
    QRectF followRowRect() const;
    QRectF sizeRowRect() const;
    QRectF sizeMinusRect() const;
    QRectF sizePlusRect() const;
    QRectF lineRowRect() const;
    QRectF lineMinusRect() const;
    QRectF linePlusRect() const;
    QRectF snapRowRect() const;
    Zone zoneAt(const QPointF& pos) const;

    QPointer<CanvasWidget> m_canvas;
    EditorSegControl* m_modeSeg = nullptr;
    HandwritingBeautifyConfig m_config;
    bool m_modelReady = false;
    bool m_runtimeAvailable = true;
    bool m_downloading = false;
    Zone m_hover = Zone::None;
};

} // namespace finily
