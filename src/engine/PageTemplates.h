#pragma once

#include "core/Types.h"

#include <QColor>
#include <QRectF>

class QPainter;

namespace finily {

// Plantillas de hoja entera (Horario, Plan de la semana…): una lámina que se repite en cada página,
// a diferencia de las tramas, que son un dibujo sin fin.
bool isPageTemplate(BackgroundTemplate tpl);
void paintPageTemplate(QPainter& painter, BackgroundTemplate tpl, const QRectF& sheet, bool darkPaper);
// Igual, pero en pequeño: `area` hace de hoja y todo se reduce con ella.
void paintPageTemplatePreview(QPainter& painter, BackgroundTemplate tpl, const QRectF& area, bool darkPaper);

} // namespace finily
