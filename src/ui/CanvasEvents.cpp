#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "PointerLibrary.h"
#include "core/Utils.h"
#include "engine/PdfPageCache.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFile>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QHideEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QMovie>
#include <QPointingDevice>
#include <QShowEvent>
#include <QTabletEvent>
#include <QTextStream>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>
#include <limits>

namespace finily {

bool CanvasWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == qApp && event) {
        if (event->type() == QEvent::TabletEnterProximity) {
            m_inTabletProximity = true;
        } else if (event->type() == QEvent::TabletLeaveProximity
                   || event->type() == QEvent::ApplicationDeactivate) {
            const bool isLeaveProximity = (event->type() == QEvent::TabletLeaveProximity);
            if (isLeaveProximity)
                m_inTabletProximity = false;
            m_tabletPendingPress = false;
            m_tabletPendingSamples.clear();
            const bool shouldEnd = isLeaveProximity
                ? ((m_tabletActive || m_tabletTipDown) && m_mode != InteractionMode::None)
                : (m_mode != InteractionMode::None);
            if (shouldEnd) {
                const QPointF endPos = m_tabletTipDown
                    ? m_lastTipScreenPos
                    : (m_hasHoverScreenPos ? m_lastHoverScreenPos : QPointF(rect().center()));
                endInput(endPos, Qt::NoModifier);
            }
            m_tabletTipDown = false;
            m_tabletActive = false;
            m_tabletLiftRun = 0;
            m_tabletLiftSamples.clear();
            m_tabletLatch = TabletLatch::None;
            m_holdEraseUpper = false;
            m_holdEraseLower = false;
            m_lastTabletButtons = Qt::NoButton;
            if (m_heldTool && m_heldTool->penButton != Qt::NoButton)
                endHeldTool();
            clearPenCursor();
            clearEraserCursor();
            updateCursorShape();
        }
    }
    return QWidget::eventFilter(watched, event);
}

namespace {
// Diagnóstico: FINILY_TABLET_LOG=1 finily  -> ~/.cache/finily/tablet-events.log
QFile* tabletLogFile() {
    static QFile* f = [] () -> QFile* {
        if (qEnvironmentVariableIsEmpty("FINILY_TABLET_LOG"))
            return nullptr;
        const QString dir = QDir::homePath() + QStringLiteral("/.cache/finily");
        QDir().mkpath(dir);
        auto* file = new QFile(dir + QStringLiteral("/tablet-events.log"));
        if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            delete file;
            return nullptr;
        }
        return file;
    }();
    return f;
}
} // namespace

