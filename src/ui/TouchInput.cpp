#include "ui/TouchInput.h"

#include "core/Utils.h"
#include "ui/CanvasWidget.h"

#include <QAbstractScrollArea>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <QTouchEvent>
#include <QWheelEvent>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace finily {
namespace {

constexpr double kSlop = 9.0;      // hasta aquí sigue siendo un toque quieto
constexpr int kPressMs = 110;      // quieto este tiempo, el botón ya se ve pulsado
constexpr int kMenuMs = 550;       // quieto en la hoja, un lápiz, un elemento o una etiqueta: su menú
constexpr int kAfterPenMs = 280;   // recién usado el lápiz, un toque en la hoja es la palma
constexpr int kAfterPenLeftMs = 140; // si ya salió de proximidad, pellizco/paneo se desbloquea antes
constexpr ulong kTapMs = 280;      // con dos o tres dedos, más largo ya no es un toque
constexpr double kTapSlop = 14.0;
constexpr double kDragSlop = 4.0;  // donde el dedo hace de ratón se arrastra casi enseguida
constexpr int kPenNearMs = 220;    // con el lápiz encima, varios contactos son la mano
constexpr int kProximityStaleMs = 2500; // salvaguarda si un digitalizador no envía LeaveProximity
constexpr int kPalmRollbackMs = 350;    // deshace un breve movimiento de la palma al llegar el lápiz
constexpr ulong kTrailMs = 80;     // la velocidad al soltar es la de este último tramo
constexpr double kMaxSpeed = 3.0;  // px/ms
// La hoja en tableta: calmada, se queda donde la deja el dedo salvo que se la lance de verdad.
constexpr double kSheetFling = 0.25;      // px/ms; más despacio no es un lanzamiento
constexpr ulong kSheetRestMs = 35;        // el dedo ya se había parado al levantarse
constexpr double kSheetBrake = 0.0015;    // px/ms²; roce fijo: frena pronto lo lento y no deja cola
constexpr double kZoomSlop = 20.0;        // dos dedos que arrastran siempre se abren o cierran un poco
constexpr double kZoomGain = 0.7;         // un pellizco avanza menos que los dedos: se llega por pasos, no de golpe
constexpr double kSwipeSlope = 1.5;       // así de tumbado, el dedo quiere pasar de página y no bajar
constexpr QPointF kOutside{-10000.0, -10000.0}; // soltar aquí no activa ningún botón

double length(const QPointF& p) { return std::hypot(p.x(), p.y()); }

// El lápiz escribe con estas; el dedo mueve la hoja.
// Con rechazo de palma activo (modo lápiz en tableta), Seleccionar y Lazo también
// mueven la hoja con 1 dedo para no seleccionar áreas por accidente: solo el lápiz traza áreas.
bool fingerPans(const CanvasWidget& canvas) {
    switch (canvas.tool()) {
    case ToolType::Hand: return true;
    case ToolType::Text:
    case ToolType::Fill: return false;
    default: return canvas.palmRejectionEnabled();
    }
}

// Lo que con ratón se abre con clic derecho, con el dedo se abre dejándolo quieto.
bool opensMenu(const QWidget* w) {
    for (; w; w = w->isWindow() ? nullptr : w->parentWidget())
        if (const QVariant menu = w->property("longPressMenu"); menu.isValid())
            return menu.toBool();
    return false;
}

bool isTextInputWidget(const QWidget* w) {
    for (; w && !w->isWindow(); w = w->parentWidget()) {
        if (qobject_cast<const CanvasWidget*>(w))
            return false;
        if (w->testAttribute(Qt::WA_InputMethodEnabled))
            return true;
    }
    return false;
}

bool isMagnifierWritingView(const QWidget* w) {
    for (; w && !w->isWindow(); w = w->parentWidget()) {
        if (w->property("magnifierWritingView").toBool())
            return true;
    }
    return false;
}

QScrollBar* scrollBarFor(QWidget* w, bool horizontal) {
    auto* area = qobject_cast<QAbstractScrollArea*>(w);
    if (!area)
        return nullptr;
    // De lado solo se desplaza lo hecho para eso: unos píxeles de más no le quitan el gesto a un deslizador.
    if (horizontal && area->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff)
        return nullptr;
    QScrollBar* bar = horizontal ? area->horizontalScrollBar() : area->verticalScrollBar();
    return bar && bar->maximum() - bar->minimum() > (horizontal ? 24 : 0) ? bar : nullptr;
}

} // namespace

