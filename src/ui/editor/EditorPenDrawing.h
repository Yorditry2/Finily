#pragma once

#include <QColor>

class QPainter;
class QRectF;

namespace finily {

struct InkPreset;

// Un lápiz de 30×90 con la punta arriba, del color y el grosor con que escribe.
void paintInkPreset(QPainter& p, const InkPreset& preset, const QColor& ink, bool dark);

// Por dónde va un grosor en su deslizador, de 0 a 1; y al revés.
// Del deslizador al grosor: crece parejo de punta a punta. broad: resaltador y borrador, que llegan más lejos.
double widthToSlider(double width, bool broad);
double sliderToWidth(double position, bool broad);
// Pista de los deslizadores de grosor: se abre de fino a grueso.
void paintWidthTrack(QPainter& p, const QRectF& track, double position, const QColor& ink, const QColor& rest);

} // namespace finily
