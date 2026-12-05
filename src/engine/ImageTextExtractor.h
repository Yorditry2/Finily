#pragma once

#include "core/Types.h"
#include "engine/ImageVectorizer.h"

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QString>
#include <QVector>

namespace finily {

enum class ImageExtractMode {
    GeometryOnly,       // 0: Solo figuras geométricas editables (sin texto ni alternativas)
    GeometryWithLabels, // 1: Figuras editables + etiquetas matemáticas del diagrama
    LatexOnly,          // 2: Extraer fórmulas / contenido de la imagen como bloques LaTeX vectoriales
    FullProblem         // 3: Digitalizar problema completo: enunciado + fórmulas + figura + etiquetas
};

struct ImageExtractOptions {
    ImageExtractMode mode = ImageExtractMode::GeometryWithLabels;
    VectorizeOptions vectorize;
    QColor textColor = QColor(QStringLiteral("#f8fafc"));
    int plainFontFamily = 0;
    bool allowOcrLabels = true;
    // Texto nativo opcional extraído de la capa vectorial de un PDF (si existe).
    QString nativePdfText;
};

struct ImageExtractResult {
    bool ok = false;
    QVector<ShapeItem> shapes;
    QVector<TextItem> texts;
    QRectF detectedDiagramRect; // En píxeles de la imagen original
    qint64 elapsedMs = 0;
    QString error;
};

// Segmenta una imagen (o la región fuera de excludePxRect) en renglones horizontales de texto/fórmulas
// en coordenadas de píxeles de `image`. Útil tanto para OCR multilínea como para pruebas unitarias.
QVector<QRect> segmentImageTextLines(const QImage& image, const QRect& excludePxRect = {});

// Prepara un recorte de imagen para OCR neuronal: normaliza polaridad a tinta negra sobre blanco puro,
// estira contraste y asegura altura óptima (~48-96 px) con margen blanco limpio.
QImage prepareCropForOcr(const QImage& image, const QRect& cropRect, int targetMinHeight = 48);

// Motor unificado de extracción local (C++20 + ONNX Runtime):
// vectoriza figuras geométricas y extrae etiquetas/fórmulas en LaTeX bonito y enunciados editables.
// Diseñado para ejecutarse en hilo secundario (no bloquea la UI).
ImageExtractResult extractContentFromImage(const QImage& image,
                                           const QRectF& targetRect,
                                           const ImageExtractOptions& options = {});

} // namespace finily
