#pragma once

#include <QString>

class QWindow;

namespace finily::android {

// Conecta el lápiz de FinilyActivity con la ventana de la app, la única que hay.
void installPen(QWindow* window);
// Carpeta pública ("Documents", "Download"): se ve en el explorador y sobrevive a desinstalar.
QString publicDirectory(const char* type);
// Manda la app al fondo sin cerrarla (gesto Atrás en la biblioteca).
void moveToBack();
// Abre el instalador del sistema con una versión nueva ya descargada.
bool installPackage(const QString& path);

} // namespace finily::android
