#pragma once

#include <QColor>
#include <QIcon>
#include <QRectF>
#include <QString>

class QPainter;

namespace finily {

// Íconos de interfaz como datos (DESIGN.md principio 6): cada ícono es un SVG
// de trazo en resources/icons/<pack>/<nombre>.svg con stroke="currentColor". Todos son una sola línea de 1.6
// en una rejilla de 24, sin rellenos ni sombras.
// Un archivo con el mismo nombre en <datos de la app>/icons/<pack>/ lo reemplaza,
// así un paquete de íconos del usuario no requiere recompilar.
//   pack "ui"     -> herramientas, navegación y acciones
//   pack "editor" -> figuras y acciones sobre lo elegido
//   pack "folder" -> símbolos sobre las carpetas
void paintUiIcon(QPainter* painter, const QRectF& rect, const QString& name,
                 const QColor& color, const QString& pack = QStringLiteral("ui"));
QIcon uiIcon(const QString& name, const QColor& color, int logicalSize = 16,
             const QString& pack = QStringLiteral("ui"));

// Minimizar, ampliar y cerrar: los mismos en Inicio y en el editor. `ink`, el dibujo; `hover`, el resaltado.
enum class WindowControl { Minimize, Maximize, Close };
void paintWindowControl(QPainter& p, const QRectF& rect, WindowControl control, bool hovered, bool maximized,
                        const QColor& ink, const QColor& hover);
void runWindowControl(QWidget* window, WindowControl control);

} // namespace finily
