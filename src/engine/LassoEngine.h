#pragma once
#include "core/Types.h"
#include <QPainter>
#include <QPolygonF>
#include <QSet>

namespace finily {
void selectByLasso(const QPolygonF& lassoPoly,const QVector<Stroke>& strokes,const QVector<ShapeItem>& shapes,QSet<QString>& outStrokeIds,QSet<QString>& outShapeIds,const LassoTargetFilter& filter = {});
QRectF computeSelectionBounds(const QVector<Stroke>& strokes,const QVector<ShapeItem>& shapes,const QSet<QString>& strokeIds,const QSet<QString>& shapeIds);
void translateSelection(QVector<Stroke>& strokes,QVector<ShapeItem>& shapes,const QSet<QString>& strokeIds,const QSet<QString>& shapeIds,const QPointF& delta);
void scaleSelection(QVector<Stroke>& strokes,QVector<ShapeItem>& shapes,const QSet<QString>& strokeIds,const QSet<QString>& shapeIds,const QPointF& anchor,double scaleX,double scaleY,
                    QVector<TextItem>* texts = nullptr,const QSet<QString>* textIds = nullptr);
void rotateSelection(QVector<Stroke>& strokes,QVector<ShapeItem>& shapes,const QSet<QString>& strokeIds,const QSet<QString>& shapeIds,const QPointF& center,double angleRad,
                     QVector<TextItem>* texts = nullptr,const QSet<QString>* textIds = nullptr);
// Comfort overloads for callers holding live text vectors.
inline void scaleSelection(QVector<Stroke>& strokes,QVector<ShapeItem>& shapes,const QSet<QString>& strokeIds,const QSet<QString>& shapeIds,const QPointF& anchor,double scaleX,double scaleY,
                           QVector<TextItem>& texts,const QSet<QString>& textIds) {
    scaleSelection(strokes,shapes,strokeIds,shapeIds,anchor,scaleX,scaleY,&texts,&textIds);
}
inline void rotateSelection(QVector<Stroke>& strokes,QVector<ShapeItem>& shapes,const QSet<QString>& strokeIds,const QSet<QString>& shapeIds,const QPointF& center,double angleRad,
                            QVector<TextItem>& texts,const QSet<QString>& textIds) {
    rotateSelection(strokes,shapes,strokeIds,shapeIds,center,angleRad,&texts,&textIds);
}
void flipSelection(QVector<Stroke>& strokes, QVector<ShapeItem>& shapes,
                   const QSet<QString>& strokeIds, const QSet<QString>& shapeIds,
                   const QRectF& bounds, bool horizontal);
bool shiftContentVertically(QVector<Stroke>& strokes, QVector<ShapeItem>& shapes,
                            QVector<ImageItem>& images, QVector<TextItem>& texts,
                            double yThreshold, double deltaY);
bool straightenSelectedStrokes(QVector<Stroke>& strokes,const QSet<QString>& strokeIds);
void drawLassoPath(QPainter& painter,const QPolygonF& poly,const ThemeConfig& theme,double zoom);
void drawLassoSelectionBox(QPainter& painter,const QRectF& bounds,const ThemeConfig& theme,double zoom,bool showHandles = true);
int hitTestLassoHandle(const QRectF& bounds,const QPointF& worldPos,double zoom);
} // namespace finily
