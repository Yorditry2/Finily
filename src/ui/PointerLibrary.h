#pragma once

#include "core/Types.h"

#include <QColor>
#include <QCursor>
#include <QString>

class QPainter;

namespace finily {

// Los punteros con que se puede escribir. El número es lo que se guarda: los nuevos van al final.
enum class PointerStyle { Pencil = 0, Ring, Cross, Dot, Arrow, Target, Halo, Nib };
inline constexpr int kPointerCount = 8;

QString pointerName(PointerStyle style);
// La punta que escribe cae en el origen del pintor.
void paintPointer(QPainter& p, PointerStyle style, const QColor& ink, bool darkSheet);

// Cursor de escribir, resaltar, rellenar o señalar. `size`: en % (100 = normal), o el radio del punto si es el láser.
QCursor toolCursor(ToolType tool, PointerStyle style, const QColor& ink, bool darkSheet, int size);
QCursor drawingDotCursor(const QColor& ink, bool darkSheet);

} // namespace finily
