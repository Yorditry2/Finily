#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QVector>

namespace finily {

// Selector de color pensado para clase:
//  · Arriba: los 5 colores de la barra (modo herramienta). Tocar uno = editar ese.
//  · Pestañas: Tonos (rejilla lista para usar) · Paletas · Personalizado (degradado + hex).
class EditorColorPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorColorPopover(QWidget* parent = nullptr);

    void setColor(const QColor& color);
    QColor color() const { return m_color; }
    void applyEditorTheme(bool dark) override;
    // Modo herramienta: muestra los 5 colores de la barra y la pestaña Paletas.
    void setPaletteMode(bool on, const QVector<QColor>& barColors = {}, int activeSlot = 0);

signals:
    void paletteChosen(const QVector<QColor>& colors);
    void slotSelected(int index);
    void colorPicked(const QColor& color);
    void colorCommitted(const QColor& color);
    void closeRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    enum class DragMode { None, SvSquare, HueBar };
    enum class Tab { Tones = 0, Palettes = 1, Custom = 2 };

    QVector<Tab> visibleTabs() const;
    QRectF tabRect(int visibleIndex) const;
    QRectF slotRect(int index) const;
    QRectF toneRect(int row, int col) const;
    QRectF paletteRowRect(int index) const;
    QRectF svRect() const;
    QRectF hueRect() const;
    int paletteCount() const;
    QVector<QColor> paletteColors(int index) const;
    QString paletteName(int index) const;
    void layoutForMode();
    void updateFromSv(const QPointF& pos);
    void updateFromHue(const QPointF& pos);
    void pickColor(const QColor& c, bool commit);
    void rebuildSvCache();

    QColor m_color{0x02, 0x84, 0xC7};
    qreal m_hue = 0.55;
    qreal m_sat = 0.98;
    qreal m_val = 0.78;
    DragMode m_drag = DragMode::None;
    Tab m_tab = Tab::Tones;
    EditorLineEdit* m_hexEdit = nullptr;
    bool m_paletteMode = false;
    QVector<QColor> m_barColors;
    int m_activeSlot = 0;
    QVector<QColor> m_userPalette;
    QPointF m_hoverPos{-1, -1};
    QImage m_svCache;
    qreal m_cachedHue = -1.0;
};

class EditorFineWidthPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorFineWidthPopover(QWidget* parent = nullptr);

    void configure(ToolType tool, double mm);
    double widthMm() const { return m_widthMm; }
    void applyEditorTheme(bool dark) override;

signals:
    void widthChanged(double mm);
    void closeRequested();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    ToolType m_tool = ToolType::Pen;
    double m_widthMm = 2.4;
    double m_minMm = 0.5;
    double m_maxMm = 8.0;
    double m_stepMm = 0.2;
    EditorSlider* m_slider = nullptr;
};

} // namespace finily
