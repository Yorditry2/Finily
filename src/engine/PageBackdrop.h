#pragma once

#include "core/Types.h"

class QPainter;
class QRectF;

namespace finily {

// Fondo de página de color sólido o degradado lineal de 2 paradas, 100 % vectorial.
void drawPageBackdrop(QPainter& painter, const QRectF& rect, const PageBackdrop& backdrop);

} // namespace finily