void CanvasWidget::tabletEvent(QTabletEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    m_inTabletProximity = true;
    m_lastHoverScreenPos = event->position();
    m_hasHoverScreenPos = true;

    const bool eraserTip = m_stylusEraserTipEnabled
        && (event->pointerType() == QPointingDevice::PointerType::Eraser);
    const Qt::MouseButtons btns = event->buttons();
    const Qt::MouseButton btn = event->button();

    // Lower barrel button (near nib): MiddleButton (RightButton if swapped)
    // Upper barrel button (away from nib): RightButton (MiddleButton if swapped)
    const Qt::MouseButton lowerBtn = m_swapPenButtons ? Qt::RightButton : Qt::MiddleButton;
    const Qt::MouseButton upperBtn = m_swapPenButtons ? Qt::MiddleButton : Qt::RightButton;

    Qt::MouseButtons effectiveBtns = btns;
    if (event->type() == QEvent::TabletPress && btn != Qt::NoButton)
        effectiveBtns |= btn;
    else if (event->type() == QEvent::TabletRelease && btn != Qt::NoButton)
        effectiveBtns &= ~btn;

    const bool wasUpperDown = m_lastTabletButtons.testFlag(upperBtn);
    const bool wasLowerDown = m_lastTabletButtons.testFlag(lowerBtn);
    const bool isUpperDown = effectiveBtns.testFlag(upperBtn);
    const bool isLowerDown = effectiveBtns.testFlag(lowerBtn);
    const bool newlyPressedUpper = isUpperDown && !wasUpperDown;
    const bool newlyPressedLower = isLowerDown && !wasLowerDown;
    m_lastTabletButtons = effectiveBtns;

    const bool prevTip = m_tabletTipDown;
    if (!prevTip)
        m_tabletResumeFrom.reset();
    const bool isPressEvt = (event->type() == QEvent::TabletPress);
    const bool isReleaseEvt = (event->type() == QEvent::TabletRelease);
    const bool leftDown = effectiveBtns.testFlag(Qt::LeftButton);
    if (!leftDown || isReleaseEvt)
        m_tabletLatch = TabletLatch::None;
    // Nunca iniciar un trazo nuevo en hover solo por ruido residual de presión del sensor Wacom:
    // para empezar (!prevTip) se exige TabletPress o presión real sobre un toque pendiente; una vez
    // apoyado (prevTip) se mantiene solo mientras LeftButton siga abajo (nunca por presión atascada
    // en hover de QtWayland).
    const bool reportsPressure = event->pointingDevice()
        && event->pointingDevice()->capabilities().testFlag(QInputDevice::Capability::Pressure);
    // Wacom Intuos BT S en Wayland (medido con FINILY_TABLET_LOG): tras levantar el lápiz, libinput
    // sigue marcando la punta "apoyada" (LeftButton) 100-200 ms con presión residual 0.005-0.04 y el
    // lápiz arrastrándose en el aire: eso dibujaba colas largas y rayas finas. La tinta real va de
    // ~0.1 a 0.7. Histéresis: se considera aire por debajo de kTipLift y solo se re-apoya sin
    // TabletPress tras un corte temprano si vuelve con presión firme (kRetouchAfterLift).
    const auto filterLevel = size_t(std::clamp(m_contactFilterLevel, 0, 2));
    const double kTipLift = kPenLift[filterLevel];
    const double kTipRetouch = kPenTouch[filterLevel];
    const bool hoverButtonIsReal = !reportsPressure || event->pressure() >= kTipRetouch;
    // La misma tableta emite TabletPress falsos con presión de aire (0.055-0.067) mientras el lápiz
    // planea, y luego arrastra cientos de px con presión <0.07: un trazo fantasma completo. Con
    // herramientas de tinta/figura/borrador el trazo no arranca hasta presión de tinta real (los
    // toques reales empiezan en 0.10-0.5); si nunca llega, no se dibuja nada.
    const bool inkTool = eraserTip || m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
        || m_tool == ToolType::Highlighter || m_tool == ToolType::Shape || m_tool == ToolType::Eraser
        || m_tool == ToolType::Show; // un toque fantasma mostraría algo antes de tiempo
    const bool pressIsReal = !reportsPressure || !inkTool || event->pressure() >= kTipRetouch;
    const double kRetouchAfterLift = std::max(0.20, kTipRetouch * 2.5);
    const bool allowPressStart = (m_tabletLatch != TabletLatch::UntilRelease)
        && isPressEvt && (leftDown || btn == Qt::NoButton) && pressIsReal;
    const bool allowPendingStart = (m_tabletLatch == TabletLatch::None)
        && m_tabletPendingPress && leftDown && hoverButtonIsReal;
    const bool allowLiftRetouch = (m_tabletLatch == TabletLatch::AfterEarlyLift)
        && reportsPressure && leftDown && event->pressure() >= kRetouchAfterLift;
    const bool curTip = !isReleaseEvt
        && (prevTip
                ? leftDown
                : (allowPressStart || allowPendingStart || allowLiftRetouch));

    if (newlyPressedUpper)
        notePenButton(QStringLiteral("upper"));
    if (newlyPressedLower)
        notePenButton(QStringLiteral("lower"));
    if (m_heldTool && m_heldTool->penButton != Qt::NoButton && !curTip && !prevTip
        && !effectiveBtns.testFlag(m_heldTool->penButton))
        endHeldTool();
    auto handleButtonTrigger = [&](TabletAction action, Qt::MouseButton button) -> bool {
        if (action == TabletAction::None || action == TabletAction::HoldEraser)
            return false;
        const ToolType before = m_tool;
        executeTabletAction(action, event->position());
        beginHeldTool(before);
        if (m_heldTool)
            m_heldTool->penButton = button;
        return true;
    };

    if (QFile* log = tabletLogFile()) {
        const char* tn = event->type() == QEvent::TabletPress ? "PRESS"
            : event->type() == QEvent::TabletRelease ? "RELEASE" : "move";
        log->write(QStringLiteral("%1 %2 x=%3 y=%4 p=%5 btns=%6 btn=%7 prev=%8 cur=%9 run=%10 mode=%11\n")
                       .arg(event->timestamp()).arg(QLatin1String(tn))
                       .arg(event->position().x(), 0, 'f', 1).arg(event->position().y(), 0, 'f', 1)
                       .arg(event->pressure(), 0, 'f', 4).arg(int(btns)).arg(int(btn))
                       .arg(int(prevTip)).arg(int(curTip)).arg(m_tabletLiftRun).arg(int(m_mode))
                       .toLatin1());
        log->flush();
    }

    if (!prevTip && !curTip) {
        if (event->type() != QEvent::TabletRelease) {
            if (newlyPressedUpper && handleButtonTrigger(m_stylusUpperAction, upperBtn))
                return;
            if (newlyPressedLower && handleButtonTrigger(m_stylusLowerAction, lowerBtn))
                return;
        }
        if (inkTool && reportsPressure) {
            if (m_tabletLatch != TabletLatch::UntilRelease
                && isPressEvt && (btn == Qt::LeftButton || btn == Qt::NoButton)) {
                m_tabletPendingPress = true;
                m_tabletPendingEraser = eraserTip || m_holdEraseUpper || m_holdEraseLower;
                m_tabletPendingSamples.clear();
                m_tabletPendingSamples.append({event->position(), event->pressure(),
                                               event->xTilt(), event->yTilt(),
                                               event->timestamp(), event->modifiers()});
                return;
            }
            if (m_tabletPendingPress && event->type() == QEvent::TabletMove
                && leftDown && !m_tabletPendingSamples.isEmpty()) {
                const auto& first = m_tabletPendingSamples.front();
                const double travel = pointDistance(first.screenPos, event->position());
                const bool timestampWentBack = (event->timestamp() < first.timestamp);
                const qint64 elapsed = timestampWentBack ? 0 : qint64(event->timestamp() - first.timestamp);
                if (!timestampWentBack && travel <= 20.0 && m_tabletPendingSamples.size() < 12 && elapsed <= 80) {
                    m_tabletPendingSamples.append({event->position(), event->pressure(),
                                                   event->xTilt(), event->yTilt(),
                                                   event->timestamp(), event->modifiers()});
                    return;
                }
                m_tabletPendingPress = false;
                m_tabletPendingSamples.clear();
                m_tabletLatch = TabletLatch::UntilRelease;
            } else if (m_tabletPendingPress && isReleaseEvt) {
                const auto buffered = std::move(m_tabletPendingSamples);
                const bool pendEraser = m_tabletPendingEraser;
                m_tabletPendingPress = false;
                m_tabletPendingSamples.clear();
                if (!buffered.isEmpty()) {
                    const auto& first = buffered.front();
                    const QPointF p0 = first.screenPos;
                    double maxTravel = pointDistance(p0, event->position());
                    double maxP = first.pressure;
                    for (const auto& s : buffered) {
                        maxTravel = std::max(maxTravel, pointDistance(p0, s.screenPos));
                        maxP = std::max(maxP, s.pressure);
                    }
                    const qint64 duration = (event->timestamp() >= first.timestamp)
                        ? qint64(event->timestamp() - first.timestamp)
                        : (std::numeric_limits<qint64>::max() / 2);
                    const bool isRealTap = maxTravel <= 18.0 && duration <= 90
                        && (maxP >= 0.18 || (maxP >= kTipRetouch && duration >= 14));
                    if (isRealTap) {
                        const bool eraser = pendEraser || eraserTip || m_holdEraseUpper || m_holdEraseLower;
                        m_tabletTipDown = true;
                        m_tabletActive = true;
                        m_inputEventTs = first.timestamp;
                        beginInput(first.screenPos, first.pressure, first.tiltX, first.tiltY,
                                   true, eraser, Qt::LeftButton, first.mods);
                        for (qsizetype i = 1; i < buffered.size(); ++i) {
                            const auto& s = buffered[i];
                            m_inputEventTs = s.timestamp;
                            moveInput(s.screenPos, s.pressure, s.tiltX, s.tiltY,
                                      true, eraser, s.mods);
                        }
                        m_inputEventTs = event->timestamp();
                        endInput(event->position(), event->modifiers());
                        m_tabletTipDown = false;
                        m_tabletActive = false;
                        updateHoverCursors(screenToWorld(event->position()), eraser);
                        updateCursorShape();
                    }
                }
                return;
            } else if (m_tabletPendingPress && !effectiveBtns.testFlag(Qt::LeftButton)) {
                m_tabletPendingPress = false;
                m_tabletPendingSamples.clear();
            }
        } else if (m_tabletPendingPress) {
            m_tabletPendingPress = false;
            m_tabletPendingSamples.clear();
        }
    }

    m_holdEraseUpper = (m_stylusUpperAction == TabletAction::HoldEraser) && isUpperDown;
    m_holdEraseLower = (m_stylusLowerAction == TabletAction::HoldEraser) && isLowerDown;
    const bool useEraser = eraserTip || m_holdEraseUpper || m_holdEraseLower;

    if (!prevTip && curTip) {
        m_tabletLatch = TabletLatch::None;
        if (m_tabletPendingPress && !m_tabletPendingSamples.isEmpty()) {
            const auto buffered = std::move(m_tabletPendingSamples);
            const bool pendEraser = m_tabletPendingEraser;
            m_tabletPendingPress = false;
            m_tabletPendingSamples.clear();
            m_tabletTipDown = true;
            m_tabletActive = true;
            m_tabletLiftRun = 0;
            m_tabletLiftSamples.clear();
            QVector<PendingTabletSample> replay;
            for (const auto& s : buffered) {
                if (event->timestamp() >= s.timestamp
                    && (event->timestamp() - s.timestamp) <= 24
                    && pointDistance(s.screenPos, event->position()) <= 8.0) {
                    replay.append(s);
                }
            }
            m_tabletPeakPressure = event->pressure();
            for (const auto& s : replay)
                m_tabletPeakPressure = std::max(m_tabletPeakPressure, s.pressure);
            m_lastTipScreenPos = event->position();
            if (!replay.isEmpty()) {
                const auto& s0 = replay.front();
                m_tabletPressTs = s0.timestamp;
                m_penLift.press(s0.screenPos, s0.pressure, s0.timestamp);
                m_inputEventTs = s0.timestamp;
                beginInput(s0.screenPos, s0.pressure, s0.tiltX, s0.tiltY,
                           true, pendEraser || useEraser, Qt::LeftButton, s0.mods);
                for (qsizetype i = 1; i < replay.size(); ++i) {
                    const auto& si = replay[i];
                    m_inputEventTs = si.timestamp;
                    moveInput(si.screenPos, si.pressure, si.tiltX, si.tiltY,
                              true, pendEraser || useEraser, si.mods);
                }
                m_inputEventTs = event->timestamp();
                moveInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                          true, useEraser, event->modifiers());
            } else {
                m_tabletPressTs = event->timestamp();
                m_penLift.press(event->position(), event->pressure(), event->timestamp());
                m_inputEventTs = event->timestamp();
                beginInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                           true, pendEraser || useEraser, Qt::LeftButton, event->modifiers());
            }
            updateCursorShape();
            return;
        }
        m_tabletPendingPress = false;
        m_tabletPendingSamples.clear();
        const QPointF world = screenToWorld(event->position());
        const qint64 now = nowMs();
        const bool doubleTap = !useEraser && m_lastTabletTapMs > 0
            && (now - m_lastTabletTapMs <= 340)
            && pointDistance(world, m_lastTabletTapWorld) * m_doc.viewport().zoom <= 14.0;
        m_lastTabletTapMs = now;
        m_lastTabletTapWorld = world;
        if (doubleTap
            && (m_tool == ToolType::Text || m_tool == ToolType::Select
                || (m_tool == ToolType::Lasso && m_lassoFilter.ink))
            && std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(), [&](const TextItem& item) {
                   return isLayerEditable(item.layerId) && isLayerVisible(item.layerId)
                       && item.bounds.adjusted(-4.0, -4.0, 4.0, 4.0).contains(world);
               })) {
            m_mode = InteractionMode::None;
            m_tabletTipDown = true;
            m_tabletActive = true;
            beginTextEditAt(event->position(), world);
            return;
        }
        m_tabletTipDown = true;
        m_tabletActive = true;
        m_tabletLiftRun = 0;
        m_tabletLiftSamples.clear();
        m_tabletPeakPressure = event->pressure();
        m_tabletPressTs = event->timestamp();
        m_lastTipScreenPos = event->position();
        m_penLift.press(event->position(), event->pressure(), event->timestamp());
        beginInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                   true, useEraser, Qt::LeftButton, event->modifiers());
        updateCursorShape();
        return;
    }

    // Anti-rayas fantasma: con la punta "apoyada" pero presión de aire (ver kTipLift), los puntos no
    // se añaden; tras 2 muestras seguidas se cierra el trazo/figura/borrado en el último punto con
    // contacto real. Solo cuando el trazo ya tuvo presión de tinta real (trazos muy suaves intactos)
    // y no al arrastrar objetos: esos esperan quietos (ver PenLift) a que se levante del todo.
    const bool liftSensitiveMode = m_mode == InteractionMode::Draw
        || m_mode == InteractionMode::ShapeCreate || m_mode == InteractionMode::Erase;
    if (prevTip && curTip)
        m_tabletPeakPressure = std::max(m_tabletPeakPressure, event->pressure());
    if (prevTip && curTip && reportsPressure && liftSensitiveMode
        && event->type() == QEvent::TabletMove && m_tabletPeakPressure >= 2.0 * kTipLift) {
        // Tras varios avisos sin presión solo cuenta como vuelta un apoyo de verdad, no el ruido del aire.
        if (event->pressure() < (m_tabletLiftSamples.size() > 1 ? kTipRetouch : kTipLift)) {
            if (m_mode == InteractionMode::Draw && m_activeStroke.fluid) {
                // Escribiendo suelto la presión cae a media letra y vuelve (medido: 20 de 154 trazos). Se
                // espera un poco antes de cortar; si no vuelve, el trazo acaba donde hubo contacto.
                constexpr quint64 kBridgeMs = 60;
                m_tabletLiftSamples.append({event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                                            event->timestamp(), event->modifiers()});
                if (event->timestamp() - m_tabletLiftSamples.front().timestamp <= kBridgeMs)
                    return;
                m_tabletLiftSamples.clear();
                m_tabletLiftRun = 1;
            }
            if (++m_tabletLiftRun < 2) // 2 muestras (~16 ms): corta estelas en el aire y tolera una caída suelta
                return;
            m_tabletLiftRun = 0;
            m_tabletLiftSamples.clear();
            endInput(m_lastTipScreenPos, event->modifiers());
            m_tabletTipDown = false;
            m_tabletActive = false;
            m_tabletLatch = TabletLatch::AfterEarlyLift;
            updateHoverCursors(screenToWorld(event->position()), useEraser);
            updateCursorShape();
            return;
        }
        m_tabletLiftRun = 0;
        if (!m_tabletLiftSamples.isEmpty()) {
            const quint64 now = m_inputEventTs;
            for (const auto& s : std::exchange(m_tabletLiftSamples, {})) {
                m_inputEventTs = s.timestamp;
                moveInput(s.screenPos, s.pressure, s.tiltX, s.tiltY, true, useEraser, s.mods);
            }
            m_inputEventTs = now;
        }
    }
    const bool dragging = m_mode != InteractionMode::None && m_mode != InteractionMode::Draw
        && m_mode != InteractionMode::Erase && m_mode != InteractionMode::LaserTrail;
    if (prevTip && curTip && reportsPressure
        && m_penLift.holds(event->position(), event->pressure(), event->timestamp(), kTipLift) && dragging)
        return;
    if (curTip && (!reportsPressure || event->pressure() >= kTipLift || !liftSensitiveMode))
        m_lastTipScreenPos = event->position();

    if (prevTip && curTip) {
        // El botón del lápiz también vale sin levantar la punta: apretarlo borra y soltarlo vuelve a escribir.
        const bool erasing = m_mode == InteractionMode::Erase && m_tool != ToolType::Eraser;
        if ((erasing && !useEraser) || (useEraser && m_mode == InteractionMode::Draw)) {
            endInput(event->position(), event->modifiers());
            updateHoverCursors(screenToWorld(event->position()), useEraser);
            updateCursorShape();
            m_tabletResumeFrom = event->position();
            return;
        }
        if (m_tabletResumeFrom) {
            // Quien ya iba a levantar el lápiz no deja una rayita: se sigue cuando la punta avanza un poco.
            if (QLineF(*m_tabletResumeFrom, event->position()).length() < 7.0)
                return;
            m_tabletResumeFrom.reset();
            beginInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                       true, useEraser, Qt::LeftButton, event->modifiers());
            updateCursorShape();
            return;
        }
        if (tabletUi() && !useEraser) {
            const bool showPen = (m_tabletPointerVisible || m_presentationMode) && !m_spaceHeld
                && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
                    || m_tool == ToolType::Highlighter || m_tool == ToolType::Laser
                    || m_tool == ToolType::Shape || m_tool == ToolType::Polyline
                    || m_tool == ToolType::Text || m_presentationMode);
            updatePenCursor(screenToWorld(event->position()), showPen);
        }
        moveInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                  true, useEraser, event->modifiers());
        return;
    }

    if (prevTip && !curTip) {
        const bool singleFrameBlip = reportsPressure
            && m_mode == InteractionMode::Draw
            && m_hasActiveStroke
            && m_activeStroke.points.size() <= 1
            && m_tabletPeakPressure < 0.18
            && event->timestamp() >= m_tabletPressTs
            && (event->timestamp() - m_tabletPressTs) <= 14;
        if (singleFrameBlip) {
            cancelInteraction();
            m_tabletLatch = TabletLatch::None;
            updateHoverCursors(screenToWorld(event->position()), useEraser);
            updateCursorShape();
            return;
        }
        // El TabletRelease llega al final de la cola en el aire: cerrar en el último contacto real.
        const QPointF endPos = reportsPressure ? m_lastTipScreenPos : event->position();
        if (!reportsPressure)
            moveInput(endPos, event->pressure(), event->xTilt(), event->yTilt(),
                      true, useEraser, event->modifiers());
        endInput(endPos, event->modifiers());
        m_tabletTipDown = false;
        m_tabletActive = false;
        m_tabletLiftRun = 0;
        m_tabletLiftSamples.clear();
        m_tabletLatch = TabletLatch::None;
        updateHoverCursors(screenToWorld(event->position()), useEraser);
        updateCursorShape();
        return;
    }

    // Hover puro (!prevTip && !curTip): nunca borra ni inicia trazo al pulsar el botón del lápiz en el aire.
    m_tabletActive = false;
    if (m_mode == InteractionMode::None) {
        updateHoverCursors(screenToWorld(event->position()), useEraser);
        updateCursorShape();
    }
    // Al volver de una barra, Qt solo cambia el puntero de la ventana si le llega un ratón:
    // sin aceptar este, lo crea él (mouseMoveEvent lo descarta) y deja de verse la flecha de la barra.
    if (!tabletUi() && !underMouse())
        event->ignore();
}

