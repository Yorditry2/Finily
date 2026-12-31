#pragma once

#include <QRectF>
#include <QString>

class QPainter;

namespace finily {

// La firma del profesor sobre lo que ven los alumnos y lo que se exporta. Es de la app, no de cada cuaderno.
struct Watermark {
    enum Place { Corner = 0, Repeated = 1 };
    bool on = false;
    QString text;
    int place = Corner;
    int strength = 1; // 0 suave, 1 normal, 2 fuerte

    bool operator==(const Watermark&) const = default;
    bool isVisible() const { return on && !text.trimmed().isEmpty(); }
};

Watermark watermark(); // la guardada; se puede pedir en cada cuadro y desde cualquier hilo
void setWatermark(const Watermark& mark);
void drawWatermark(QPainter& p, const QRectF& area, bool darkPaper, const Watermark& mark);

} // namespace finily
