#pragma once

#include "core/Types.h"

#include <QSet>
#include <QString>
#include <QVector>

namespace finily {

struct HandwritingRefinerOptions {
    bool preserveNaturalSlant = true; // Suaviza hacia la inclinación mediana del usuario
    bool snapToPaperLines = false;    // Imanta suavemente la línea base a las rayas del papel
    double paperStepWorld = 0.0;      // Paso en unidades de mundo (> 0 activa el imantado)
    bool skipDrawings = false;        // Omite dibujos/figuras grandes (modo automático)
    double worldPerScreenPx = 1.0;    // 1 / zoom para umbrales independientes del zoom
};

// Heurística ligera para distinguir escritura a mano de dibujos, flechas largas o diagramas.
bool looksLikeHandwritingStrokes(const QVector<Stroke>& strokes,
                                 const QSet<QString>& ids,
                                 double worldPerScreenPx = 1.0);

// Pulido geométrico puro C++ (0 MB IA, < 1 MB RAM): suavizado Taubin preservando esquinas,
// agrupación de renglones con diacríticos españoles (i/j, tildes, ñ), nivelación de línea base,
// imantado opcional a rayas del papel, cohesión horizontal y ritmo vertical entre renglones.
bool refineHandwritingStrokes(QVector<Stroke>& strokes,
                              const QSet<QString>& ids,
                              const HandwritingRefinerOptions& opts = {});

} // namespace finily
