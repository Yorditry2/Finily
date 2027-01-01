#pragma once
#include "core/Types.h"
#include <optional>

namespace finily {
// Puntos provisionales por delante del último punto (0..2) para que la tinta no quede
// "detrás" del lápiz. Ajuste cuadrático por mínimos cuadrados sobre ~40 ms de timestamps,
// horizonte ~1 cuadro (16 ms) con ventana de ajuste ~10 px de recorrido (16..40 ms),
// amortiguado con poca velocidad o curva cerrada, sin predecir si el lápiz frena fuerte,
// acotado por la velocidad reciente medida (últimos 8 ms / último intervalo: detecta
// paradas en seco con 1-2 muestras), reducido al 70% a velocidad alta y limitado a
// clamp(velocidad*horizonte*1.25, 6, 24) px de pantalla. Solo se usa al
// dibujar en pantalla; nunca se guarda en el trazo ni requiere copiarlo.
QVector<StrokePoint> predictedTipPoints(const Stroke& stroke, double zoom, double horizonMs = 16.0);
// Último de los puntos anteriores (o nullopt si no se predice).
std::optional<StrokePoint> predictTip(const Stroke& stroke, double zoom);
// Región (en coordenadas del mundo) que cambia al llegar un punto nuevo:
// la cola del trazo, porque el afinado del final depende de la longitud.
QRectF liveDirtyRect(const Stroke& stroke, double zoom);
// Copia del trazo con la punta predicha añadida (O(n); preferir predictedTipPoints).
Stroke withPredictedTip(const Stroke& stroke, double zoom);
// Quita los "ganchitos" que deja el sensor al apoyar o levantar el lápiz rápido:
// un tramo muy corto (en píxeles de pantalla) que dobla bruscamente justo donde la
// presión cae. Solo actúa con presión de hardware; devuelve true si recortó algo.
bool trimPenHooks(Stroke& stroke, double zoom);
// Remate al soltar: si el lápiz se levantó en movimiento (un "latigazo"), la presión
// del último tramo se limita con una rampa para que la punta salga afilada, como con
// tinta real, sin alargar ni acortar el trazo. Si se levantó despacio, no cambia nada (punta redonda). Solo pluma con
// presión de hardware; devuelve true si cambió algo.
bool taperPenFlick(Stroke& stroke, double zoom);
// Pulido opcional al soltar el lápiz: suaviza micro-ondulaciones en curvas preservando
// las esquinas agudas (donde el ángulo de giro supera el umbral) y los extremos.
bool refineStrokePreservingCorners(Stroke& stroke, double zoom = 1.0);
// Suavizado centrado (sin retraso) del temblor del lápiz: cada punto se promedia con
// sus vecinos de antes y de después, pesados por distancia a lo largo del trazo. Como
// necesita "el futuro", los últimos puntos se ajustan cuando llegan los siguientes; la
// punta queda siempre exactamente bajo el lápiz. Los extremos no se mueven.
class InkSmoother {
public:
    static constexpr int kMaxRadius = 8;         // máximo de vecinos a cada lado (<= 8 para respetar LiveInkRenderer)
    static constexpr double kStartPressureMin = 0.06; // presión por debajo = "sin contacto real" al inicio
    static constexpr qint64 kStartWindowMs = 40;      // ventana para encontrar la primera presión válida
    static constexpr double kMinStepPx = 0.7;   // paso mínimo (px de pantalla) entre puntos
    // sigma <= 0: desactivado. minStepWorld > 0 activa la fusión de `add` (usar kMinStepPx / zoom).
    void reset(double sigmaWorld, int radius = kMaxRadius, double minStepWorld = 0.0);
    void push(Stroke& stroke);                  // llamar tras añadir un punto
    // Añade `pt` al trazo y suaviza. Si cae a menos de minStepWorld del penúltimo punto (ruido
    // subpíxel que dibuja zigzags en letras pequeñas y lentas) NO añade un punto: reemplaza el
    // último, de modo que la punta sigue exactamente al lápiz sin retraso y la geometría solo
    // gana puntos separados >= minStepWorld. Igual en vivo y al soltar (se aplica al construir).
    // Devuelve true si añadió un punto, false si reemplazó el último.
    bool add(Stroke& stroke, const StrokePoint& pt);
private:
    void smoothPressure(QVector<StrokePoint>& pts);
    void repairStartPressure(Stroke& stroke);
    QVector<QPointF> m_raw;
    QVector<double> m_rawPressure;
    QVector<QPointF> m_rawTilt; // (tiltX, tiltY) crudos, suavizados igual que la presion
    double m_sigma = 0;
    double m_minStep = 0;
    int m_radius = kMaxRadius;
};

// Curva de la Pluma, como el lápiz de OpenBoard (UBGraphicsStroke::addPoint, GPL v3): toma un punto
// cada ~10 px de pantalla y une los puntos medios con curvas cuadráticas, así el pulso no se marca.
// Lo ya trazado no cambia nunca: solo el último punto, que va siempre bajo el lápiz.
class FluidPen {
public:
    static constexpr double kSpacingPx = 10.0;
    void reset(double spacingWorld);
    void add(Stroke& stroke, const StrokePoint& pt);
private:
    StrokePoint m_before;   // penúltimo punto recibido
    StrokePoint m_control;  // último punto recibido
    double m_spacing = 0.0;
    double m_travel = 0.0;
    int m_received = 0;
    bool m_hasTip = false;
};
} // namespace finily
