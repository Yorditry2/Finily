#pragma once

#include "core/Types.h"
#include "core/Utils.h"
#include "PdfImport.h"

class QPainter;

namespace finily {

// Rectángulo del badge clicable de un marcador de apunte (① o ↩ Volver).
QRectF noteAnchorBadgeRect(const NoteAnchor& anchor);

// Dibuja un marcador de apunte numerado (en lienzo y en exportación PDF).
void drawNoteAnchor(QPainter& painter, const NoteAnchor& anchor, bool hovered = false);

bool exportDocumentToPdf(const QString& filePath, const QVector<Stroke>& strokes,
                         const QVector<ShapeItem>& shapes, const QVector<ImageItem>& images,
                         const ThemeConfig& theme, BackgroundTemplate tpl,
                         const QVector<TextItem>& texts = {});

// Every notebook page produces one sheet, or one sheet per imported PDF slide.
bool exportPagesToPdf(const QString& filePath, const QVector<PageData>& pages,
                      const ThemeConfig& theme, BackgroundTemplate tpl,
                      PageFormat pageFormat = PageFormat::Infinite,
                      double templateScale = 1.0);

} // namespace finily
