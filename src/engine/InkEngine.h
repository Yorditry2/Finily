#pragma once

#include "core/Types.h"

#include <QImage>
#include <QPainter>
#include <optional>

namespace finily {

class VelocityGaussianStabilizer {
public:
    static constexpr double kNoiseOnlyStrength = 0.08;
    void reset();
    void setStrength(double strength);
    StrokePoint filter(const StrokePoint& point);

private:
    double m_strength = 0.15;
    bool m_hasState = false;
    double m_lastX = 0.0;
    double m_lastY = 0.0;
    double m_dxFilt = 0.0;
    double m_dyFilt = 0.0;
    qint64 m_lastTs = 0;
};

// Tinta en vivo: la parte ya "congelada" del trazo se pinta una sola vez en una
// capa de píxeles; en cada cuadro solo se vuelve a dibujar la cola.
class LiveInkRenderer {
public:
    static bool eligible(const Stroke& stroke);
    void reset();
    void reset(QImage& layer);
    bool usable(const Viewport& vp, const QSize& pixels, double dpr = 1.0) const;
    qsizetype frozenPointIndex() const { return m_frozenPoint; }
    void advance(const Stroke& stroke, QImage& layer, const Viewport& vp,
                 const QSize& pixels, double dpr);
    // Cola sin congelar (+ puntos provisionales `extra` de la predicción, sin copiar el trazo).
    void drawTail(QPainter& painter, const Stroke& stroke,
                  const QVector<StrokePoint>& extra = {}) const;
    // Presenta capa congelada + cola en el área sucia `dirty` (píxeles lógicos). El lápiz
    // (textura translúcida) compone cobertura+cola, textura y opacidad en una sola pasada.
    void drawLive(QPainter& painter, const Stroke& stroke, const QVector<StrokePoint>& extra,
                  const QImage& layer, const QRect& dirty, bool lightBackground = false) const;

private:
    QPainterPath tailPath(const Stroke& stroke, const QVector<StrokePoint>& extra, double zoom,
                          QPainterPath* dustOut = nullptr) const;
    qsizetype m_frozenPoint = -1;
    QVector<double> m_pointDist;
    QVector<quint32> m_pressHist; // presión calibrada de los puntos congelados (lápiz)
    QVector<quint32> m_tiltHist;  // |tilt| (grados) de los puntos congelados (lápiz)
    qsizetype m_pressCount = 0;
    QRect m_dirtyRect;
    bool m_layerDirty = false;
    Viewport m_vp;
    QSize m_pixels;
    double m_dpr = 1.0;
    mutable QImage m_hlTmp;
};

QRectF computeBounds(const QVector<StrokePoint>& points, double padding = 0.0);
// Margen de bounds de un trazo: el lápiz inclinado puede ensancharse hasta ~1.5x size.
inline double strokeBoundsPadding(const Stroke& s) {
    return (s.tool != ToolType::Highlighter && s.tipStyle == int(PenTip::Pencil)) ? s.size * 1.6 : s.size * 0.7;
}
bool hitTestStroke(const Stroke& stroke, const QPointF& worldPos, double radius);
std::optional<QVector<Stroke>> eraseStrokePartially(const Stroke& stroke,
                                                    const QPointF& worldPos,
                                                    double radius);
// Resaltador continuo: quita solo lo que pisa el borrador al ir de `from` a `to`. Sin valor = no lo toca.
bool canTrimHighlight(const Stroke& stroke);
std::optional<QVector<Stroke>> trimHighlight(const Stroke& stroke, const QPointF& from, const QPointF& to,
                                             double radius);
void drawStroke(QPainter& painter, const Stroke& stroke, bool lightBackground = false);
// Nivel de detalle con que se calcula el contorno a ese zoom: mientras no cambie, sirve el guardado.
int strokeDetailBucket(double zoom);
// Calcula por adelantado, repartidos entre núcleos, los contornos que drawStroke va a necesitar a
// ese zoom. No cambia el dibujo: deja en cada trazo la misma caché que él dejaría de uno en uno.
void prepareStrokePaths(const QVector<const Stroke*>& strokes, double zoom);
// Olvida el contorno guardado del trazo; drawStroke lo rehace igual cuando haga falta.
void dropStrokePathCache(const Stroke& stroke);
// Grosor relativo (0..~1.25) que da cada perfil a una presión cruda [0,1].
double inkPressureFactor(double pressure, PressureProfile profile);
void drawBackgroundTemplate(QPainter& painter, BackgroundTemplate tpl, const ThemeConfig& theme,
                            const Viewport& vp, const QRectF& visibleWorldRect,
                            double templateScale = 1.0, const QRectF& sheetRect = QRectF());

} // namespace finily