TouchInput::TouchInput(QWidget* root)
    : QObject(root)
    , m_root(root)
    , m_window(root->windowHandle()) {
    Q_ASSERT(m_window);
    m_window->installEventFilter(this);
    if (auto* app = QCoreApplication::instance())
        app->installEventFilter(this);

    m_holdTimer.setSingleShot(true);
    m_holdTimer.setInterval(kPressMs);
    connect(&m_holdTimer, &QTimer::timeout, this, [this] {
        if (m_mode != Mode::Waiting || m_onCanvas)
            return;
        pressMouse(Qt::LeftButton);
    });
    m_menuTimer.setSingleShot(true);
    m_menuTimer.setInterval(kMenuMs);
    connect(&m_menuTimer, &QTimer::timeout, this, [this] {
        if (m_mode == Mode::Mouse && !m_decided && opensMenu(m_target))
            dropMouse(); // ya estaba pulsado: que al soltar no cuente como toque
        else if (m_mode != Mode::Waiting || !m_onCanvas)
            return;
        m_mode = Mode::Ignored;
        sendMouse(QEvent::MouseButtonPress, m_start, Qt::RightButton, Qt::RightButton);
        sendMouse(QEvent::MouseButtonRelease, m_start, Qt::RightButton, Qt::NoButton);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        if (!m_target || qobject_cast<CanvasWidget*>(m_target.data()))
            return;
        // Desde Qt 6.8 este aviso solo acompaña a los clics que llegan del sistema; carpetas y etiquetas esperan por él.
        QContextMenuEvent e(QContextMenuEvent::Mouse, m_target->mapFrom(m_root, m_start.toPoint()),
                            m_window->mapToGlobal(m_start.toPoint()));
        QCoreApplication::sendEvent(m_target, &e);
#endif
    });
    m_coastTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_coastTimer, &QTimer::timeout, this, &TouchInput::coast);
    m_listBack.setDuration(420);
    m_listBack.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_listBack, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        m_listPull = v.toDouble();
        showListPull();
    });
}

bool TouchInput::eventFilter(QObject* watched, QEvent* event) {
    if (watched == QCoreApplication::instance()) {
        switch (event->type()) {
        case QEvent::TabletEnterProximity:
            m_penInProximity = true;
            m_sincePenNear.start();
            if (m_mode != Mode::Idle || m_coastTimer.isActive())
                cancelCanvasPalm(true);
            return false;
        case QEvent::TabletLeaveProximity:
            m_penInProximity = false;
            m_penDown = false;
            m_sincePenLeave.start();
            return false;
        case QEvent::ApplicationDeactivate:
            endPinch();
            m_penInProximity = false;
            m_penDown = false;
            return false;
        default:
            return false;
        }
    }
    if (watched != m_window)
        return false;
    switch (event->type()) {
    case QEvent::TabletEnterProximity:
        m_penInProximity = true;
        m_sincePenNear.start();
        if (m_mode != Mode::Idle || m_coastTimer.isActive())
            cancelCanvasPalm(true);
        return false;
    case QEvent::TabletLeaveProximity:
        m_penInProximity = false;
        m_penDown = false;
        m_sincePenLeave.start();
        return false;
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::TabletRelease: {
        const bool down = static_cast<QTabletEvent*>(event)->buttons().testFlag(Qt::LeftButton);
        m_penInProximity = true;
        m_sincePenNear.start();
        if (down && !m_penDown) { // empieza a escribir: lo que hubiera de dedos era la palma
            m_coastTimer.stop();
            cancelCanvasPalm(true);
            cancel();
            if (m_swiped)
                m_swiped->settlePageSwipe(); // se escribe en la página nueva, no en la que se va
        } else if (!down && !m_penDown) {
            if (m_mode != Mode::Idle || m_coastTimer.isActive())
                cancelCanvasPalm(true);
        }
        if (down || m_penDown)
            m_sincePen.start();
        m_penDown = down;
        return false;
    }
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
        event->accept();
        handleTouch(static_cast<QTouchEvent*>(event));
        return true;
    case QEvent::TouchCancel:
        event->accept();
        cancel();
        m_mode = Mode::Idle;
        return true;
    default:
        return false;
    }
}

