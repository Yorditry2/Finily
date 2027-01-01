#pragma once

#include "ui/DesignTokens.h"

#include <QPixmap>
#include <QSize>
#include <QString>

// Imagen de fondo de Inicio. El programa la desenfoca, la aclara u oscurece para que todo se lea
// encima y saca de ella sus colores. Solo vale mientras se ve Inicio: al escribir todo queda liso.
namespace finily::homephoto {

bool exists();
bool choose(const QString& file); // se guarda una copia; false si no se pudo leer
void remove();
int revision(); // sube con cada cambio

// Inicio la enciende al mostrarse y el editor la apaga.
void setShown(bool shown);
bool active(); // hay imagen y se ve Inicio

const QPixmap& thumbnail();
QPixmap backdrop(bool dark, const QSize& size, qreal dpr); // desenfocada, cubre todo el tamaño
tokens::Palette palette(bool dark);

} // namespace finily::homephoto
