#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace finily {

struct SpellIssue {
    int start = 0;           // Índice de inicio en el texto original
    int length = 0;          // Longitud del tramo problemático (palabra o par partido)
    QString original;        // Texto original tal como aparece (sin puntuación externa)
    QStringList suggestions; // Hasta 3 sugerencias ordenadas por relevancia (con capitalización preservada)
    bool isSplitWord = false;
};

// Autocorrector 100 % offline para español (diccionario embebido de frecuencias +
// restauración de tildes/ñ + Damerau-Levenshtein + lista personal de palabras ignoradas).
class SpellChecker {
public:
    static SpellChecker& instance();

    bool isLoaded() const;
    int dictionarySize() const;

    bool isKnownWord(const QString& word) const;
    QStringList suggest(const QString& word, int maxSuggestions = 3) const;

    // Detecta palabras desconocidas, tildes faltantes y palabras partidas accidentalmente.
    QVector<SpellIssue> analyzeText(const QString& text) const;

    // Corrige automáticamente el texto aplicando la mejor sugerencia a cada error detectado.
    QString autocorrectText(const QString& text, int* changesCountOut = nullptr) const;

    // Versión conservadora para post-procesado OCR: solo repara palabras partidas claras,
    // restauración exacta de acentos o errores obvios de 1 edición en palabras de >= 4 letras.
    QString autocorrectOcrText(const QString& text) const;

    // Diccionario personal de palabras ignoradas (nombres propios, marcas como "Finily", etc.).
    static void ignoreWord(const QString& word);
    static bool isIgnoredWord(const QString& word);
    static QString stripDiacritics(const QString& text);

private:
    SpellChecker();
    ~SpellChecker();
    SpellChecker(const SpellChecker&) = delete;
    SpellChecker& operator=(const SpellChecker&) = delete;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace finily
