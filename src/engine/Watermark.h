#pragma once

#include <QColor>
#include <QRectF>
#include <QString>
#include <QVector>

class QImage;
class QPainter;

namespace finily {

// La firma del profesor sobre la hoja. Es de la app, no de cada cuaderno; puede tener varias y usa una.
struct Watermark {
    static constexpr int kMinSize = 30, kMaxSize = 2000, kMinOpacity = 5;
    static constexpr int kOpacity = 45, kRepeatedOpacity = 9, kRepeatedAngle = -28; // de entrada

    bool on = false; // vale para todas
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
    bool isEmpty() const { return useImage ? image == 0 : text.trimmed().isEmpty(); }
    bool isVisible() const { return on && !isEmpty(); }
};

enum class WatermarkPlace { Sheet, Audience, Export }; // la hoja del profesor, la ventana de alumnos y lo exportado

Watermark watermark(); // la puesta; se puede pedir en cada cuadro y desde cualquier hilo
Watermark watermark(WatermarkPlace place); // la misma, apagada si ahí no se ve
bool watermarkShown(WatermarkPlace place);
void setWatermarkShown(WatermarkPlace place, bool shown);

QVector<Watermark> savedWatermarks();
int currentWatermark(); // su lugar entre las guardadas; -1 si no hay
void chooseWatermark(int index);
void insertWatermark(int index, const Watermark& mark); // y queda puesta
void removeWatermark(int index);
void setWatermark(const Watermark& mark, bool store = true); // sin guardar en disco mientras se arrastra
// Copia la imagen junto a los datos de la app y da su número, para `image`. 0 si no se puede leer o guardar.
qint64 storeWatermarkImage(const QString& path);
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
