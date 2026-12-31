#pragma once

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace finily {

struct OcrCharAlt {
    QString text;
    double prob = 0.0;
};

struct OcrCharHypothesis {
    QString best;
    double bestProb = 0.0;
    QVector<OcrCharAlt> alts;
};

// Corrector ligero en español guiado por hipótesis CTC y léxico de frecuencia embebido.
// Corrige confusiones visuales habituales en escritura manuscrita (t/f, m/n, r/i, S/5, O/0)
// y espaciado de signos españoles sin alterar variables sueltas ni texto de muy alta confianza.
QString correctRecognizedSpanishLine(const QString& rawLine,
                                     const QVector<OcrCharHypothesis>& hyps = {});

// Devuelve alternativas ordenadas: [0] línea corregida principal, [1] lectura cruda limpia (si
// difiere) y candidatas secundarias del léxico dentro de bestCost + 0.35.
QStringList spanishLineAlternatives(const QString& rawLine,
                                    const QVector<OcrCharHypothesis>& hyps = {},
                                    int maxAlts = 4);

// Léxico embebido (vocabulario común + escolar): palabra en minúsculas -> puesto por frecuencia.
const QHash<QString, int>& spanishLexiconRanks();
bool isProtectedSpanishTerm(const QString& lowerWord);

} // namespace finily
