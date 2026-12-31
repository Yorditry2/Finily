#pragma once

#include "core/Types.h"

class QPainter;

namespace finily {

// Lo que hay en una capa visible, para pintarla de una vez. Las páginas de PDF no son de ninguna: van debajo de todas.
struct LayerSlice {
    QString id;
    double opacity = 1.0;
    QVector<ImageItem> images;
    QVector<ShapeItem> shapes;
    QVector<Stroke> strokes;
    QVector<TextItem> texts;

    bool isEmpty() const { return images.isEmpty() && shapes.isEmpty() && strokes.isEmpty() && texts.isEmpty(); }
    QRectF bounds() const;
    void draw(QPainter& p, bool lightBackground) const; // sin su opacidad
};

// De abajo arriba. Sin `hidden`, las capas ocultas no salen.
QVector<LayerSlice> pageSlices(const PageData& page, bool hidden = false);

} // namespace finily