void TouchInput::handleTouch(QTouchEvent* event) {
    m_eventTime = event->timestamp();
    watchTap(*event);
    std::array<QPointF, 8> down{};
    int downCount = 0;
    QPointF lifted = m_last;
    for (const QEventPoint& p : event->points()) {
        if (p.state() == QEventPoint::Released)
            lifted = p.scenePosition();
        else if (downCount < int(down.size()))
            down[size_t(downCount++)] = p.scenePosition();
    }
    if (event->type() == QEvent::TouchBegin) {
        endPinch();
        if (m_mode != Mode::Idle) {
            m_holdTimer.stop();
            m_menuTimer.stop();
            if (m_mode == Mode::Mouse)
                dropMouse();
        }
        clearTouchSelection();
        m_allowFingerTapSelect = false;
        m_mode = Mode::Idle;
    }
    if (event->type() == QEvent::TouchEnd || downCount == 0) {
        endPinch();
        if (!finishTap())
            finish(lifted);
        clearTouchSelection();
        m_allowFingerTapSelect = false;
        m_mode = Mode::Idle;
        m_onTextInput = false;
        return;
    }
    if (m_mode == Mode::Ignored)
        return;
    if (m_mode == Mode::Idle)
        begin(down[0]);
    if (m_mode == Mode::Ignored)
        return;
    if (downCount >= 2)
        moveTwo(down[0], down[1]);
    else
        moveOne(down[0]);
}

void TouchInput::begin(const QPointF& pos) {
    m_coastTimer.stop();
    if (m_swiped)
        m_swiped->settlePageSwipe();
    m_start = m_last = pos;
    m_carry = m_speed = {};
    m_trail.clear();
    m_zoomCarry = 0.0;
    m_decided = false;
    m_pinched = m_settling = false;
    m_clock.start();
    m_touchBeginClock.start();
    m_target = m_root->childAt(pos.toPoint());
    if (!m_target)
        m_target = m_root;
    auto* canvas = qobject_cast<CanvasWidget*>(m_target.data());
    // La superficie GPU cubre el lienzo.
    if (!canvas && m_target->parentWidget())
        canvas = m_target->inherits("QOpenGLWidget") ? qobject_cast<CanvasWidget*>(m_target->parentWidget()) : nullptr;
    if (canvas)
        m_target = canvas;
    m_onCanvas = canvas != nullptr;
    const bool onMagnifierView = !m_onCanvas && isMagnifierWritingView(m_target);
    m_onTextInput = !m_onCanvas && !onMagnifierView && isTextInputWidget(m_target);
    m_allowFingerTapSelect = false;
    clearTouchSelection();
    if (penBlocksCanvas(canvas)) {
        m_mode = Mode::Ignored;
        return;
    }
    if (onMagnifierView) {
        const CanvasWidget* hostCanvas = qobject_cast<CanvasWidget*>(m_root);
        if (!hostCanvas)
            hostCanvas = m_root->findChild<CanvasWidget*>();
        if (penBlocksCanvas(hostCanvas)) {
            m_mode = Mode::Ignored;
            return;
        }
    }
    m_mode = Mode::Waiting;
    if (canvas)
        m_tapView = canvas->viewport();
    if (m_onTextInput || onMagnifierView) {
        m_decided = true;
        m_holdTimer.start();
    } else if (!m_onCanvas) {
        m_holdTimer.start();
        m_menuTimer.start();
    } else if (fingerPans(*canvas)) {
        const QPointF canvasPos = pos - QPointF(canvas->mapTo(m_root, QPoint(0, 0)));
        if (canvas->tool() != ToolType::Hand && canvas->canFingerManipulateSelectionAt(canvasPos)) {
            m_touchSelectCanvas = canvas;
            canvas->setTouchSelectionActive(true);
            m_onCanvas = false;
            m_decided = true;
            m_holdTimer.start();
        } else {
            if (onSheetTouched)
                onSheetTouched();
            m_allowFingerTapSelect = (canvas->tool() != ToolType::Hand);
            m_menuTimer.start();
        }
    } else {
        if (onSheetTouched && !canvas->isInlineTextEditing() && !canvas->hasSelection())
            onSheetTouched();
        m_onCanvas = false; // aquí el dedo es como el ratón, salvo que enseguida llegue otro dedo
        m_decided = true;
        m_holdTimer.start();
    }
}