CanvasWidget::HoveredPdfLink CanvasWidget::pdfLinkAtWorld(const QPointF& world) const {
    for (const auto& img : m_doc.images()) {
        if (!img.isPdfPage || img.pdfPageIndex < 0 || img.pdfSourcePath.isEmpty()
            || !img.rect.contains(world) || img.rect.width() <= 0.0 || img.rect.height() <= 0.0) {
            continue;
        }
        if (m_cachedLinksPath != img.pdfSourcePath || m_cachedLinksPdfPage != img.pdfPageIndex) {
            m_cachedLinksPath = img.pdfSourcePath;
            m_cachedLinksPdfPage = img.pdfPageIndex;
            m_cachedLinks = PdfPageCache::linksForPage(img.pdfSourcePath, img.pdfPageIndex);
        }
        if (m_cachedLinks.isEmpty())
            continue;
        const double nx = (world.x() - img.rect.left()) / img.rect.width();
        const double ny = (world.y() - img.rect.top()) / img.rect.height();
        for (const auto& link : std::as_const(m_cachedLinks)) {
            if (!link.rectNorm.contains(QPointF(nx, ny)))
                continue;
            HoveredPdfLink hit;
            hit.worldRect = QRectF(
                img.rect.left() + link.rectNorm.left() * img.rect.width(),
                img.rect.top() + link.rectNorm.top() * img.rect.height(),
                link.rectNorm.width() * img.rect.width(),
                link.rectNorm.height() * img.rect.height());
            if (link.targetPage >= 0) {
                hit.notebookPageIndex = notebookPageIndexForPdfPage(img.pdfSourcePath, link.targetPage);
                hit.targetLocationNorm = link.targetLocationNorm;
            }
            hit.url = link.url;
            if (hit.valid())
                return hit;
        }
    }
    return {};
}

