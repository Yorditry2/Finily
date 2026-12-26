#pragma once

// Tokens de diseño aprobados (DESIGN.md §4 y «Movimiento»).
// Fuente única de colores, radios y tiempos de la interfaz: no repetir
// valores sueltos en los widgets, leerlos de aquí.

#include "core/Utils.h"

#include <QEasingCurve>
#include <QPainter>
#include <QPointF>
#include <QColor>
#include <QVariantAnimation>

#include <algorithm>

namespace finily::tokens {

// Una sola familia de grises para toda la app: debajo la mesa (bg), encima todo lo que
// flota —barras, menús, paneles y ventanas— del mismo color (surface), y dentro de ello
// los grupos y campos un punto aparte (raised).
struct Palette {
    QColor bg;          // la mesa: biblioteca y lo que rodea la hoja
    QColor surface;     // todo lo que flota
    QColor raised;      // grupos, campos y botones dentro de lo que flota
    QColor hover;       // al pasar por encima
    QColor soft;        // lo elegido
    QColor knob;        // pastilla que se desliza
    QColor border;      // separadores
    QColor borderPop;   // borde de lo que flota
    QColor text;        // texto principal
    QColor muted;       // fechas, subtítulos
    QColor faint;       // marcadores de posición
    QColor icon;        // iconos de navegación
    QColor accent;      // CTA «+ Nuevo», «Crear…»
    QColor accentFg;    // texto/icono sobre accent
    QColor accentText;  // el acento como texto
    QColor danger;      // acciones irreversibles
    QColor dangerFg;
    QColor dangerSoft;
    QColor scrim;       // velo detrás de una ventana
};

inline Palette lightPalette() {
    return {
        QColor("#F2F2F6"), QColor("#FFFFFF"), QColor("#F2F2F6"),
        QColor(0, 0, 0, 14), QColor(0, 0, 0, 23), QColor("#FFFFFF"),
        QColor(0, 0, 0, 26), QColor(50, 45, 30, 41),
        QColor("#1D1D1F"), QColor("#6B6B70"), QColor(107, 107, 112, 150), QColor("#3A3A3F"),
        QColor("#3347D6"), QColor("#FFFFFF"), QColor("#3347D6"),
        QColor("#D70015"), QColor("#FFFFFF"), QColor(215, 0, 21, 36), QColor(0, 0, 0, 82),
    };
}

inline Palette darkPalette() {
    return {
        QColor("#0B0B0D"), QColor("#1C1C1E"), QColor("#2A2A2E"),
        QColor(255, 255, 255, 20), QColor(255, 255, 255, 41), QColor("#4A4A4F"),
        QColor(255, 255, 255, 33), QColor(255, 255, 255, 38),
        QColor("#F5F5F7"), QColor("#A1A1A6"), QColor(161, 161, 166, 150), QColor("#DCDCE2"),
        QColor("#5263EA"), QColor("#FFFFFF"), QColor("#8E9BFF"),
        QColor("#FF6961"), QColor("#2A0705"), QColor(255, 105, 97, 36), QColor(0, 0, 0, 115),
    };
}

inline Palette paletteFor(bool dark) { return dark ? darkPalette() : lightPalette(); }

// Carpetas de 2 tonos (paquete por defecto; el índice se guarda en la carpeta).
struct FolderColor {
    QColor body1;  // cuerpo, arriba
    QColor body2;  // cuerpo, abajo
    QColor flap;   // solapa trasera
    QColor ink;    // símbolo sobre la carpeta
};

inline const FolderColor& folderColor(int index) {
    static const FolderColor colors[] = {
        {QColor("#F2A4B9"), QColor("#E78FA8"), QColor("#D57892"), QColor("#8C3952")}, // rosa
        {QColor("#EDD1B8"), QColor("#E1C0A2"), QColor("#CCA887"), QColor("#7A5739")}, // arena
        {QColor("#A6CEBB"), QColor("#92BFA9"), QColor("#77A38E"), QColor("#315C48")}, // salvia
        {QColor("#A9C7E8"), QColor("#92B5DD"), QColor("#7499C6"), QColor("#2F5482")}, // cielo
        {QColor("#C5B7E6"), QColor("#B3A2DC"), QColor("#9682C6"), QColor("#4F3D85")}, // lavanda
        {QColor("#F5BFA0"), QColor("#EDA984"), QColor("#D98B64"), QColor("#8A4526")}, // durazno
        {QColor("#EDE09A"), QColor("#E3D27C"), QColor("#C9B65C"), QColor("#6B5B17")}, // limón
        {QColor("#B9BCC6"), QColor("#A3A7B3"), QColor("#868B99"), QColor("#363A45")}, // grafito
    };
    constexpr int count = int(sizeof(colors) / sizeof(colors[0]));
    return colors[((index % count) + count) % count];
}

namespace radius {
inline constexpr qreal Window = 28.0; // ventanas y confirmaciones
inline constexpr qreal Panel = 22.0;  // menús y paneles
inline constexpr qreal Row = 14.0;    // filas y botones dentro de un panel
} // namespace radius

// Alto de lo que flota: las barras y, un punto menos, cápsulas, avisos, campos y botones.
namespace size {
inline constexpr int Bar = 48;
inline constexpr int Capsule = 44;
inline constexpr int MenuRow = 38;
} // namespace size

namespace space {
inline constexpr int SidebarWidth = 248;
inline constexpr int HeaderHeight = 66;
inline constexpr int FloatCardWidth = 344;
} // namespace space

// Movimiento: todo lo que se abre entra igual, y lo que sale tarda menos.
namespace motion {
inline constexpr int Fade = 80;   // cambio de contenido en su sitio
inline constexpr int Open = 180;  // entrar
inline constexpr int Close = 120; // salir
inline constexpr int Slide = 200; // lo que se mueve o cambia de tamaño en su sitio
inline constexpr int Travel = 320; // recorridos largos: abrir la tapa, reordenar páginas, ir a la papelera

// Sale con impulso y frena suave.
inline QEasingCurve easeOut() {
    QEasingCurve c(QEasingCurve::BezierSpline);
    c.addCubicBezierSegment(QPointF(0.16, 1.0), QPointF(0.3, 1.0), QPointF(1.0, 1.0));
    return c;
}

// Para los recorridos largos: arranca y frena suave.
inline QEasingCurve glide() {
    QEasingCurve c(QEasingCurve::BezierSpline);
    c.addCubicBezierSegment(QPointF(0.32, 0.72), QPointF(0.0, 1.0), QPointF(1.0, 1.0));
    return c;
}

// Fundido con un pelo de tamaño, sin rebote. «origin» es el punto que no se mueve.
inline void applyEntry(QPainter& p, qreal progress, const QPointF& origin) {
    const qreal t = std::clamp(progress, 0.0, 1.0);
    p.setOpacity(p.opacity() * t);
    if (t >= 1.0)
        return;
    const qreal k = 0.96 + 0.04 * t;
    p.translate(origin);
    p.scale(k, k);
    p.translate(-origin);
}

inline void run(QVariantAnimation* anim, qreal from, bool open) {
    anim->stop();
    anim->setDuration(open ? Open : Close);
    anim->setEasingCurve(open ? easeOut() : QEasingCurve(QEasingCurve::Linear));
    anim->setStartValue(from);
    anim->setEndValue(open ? 1.0 : 0.0);
    anim->start();
}

} // namespace motion

} // namespace finily::tokens