void TouchInput::moveOne(const QPointF& pos) {
    const QPointF delta = pos - m_last;
    switch (m_mode) {
    case Mode::Waiting:
    case Mode::Mouse: {
        const bool pressed = m_mode == Mode::Mouse;
        const QPointF total = pos - m_start;
        // Al pasar el margen se decide una sola vez: desplazar lo que haya debajo, o arrastrar.
        if (!m_decided) {
            if (length(total) <= kSlop)
                return;
            m_holdTimer.stop();
            m_menuTimer.stop();
            m_decided = true;
            if (auto* canvas = calmSheet() ? qobject_cast<CanvasWidget*>(m_target.data()) : nullptr;
                canvas && std::abs(total.x()) > std::abs(total.y()) * kSwipeSlope && canvas->beginPageSwipe(total.x())) {
                m_mode = Mode::Swipe;
                m_swiped = canvas;
                m_start = m_last = pos;
                trackFinger(pos);
                return;
            }
            if (m_onCanvas || scroll(total, true)) {
                if (pressed)
                    dropMouse();
                m_mode = Mode::Scroll;
                m_last = pos;
                m_clock.restart();
                return;
            }
        }
        if (m_mode == Mode::Waiting) {
            if (length(total) <= kDragSlop)
                return;
            m_holdTimer.stop();
            pressMouse(Qt::LeftButton);
        }
        if (delta.isNull())
            return;
        m_last = pos;
        sendMouse(QEvent::MouseMove, pos, Qt::NoButton, Qt::LeftButton);
        return;
    }
    case Mode::Scroll:
        if (delta.isNull())
            return;
        if (m_settling) { // los dedos no se levantan a la vez: el último no debe correr la hoja
            if (length(delta) <= kSlop)
                return;
            m_settling = false;
            m_last = pos;
            return;
        }
        m_last = pos;
        trackFinger(pos);
        scroll(delta, false);
        return;
    case Mode::Swipe:
        m_last = pos;
        trackFinger(pos);
        if (m_swiped)
            m_swiped->movePageSwipe(pos.x() - m_start.x());
        return;
    case Mode::Pinch: // se levantó uno de los dos: sigue con el otro, sin salto
        endPinch();
        m_mode = Mode::Scroll;
        m_settling = calmSheet();
        m_last = pos;
        m_trail.clear();
        m_clock.restart();
        return;
    default:
        return;
    }
}

void TouchInput::trackFinger(const QPointF& pos) {
    m_clock.restart();
    m_trail.append({m_eventTime, pos});
    if (m_trail.size() > 64)
        m_trail.removeFirst();
}

void TouchInput::moveTwo(const QPointF& a, const QPointF& b) {
    if (m_onTextInput)
        return;
    auto* canvas = qobject_cast<CanvasWidget*>(m_target.data());
    if (penBlocksCanvas(canvas)) {
        cancel();
        return;
    }
    const QPointF center = (a + b) / 2.0;
    const double spread = std::max(24.0, length(a - b));
    if (m_mode != Mode::Pinch) {
        m_holdTimer.stop();
        m_menuTimer.stop();
        if (m_mode == Mode::Mouse) {
            if (canvas) {
                canvas->cancelInteraction(); // el primer dedo no quería dibujar
                sendMouse(QEvent::MouseButtonRelease, m_last, Qt::LeftButton, Qt::NoButton);
            } else {
                dropMouse();
            }
            clearTouchSelection();
        }
        m_allowFingerTapSelect = false;
        if (canvas) {
            canvas->cancelPageSwipe();
            m_onCanvas = true;
            canvas->beginPinch();
        }
        m_mode = Mode::Pinch;
        m_pinched = true;
        m_zoomWaiting = calmSheet();
        m_last = center;
        m_spread = spread;
        m_trail.clear();
        return;
    }
    const QPointF delta = center - m_last;
    m_last = center;
    double factor = 1.0;
    if (!m_zoomWaiting) {
        factor = spread / m_spread;
        if (calmSheet())
            factor = std::pow(factor, kZoomGain);
        m_spread = spread;
    } else if (std::abs(spread - m_spread) > kZoomSlop) {
        m_zoomWaiting = false; // el zoom empieza desde aquí, sin salto
        m_spread = spread;
    }
    if (canvas) {
        canvas->pinchViewport(factor, delta, canvas->mapFrom(m_root, center));
        return;
    }
    scroll(delta, false);
    m_zoomCarry += std::log(factor) / 0.0015; // Ctrl+rueda del panel de referencia
    if (const int zoom = int(m_zoomCarry)) {
        m_zoomCarry -= zoom;
        if (m_target && m_target->inherits("finily::SplitReferencePane"))
            sendWheel({}, zoom, center);
    }
}

