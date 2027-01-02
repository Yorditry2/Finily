#pragma once
#include "core/Types.h"
#include <QPainter>
#include <QSet>
#include <optional>

namespace finily {
// Academy shapes share the same path, bounds and hit-testing contract:
// RightAngle uses [arm end, corner, arm end], Brace uses directed endpoints,
// and Axes uses a rectangle with four independently draggable corner handles.
QRectF computeShapeBounds(const ShapeItem& shape);
QVector<QPointF> getShapeHandles(const ShapeItem& shape);
// Ángulo automático: distancia al arco o a su relleno (0 dentro); infinito si no es uno.
double autoAngleDistance(const ShapeItem& shape, const QPointF& point);
// Cambia el tamaño de un ángulo automático sin que se salga de sus dos lados.
bool setAutoAngleArm(ShapeItem& angle, const QVector<ShapeItem>& shapes, double arm);
void applyHandleDrag(ShapeItem& shape,int handleIndex,const QPointF& newWorldPos);
// Reglas de las figuras con nombre (FigureRules.cpp).
constexpr int kFreeQuad = 6, kFreePolygon = 0; // variantes que mueven cada vértice por su cuenta
bool dragNamedFigureVertex(ShapeItem& shape, int index, const QPointF& to); // false: no tiene regla
bool scalesOnlyEvenly(const ShapeItem& shape, bool horizontal); // estirarla por un lado la cambiaría
bool canTurnShape(const ShapeItem& shape);
// Giro (radianes) atraído a los múltiplos de «step», medidos por el lado más largo de la figura.
double steadyTurn(const ShapeItem& shape, double angle, double step, double pull);
void translateShape(ShapeItem& shape,const QPointF& delta);
// Apoya la figura en el lado más cercano de otra: qué girar (sobre su centro) y qué mover para que quede tocándolo.
struct ShapeRest { double angle = 0.0; QPointF delta; QPointF a, b; };
std::optional<ShapeRest> restOnShapes(const ShapeItem& shape,const QVector<ShapeItem>& shapes,double zoom,int strength);
void scaleShape(ShapeItem& shape, QPointF anchor, double scaleX, double scaleY);
QRectF shapeGeometryBounds(const ShapeItem& shape);
bool containsShapeInterior(const ShapeItem& shape, QPointF point);
bool canFillShape(const ShapeItem& shape);
bool supportsLineEnding(const ShapeItem& shape);
// La intensidad del relleno en su deslizador, de 0 a 1, y al revés: se nota parejo de punta a punta.
double shadeToSlider(double opacity, ShadePattern pattern);
double sliderToShade(double position, ShadePattern pattern);
// El punto de girar, sobre el marco; debajo si arriba se saldría de la hoja.
QPointF shapeTurnHandle(const ShapeItem& shape, double zoom, const QRectF& sheet = {});
int hitTestResizeHandle(const ShapeItem& shape, QPointF point, double zoom);
bool hitTestShape(const ShapeItem& shape,const QPointF& worldPos,double tolerance);
int hitTestHandle(const ShapeItem& shape,const QPointF& worldPos,double handleRadiusWorld);
void drawShape(QPainter& painter,const ShapeItem& shape);
// Una figura trazándose: cuánto recorre el lápiz (0 si no tiene contorno: solo asoma), y la figura con parte recorrida
// y con lo que no es contorno (relleno, flechas, medidas) a medio salir; la curva de unos ejes sale de izquierda a derecha.
double shapeInkLength(const ShapeItem& shape);
void drawShapeTraced(QPainter& painter, const ShapeItem& shape, double inkLength, double rest);
// Imagen suelta o sticker con su giro, volteo, opacidad y esquinas.
void drawImageItem(QPainter& painter, const ImageItem& image, const QImage& pixels);
void drawSelectionFrame(QPainter& painter, const QPolygonF& outline, double zoom);
// Tirador blanco con borde azul; el de girar va relleno.
enum class SelectionHandle { Resize, Vertex, Turn };
void drawSelectionHandle(QPainter& painter, const QPointF& center, double zoom, SelectionHandle kind = SelectionHandle::Resize);
void drawSelectionOverlay(QPainter& painter, const ShapeItem& shape, double zoom, bool showResizeHandles = false, const QRectF& sheet = {});
void drawSmartGuides(QPainter& painter,const QVector<SmartGuide>& guides,double zoom);
struct SnapResult { QPointF point; QVector<SmartGuide> guides; bool contact = false; };
SnapResult snapShapeVertex(const ShapeItem& shape, int index, const SnapResult& external,
                          QPointF raw, double zoom,
                          const SmartGuideOptions& guideOpts = {});
// Dónde queda un vértice al arrastrarlo: endereza los lados de su propia figura y mira también las demás.
// «anchor» es el punto de apoyo de las figuras que no van de vértice a vértice (rectángulo, círculo, línea).
SnapResult snapDraggedVertex(const ShapeItem& shape, int index, const QPointF& raw,
                             const std::optional<QPointF>& anchor, const QVector<ShapeItem>& shapes,
                             double zoom, const SmartGuideOptions& opts, bool fineAngle = false);
SnapResult snapPointWithGuides(const QPointF& rawWorld,const std::optional<QPointF>& anchorWorld,
                              const QVector<ShapeItem>& otherShapes,const QString& excludeShapeId,double zoom,
                              bool align = true,const SmartGuideOptions& guideOpts = {},
                              bool fineAngleStep = false);
inline SnapResult snapPointWithGuides(const QPointF& rawWorld,const std::optional<QPointF>& anchorWorld,
                                      const QVector<ShapeItem>& otherShapes,const QString& excludeShapeId,double zoom,
                                      const SmartGuideOptions& guideOpts, bool fineAngleStep = false) {
    return snapPointWithGuides(rawWorld, anchorWorld, otherShapes, excludeShapeId, zoom, true, guideOpts, fineAngleStep);
}
std::optional<ShapeItem> shadedRegionAt(const QPointF& point, const QVector<ShapeItem>& shapes,
                                      const QColor& color, ShadePattern pattern);
std::optional<ShapeItem> shadedRegionForShape(const ShapeItem& shape, const QColor& color, ShadePattern pattern);
void initializeShapeLinks(QVector<ShapeItem>& shapes);
void attachNewShape(QVector<ShapeItem>& shapes);
// Quita los ángulos que se quedaron sin uno de sus lados. Un relleno no es un lado.
void removeOrphanAngles(QVector<ShapeItem>& shapes, const QVector<ShapeItem>& removed, double zoom);
bool updateShapeLinks(QVector<ShapeItem>& shapes, const QVector<ShapeItem>& original,
                      const QSet<QString>& edited);
std::optional<ShapeItem> recognizeFreehandShape(const Stroke& stroke, const AutoShapeOptions& opts = {});
std::optional<ShapeItem> tryRecognizeFreehandArrow(const Stroke& stroke, double zoom);
bool tryAttachArrowheadToLine(const Stroke& stroke, QVector<ShapeItem>& shapes, double zoom,
                              QString* outUpdatedId = nullptr);
bool trySnapFreehandDividerOnEdge(const Stroke& stroke, QVector<ShapeItem>& shapes, double zoom,
                                  QString* outCreatedId = nullptr);
std::optional<ShapeItem> trySnapAngleArcAtVertex(const Stroke& stroke, const QVector<ShapeItem>& shapes, double zoom,
                                                 bool allowAngleArc = true, bool allowRightAngle = true);
ShapeFamily classifyShapeFamily(const ShapeItem& shape, int* outVariant = nullptr);
bool morphShapeToVariant(ShapeItem& shape, ShapeFamily family, int variant);
bool stampOrCycleCongruenceMark(QVector<ShapeItem>& shapes,
                                const QPointF& worldPos,
                                const QString& markSpec,
                                const QColor& color,
                                double strokeSize,
                                double zoom,
                                QString* outCreatedId = nullptr);
bool isCongruenceMarkShape(const ShapeItem& shape);
bool constrainCongruenceMarkToEdge(ShapeItem& mark,
                                   const QVector<ShapeItem>& shapes,
                                   int handleIndex,
                                   const QPointF& targetWorld,
                                   const QPointF& dragDelta);
bool isPointNearGeometryEdge(const QPointF& worldPos,
                             const QVector<ShapeItem>& shapes,
                             double zoom,
                             double maxDistPx = 20.0,
                             QPointF* outEdgePoint = nullptr);
// style: 0 = brillo/resaltado luminoso, 1 = color sólido limpio, 2 = guiones/punteado
std::optional<ShapeItem> createHighlightedSegment(const QVector<ShapeItem>& shapes,
                                                  const QPointF& worldPos,
                                                  const QColor& color,
                                                  double baseStrokeSize,
                                                  double zoom,
                                                  int style = 0);
bool isValidMathFunction(const QString& expr);
// Borrado parcial de figuras 2D (Line, Polyline, Triangle, Rectangle, Circle, Ellipse, Curve, Arc).
// Con trimToIntersections=true (Shift) recorta limpio el tramo entre intersecciones con otras figuras.
std::optional<QVector<ShapeItem>> eraseShapePartially(const ShapeItem& shape,
                                                      const QVector<ShapeItem>& allShapes,
                                                      const QPointF& center,
                                                      double radius,
                                                      bool trimToIntersections = false);
} // namespace finily
