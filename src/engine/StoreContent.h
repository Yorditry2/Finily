#pragma once

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QString>
#include <QVector>

namespace finily {

enum class StorePackKind;

// Lo que traen los paquetes de Paletas, Portadas y Punteros de la Tienda. Cada uno es un JSON con sus piezas;
// las imágenes van dentro, en base64 (PNG, JPG o WebP). Cómo se arman: tienda/LEEME.md.
struct StorePalette {
    enum Use { LightPaper, DarkPaper, Highlighter };
    QString name;
    QVector<QColor> colors; // siempre cinco, los de la barra
    Use use = LightPaper;
};

struct StoreCover {
    QString id; // sale de su imagen: el mismo en cualquier equipo
    QString name;
};

QVector<StorePalette> storePalettes(); // de los paquetes instalados
QVector<StoreCover> storeCovers();
bool isStoreCover(const QString& designId);
QImage storeCoverImage(const QString& designId); // nula si aquí no está
QString pointersDir(); // los de la Tienda quedan junto a los que agrega cada uno

// Nada se guarda si una sola pieza no es válida.
bool installStoreContent(StorePackKind kind, const QString& packId, const QByteArray& bytes);
// Las imágenes de portada se conservan: hay cuadernos que las usan.
void removeStoreContent(StorePackKind kind, const QString& packId);

} // namespace finily