// Dos o tres dedos que se posan y se levantan casi a la vez, sin moverse.
void TouchInput::watchTap(const QTouchEvent& event) {
    if (event.type() == QEvent::TouchBegin) {
        m_tapSpots.clear();
        m_tapStart = m_eventTime;
        m_tapPossible = !m_penDown && !m_penInProximity
            && !(m_sincePenNear.isValid() && m_sincePenNear.elapsed() < kPenNearMs);
    }
    for (const QEventPoint& p : event.points()) {
        if (p.state() == QEventPoint::Pressed)
            m_tapSpots.insert(p.id(), p.scenePosition());
        else if (length(p.scenePosition() - m_tapSpots.value(p.id(), kOutside)) > kTapSlop)
            m_tapPossible = false;
    }
}

bool TouchInput::finishTap() {
    auto* canvas = qobject_cast<CanvasWidget*>(m_target.data());
    const int fingers = int(m_tapSpots.size());
    if (!m_tapPossible || !canvas || !onFingersTap || m_mode == Mode::Ignored || m_mode == Mode::Idle
        || m_eventTime - m_tapStart > kTapMs || fingers < 2 || fingers > 3)
        return false;
    m_tapPossible = false;
    canvas->setViewport(m_tapView);
    onFingersTap(fingers);
    return true;
}

void TouchInput::finish(const QPointF& pos) {
    m_holdTimer.stop();
    m_menuTimer.stop();
    switch (m_mode) {
    case Mode::Waiting:
        if (m_onCanvas) {
            if (m_allowFingerTapSelect) {
                if (auto* canvas = qobject_cast<CanvasWidget*>(m_target.data())) {
                    const QPointF canvasPos = pos - QPointF(canvas->mapTo(m_root, QPoint(0, 0)));
                    canvas->touchTapAt(canvasPos);
                }
            }
            break; // un toque corto selecciona en tableta, sin dibujar tinta
        }
        pressMouse(Qt::LeftButton);
        [[fallthrough]];
    case Mode::Mouse:
        sendMouse(QEvent::MouseButtonRelease, pos, Qt::LeftButton, Qt::NoButton);
        break;
    case Mode::Scroll:
        m_speed = m_clock.elapsed() < 60 && !isPulled() ? releaseSpeed() : QPointF();
        if (calmSheet() && (m_pinched || m_trail.isEmpty() || m_eventTime - m_trail.last().first > kSheetRestMs))
            m_speed = {};
        if (length(m_speed) > (calmSheet() ? kSheetFling : 0.15)) {
            m_clock.restart();
            // Al ritmo de la pantalla: a 90, 120 o 144 Hz, 60 pasos por segundo se ven a saltos.
            const double hz = m_window->screen() ? m_window->screen()->refreshRate() : 60.0;
            m_coastTimer.start(std::clamp(int(1000.0 / std::max(hz, 30.0)), 5, 16));
        } else {
            releasePull();
        }
        break;
    case Mode::Swipe:
        if (m_swiped)
            m_swiped->releasePageSwipe(m_eventTime - m_trail.last().first > kSheetRestMs ? 0.0 : releaseSpeed().x());
        break;
    case Mode::Pinch:
        releasePull();
        break;
    default:
        break;
    }
}

