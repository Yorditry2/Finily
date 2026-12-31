#pragma once

#include "core/Types.h"
#include "engine/StickerLibrary.h"

#include <QColor>
#include <QPointF>
#include <QString>
#include <QStringList>
#include <QVector>

namespace finily {

// Sellos para docentes: etiquetas de texto («Ejercicio», «Solución»…) dentro de un marco.
struct SealPreset {
    QString text;
    QColor color;
    QString category;
};

QVector<SealPreset> sealPresets();

// Devuelve texto + marco con un groupId común, centrado en centerWorld y con los colores adaptados al tema.
InstantiatedSticker instantiateSeal(const QString& text, const QColor& color,
                                    const QPointF& centerWorld, const ThemeConfig& theme,
                                    double scale = 1.0);

// Los hechos con algo de la hoja: por cada uno, su dibujo (.png) y al lado lo que lleva (.json). El último, primero.
QStringList savedSeals();
QString savedSealsDir();
QString savedSealData(const QString& preview);
void removeSavedSeal(const QString& preview);

// Tamaño justo (en px lógicos) que ocupa la vista previa de un sello.
QSize sealThumbnailSize(const QString& text);

QPixmap renderSealThumbnail(const QString& text, const QColor& color,
                            const QSize& pixelSize, const ThemeConfig& theme);

} // namespace finily
