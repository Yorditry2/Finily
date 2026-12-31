#pragma once

#include "core/Types.h"

#include <QColor>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QString>
#include <QVector>

#include <optional>

class QPainter;

namespace finily {

// Línea visual ya posicionada en coordenadas LOCALES (origen = item.pos sin rotar).
struct PositionedTextLine {
    QString rawText;     // Texto de origen del segmento (sin prefijo)
    QString prefix;      // "• " / "1. " en la primera línea de cada párrafo
    QString displayText; // prefix + rawText, listo para QPainterPath::addText
    QRectF lineRect;
    QPointF baselinePos;
    int lineIndex = 0;
};

struct TextLayoutResult {
    QVector<PositionedTextLine> lines;
    QRectF localBox;
    QPointF localCenter;
};

// Word-wrap real (QTextLayout), listas, alineación, interlineado y spacing.
TextLayoutResult layoutTextItem(const TextItem& item);

// Color del efecto: el explícito si es válido; si no, uno con buen contraste.
QColor effectiveTextEffectColor(const TextItem& item, bool isDarkCanvas);

// Render 100 % vectorial (compatible con PDF) de los 5 efectos y la rotación.
// `written` menor que 1 es a medio escribir: las primeras letras, ya en su sitio definitivo.
void drawRichTextItem(QPainter& painter, const TextItem& item, bool isDarkCanvas = false, double written = 1.0);

// AABB en coordenadas de mundo, incluyendo rotación, sombra/contorno/pastilla.
QRectF computeTextWorldBounds(const TextItem& item);

// 4 vértices del rectángulo local rotado en coordenadas de mundo (TL, TR, BR, BL).
QPolygonF textOrientedQuad(const TextItem& item);

// Hit-test exacto: transforma worldPt con la rotación inversa antes de probar.
bool hitTestTextItem(const TextItem& item, const QPointF& worldPt, double toleranceWorld = 6.0);

// Borra únicamente la(s) palabra(s) tocadas dentro de un TextItem no-LaTeX,
// conservando posición exacta bajo rotación, alineación, wrapWidth, lineHeight y letterSpacing.
// Devuelve std::nullopt si no se tocó ninguna palabra; vector vacío si se borraron todas.
std::optional<QVector<TextItem>> eraseTextWordsAt(const TextItem& item,
                                                  const QPointF& worldPt,
                                                  double radiusWorld);

} // namespace finily