void TouchInput::endPinch() {
    if (m_mode == Mode::Pinch) {
        if (auto* canvas = qobject_cast<CanvasWidget*>(m_target.data()))
            canvas->endPinch();
    }
}

void TouchInput::cancel() {
    endPinch();
    m_holdTimer.stop();
    m_menuTimer.stop();
    releasePull();
    if (m_mode == Mode::Swipe && m_swiped)
        m_swiped->cancelPageSwipe();
    if (m_mode == Mode::Mouse) {
        if (auto* canvas = qobject_cast<CanvasWidget*>(m_target.data()))
            canvas->cancelInteraction();
        dropMouse();
    }
    clearTouchSelection();
    m_allowFingerTapSelect = false;
    if (m_mode != Mode::Idle)
        m_mode = Mode::Ignored;
}

void TouchInput::clearTouchSelection() {
    if (m_touchSelectCanvas) {
        m_touchSelectCanvas->setTouchSelectionActive(false);
        m_touchSelectCanvas.clear();
    }
}

bool TouchInput::penBlocksCanvas(const CanvasWidget* canvas) const {
    if (m_penDown)
        return true;
    if (!canvas)
        return false;
    const bool penRecentlyLeft = !m_penInProximity && m_sincePenLeave.isValid()
        && m_sincePenLeave.elapsed() >= 80;
    const int afterPenLimit = penRecentlyLeft ? kAfterPenLeftMs : kAfterPenMs;
    if (m_sincePen.isValid() && m_sincePen.elapsed() < afterPenLimit)
        return true;
    if (canvas->palmRejectionEnabled()) {
        if (m_penInProximity
            && (!m_sincePenNear.isValid() || m_sincePenNear.elapsed() < kProximityStaleMs))
            return true;
        if (!penRecentlyLeft && m_sincePenNear.isValid() && m_sincePenNear.elapsed() < kPenNearMs)
            return true;
    }
    return false;
}

void TouchInput::cancelCanvasPalm(bool restoreViewport) {
    auto* canvas = qobject_cast<CanvasWidget*>(m_target.data());
    if (!canvas || !canvas->palmRejectionEnabled())
        return;
    m_coastTimer.stop();
    if (restoreViewport && m_tapView.zoom > 0.0
        && (m_mode == Mode::Scroll || m_mode == Mode::Pinch)
        && m_touchBeginClock.isValid() && m_touchBeginClock.elapsed() < kPalmRollbackMs) {
        canvas->setViewport(m_tapView);
    }
    if (m_mode != Mode::Idle && m_mode != Mode::Ignored)
        cancel();
}

void TouchInput::pressMouse(Qt::MouseButton button) {
    m_mode = Mode::Mouse;
    sendMouse(QEvent::MouseMove, m_start, Qt::NoButton, Qt::NoButton);
    sendMouse(QEvent::MouseButtonPress, m_start, button, button);
}

void TouchInput::sendMouse(QEvent::Type type, const QPointF& pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
    // Por la ventana, como un ratón de verdad: Qt decide a quién le toca.
    QMouseEvent e(type, pos, pos, m_window->mapToGlobal(pos), button, buttons, Qt::NoModifier,
                  Qt::MouseEventNotSynthesized);
    QCoreApplication::sendEvent(m_window, &e);
}

void TouchInput::dropMouse() {
    sendMouse(QEvent::MouseButtonRelease, kOutside, Qt::LeftButton, Qt::NoButton);
}

// probe: ¿hay algo que desplazar aquí? Si lo hay, ya se mueve.
bool TouchInput::scroll(const QPointF& delta, bool probe) {
    if (!m_target || m_onTextInput)
        return false;
    const bool horizontal = std::abs(delta.x()) > std::abs(delta.y());
    m_carry += delta;
    const QPoint px(int(m_carry.x()), int(m_carry.y()));
    if (px.isNull())
        return false;
    if (auto* canvas = m_onCanvas ? qobject_cast<CanvasWidget*>(m_target.data()) : nullptr) {
        canvas->touchScroll(px);
        m_carry -= px;
        return true;
    }
    for (QWidget* w = m_target; w; w = w->isWindow() ? nullptr : w->parentWidget()) {
        QScrollBar* const v = scrollBarFor(w, false);
        QScrollBar* const h = scrollBarFor(w, true);
        if ((probe && (horizontal ? h : v)) || (!probe && (h || v))) {
            if (h)
                h->setValue(h->value() - px.x());
            if (v)
                scrollList(qobject_cast<QScrollArea*>(w), v, px.y());
            m_carry -= px;
            return true;
        }
    }
    // Deslizadores y colores se arrastran de lado: ahí manda el ratón, no la rueda.
    if (probe && horizontal && !m_target->inherits("finily::SplitReferencePane"))
        return false;
    if (!sendWheel(px, 0, m_last))
        return false;
    m_carry -= px;
    return true;
}

