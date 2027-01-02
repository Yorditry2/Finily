#pragma once

#include "core/Types.h"

#include <QImage>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

namespace finily {

struct OcrLineSegment {
    QSet<QString> strokeIds;
    QRectF bounds;
    double baselineY = 0.0;
    double medianBodyHeight = 0.0;
    double xHeight = 0.0;
    double bodyVisualSpan = 0.0;
};

struct OcrParagraphCluster {
    QVector<OcrLineSegment> lines;
    QSet<QString> strokeIds;
    QRectF bounds;
};

struct TextOcrBlock {
    TextItem item;
    QSet<QString> consumedStrokeIds;
    double confidence = 0.0;
    QString rawText;
    QStringList alternatives;
};

struct TextOcrResult {
    bool ok = false;
    QVector<TextOcrBlock> blocks;
    QString error;
    int elapsedMs = 0;
};

struct SuperscriptMark {
    QString strokeId;
    QVector<QString> extraStrokeIds;
    QString symbol; // "°", "′" o "″"
    double normX = 0.0;
    double anchorRightX = 0.0;
};

struct TextOcrOptions {
    bool autoMode = false; // Activa guardias estrictas anti-dibujo/fórmula y umbral de confianza
    double paperStepWorld = 0.0;
    double worldPerScreenPx = 1.0;
    bool skipTrailingEquals = false; // true cuando la calculadora inteligente está activa
};

// Motor offline ligero de reconocimiento de escritura manuscrita en español/latín
// sobre ONNX Runtime: `PP-OCRv6_small_rec` en PC (21 MB) y `latin_PP-OCRv5_mobile_rec` en tableta
// (7.5 MB). Ambos con licencia Apache 2.0.
class TextOcrEngine {
public:
    static constexpr int kInputHeight = 48;
    static constexpr int kMinInputWidth = 24;
    static constexpr int kMaxInputWidth = 1600;

    static TextOcrEngine& instance();
    static QString defaultModelDir();

    bool isRuntimeAvailable(QString* errorOut = nullptr) const;
    bool isModelReady(const QString& modelDir = {}) const;
    bool isModelLoaded() const;
    bool loadModel(const QString& modelDir = {}, QString* errorOut = nullptr);
    void unloadModel();

    // Segmenta trazos en renglones (adjuntando acentos/puntos españoles) y párrafos/columnas.
    static QVector<OcrParagraphCluster> segmentParagraphLines(const QVector<Stroke>& strokes,
                                                              const QSet<QString>& selectedIds,
                                                              bool autoMode = false,
                                                              bool skipTrailingEquals = true,
                                                              double worldPerScreenPx = 1.0);

    // Copia los trazos de un renglón con los huecos enormes recortados y las palabras a la misma altura,
    // que es como el modelo sabe leerlos.
    static QVector<Stroke> tidyLineStrokes(const QVector<Stroke>& strokes, const QSet<QString>& lineStrokeIds);

    // Detecta marcas voladas de grado (°) y prima (′ / ″) a la derecha superior de un cuerpo.
    static QVector<SuperscriptMark> detectSuperscriptMarks(const QVector<Stroke>& strokes,
                                                           const QSet<QString>& lineStrokeIds);

    // Guardia estricta de modo automático: rechaza símbolos sueltos, letras griegas,
    // notación f(x) y expresiones matemáticas puras para no confundir texto con fórmulas.
    static bool looksLikeMathOrIsolatedSymbol(const QString& text);

    // Rasteriza un renglón horizontalizado a RGB888 fondo blanco, tinta negra, alto = 48 px.
    static QImage rasterizeLineForOcr(const QVector<Stroke>& strokes,
                                      const QSet<QString>& lineStrokeIds);

    // Reconoce una imagen ya recortada de un único renglón (útil en tests y reutilización).
    bool recognizeLineImage(const QImage& image,
                            QString& outText,
                            double& outConfidence,
                            QString* errorOut = nullptr,
                            bool applySpanishCorrection = true);

    // Reconoce uno o varios párrafos y construye los TextItem calibrados según `config`.
    TextOcrResult recognizeParagraph(const QVector<Stroke>& strokes,
                                     const QSet<QString>& selectedIds,
                                     const HandwritingBeautifyConfig& config,
                                     const TextOcrOptions& opts = {});

private:
    TextOcrEngine();
    ~TextOcrEngine();
    TextOcrEngine(const TextOcrEngine&) = delete;
    TextOcrEngine& operator=(const TextOcrEngine&) = delete;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace finily
