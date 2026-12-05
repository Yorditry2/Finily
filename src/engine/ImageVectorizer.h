#pragma once

#include "core/Types.h"

#include <QColor>
#include <QImage>
#include <QRectF>
#include <QVector>

namespace finily {

struct VectorizeOptions {
    QColor inkColor = QColor(QStringLiteral("#f8fafc"));
    double strokeSize = 2.6;
    bool detectRightAngles = true;
    bool promotePolygons = true;
    bool detectEllipses = true;
    bool detectArrows = true;
    bool detectAngleArcs = true;
    bool detectShadedRegions = true;
    bool preserveColors = true;
    bool darkCanvas = true;
};

struct VectorizeLabelRegion {
    QRectF rectPx;               // En coordenadas de píxeles de la imagen original
    QImage cleanCrop;            // Recorte 100% limpio (solo píxeles del texto sobre blanco, sin líneas de la figura)
    QColor semanticColor;        // Color semántico muestreado (o inválido si es tinta neutra)
    bool isVertexCandidate = false; // true si es una etiqueta compacta junto a un vértice/extremo/tangencia
    bool insideAngleMarker = false; // true si está dentro de la abertura de un ángulo marcado (incógnita)
};

struct VectorizeResult {
    QVector<ShapeItem> shapes;
    QRectF detectedDiagramRect; // En coordenadas de píxeles de la imagen original
    QVector<QRectF> detectedDiagramRects; // Tight boxes per separate figure island in original image pixel coords
    QVector<QRectF> textLabelRegions; // Cajas de etiquetas pequeñas (A, B, C, 30°, x) en px originales
    QVector<VectorizeLabelRegion> labelRegions; // Versión enriquecida con recorte limpio, color y rol
    qint64 elapsedMs = 0;
};

// Vectoriza localmente (100% C++, sin internet, <50 ms) las figuras geométricas
// de una captura de problema (triángulos, cuadriláteros, polígonos, segmentos, flechas,
// círculos, elipses, arcos, ángulos, regiones sombreadas y 90°) filtrando el texto
// pequeño (devuelto aparte en textLabelRegions) y mapeando las coordenadas exactas
// dentro de targetRect.
VectorizeResult vectorizeGeometryFromImage(const QImage& image,
                                           const QRectF& targetRect,
                                           const VectorizeOptions& options = {});

} // namespace finily