// Las listas también ceden un poco al llegar al final.
void TouchInput::scrollList(QScrollArea* area, QScrollBar* bar, int dy) {
    m_listBack.stop();
    if (m_list != area) {
        m_listPull = 0.0;
        m_list = area;
    }
    const double wanted = m_listPull + dy;
    const int before = bar->value();
    bar->setValue(before - int(wanted));
    m_listPull = area ? wanted - (before - bar->value()) : 0.0;
    showListPull();
}

void TouchInput::showListPull() {
    if (!m_list || !m_list->widget())
        return;
    const double size = std::max(1, m_list->viewport()->height());
    const double give = (1.0 - 1.0 / (std::abs(m_listPull) * 0.55 / size + 1.0)) * size;
    m_list->widget()->move(m_list->widget()->x(),
                           -m_list->verticalScrollBar()->value() + int(std::copysign(give, m_listPull)));
}

bool TouchInput::calmSheet() const { return m_onCanvas && tabletUi(); }

bool TouchInput::isPulled() const {
    const auto* canvas = m_onCanvas ? qobject_cast<const CanvasWidget*>(m_target.data()) : nullptr;
    return canvas ? canvas->isPulled() : std::abs(m_listPull) >= 1.0;
}

void TouchInput::releasePull() {
    if (auto* canvas = m_onCanvas ? qobject_cast<CanvasWidget*>(m_target.data()) : nullptr)
        canvas->releasePull();
    if (std::abs(m_listPull) < 1.0 || m_listBack.state() == QAbstractAnimation::Running)
        return;
    m_listBack.setStartValue(m_listPull);
    m_listBack.setEndValue(0.0);
    m_listBack.start();
}

bool TouchInput::sendWheel(const QPoint& pixels, int zoom, const QPointF& pos) {
    const QPointF global = m_window->mapToGlobal(pos);
    const QPoint angle = zoom ? QPoint(0, zoom) : pixels;
    for (QPointer<QWidget> w = m_target; w; w = w->isWindow() ? nullptr : w->parentWidget()) {
        QWheelEvent e(w->mapFrom(m_root, pos), global, pixels, angle, Qt::NoButton,
                      zoom ? Qt::ControlModifier : Qt::NoModifier, Qt::NoScrollPhase, false);
        e.ignore();
        QCoreApplication::sendEvent(w, &e);
        if (e.isAccepted())
            return true;
        if (!w)
            return false;
    }
    return false;
}

QPointF TouchInput::releaseSpeed() const {
    const auto recent = std::find_if(m_trail.cbegin(), m_trail.cend(), [this](const auto& sample) {
        return sample.first + kTrailMs >= m_eventTime;
    });
    if (recent == m_trail.cend())
        return {};
    const double ms = double(m_trail.last().first) - double(recent->first);
    if (ms < 10.0)
        return {};
    const QPointF speed = (m_trail.last().second - recent->second) / ms;
    return speed * std::min(1.0, kMaxSpeed / std::max(length(speed), 1e-6));
}

void TouchInput::coast() {
    const double ms = std::clamp<double>(double(m_clock.restart()), 1.0, 50.0);
    m_speed *= std::exp(-ms / (isPulled() ? 30.0 : 325.0)); // pasado el tope se frena enseguida
    if (calmSheet()) {
        const double speed = length(m_speed);
        m_speed *= std::max(0.0, 1.0 - kSheetBrake * ms / std::max(speed, 1e-6));
    }
    if (!m_target || length(m_speed) < 0.03) {
        m_coastTimer.stop();
        releasePull();
        return;
    }
    scroll(m_speed * ms, false);
}

} // namespace finily