void CanvasWidget::updateHoveredPdfLink(const QPointF& world, Qt::KeyboardModifiers mods) {
    const bool allowLinks = (m_tool == ToolType::Hand || m_tool == ToolType::Select)
        || (mods & Qt::ControlModifier);
    const HoveredPdfLink next = allowLinks ? pdfLinkAtWorld(world) : HoveredPdfLink{};
    if (next == m_hoveredPdfLink)
        return;
    m_hoveredPdfLink = next;
    if (m_hoveredPdfLink.valid()) {
        const CursorKey linkKey{6, -1, 0, false};
        if (m_lastCursorKey != linkKey) {
            m_lastCursorKey = linkKey;
            setCursor(Qt::PointingHandCursor);
        }
    } else {
        updateCursorShape();
    }
    update();
}

bool CanvasWidget::activatePdfLink(const HoveredPdfLink& link) {
    if (!link.valid())
        return false;
    if (link.notebookPageIndex >= 0) {
        jumpToPageFromLink(link.notebookPageIndex, link.targetLocationNorm);
        return true;
    }
    const QString scheme = link.url.scheme().toLower();
    if (link.url.isValid() && (scheme == QLatin1String("http") || scheme == QLatin1String("https"))) {
        QDesktopServices::openUrl(link.url);
        return true;
    }
    return false;
}

