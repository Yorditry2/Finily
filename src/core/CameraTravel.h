#pragma once

#include <QRectF>

#include <algorithm>
#include <cmath>

namespace finily {

// El viaje de la vista de una parte de la hoja a otra. Si quedan lejos se aleja un poco a medio camino, para que se
// entienda adónde va (van Wijk y Nuij, «Smooth and efficient zooming and panning»). Arranca y frena suave.
class CameraTravel {
public:
    CameraTravel() = default;
    CameraTravel(const QRectF& from, const QRectF& to) : m_from(from), m_to(to) {
        const double w0 = from.width(), w1 = to.width();
        if (w0 <= 0.0 || w1 <= 0.0)
            return;
        const QPointF move = to.center() - from.center();
        m_far = std::hypot(move.x(), move.y());
        if (m_far < 1e-3 * std::min(w0, w1)) {
            m_far = 0.0;
            m_length = std::abs(std::log(w1 / w0)) / kRho;
        } else {
            const double grow = w1 * w1 - w0 * w0, bend = kRho * kRho * kRho * kRho * m_far * m_far;
            m_r0 = std::asinh(-(grow + bend) / (2.0 * w0 * kRho * kRho * m_far));
            m_length = (std::asinh(-(grow - bend) / (2.0 * w1 * kRho * kRho * m_far)) - m_r0) / kRho;
        }
        m_ms = std::clamp(350.0 + 300.0 * m_length, 380.0, 950.0);
    }

    void keepInside(const QRectF& sheet) { m_sheet = sheet; } // de paso no se asoma a lo de fuera
    double ms() const { return m_ms; }
    static double eased(double t) {
        t = std::clamp(t, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    }

    // `t` de 0 a 1 en el tiempo.
    QRectF at(double t) const {
        if (t <= 0.0)
            return m_from;
        if (t >= 1.0 || m_from.width() <= 0.0 || m_to.width() <= 0.0)
            return m_to;
        const double e = eased(t), s = kRho * m_length * e, w0 = m_from.width();
        double wide = w0 * std::pow(m_to.width() / w0, e), along = e;
        if (m_far > 0.0) {
            wide = w0 * std::cosh(m_r0) / std::cosh(s + m_r0);
            along = w0 / (kRho * kRho * m_far) * (std::cosh(m_r0) * std::tanh(s + m_r0) - std::sinh(m_r0));
        }
        const double shape0 = m_from.height() / w0, shape1 = m_to.height() / m_to.width();
        QRectF view(0.0, 0.0, wide, wide * (shape0 + (shape1 - shape0) * e));
        view.moveCenter(m_from.center() + (m_to.center() - m_from.center()) * along);
        if (view.width() <= m_sheet.width())
            view.moveLeft(std::clamp(view.left(), m_sheet.left(), m_sheet.right() - view.width()));
        if (view.height() <= m_sheet.height())
            view.moveTop(std::clamp(view.top(), m_sheet.top(), m_sheet.bottom() - view.height()));
        return view;
    }

    // Todo lo que se llega a ver por el camino.
    QRectF covered() const {
        QRectF all = m_from | m_to;
        for (int i = 1; i < 24; ++i)
            all |= at(i / 24.0);
        return all;
    }

private:
    static constexpr double kRho = 1.3; // cuánto se aleja: más, más
    QRectF m_from, m_to, m_sheet;
    double m_far = 0.0, m_r0 = 0.0, m_length = 0.0, m_ms = 380.0;
};

} // namespace finily
