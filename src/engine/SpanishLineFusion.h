#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <vector>

namespace finily {

// Una lectura del mismo renglón: probabilidades CTC por paso y la recta que lleva
// cada paso a la coordenada horizontal de la tinta (común a todas las lecturas).
struct CtcReading {
    std::vector<float> probs; // steps × classes
    int steps = 0;
    int classes = 0;
    double xOrigin = 0.0;  // x de la tinta en el centro del paso 0
    double xPerStep = 1.0; // avance en x por paso
};

struct LineInkHints {
    QVector<double> colonXs; // posiciones donde la tinta muestra dos puntos apilados
    double tolerance = 0.0;  // margen horizontal para atribuir un signo a esa tinta
};

struct FusedLine {
    QString text;
    double confidence = 0.0;
    QStringList alternatives; // la principal primero
};

// Combina varias lecturas del renglón. Cada palabra se decide comparando, sobre la tinta de
// todas las lecturas, lo que leyó cada una y las palabras parecidas del léxico español.
FusedLine fuseSpanishReadings(const std::vector<CtcReading>& readings,
                              const QVector<QString>& vocab,
                              const LineInkHints& hints = {},
                              int maxAlts = 4);

// true si una sola lectura ya es segura: probabilidad alta y todas sus palabras en el léxico.
bool isReadingConclusive(const CtcReading& reading, const QVector<QString>& vocab);

} // namespace finily