void CanvasWidget::mousePressEvent(QMouseEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    beginInput(event->position(), 0.5, 0.0, 0.0, false, false, event->button(), event->modifiers());
}

void CanvasWidget::mouseMoveEvent(QMouseEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    // Si se perdió un mouseRelease fuera de la ventana, jamás seguir trazando/arrastrando sin botón pulsado.
    if (!event->buttons().testFlag(Qt::LeftButton)
        && m_mode != InteractionMode::None && m_mode != InteractionMode::Pan) {
        endInput(event->position(), event->modifiers());
        return;
    }
    m_lastHoverScreenPos = event->position();
    m_hasHoverScreenPos = true;
    if (m_mode == InteractionMode::None) {
        const auto world = screenToWorld(event->position());
        updateHoveredPdfLink(world, event->modifiers());
        const bool showPen = !m_spaceHeld && !m_hoveredPdfLink.valid()
            && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
                || m_tool == ToolType::Highlighter || m_tool == ToolType::Laser);
        updatePenCursor(world, showPen);
        updateEraserCursor(world, m_tool == ToolType::Eraser && !m_hoveredPdfLink.valid());
    }
    moveInput(event->position(), 0.5, 0.0, 0.0, false, false, event->modifiers());
}

void CanvasWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    event->accept();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    if ((m_tool == ToolType::Text || m_tool == ToolType::Lasso || m_tool == ToolType::Select)
        && event->button() == Qt::LeftButton) {
        const auto world = screenToWorld(event->position());
        const double tol = 6.0 / std::max(0.05, m_doc.viewport().zoom);
        // Doble clic en un tirador lateral: restaura el ancho automático.
        const auto& constTexts = std::as_const(m_doc).texts();
        qsizetype targetIdx = -1;
        for (qsizetype i = 0; i < constTexts.size(); ++i) {
            const auto& item = constTexts.at(i);
            if (item.id != m_selectedTextId || item.locked)
                continue;
            const int handle = hitTestTextHandle(item, world);
            if (handle == 4 || handle == 5) {
                targetIdx = i;
                break;
            }
        }
        if (targetIdx >= 0) {
            const DocumentSnapshot before = currentSnapshot();
            auto& text = m_doc.texts()[targetIdx];
            text.wrapWidth = 0.0;
            text.bounds = computeTextWorldBounds(text);
            pushUndoSnapshot(before);
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            return;
        }
        if (std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(), [&](const TextItem& item) {
                // Un doble clic directo abre el editor incluso en texto de la
                // capa base: permite corregir erratas sin desarmar la diapo.
                return isLayerEditable(item.layerId) && isLayerVisible(item.layerId)
                    && hitTestTextBody(item, world, tol);
            })) {
            m_mode = InteractionMode::None;
            beginTextEditAt(event->position(), world);
            return;
        }
    }
    if (m_tool == ToolType::Polyline && m_polylineActive && event->button() == Qt::LeftButton) {
        const auto world = screenToWorld(event->position());
        if (m_polylineVertices.size() >= 3
            && pointDistance(world, m_polylineVertices.front()) * m_doc.viewport().zoom <= 14.0) {
            finishActivePolyline(true);
        } else {
            if (pointDistance(world, m_polylineVertices.back()) * m_doc.viewport().zoom > 2.0)
                beginInput(event->position(), 0.5, 0.0, 0.0, false, false, Qt::LeftButton,
                           event->modifiers());
            finishActivePolyline();
        }
    }
}

