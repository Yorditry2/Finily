#pragma once

#include "core/Types.h"
#include "core/Utils.h"
#include "ui/editor/EditorTheme.h"
#include "ui/editor/LiveSlide.h"

#include <QRect>
#include <QVector>

#include <functional>

class QTimer;
class QVariantAnimation;

namespace finily {

// Una barra que se puede llevar a cualquiera de los cuatro bordes. No sabe qué lleva dentro: cada barra le
// da una lista de piezas y ella las coloca, las pinta y reparte los toques.
class EditorBar : public EditorGlassCard {
    Q_OBJECT

public:
    static constexpr int kThick = 60; // por dentro siempre mide esto; se pinta y se toca a escala
    static int inner() { return tabletUi() ? 50 : kThick; } // en la tableta, más delgada

    static int sizeIndex(); // 0 pequeña, 1 normal, 2 grande
    static void setSizeIndex(int index);
    static qreal scale();
    static int thick(); // en pantalla
    static bool isLocked(); // sin asa: no se arrastra
    static void setLocked(bool locked);
    static bool isFixed(); // pegadas al borde en vez de separadas
    static void setFixed(bool fixed);
    // Suelta; pegada a su borde; o encima de una franja que ya pinta el fondo.
    enum class Seat { Loose, Edge, Strip };
    void setSeat(Seat seat);
    Seat seat() const { return m_seat; }
    void refreshLook(); // cambió el tamaño o si está fija

    explicit EditorBar(QWidget* parent = nullptr);

    ToolbarDockMode side() const { return m_side; }
    bool vertical() const { return m_side == ToolbarDockMode::Left || m_side == ToolbarDockMode::Right; }
    bool isEmpty() const { return m_items.isEmpty(); }
    void fitLength(int length);
    // Dónde está una pieza, en coordenadas del padre; si no la hay, toda la barra.
    QRect itemRect(const QString& key) const;
    bool hasItem(const QString& key) const { return indexOf(key) >= 0; }

    // Abajo, sobre la hoja, se queda tenue mientras no se la busca para dejar ver lo escrito.
    void wake();
    void rest(); // en un momento, si nada lo impide
    static bool dimsWhenIdle(); // Ajustes › Avanzado
    static void setDimsWhenIdle(bool dims);
    bool isResting() const { return m_resting; }
    void setStaysAwake(std::function<bool()> staysAwake) { m_staysAwake = std::move(staysAwake); }

signals:
    void tooltipRequested(const QString& text, const QRect& anchorInParent, bool above, bool beside);
    void moving(const QPoint& at);
    void docked(const QPoint& at); // se soltó aquí (en el padre)
    void swipedUp(); // en la fila de arriba, para esconderla

protected:
    enum class Look {
        Button, // fondo redondo al pasar y al elegirlo
        Bare    // lo pinta todo ella: lápices, colores, deslizadores
    };
    struct Item {
        QString key;
        qreal length = 40.0;
        QString tip;
        std::function<void(QPainter&, const QRectF&, bool hovered)> paint;
        std::function<void(const QRect& anchor)> tap;
        std::function<void(const QRect& anchor)> menu;          // clic derecho
        std::function<void(double value, bool finished)> slide; // de 0 a 1
        double value = 0.0;
        int steps = 0; // con pasos: los puntos y el número los pinta la barra
        bool on = false;
        bool newGroup = false; // delante va una rayita
        bool repeats = false;  // dejándolo pulsado sigue
        Look look = Look::Button;
        QWidget* field = nullptr;
        QColor onColor; // fondo cuando está elegido; sin color, el gris de siempre
        QRectF rect;
    };

    // Las piezas para este momento. roomy: hay sitio para palabras y deslizadores; si no, solo iconos.
    virtual QVector<Item> build(bool roomy) = 0;
    void rebuild(ToolbarDockMode side);

    // Piezas corrientes
    Item icon(const QString& key, const QString& name, const QString& tip, bool on, std::function<void()> tap,
              const QString& pack = QStringLiteral("ui"));
    Item chip(const QString& key, const QString& name, const QString& text, bool on, std::function<void()> tap,
              const QString& pack = QStringLiteral("ui"));
    Item label(const QString& text, qreal length, bool strong) const;

    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    int indexOf(const QString& key) const;
    int indexAt(const QPointF& pos) const;
    QRect anchorOf(const Item& item) const;
    QRectF gripRect() const;
    qreal gripLength() const;
    void slideTo(const QPointF& pos, bool finished);
    void setHover(int index);
    qreal lengthOf(const QVector<Item>& items) const;
    void moveKnob();
    void paintBar(QPainter& p);
    void paintBack(QPainter& p) const;
    Seat m_seat = Seat::Loose;
    void setResting(bool resting);
    void setStrength(qreal strength);

    bool m_roomy = true;
    QVector<Item> m_items;
    ToolbarDockMode m_side = ToolbarDockMode::Top;
    int m_limit = 4000;
    int m_hover = -1;
    int m_pressed = -1;
    int m_slide = -1;
    bool m_gripped = false;
    bool m_moving = false;
    bool m_longPressed = false;
    QPointF m_pressPos;
    LiveSlide m_live;
    QTimer* m_repeat = nullptr;
    QTimer* m_longPress = nullptr;
    QTimer* m_restTimer = nullptr;
    QVariantAnimation* m_strengthAnim = nullptr;
    qreal m_strength = 1.0; // 1: se ve entera
    bool m_resting = false;
    std::function<bool()> m_staysAwake;
    // El fondo de color de lo elegido se desliza de un botón a otro.
    QVariantAnimation* m_knobAnim = nullptr;
    QRectF m_knob, m_knobFrom, m_knobTo;
    QColor m_knobColor, m_knobColorFrom, m_knobColorTo;
};

} // namespace finily
