#pragma once

#include <QPointF>
#include <QVector>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>

namespace finily {

// Presión de aire y de tinta real según Ajustes → «Filtro de toques fantasma» (Suave / Normal / Estricto).
#ifdef Q_OS_ANDROID
// La pantalla ya avisa cuándo toca y cuándo se levanta la punta: todo contacto vale, también el muy suave.
inline constexpr std::array<double, 3> kPenLift = {0.0, 0.0, 0.0};
inline constexpr std::array<double, 3> kPenTouch = {0.0, 0.0, 0.0};
#else
inline constexpr std::array<double, 3> kPenLift = {0.012, 0.028, 0.050};
inline constexpr std::array<double, 3> kPenTouch = {0.025, 0.052, 0.100};
#endif

inline std::atomic<int>& contactFilterStorage() {
    static std::atomic<int> level{-1};
    return level;
}
inline int cachedContactFilterLevel() {
    return contactFilterStorage().load(std::memory_order_relaxed);
}
inline void setCachedContactFilterLevel(int level) {
    contactFilterStorage().store(std::clamp(level, 0, 2), std::memory_order_relaxed);
}

// Al arrastrar algo con el lápiz, la mano sigue moviéndose mientras se levanta y la tableta sigue
// avisando desde el aire (medido: 5-11 px de media, hasta 23). Nada de eso debe mover lo arrastrado.
class PenLift {
public:
    void press(const QPointF& pos, double pressure, quint64 ms) {
        m_recent = {{ms, pressure}};
        m_peak = pressure;
        m_pos = m_firm = pos;
    }

    // Cierto si este movimiento es solo la mano levantándose: lo arrastrado se queda en pos().
    bool holds(const QPointF& pos, double pressure, quint64 ms, double lift) {
        m_peak = std::max(m_peak, pressure);
        m_recent.removeIf([ms](const Sample& s) { return s.ms + kWindowMs < ms; });
        m_recent.append({ms, pressure});
        if (m_peak >= 2.0 * lift) { // quien arrastra siempre muy suave, sigue moviendo
            if (pressure < lift)
                return true;
            const double recent = std::max_element(m_recent.cbegin(), m_recent.cend(), [](const Sample& a, const Sample& b) {
                                      return a.pressure < b.pressure;
                                  })->pressure;
            if (pressure >= kFirm * recent)
                m_firm = pos;
            else if (std::hypot(pos.x() - m_firm.x(), pos.y() - m_firm.y()) <= kSlackPx)
                return true;
        }
        m_pos = pos;
        return false;
    }

    QPointF pos() const { return m_pos; }

private:
    struct Sample {
        quint64 ms = 0;
        double pressure = 0.0;
    };
    static constexpr quint64 kWindowMs = 100;
    static constexpr double kFirm = 0.6;   // con menos de esta parte de la presión reciente, se está levantando
    static constexpr double kSlackPx = 5.0;

    QVector<Sample> m_recent;
    double m_peak = 0.0;
    QPointF m_firm; // último apoyo firme
    QPointF m_pos;  // última posición que movió algo
};

} // namespace finily
