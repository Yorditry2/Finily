#pragma once

#include "core/Types.h"

#include <QRectF>
#include <QSet>
#include <QString>
#include <QVector>

namespace finily {

// Resultado de detectar un signo "=" recién escrito a mano (los dos últimos trazos).
struct EqualsSignMatch {
    bool found = false;
    QString topStrokeId, bottomStrokeId;
    QRectF bounds; // caja del "="
    QString rejectReason; // motivo concreto del rechazo (diagnóstico de la calculadora)
};

// `worldPerScreenPx` (= 1/zoom) escala los umbrales absolutos para que la detección
// funcione igual con el lienzo ampliado o reducido.
EqualsSignMatch detectEqualsSign(const QVector<Stroke>& strokes, double worldPerScreenPx = 1.0);

// Expresión escrita a la izquierda de un "=" ya detectado.
struct CalcExpressionGroup {
    bool found = false;
    QSet<QString> strokeIds; // trazos de la expresión (sin el "=")
    QRectF bounds;
    double lineHeight = 0; // altura estimada de la escritura (para dimensionar el resultado)
};

CalcExpressionGroup groupExpressionLeftOf(const QVector<Stroke>& strokes,
                                          const EqualsSignMatch& eq,
                                          const QSet<QString>& excludeIds = {},
                                          double worldPerScreenPx = 1.0);

} // namespace finily
