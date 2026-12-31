#pragma once

#include "core/Types.h"

#include <QElapsedTimer>
#include <QEvent>
#include <QHash>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>
#include <QVector>

#include <functional>
#include <utility>

class QScrollArea;
class QScrollBar;
class QTouchEvent;
class QWidget;
class QWindow;

namespace finily {

class CanvasWidget;

// Dedos en pantallas táctiles, todo en un solo sitio. Recibe los toques antes que los widgets y los
// convierte en lo que ya entienden: rueda (desplazar), Ctrl+rueda (pellizcar) y ratón (tocar y arrastrar).
// En el lienzo, con «Ignorar la palma», un dedo mueve la hoja y solo el lápiz escribe.
class TouchInput : public QObject {
public:
    explicit TouchInput(QWidget* root); // la ventana principal, ya creada

    std::function<void(int fingers)> onFingersTap; // toque corto en la hoja con dos o tres dedos a la vez
    std::function<void()> onSheetTouched; // un dedo va a mover la hoja: cerrar lo que esté abierto encima

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Mode { Idle, Waiting, Mouse, Scroll, Swipe, Pinch, Ignored };

    void handleTouch(QTouchEvent* event);
    void begin(const QPointF& pos);
    void moveOne(const QPointF& pos);
    void endPinch();
    void moveTwo(const QPointF& a, const QPointF& b);
    void finish(const QPointF& pos);
    void cancel();
    void clearTouchSelection();
    bool penBlocksCanvas(const CanvasWidget* canvas) const;
    void cancelCanvasPalm(bool restoreViewport);
    void watchTap(const QTouchEvent& event);
    bool finishTap();
    void pressMouse(Qt::MouseButton button);
    void sendMouse(QEvent::Type type, const QPointF& pos, Qt::MouseButton button, Qt::MouseButtons buttons);
    void dropMouse();
    bool scroll(const QPointF& delta, bool probe);
    bool sendWheel(const QPoint& pixels, int zoom, const QPointF& pos);
    QPointF releaseSpeed() const;
    void coast();
    void scrollList(QScrollArea* area, QScrollBar* bar, int dy);
    void showListPull();
    bool calmSheet() const; // la hoja en tableta: menos inercia y zoom solo a propósito
    bool isPulled() const;
    void releasePull();
    void trackFinger(const QPointF& pos);

    QWidget* m_root;
    QWindow* m_window;
    QPointer<QWidget> m_target;
    Mode m_mode = Mode::Idle;
    bool m_onCanvas = false;
    bool m_onTextInput = false;
    bool m_allowFingerTapSelect = false;
    QPointer<CanvasWidget> m_touchSelectCanvas;
    QPointer<CanvasWidget> m_swiped; // la hoja que quizá aún está acabando de pasar
    bool m_decided = false;   // ya se sabe si este dedo desplaza o arrastra
    bool m_pinched = false;     // en este gesto ya hubo dos dedos: al soltar no hay inercia
    bool m_settling = false;    // queda un dedo tras pellizcar y aún no arrastra a propósito
    bool m_zoomWaiting = false; // dos dedos puestos, sin separarse lo bastante para hacer zoom
    bool m_penDown = false;
    bool m_penInProximity = false;
    QPointF m_start, m_last;
    QPointF m_carry;          // lo que queda por debajo de un píxel
    double m_spread = 0.0;    // separación de los dos dedos
    double m_zoomCarry = 0.0;
    QPointF m_speed;          // px/ms, para la inercia
    ulong m_eventTime = 0;    // hora del toque según la pantalla: llegan en ráfagas y el reloj propio engaña
    QVector<std::pair<ulong, QPointF>> m_trail; // por dónde pasó el dedo al desplazar
    QHash<int, QPointF> m_tapSpots; // dónde se posó cada dedo
    bool m_tapPossible = false;
    ulong m_tapStart = 0;
    Viewport m_tapView;             // la hoja antes del toque: los dedos siempre resbalan un poco
    QElapsedTimer m_clock, m_sincePen, m_sincePenNear, m_sincePenLeave, m_touchBeginClock;
    QPointer<QScrollArea> m_list; // la lista de la que se tira más allá del tope
    double m_listPull = 0.0;
    QVariantAnimation m_listBack;
    QTimer m_holdTimer, m_menuTimer, m_coastTimer;
};

} // namespace finily
