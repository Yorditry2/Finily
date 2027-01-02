#pragma once

#include "engine/LibraryStore.h"

#include <QImage>
#include <QRectF>
#include <QVector>

class QPainter;

namespace finily {

// Dibujo de los «objetos» de la biblioteca (mockup 00): sin caja dura,
// cada objeto es su propia silueta. Todos los tamaños son
// el tamaño visual en píxeles lógicos; `bottomCenter` ancla la base.
namespace libobj {

constexpr qreal kVisualHeight = 200.0; // alto del área visual de la tarjeta

// Carpeta con la solapa detrás y, si hay `sheets`, las primeras hojas asomando.
// `open` (0..1) las abre en abanico; `tilt` (0..1) inclina el frente para recibir algo.
QRectF folderRect(const QPointF& bottomCenter);
void paintFolder(QPainter& p, const QPointF& bottomCenter, int colorIndex, int iconIndex, qreal open,
                 const QVector<QImage>& sheets = {}, qreal tilt = 0.0);
// La misma carpeta, centrada dentro de una tarjeta.
void paintFolderIn(QPainter& p, const QRectF& tile, const FolderMeta& meta, qreal open,
                   const QVector<QImage>& sheets = {}, qreal tilt = 0.0);

// Miniatura de un documento para asomar en su carpeta (ya recortada y pequeña).
QImage folderSheet(const NotebookMeta& meta);

// Pizarra infinita: marco redondeado con la vista previa.
QRectF boardRect(const QPointF& bottomCenter);
void paintBoard(QPainter& p, const QPointF& bottomCenter, const NotebookMeta& meta, bool dark);

// Diseños de portada de cuaderno: los de Finily y, detrás, los descargados de la Tienda.
struct CoverDesignInfo {
    QString id;
    QString label;
};
QVector<CoverDesignInfo> coverDesigns();
QString coverDesignLabel(const QString& id);
void paintCoverDesign(QPainter& p, const QRectF& box, const QColor& baseColor, const QString& designId);

// Cuaderno con tapa de color, lomo, diseño o símbolo.
QRectF bookRect(const QPointF& bottomCenter, PageFormat fmt);
void paintBook(QPainter& p, const QPointF& bottomCenter, const NotebookMeta& meta, bool dark);

// Presentación 16:9: dos láminas panorámicas escalonadas, sin caja dura.
QRectF presentationRect(const QPointF& bottomCenter);
void paintPresentation(QPainter& p, const QPointF& bottomCenter, const NotebookMeta& meta);

// Documento PDF: hoja blanca con primera página y etiqueta «PDF».
QRectF pdfRect(const QPointF& bottomCenter, bool wide = false);
void paintPdf(QPainter& p, const QPointF& bottomCenter, const NotebookMeta& meta, bool dark);

// Rectángulo del objeto que corresponde a un documento.
QRectF documentRect(const QPointF& bottomCenter, const NotebookMeta& meta);
void paintDocument(QPainter& p, const QPointF& bottomCenter, const NotebookMeta& meta, bool dark);

} // namespace libobj
} // namespace finily
