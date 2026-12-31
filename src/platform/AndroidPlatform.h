#pragma once

#include <QString>

#include <functional>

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

struct Recovery {
    enum Phase { Started, WrongFolder, Done }; // los mismos valores que FinilyActivity
    Phase phase = Started;
    int notebooks = 0;
    int failed = 0;
};
// Pide la carpeta de la biblioteca y devuelve a la app los cuadernos de una instalación anterior.
// `progress` corre en el hilo de la interfaz; no se llama si se cierra sin elegir.
void recoverLibrary(const QString& library, std::function<void(const Recovery&)> progress);
// Abre la cámara del sistema; devuelve la ruta temporal del archivo o cadena vacía si no se pudo abrir.
void takePhoto(std::function<void(const QString& path)> onReady);
// Otra app pidió abrir un archivo con Finily. Poner antes de installPen.
void setFileArrivedCallback(std::function<void(const QString& uri)> onArrived);
// Alto actual del teclado virtual en píxeles físicos y aviso cuando cambia.
void setImeInsetCallback(std::function<void(int bottomPx)> onChanged);
int imeBottomInsetPx();

} // namespace finily::android
