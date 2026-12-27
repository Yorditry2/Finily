#pragma once

#include <QString>
#include <QStringList>

class QWidget;

// Elegir archivos. En PC son los diálogos del sistema. En Android los archivos elegidos llegan como
// permisos temporales, no como rutas: se copian a la app; y lo exportado va directo a Descargas/Finily.
namespace finily::files {

QString open(QWidget* parent, const QString& title, const QString& dir, const QString& filter);
QStringList openMany(QWidget* parent, const QString& title, const QString& dir, const QString& filter);
QString save(QWidget* parent, const QString& title, const QString& suggested, const QString& filter,
             bool confirmOverwrite = true);
QString folder(QWidget* parent, const QString& title, const QString& dir);
// «PDF guardado ✓» y, donde no se eligió la carpeta, dónde quedó.
QString savedNotice(const QString& text);

} // namespace finily::files
