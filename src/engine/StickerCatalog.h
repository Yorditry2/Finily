#pragma once

#include "engine/StickerLibrary.h"

namespace finily {

// Los dibujos de Física que vienen con el programa. Los de Geometría, Biología y Química esperan en `tienda/dibujos`.
void appendPhysicsStickers(QVector<StickerTemplate>& list);

} // namespace finily
