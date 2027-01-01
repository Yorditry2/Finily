#pragma once

#include <QColor>
#include <QRectF>
#include <QString>

class QImage;
class QPainter;

namespace finily {

// La firma del profesor sobre lo que ven los alumnos y lo que se exporta. Es de la app, no de cada cuaderno.
struct Watermark {
    static constexpr int kMinSize = 30, kMaxSize = 2000, kMinOpacity = 5;
    static constexpr int kOpacity = 45, kRepeatedOpacity = 9, kRepeatedAngle = -28; // de entrada

    bool on = false;
    QString text = {};
    bool repeated = false;  // por toda la hoja; entonces el lugar no cuenta
    double x = 1.0, y = 1.0; // de 0 (pegada a un borde) a 1 (al otro); 0,5 es el centro
    int size = 100;         // %
    int angle = 0;          // grados, a la derecha
    int opacity = kOpacity; // %
    int font = 0;           // índice del catálogo de letras
    QColor color = {};      // sin color: negra, o blanca si la hoja es oscura
    bool useImage = false;
    qint64 image = 0;       // la imagen guardada; 0 si no hay
    bool dropWhite = true;  // el fondo blanco de la imagen se vuelve transparente

    bool operator==(const Watermark&) const = default;
    bool isVisible() const { return on && (useImage ? image != 0 : !text.trimmed().isEmpty()); }
};

Watermark watermark(); // la guardada; se puede pedir en cada cuadro y desde cualquier hilo
void setWatermark(const Watermark& mark, bool store = true); // sin guardar en disco mientras se arrastra
// Copia la imagen junto a los datos de la app y la deja puesta. Falso si no se puede leer o guardar.
bool setWatermarkImage(const QString& path);
void removeWatermarkImage();
QImage watermarkImage(const Watermark& mark);
bool watermarkImageHasWhite(const Watermark& mark); // tiene fondo blanco que quitar
void drawWatermark(QPainter& p, const QRectF& area, bool darkPaper, const Watermark& mark);

// Dónde cae en la hoja (la del medio, si se repite), para moverla con la mano.
struct WatermarkSpot {
    QPointF center;
    QSizeF box;   // sin girar
    int size = 0; // el que de verdad se ve: no crece más allá de la hoja
};
WatermarkSpot watermarkSpot(const QRectF& area, const Watermark& mark);
void moveWatermark(Watermark& mark, const QRectF& area, const QPointF& center);

} // namespace finily
