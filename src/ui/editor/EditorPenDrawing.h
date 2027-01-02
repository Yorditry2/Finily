#pragma once

#include <QColor>

class QPainter;
class QRectF;

namespace finily {

struct InkPreset;

// Un lápiz de 30×90 con la punta arriba, del color y el grosor con que escribe.
void paintInkPreset(QPainter& p, const InkPreset& preset, const QColor& ink, bool dark);

// Los diez pasos de grosor, de punto chico a punto grande, con el número dentro del botón.
// factory: el paso de fábrica, marcado debajo; 0 si no hay.
void paintWidthSteps(QPainter& p, const QRectF& track, int step, int factory, qreal knob, const QColor& ink, const QColor& rest);
// Lo que mide en la barra el punto de ese paso.
qreal widthDotRadius(int step);

} // namespace finily