void CanvasWidget::mouseReleaseEvent(QMouseEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    if (m_mode == InteractionMode::Pan
        && (event->buttons() & (Qt::LeftButton | Qt::MiddleButton | Qt::RightButton))) {
        return;
    }
    if (m_mode == InteractionMode::Draw && event->button() != Qt::LeftButton)
        return;
    const auto delta = event->position() - m_panStartScreen;
    const bool rightClick = m_mode == InteractionMode::Pan && event->button() == Qt::RightButton
        && std::hypot(delta.x(), delta.y()) < 4.0;
    const QString anchorId = rightClick ? m_rightClickAnchorId : QString();
    m_rightClickPending = false;
    m_rightClickAnchorId.clear();
    if (!anchorId.isEmpty()) {
        m_mode = InteractionMode::None;
        updateCursorShape();
        emit noteAnchorMenuRequested(event->globalPosition().toPoint(), anchorId);
        return;
    }
    if (rightClick) {
        m_mode = InteractionMode::None;
        updateCursorShape();
        openContextMenu(event->position());
        return;
    }
    endInput(event->position(), event->modifiers());
}

void CanvasWidget::wheelEvent(QWheelEvent* event) {
    event->accept();
    if (m_textEditor)
        finishTextEditor(true);
    if (m_zoomAnimation->state() == QAbstractAnimation::Running) {
        m_zoomAnimation->stop();
        invalidateStaticCache();
    }
    if (m_mode != InteractionMode::None)
        return;
    const auto mods = event->modifiers();
    if (mods.testFlag(Qt::ControlModifier)) {
        const double delta = event->pixelDelta().isNull()
            ? event->angleDelta().y()
            : event->pixelDelta().y() * 2.0;
        zoomByFactor(std::exp(delta * 0.0015), event->position());
        return;
    }
    QPointF scrollDelta;
    if (!event->pixelDelta().isNull()) {
        scrollDelta = QPointF(event->pixelDelta());
    } else {
        const QPoint angle = event->angleDelta();
        if (mods.testFlag(Qt::ShiftModifier) && angle.x() == 0)
            scrollDelta = QPointF(angle.y() * 1.2, 0.0);
        else
            scrollDelta = QPointF(angle.x() * 1.2, angle.y() * 1.2);
    }
    scrollBy(scrollDelta, false);
}

void CanvasWidget::scrollBy(const QPointF& delta, bool elastic) {
    if (delta.isNull() || m_mode != InteractionMode::None)
        return;
    if (m_textEditor)
        finishTextEditor(true);
    if (m_zoomAnimation->state() == QAbstractAnimation::Running) {
        m_zoomAnimation->stop();
        invalidateStaticCache();
    }
    if (m_pullBack)
        m_pullBack->stop();
    clearPenCursor();
    Viewport& vp = m_doc.viewport();
    if (vp != m_pullView)
        m_pull = m_pullShown = {};
    // Dónde estaría la hoja sin tope, y cuánto se pasa.
    const QPointF free = QPointF(vp.x, vp.y) - m_pullShown + m_pull + delta;
    vp.x = free.x();
    vp.y = free.y();
    clampFiniteViewport();
    m_pullShown = {};
    m_pull = elastic ? free - QPointF(vp.x, vp.y) : QPointF();
    if (activeFiniteSheetRect().width() * vp.zoom <= width() - sheetMargins().side * 2.0 + 0.5)
        m_pull.setX(0.0); // si cabe de ancho, no baila de lado
    showPull();
    showScrolled();
}

void CanvasWidget::showPull() {
    // Cuanto más se tira, menos cede: nunca pasa de la mitad de la pantalla.
    const auto give = [](double pull, double size) {
        const double soft = (1.0 - 1.0 / (std::abs(pull) * 0.55 / std::max(1.0, size) + 1.0)) * size;
        return std::round(std::copysign(soft, pull)); // píxeles enteros: la caché se desplaza sin redibujar
    };
    const QPointF next(give(m_pull.x(), width()), give(m_pull.y(), height()));
    Viewport& vp = m_doc.viewport();
    vp.x += next.x() - m_pullShown.x();
    vp.y += next.y() - m_pullShown.y();
    m_pullShown = next;
    m_pullView = vp;
}

void CanvasWidget::releasePull() {
    if (m_pullShown.isNull() || (m_pullBack && m_pullBack->state() == QAbstractAnimation::Running))
        return;
    if (!m_pullBack) {
        m_pullBack = new QVariantAnimation(this);
        m_pullBack->setDuration(420);
        m_pullBack->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_pullBack, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            if (m_doc.viewport() != m_pullView) { // otro mandó en la vista: no estorbar
                m_pull = m_pullShown = {};
                m_pullBack->stop();
                return;
            }
            m_pull = v.toPointF();
            showPull();
            showScrolled();
        });
    }
    m_pullBack->setStartValue(m_pull);
    m_pullBack->setEndValue(QPointF());
    m_pullBack->start();
}

void CanvasWidget::showScrolled() {
    if (m_zooming) { // al pellizcar también se arrastra
        showZoomed();
        return;
    }
    const double dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    const Viewport& vp = m_doc.viewport();
    const bool canShift = !m_staticCacheDirty && !m_staticCache.isNull()
        && m_staticCache.size() == pixels && m_staticCache.devicePixelRatio() == dpr
        && m_cacheViewport.zoom > 0.0 && std::abs(vp.zoom - m_cacheViewport.zoom) < 1e-9
        && m_hlBackground.isNull() && m_hlInk.isNull()
        && !m_hasActiveStroke && !m_hasActiveShape;
    if (canShift) {
        if (m_viewportSettleTimer) {
            const double dx = (vp.x - m_cacheViewport.x) * dpr;
            const double dy = (vp.y - m_cacheViewport.y) * dpr;
            const bool hasFractional = std::abs(dx - std::round(dx)) > 1e-3
                                    || std::abs(dy - std::round(dy)) > 1e-3;
            if (hasFractional)
                m_viewportSettleTimer->start(m_streamMode ? 150 : 90);
            else
                m_viewportSettleTimer->stop();
        }
        if (m_streamMode)
            requestInkUpdate(rect());
        else
            update();
    } else {
        if (m_viewportSettleTimer)
            m_viewportSettleTimer->stop();
        invalidateStaticCache();
    }
}

void CanvasWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_0 && event->modifiers().testFlag(Qt::ControlModifier)) {
        resetViewport();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_P && !event->isAutoRepeat() && event->modifiers() == Qt::NoModifier) {
        setTool(m_lastWriteTool);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Space) {
        clearPenCursor();
        m_spaceHeld = true;
        updateCursorShape();
        event->accept();
        return;
    }
    if (m_polylineActive && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        finishActivePolyline();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        cancelInteraction();
        if (m_markingZoom)
            toggleAudienceZoom();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        deleteSelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Cut)) {
        cutSelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        pasteFromClipboard();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_D && event->modifiers().testFlag(Qt::ControlModifier)) {
        duplicateSelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Undo)) {
        undo();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Redo)) {
        redo();
        event->accept();
        return;
    }
    if (pageCount() > 1 && !hasLassoSelection() && !hasSelectedShape()
        && !hasSelectedText() && !hasSelectedImage()) {
        if (event->key() == Qt::Key_Left) {
            prevPage();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Right) {
            nextPage();
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

void CanvasWidget::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHeld = false;
        updateCursorShape();
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void CanvasWidget::focusOutEvent(QFocusEvent* event) {
    if (m_textEditor && m_textEditor->hasFocus()) {
        QWidget::focusOutEvent(event);
        return;
    }
    if (m_mode != InteractionMode::None) {
        if (m_mode == InteractionMode::Draw || m_mode == InteractionMode::Pan
            || m_mode == InteractionMode::LaserTrail) {
            endInput(lastHoverScreenPos(), Qt::NoModifier);
        }
        if (m_mode != InteractionMode::None)
            cancelInteraction();
    }
    m_spaceHeld = false;
    m_tabletActive = false;
    m_tabletTipDown = false;
    m_tabletLiftRun = 0;
    m_tabletLiftSamples.clear();
    m_tabletLatch = TabletLatch::None;
    m_tabletPendingPress = false;
    m_tabletPendingSamples.clear();
    m_holdEraseUpper = false;
    m_holdEraseLower = false;
    m_lastTabletButtons = Qt::NoButton;
    if (m_heldTool && m_heldTool->penButton != Qt::NoButton)
        endHeldTool();
    clearPenCursor();
    clearEraserCursor();
    updateCursorShape();
    QWidget::focusOutEvent(event);
}

void CanvasWidget::switchTabletTool(ToolType tool) {
    if (m_tool == tool)
        return;
    setTool(tool);
}

void CanvasWidget::executeTabletAction(TabletAction action, const QPointF& screenPos) {
    switch (action) {
    case TabletAction::None:
    case TabletAction::HoldEraser:
        return;
    case TabletAction::Undo:
        undo();
        return;
    case TabletAction::Redo:
        redo();
        return;
    case TabletAction::Pen:
        switchTabletTool(ToolType::Pen);
        return;
    case TabletAction::Highlighter:
        switchTabletTool(ToolType::Highlighter);
        return;
    case TabletAction::Eraser:
        switchTabletTool(ToolType::Eraser);
        return;
    case TabletAction::LastWriteTool:
        switchTabletTool(m_lastWriteTool == ToolType::Ballpoint ? ToolType::Ballpoint : ToolType::Pen);
        return;
    case TabletAction::Lasso:
        switchTabletTool(ToolType::Lasso);
        return;
    case TabletAction::Select:
        switchTabletTool(ToolType::Select);
        return;
    case TabletAction::Shapes:
        switchTabletTool(ToolType::Shape);
        return;
    case TabletAction::Polyline:
        switchTabletTool(ToolType::Polyline);
        return;
    case TabletAction::Hand:
        switchTabletTool(ToolType::Hand);
        return;
    case TabletAction::Laser:
        switchTabletTool(ToolType::Laser);
        return;
    case TabletAction::NextPage:
        nextPage();
        return;
    case TabletAction::PrevPage:
        prevPage();
        return;
    case TabletAction::RightClickMenu:
        if (m_polylineActive) {
            finishActivePolyline();
            return;
        }
        if (const int naIdx = noteAnchorIndexAtWorld(screenToWorld(screenPos)); naIdx >= 0) {
            emit noteAnchorMenuRequested(mapToGlobal(screenPos.toPoint()), m_doc.noteAnchors().at(naIdx).id);
        } else {
            openContextMenu(screenPos);
        }
        return;
    }
}

void CanvasWidget::setViewport(const Viewport& vp) {
    m_zoomAnimation->stop();
    if (m_viewportSettleTimer)
        m_viewportSettleTimer->stop();
    m_doc.viewport() = vp;
    invalidateStaticCache();
    emit viewportChanged(vp.zoom);
    update();
}

void CanvasWidget::enterEvent(QEnterEvent* event) {
    QWidget::enterEvent(event);
    m_lastCursorKey = {};
    unsetCursor();
    updateCursorShape();
}

void CanvasWidget::leaveEvent(QEvent* event) {
    m_holdEraseUpper = false;
    m_holdEraseLower = false;
    m_lastTabletButtons = Qt::NoButton;
    if (m_heldTool && m_heldTool->penButton != Qt::NoButton)
        endHeldTool();
    clearPenCursor();
    clearEraserCursor();
    QWidget::leaveEvent(event);
}

void CanvasWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    for (auto it = m_animatedPlayers.begin(); it != m_animatedPlayers.end(); ++it) {
        if (!it->movie)
            continue;
        bool wantPaused = m_streamMode;
        if (!wantPaused) {
            for (const ImageItem& img : m_doc.images()) {
                if (img.id == it.key()) {
                    wantPaused = img.animatedPaused;
                    break;
                }
            }
        }
        if (!wantPaused && it->movie->state() != QMovie::Running)
            it->movie->setPaused(false);
    }
}

void CanvasWidget::hideEvent(QHideEvent* event) {
    for (auto it = m_animatedPlayers.begin(); it != m_animatedPlayers.end(); ++it) {
        if (it->movie && it->movie->state() == QMovie::Running)
            it->movie->setPaused(true);
    }
    QWidget::hideEvent(event);
}

void CanvasWidget::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData() && (event->mimeData()->hasImage() || event->mimeData()->hasUrls()))
        event->acceptProposedAction();
}

