#include "PenLiftFilter.h"

#include "CanvasWidget.h"
#include "SplitReferencePane.h"
#include "core/Utils.h"

#include <QCoreApplication>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QTabletEvent>

#include <utility>

namespace finily {

bool PenLiftFilter::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::TabletPress:
    case QEvent::TabletMove:
    case QEvent::TabletRelease: {
        if (!watched->isWidgetType() || qobject_cast<CanvasWidget*>(watched) || qobject_cast<SplitReferencePane*>(watched))
            return false;
        auto* pen = static_cast<QTabletEvent*>(event);
        if (event->type() == QEvent::TabletPress) {
            m_releasing = false;
            m_down = pen->button() == Qt::LeftButton && pen->pointingDevice()
                && pen->pointingDevice()->capabilities().testFlag(QInputDevice::Capability::Pressure);
            if (m_down) {
                int lvl = cachedContactFilterLevel();
                if (lvl < 0) {
                    lvl = std::clamp(readAppSetting(QStringLiteral("tablet/contactFilter"), 1).toInt(), 0, 2);
                    setCachedContactFilterLevel(lvl);
                }
                m_threshold = kPenLift[size_t(lvl)];
                m_lift.press(pen->globalPosition(), pen->pressure(), pen->timestamp());
            }
        } else if (m_down && event->type() == QEvent::TabletRelease) {
            m_down = false;
            m_releasing = true;
        } else if (m_down && m_lift.holds(pen->globalPosition(), pen->pressure(), pen->timestamp(), m_threshold)) {
            event->accept(); // aceptado: Qt no lo convierte en ratón
            return true;
        }
        return false;
    }
    case QEvent::MouseButtonPress:
        m_releasing = false;
        return false;
    case QEvent::MouseButtonRelease: {
        if (!watched->isWidgetType() || !std::exchange(m_releasing, false))
            return false;
        auto* mouse = static_cast<QMouseEvent*>(event);
        const QPointF back = m_lift.pos() - mouse->globalPosition();
        QMouseEvent still(mouse->type(), mouse->position() + back, mouse->scenePosition() + back, m_lift.pos(), mouse->button(),
                          mouse->buttons(), mouse->modifiers(), mouse->pointingDevice());
        still.setTimestamp(mouse->timestamp());
        QCoreApplication::sendEvent(watched, &still);
        event->setAccepted(still.isAccepted());
        return true;
    }
    default:
        return false;
    }
}

} // namespace finily
