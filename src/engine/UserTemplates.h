#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QVector>

namespace finily {

// Plantillas del usuario («Mías»): una imagen que hace de hoja. Su número sale del contenido,
// así que la misma hoja se llama igual en cualquier equipo, y cada cuaderno se lleva la suya dentro.
struct UserTemplate {
    BackgroundTemplate tpl = BackgroundTemplate::Blank;
    QString name;
};

QVector<UserTemplate> userTemplates(); // las más recientes primero
QString userTemplateName(BackgroundTemplate tpl);
// Copia una imagen, o la primera página de un PDF, a la biblioteca. Vacío si no se pudo leer.
std::optional<BackgroundTemplate> addUserTemplate(const QString& sourcePath);
// Solo la quita de la lista: los cuadernos que la usan guardan su copia.
bool removeUserTemplate(BackgroundTemplate tpl);

// Nula si no está en la biblioteca ni ha llegado dentro de un documento.
QImage userTemplateImage(BackgroundTemplate tpl);
QByteArray userTemplateData(BackgroundTemplate tpl);
void registerUserTemplate(int id, const QByteArray& data);

} // namespace finily
