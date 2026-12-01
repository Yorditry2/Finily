#pragma once

#include "core/Types.h"

#include <QPointF>
#include <QVector>
#include <QWidget>

#include <optional>

namespace finily {

// Calcula la curva personal: min = percentil 20 de las presiones suaves, max = percentil 80 de
// las firmes, gamma tal que la presión mediana de todo el muestreo quede en el centro (0.5).
// Devuelve nullopt si faltan muestras o el rango útil es demasiado estrecho (< 0.10).
std::optional<PressureCurve> computePressureCalibration(const QVector<double>& soft,
                                                        const QVector<double>& firm);

// Vista modal propia (pintada con QPainter) para la calibración guiada de presión.
// Se muestra sobre Ajustes; `saved` se emite al pulsar Guardar y `closed` siempre al terminar.
class PressureCalibrationOverlay : public QWidget {
    Q_OBJECT
public:
    explicit PressureCalibrationOverlay(QWidget* parent);
    void setDark(bool dark);
    void start(); // reinicia el flujo y muestra el overlay

signals:
    void saved(const PressureCurve& curve);
    void closed();

protected:
    void paintEvent(QPaintEvent*) override;
    void tabletEvent(QTabletEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    enum class Step { Soft, Firm, Result };
    struct Sample {
        QPointF pos;
        double pressure = 0.0;
    };
    using Line = QVector<Sample>;

    QRectF cardRect() const;
    QRectF drawRect() const;
    QRectF plotRect() const;
    QRectF testRect() const;
    QRectF buttonRect(int index) const; // 0 Cancelar, 1 Repetir, 2 Guardar
    void restart();
    void finishLine();
    void paintLine(QPainter& p, const Line& line, bool useCurve) const;
    void paintCurvePlot(QPainter& p, const QRectF& r) const;

    bool m_dark = false;
    Step m_step = Step::Soft;
    int m_linesDone = 0;
    QVector<double> m_soft;
    QVector<double> m_firm;
    QVector<Line> m_lines;     // líneas del paso actual
    Line m_current;
    bool m_drawing = false;
    double m_livePressure = 0.0;
    bool m_noTablet = false;
    bool m_rangeTooNarrow = false;
    std::optional<PressureCurve> m_result;
};

} // namespace finily
