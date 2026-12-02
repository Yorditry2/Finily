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

enum class HandwritingModelBackend {
    None = 0,
    PaddleCtc,    // PP-OCRv5 Latin (rec.onnx + dict.txt), CTC ultrarrápido en CPU
    TrOcrSeq2Seq, // Reservado para modelos Transformer Encoder-Decoder (encoder/decoder/tokenizer)
};

struct HandwritingLineGroup {
    QVector<qsizetype> strokeIndices;
    QRectF worldBounds;
    double baselineAngleRad = 0.0;    // Pendiente estimada del renglón (para deskew)
    double estimatedBodyHeight = 0.0; // Altura mediana de cuerpo de letra del renglón
};

struct CtcDecodeCandidate {
    QString text;
    double logProb = 0.0;
    double confidence = 0.0; // [0.0, 1.0]
};

struct HandwritingLineResult {
    QString text;
    QStringList candidates; // Hasta 4 candidatos únicos ordenados por confianza
    double confidence = 0.0;
    QRectF worldBounds;
    double estimatedLineHeight = 0.0;
};

struct HandwritingOcrResult {
    bool ok = false;
    QString text;              // Texto completo reconocido (renglones unidos por '\n')
    QStringList candidates;    // Hasta 4 alternativas completas únicas (candidates[0] == text si ok)
    QVector<HandwritingLineResult> lines;
    double averageConfidence = 0.0;
    double estimatedLineHeight = 0.0;
    QString error;
    int elapsedMs = 0;
};

// Motor neuronal offline de reconocimiento de escritura manuscrita general a texto
// (ONNX Runtime cargado dinámicamente + PP-OCRv5 Latin CTC + memoria adaptativa por usuario).
class HandwritingOcrEngine {
public:
    static HandwritingOcrEngine& instance();

    static QString defaultModelDir();

    bool isRuntimeAvailable(QString* errorOut = nullptr) const;
    bool isModelReady(const QString& modelDir = {}) const;
    HandwritingModelBackend detectedBackend(const QString& modelDir = {}) const;
    bool loadModel(const QString& modelDir = {}, QString* errorOut = nullptr);
    void unloadModel();

    // Segmenta trazos seleccionados en renglones ordenados de arriba a abajo,
    // asociando previamente puntos/tildes/barras (á, é, í, ó, ú, ñ, i, j, t) a su cuerpo.
    static QVector<HandwritingLineGroup> segmentStrokesIntoLines(const QVector<Stroke>& strokes,
                                                                 const QSet<QString>& selectedIds);

    // Rasteriza un renglón enderezado (deskew) en tira horizontal nítida (altura 48 px, tinta negra sobre blanco).
    static QImage rasterizeLineForOcr(const QVector<Stroke>& strokes,
                                      const HandwritingLineGroup& line,
                                      double strokeThicknessScale = 1.0);

    // Decodificador CTC Prefix Beam Search (blank en índice 0, charset[1..N-1]).
    static QVector<CtcDecodeCandidate> decodeCtcSequence(const float* data,
                                                         int seqLen,
                                                         int numClasses,
                                                         const QStringList& charset,
                                                         bool alreadySoftmaxed = true,
                                                         int beamWidth = 5,
                                                         int maxCandidates = 4);

    // Reconoce una imagen ya recortada de un renglón.
    HandwritingOcrResult recognizeLineImage(const QImage& image);

    // Segmenta los trazos seleccionados en renglones, reconoce cada línea y aplica correcciones aprendidas.
    HandwritingOcrResult recognizeStrokes(const QVector<Stroke>& strokes,
                                          const QSet<QString>& selectedIds);

    static QString cleanRecognizedText(const QString& raw);
    static void recordUserCorrection(const QString& fromText, const QString& toText);
    static QString applyUserCorrections(const QString& text);
    static QString userCorrectionForWord(const QString& word);

private:
    HandwritingOcrEngine();
    ~HandwritingOcrEngine();
    HandwritingOcrEngine(const HandwritingOcrEngine&) = delete;
    HandwritingOcrEngine& operator=(const HandwritingOcrEngine&) = delete;

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace finily
