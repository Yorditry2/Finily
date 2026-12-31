#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <memory>

namespace finily {

// Disponible en PC y Android (libonnxruntime.so va incluido en el APK y el modelo se descarga bajo demanda).
inline constexpr bool kMathOcrIncluded = true;

struct MathOcrResult {
    bool ok = false;
    QString latex;
    QString error;
    int elapsedMs = 0;
    QStringList candidates; // Candidatos únicos limpios ordenados por confianza (candidates[0] == latex si ok)
};

// Decodificador puro C++ para `tokenizer.json` (HuggingFace ByteLevel BPE / SentencePiece).
class MathOcrTokenizer {
public:
    bool loadFromFile(const QString& filePath, QString* errorOut = nullptr);
    bool loadFromJson(const QByteArray& jsonData, QString* errorOut = nullptr);
    void clear();

    bool isValid() const { return !m_idToToken.isEmpty(); }
    QString decode(const QVector<int64_t>& tokenIds, bool skipSpecialTokens = true) const;

    int64_t padTokenId() const { return m_padId; }
    int64_t bosTokenId() const { return m_bosId; }
    int64_t eosTokenId() const { return m_eosId; }

private:
    QHash<int64_t, QString> m_idToToken;
    QSet<int64_t> m_specialIds;
    bool m_isByteLevel = true;
    int64_t m_padId = 0;
    int64_t m_bosId = 1;
    int64_t m_eosId = 2;
    int64_t m_unkId = 3;
};

// Motor neuronal offline de reconocimiento de fórmulas manuscritas a LaTeX
// (ONNX Runtime cargado dinámicamente con QLibrary). En PC lee TexTeller 3; en tabletas, por memoria,
// pix2text-mfr-1.5.
class MathOcrEngine {
public:
    static MathOcrEngine& instance();

    static QString defaultModelDir();

    bool isRuntimeAvailable(QString* errorOut = nullptr) const;
    bool isModelReady(const QString& modelDir = {}) const;
    bool isModelLoaded() const;
    bool isLineMode() const;
    bool loadModel(const QString& modelDir = {}, QString* errorOut = nullptr);
    void unloadModel();

    static QImage rasterizeStrokesForOcr(const QVector<Stroke>& strokes,
                                         const QSet<QString>& selectedIds);
    // Encuadre de TexTeller: renglón entero, letra sin deformar y arriba a la izquierda.
    static QImage rasterizeStrokesForLines(const QVector<Stroke>& strokes,
                                           const QSet<QString>& selectedIds);
    // Variante con trazo ligeramente más lleno y encuadre ajustado (reintento SmartCalc).
    static QImage rasterizeStrokesForOcrTight(const QVector<Stroke>& strokes,
                                              const QSet<QString>& selectedIds);
    // Variante 1:1 (sin estiramiento vertical) con trazo más lleno para reintentos SmartCalc.
    static QImage rasterizeStrokesForOcrBold(const QVector<Stroke>& strokes,
                                             const QSet<QString>& selectedIds);

    MathOcrResult recognizeImage(const QImage& image);
    MathOcrResult recognizeImageFast(const QImage& image);
    MathOcrResult recognizeStrokes(const QVector<Stroke>& strokes,
                                   const QSet<QString>& selectedIds);
    MathOcrResult recognizeStrokesFast(const QVector<Stroke>& strokes,
                                       const QSet<QString>& selectedIds);

    // Segmenta selecciones grandes (varios renglones o líneas muy anchas) en grupos
    // ordenados de arriba a abajo y, dentro de cada renglón, de izquierda a derecha.
    static QVector<QVector<QSet<QString>>> segmentStrokesForLargeMath(
        const QVector<Stroke>& strokes,
        const QSet<QString>& selectedIds);

    static QString cleanRecognizedLatex(const QString& raw);
    static QStringList buildConfusableAlternatives(const QString& latex,
                                                   const QStringList& beamCandidates = {});
    static void recordUserCorrection(const QString& fromLatex, const QString& toLatex);
    static int confusableUserBias(const QString& fromToken, const QString& toToken);

private:
    MathOcrEngine();
    ~MathOcrEngine();
    MathOcrEngine(const MathOcrEngine&) = delete;
    MathOcrEngine& operator=(const MathOcrEngine&) = delete;

    QImage imageForModel(const QVector<Stroke>& strokes, const QSet<QString>& ids);
    MathOcrResult recognizeImageInternal(const QImage& image, bool fastMode);

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace finily
