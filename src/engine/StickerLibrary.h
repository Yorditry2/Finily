#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QPointF>
#include <QString>
#include <QVector>

namespace finily {

// Un dibujo de los paquetes de la Tienda: esquema, nombre y fórmula.
struct StickerTemplate {
    QString title;
    QString category; // su tema
    QString formula;
    QVector<ShapeItem> shapes;
    QVector<Stroke> strokes;
    QVector<TextItem> texts;
};

struct InstantiatedSticker {
    QVector<ShapeItem> shapes;
    QVector<Stroke> strokes;
    QVector<TextItem> texts;
    QString groupId;
    QString title;
};

QVector<StickerTemplate> stickersFromJson(const QByteArray& json);

// Listo para la hoja: agrupado, centrado en `centerWorld` y con colores que se ven en ese tema.
InstantiatedSticker instantiateSticker(const StickerTemplate& tpl,
                                       const QPointF& centerWorld,
                                       const ThemeConfig& theme,
                                       double scale = 1.0);

} // namespace finily
