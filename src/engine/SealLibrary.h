#pragma once

#include "core/Types.h"
#include "engine/StickerLibrary.h"

#include <QColor>
#include <QPointF>
#include <QString>
#include <QVector>

namespace finily {

// Sellos para docentes: etiquetas de texto ("Ejercicio", "Solución"…) con marco, subrayado o resaltador.
enum class SealStyle {
    Outline = 0,   // contorno rectangular
    Hand = 1,      // óvalo a mano (Caveat)
    Underline = 2, // subrayado
    Highlight = 3  // resaltador
};

struct SealPreset {
    QString text;
    QColor color;
    QString category;
};

QVector<SealPreset> sealPresets();
QStringList sealStyleNames();

// Devuelve texto + marco con un groupId común, centrado en centerWorld y con los colores adaptados al tema.
InstantiatedSticker instantiateSeal(const QString& text, const QColor& color, SealStyle style,
                                    const QPointF& centerWorld, const ThemeConfig& theme,
                                    double scale = 1.0);

// Tamaño justo (en px lógicos) que ocupa la vista previa de un sello.
QSize sealThumbnailSize(const QString& text, SealStyle style);

QPixmap renderSealThumbnail(const QString& text, const QColor& color, SealStyle style,
                            const QSize& pixelSize, const ThemeConfig& theme);

} // namespace finily
