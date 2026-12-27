#pragma once

#include <QTimer>

#include <functional>
#include <utility>

namespace finily {

// Lo que se ajusta arrastrando se aplica como mucho una vez por cuadro: el lápiz avisa cientos de
// veces por segundo y la bola tiene que ir pegada a él. Al soltar vale siempre el último valor.
class LiveSlide {
public:
    LiveSlide() {
        m_timer.setInterval(16);
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, [this] {
            if (m_next)
                std::exchange(m_next, {})();
            else
                m_timer.stop();
        });
    }

    void drag(std::function<void()> apply) {
        if (m_timer.isActive()) {
            m_next = std::move(apply);
            return;
        }
        m_timer.start();
        apply();
    }

    void finish(const std::function<void()>& apply) {
        m_timer.stop();
        m_next = {};
        apply();
    }

private:
    QTimer m_timer;
    std::function<void()> m_next;
};

} // namespace finily
