#pragma once

#include "core/Types.h"

#include <QColor>
#include <QCursor>
#include <QPixmap>
#include <QPointF>
#include <QString>
#include <QVector>

class QPainter;

namespace finily {

// Los punteros con que se puede escribir. El número es lo que se guarda: los nuevos van al final.
// Los de después de la Pluma son propios de una herramienta: resaltar, construir figuras y borrar.
enum class PointerStyle { Pencil = 0, Ring, Cross, Dot, Arrow, Target, Halo, Nib, Marker, Drafting, Rubber };
inline constexpr int kPointerCount = 8; // con los que se puede escribir

// Ajuste donde se guarda el puntero de resaltar, de hacer figuras y de borrar.
inline constexpr const char* kToolPointerKeys[] = {"ink/cursorMarker", "ink/cursorShape", "ink/cursorEraser"};

// Los que agrega cada uno desde una imagen. Su estilo es kOwnPointerFirst + n y sirve en cualquier herramienta.
inline constexpr int kOwnPointerFirst = 100;
struct OwnPointer {
    int style = 0;
    QString name;
    QPixmap image;
    QPointF tip; // el punto que escribe, de 0 a 1 en cada lado
};
const QVector<OwnPointer>& ownPointers();
const OwnPointer* ownPointer(int style);
int addOwnPointer(const QString& file); // su estilo, o -1 si no se pudo leer
void saveOwnPointer(const OwnPointer& pointer); // nombre o punta nuevos
void removeOwnPointer(int style);
inline bool isWritingPointer(int style) { return (style >= 0 && style < kPointerCount) || ownPointer(style); }

QString pointerName(PointerStyle style);
// La punta que escribe cae en el origen del pintor.
void paintPointer(QPainter& p, PointerStyle style, const QColor& ink, bool darkSheet);

// Cursor de escribir, resaltar, rellenar o señalar. `size`: en % (100 = normal), o el radio del punto si es el láser.
QCursor toolCursor(ToolType tool, PointerStyle style, const QColor& ink, bool darkSheet, int size);
QCursor drawingDotCursor(const QColor& ink, bool darkSheet);

} // namespace finily