void CanvasWidget::dropEvent(QDropEvent* event) {
    const QMimeData* mime = event->mimeData();
    if (!mime)
        return;
    if (mime->hasUrls()) {
        for (const QUrl& url : mime->urls()) {
            const QString local = url.toLocalFile();
            if (local.isEmpty())
                continue;
            if (local.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
                importPdfFile(local);
            else
                importImageFile(local);
        }
        event->acceptProposedAction();
    } else if (mime->hasImage()) {
        const QImage img = qvariant_cast<QImage>(mime->imageData());
        if (!img.isNull()) {
            QGuiApplication::clipboard()->setImage(img);
            pasteFromClipboard();
            event->acceptProposedAction();
        }
    }
}

// Los punteros con dibujo (lápiz, flecha, pluma) caen abajo a la derecha de la punta: taparían lo que se
// escribe y el sitio de la letra siguiente. Al escribir, y entre letra y letra, se ve solo un punto.
bool CanvasWidget::pointerHidesWriting() const {
    const auto style = PointerStyle(m_cursorStyle);
    if (style != PointerStyle::Pencil && style != PointerStyle::Arrow && style != PointerStyle::Nib)
        return false;
    if (m_mode == InteractionMode::Draw && m_hasActiveStroke && m_tabletActive)
        return true;
    return m_mode == InteractionMode::None && m_inTabletProximity && m_lastPenInkMs > 0
        && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint)
        && nowMs() - m_lastPenInkMs < kWritingPauseMs;
}

void CanvasWidget::updateCursorShape() {
    CursorKey key;
    if (m_mode == InteractionMode::Pan) {
        key.kind = 1;
    } else if (m_markingZoom && !m_spaceHeld) {
        key.kind = 5;
    } else if (m_zoomGrip != ZoomGrip::None && !m_spaceHeld) {
        key.kind = 9;
        key.style = int(m_zoomGrip);
    } else if (m_spaceHeld || m_tool == ToolType::Hand) {
        key.kind = 2;
    } else if (pointerHidesWriting() && !m_holdEraseUpper && !m_holdEraseLower) {
        key.kind = 8;
        key.color = m_color.rgba();
        key.darkSheet = isCurrentSheetDark();
    } else if (m_tool == ToolType::Eraser || m_mode == InteractionMode::Erase
               || m_holdEraseUpper || m_holdEraseLower) {
        // Borrando se ve solo el círculo: la goma taparía lo que queda.
        const int own = toolPointer(PointerUse::Erase);
        key.kind = 3;
        if (own >= 0 && m_mode == InteractionMode::None && m_desktopPointerVisible && !tabletUi()) {
            key.kind = 7;
            key.tool = int(ToolType::Eraser);
            key.darkSheet = isCurrentSheetDark();
            key.size = m_cursorSize;
            key.style = own;
        }
    } else if (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
               || m_tool == ToolType::Highlighter || m_tool == ToolType::Fill
               || m_tool == ToolType::Laser) {
        if (!tabletUi() && !m_desktopPointerVisible && !m_presentationMode && m_tool != ToolType::Laser) {
            key.kind = 5;
        } else {
            const QColor col = (m_tool == ToolType::Laser) ? m_laserColor : m_color;
            key.kind = 7;
            key.tool = int(m_tool);
            key.color = col.rgba();
            key.darkSheet = isCurrentSheetDark();
            key.size = m_tool == ToolType::Laser ? std::clamp(int(std::lround(5.0 * laserScale())), 3, 24) : m_cursorSize;
            key.style = m_cursorStyle;
            if (const int own = toolPointer(PointerUse::Mark); m_tool == ToolType::Highlighter && own >= 0)
                key.style = own;
        }
    } else if ((m_tool == ToolType::Shape || m_tool == ToolType::Polyline) && m_mode == InteractionMode::None
               && !m_polylineActive && m_desktopPointerVisible && !tabletUi()
               && toolPointer(PointerUse::Shape) != kPointerPlain) {
        // Solo al apuntar: mientras se traza, la cruz fina deja ver las guías y las medidas.
        const int own = toolPointer(PointerUse::Shape);
        key.kind = 7;
        key.tool = int(ToolType::Shape);
        key.color = m_color.rgba();
        key.darkSheet = isCurrentSheetDark();
        key.size = m_cursorSize;
        key.style = own >= 0 ? own : m_cursorStyle;
    } else if (m_tool == ToolType::Select) {
        key.kind = 0;
    } else if (m_tool == ToolType::Show) {
        key.kind = 10;
    } else if (m_tool == ToolType::Text) {
        key.kind = 4;
    } else {
        key.kind = 5;
    }

    if (key == m_lastCursorKey)
        return;
    m_lastCursorKey = key;

    switch (key.kind) {
    case 0:
        setCursor(Qt::ArrowCursor);
        break;
    case 1:
        setCursor(Qt::ClosedHandCursor);
        break;
    case 2:
        setCursor(Qt::OpenHandCursor);
        break;
    case 3:
        setCursor(Qt::BlankCursor);
        break;
    case 10:
        setCursor(Qt::PointingHandCursor);
        break;
    case 4:
        setCursor(Qt::IBeamCursor);
        break;
    case 7:
        setCursor(toolCursor(ToolType(key.tool), PointerStyle(key.style), QColor::fromRgba(key.color), key.darkSheet, key.size));
        break;
    case 8:
        setCursor(drawingDotCursor(QColor::fromRgba(key.color), key.darkSheet));
        break;
    case 9:
        setCursor(m_zoomGrip == ZoomGrip::Move ? Qt::SizeAllCursor
                  : m_zoomGrip == ZoomGrip::TopLeft || m_zoomGrip == ZoomGrip::BottomRight ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
        break;
    default:
        setCursor(Qt::CrossCursor);
        break;
    }
}


} // namespace finily
