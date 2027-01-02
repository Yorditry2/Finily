#pragma once

#include "core/Types.h"

#include <QColor>
#include <QImage>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

// Elementos: lo que cada quien pone una y otra vez en sus hojas. Es una carpeta del disco con carpetas dentro;
// cada pieza es un archivo: una imagen o un dibujo guardado de la hoja (.json, como una página).
namespace finily::elements {

QString root(); // la primera vez reúne lo que había (paquetes, sellos) y las pegatinas de fábrica

struct Folder {
    QStringList folders;
    QStringList items; // los dibujos primero, el último guardado arriba; luego las imágenes por su nombre
};
Folder list(const QString& folder);
QString cover(const QString& folder); // la pieza que la representa; vacío si no hay ninguna
Folder find(const QString& query);    // en todo, por el nombre de la pieza o de las carpetas donde está

QString title(const QString& path); // como se lee
bool isDrawing(const QString& path);
bool isFolder(const QString& path);

// Devuelven la ruta nueva; vacía si no se pudo (nombre vacío o repetido).
QString createFolder(const QString& parent, const QString& name);
QString rename(const QString& path, const QString& name);
QStringList move(const QStringList& paths, const QString& folder);
bool canMoveInto(const QStringList& paths, const QString& folder); // una carpeta no cabe en sí misma

using Removed = QVector<QPair<QString, QString>>; // {dónde está ahora, dónde estaba}
Removed remove(const QStringList& paths); // se puede deshacer hasta que se elimine otra cosa
void restore(const Removed& removed);

QString saveDrawing(const QString& folder, const QString& name, const PageData& items);
std::optional<PageData> loadDrawing(const QString& path);
// La tinta que no se vería sobre ese fondo pasa a verse.
void adaptInks(PageData& items, const QColor& background);
QImage renderDrawing(const PageData& items, int maxSide, bool lightBackground);

// Copia imágenes; los paquetes de WhatsApp entran como carpeta. Devuelve cuántas entraron.
int addImages(const QString& folder, const QStringList& files);

// Las pegatinas que trae Finily, láminas antiguas de dominio público (resources/pegatinas).
struct Included {
    QString id;
    QString name;
    QStringList files;
};
const QVector<Included>& included();

// Lo que trae un paquete de la Tienda, para verlo y llevarse solo algunas piezas.
struct Offered {
    QString target; // dónde queda: «Geometría/Triángulos/Base media.json»
    QString topic;  // su subcarpeta; vacío si no tiene
    QString image;  // el archivo, o vacío si es un dibujo
    PageData drawing;
};
QVector<Offered> offeredImages(const Included& pack);
QVector<Offered> offeredDrawings(const QByteArray& json, const QString& folderName); // una subcarpeta por tema
bool has(const Offered& piece);
bool add(const QVector<Offered>& pieces); // lo que ya estaba no se toca
// La carpeta de un paquete: la de su curso, o su propio nombre.
QString folderNameFor(const QString& courseId, const QString& packName);
bool hasFolder(const QString& name); // entre las primeras

} // namespace finily::elements
