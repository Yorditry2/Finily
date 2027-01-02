#pragma once

#include "core/Types.h"
#include "ui/editor/EditorOptionsBar.h"
#include "ui/editor/EditorTheme.h"
#include "ui/editor/LiveSlide.h"

#include <QColor>
#include <QVector>

#include <functional>

class QTimer;

namespace finily {

// Selector de color: Colores (rejilla lista para usar), A tu gusto (tono, viveza, claridad y código,
// con el gotero para copiar uno de la hoja) y Paletas (cambian los cinco de la barra).
class EditorColorPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorColorPopover(QWidget* parent = nullptr);

    void setColor(const QColor& color);
    QColor color() const { return m_color; }
    void applyEditorTheme(bool dark) override;
    // Modo herramienta: añade la pestaña Paletas, que compara con los colores de la barra.
    void setPaletteMode(bool on, const QVector<QColor>& barColors = {});
    void setDropperVisible(bool on);
    void setBarColors(const QVector<QColor>& colors); // los de la barra cambiaron con el panel abierto

signals:
    void paletteChosen(const QVector<QColor>& colors);
    void paletteRemoved(const QString& name, const std::function<void()>& undo);
    void colorPicked(const QColor& color, bool live); // live: todavía arrastrando
    void dropperRequested();
    void finished(); // ya se eligió con un solo toque: no queda nada más que hacer aquí
    void panelResized();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    enum class Tab { Tones = 0, Custom = 1, Palettes = 2 };

    void setTab(Tab tab);
    QRectF toneRect(int row, int col) const;
    QRectF paletteRowRect(int index) const;
    QRectF barRect(int index) const; // 0 = tono, 1 = viveza, 2 = claridad
    int hitAt(const QPointF& pos) const; // casilla, fila o deslizador según la pestaña
    QRectF removeRect(int index) const; // la ✕ de su fila
    int paletteCount() const { return int(m_palettes.size()); }
    void loadPalettes();
    void removePalette(int index);
    void dragBar(qreal x);
    void pickColor(const QColor& c, bool commit);

    QColor m_color{0x02, 0x84, 0xC7};
    std::array<qreal, 3> m_hsl{0.55, 0.98, 0.39};
    int m_dragBar = -1;
    bool m_choosing = false;
    int m_hover = -1;
    Tab m_tab = Tab::Tones;
    EditorSegControl* m_seg = nullptr;
    EditorLineEdit* m_hexEdit = nullptr;
    EditorIconButton* m_dropper = nullptr;
    bool m_canCopy = true;
    bool m_paletteMode = false;
    QVector<QColor> m_barColors;
    struct Palette {
        QString name; // vacío: la propia
        QVector<QColor> colors;
    };
    QVector<Palette> m_palettes;
    bool m_overRemove = false;
    QTimer* m_hold = nullptr; // dejar apretada una fila también la quita
    LiveSlide m_live;
};

// Un deslizador en su ventanita: el tamaño del punto que se tocó o, con la barra de pie, cualquier otro.
class EditorSliderPopover : public EditorGlassCard {
    Q_OBJECT

public:
    explicit EditorSliderPopover(QWidget* parent = nullptr);

    void configure(const EditorSliderSpec& spec);
    double value() const { return m_spec.value; } // de 0 a 1

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    void dragTo(qreal x, bool finished);
    EditorSliderSpec m_spec;
    bool m_dragging = false;
    LiveSlide m_live;
};

} // namespace finily
