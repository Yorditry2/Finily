#include "InkEngine.h"
#include "InkInternal.h"

#include <QPainter>
#include <QPainterPath>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace finily {
using namespace ink_detail;
namespace {

constexpr qsizetype kLiveInkContextPoints = 12;

// Índice en `shape.samples` que coincide exactamente con el punto fuente `ptIdx`.
qsizetype sampleIndexForSourcePoint(const LiquidShape& shape, qsizetype winStart, qsizetype ptIdx) {
    if (ptIdx <= winStart || shape.samples.isEmpty())
        return 0;
    const qsizetype targetSeg = ptIdx - 1;
    qsizetype found = -1;
    for (qsizetype i = 1; i < shape.samples.size(); ++i) {
        if (shape.samples[i].seg == targetSeg)
            found = i;
        else if (shape.samples[i].seg > targetSeg)
            break;
    }
    return found >= 0 ? found : (shape.samples.size() - 1);
}

} // namespace

namespace {

bool isCalligraphy(const Stroke& s) {
    return s.tool == ToolType::Pen && s.tipStyle == int(PenTip::Calligraphy);
}

constexpr int kPressBins = 2048;
int pressBin(double p) { return std::clamp(int(p * kPressBins), 0, kPressBins - 1); }

// Lápiz grafito: su textura (translúcida) se aplica al presentar, no al congelar.
bool isGrainyPencil(const Stroke& s) {
    return s.tool == ToolType::Pen && s.tipStyle == int(PenTip::Pencil);
}

// Puntas con textura de grano (lápiz y tiza): la capa congelada guarda solo cobertura.
bool isGrainy(const Stroke& s) {
    return s.tool == ToolType::Pen
        && (s.tipStyle == int(PenTip::Pencil) || s.tipStyle == int(PenTip::Chalk));
}

bool isChalkStroke(const Stroke& s) {
    return s.tool == ToolType::Pen && s.tipStyle == int(PenTip::Chalk);
}

bool isFreehandHighlighter(const Stroke& s) {
    return s.tool == ToolType::Highlighter
        && s.linePattern == LinePattern::Solid
        && s.tipStyle != 2
        && s.points.size() >= 2;
}

double highlighterLiveOpacity(const Stroke& stroke) {
    const double baseOp = (stroke.opacity >= 0.99 ? 0.24 : 1.0);
    return std::clamp(stroke.opacity, 0.0, 1.0) * baseOp;
}

QPen highlighterMaskPen(const Stroke& stroke) {
    const Qt::PenCapStyle cap = (stroke.tipStyle == 0) ? Qt::FlatCap : Qt::RoundCap;
    return QPen(QColor(stroke.color.red(), stroke.color.green(), stroke.color.blue()),
                std::max(0.01, stroke.size), Qt::SolidLine, cap, Qt::RoundJoin);
}

// Geometría de la ventana [startPoint, fin] (+ puntos provisionales) del trazo en vivo.
LiquidShape liveShape(const Stroke& stroke, qsizetype startPoint, double prefixDist, double zoom,
                      const QVector<StrokePoint>* extra) {
    if (isCalligraphy(stroke))
        return calligraphyShapeRange(stroke, zoom, startPoint, prefixDist, extra);
    return liquidShapeRange(stroke, startPoint, prefixDist, screenMinRadius(zoom), extra, zoom);
}

// Tinta líquida: se usa la MISMA cinta (liquidRibbon) que el trazo final. El envelope
// (disco + trapecio por muestra) acumula cobertura de antialiasing en el borde (~12% más
// de tinta), así que al soltar el trazo "adelgazaba": ahora en vivo y final coinciden.
QPainterPath liveSegmentPath(const Stroke& stroke, const LiquidShape& shape, qsizetype first,
                             qsizetype last, double zoom) {
    if (isCalligraphy(stroke))
        return calligraphyPath(shape, first, last);
    first = std::max<qsizetype>(0, first);
    last = std::min(last, shape.samples.size() - 1);
    LiquidShape sub;
    sub.samples = shape.samples.mid(first, last - first + 1);
    sub.radii = shape.radii.mid(first, last - first + 1);
    return liquidRibbon(sub, zoom);
}

} // namespace

bool LiveInkRenderer::eligible(const Stroke& s) {
    if (s.linePattern != LinePattern::Solid || s.points.size() < 2)
        return false;
    if (isFreehandHighlighter(s))
        return true;
    // Lápiz y tiza: congelables con cualquier opacidad (textura/opacidad se aplican al
    // presentar). El polvo de la tiza son motas ancladas a la distancia absoluta (chalkDustPath).
    if (isGrainy(s))
        return true;
    if ((s.tool != ToolType::Pen && s.tool != ToolType::Ballpoint)
        || s.tipStyle == int(PenTip::Pencil) || s.tipStyle == int(PenTip::Chalk)
        || (s.tipStyle == int(PenTip::Calligraphy) && s.tool != ToolType::Pen))
        return false;
    return s.opacity >= 0.999 && s.color.alpha() == 255;
}

void LiveInkRenderer::reset() {
    m_frozenPoint = -1;
    m_pointDist.clear();
    m_pressHist.clear();
    m_tiltHist.clear();
    m_pressCount = 0;
    m_layerDirty = !m_dirtyRect.isEmpty();
    m_vp = {};
    m_pixels = {};
    m_dpr = 1.0;
    m_hlTmp = QImage();
}

void LiveInkRenderer::reset(QImage& layer) {
    if (!layer.isNull() && !m_dirtyRect.isEmpty() && layer.size() == m_pixels
        && layer.devicePixelRatio() == m_dpr) {
        QPainter clr(&layer);
        clr.setCompositionMode(QPainter::CompositionMode_Clear);
        clr.fillRect(m_dirtyRect, Qt::transparent);
        m_dirtyRect = {};
        m_layerDirty = false;
    } else if (!layer.isNull() && (m_frozenPoint >= 0 || m_layerDirty)) {
        layer.fill(Qt::transparent);
        m_dirtyRect = {};
        m_layerDirty = false;
    }
    m_frozenPoint = -1;
    m_pointDist.clear();
    m_pressHist.clear();
    m_tiltHist.clear();
    m_pressCount = 0;
    m_vp = {};
    m_pixels = {};
    m_dpr = 1.0;
    m_hlTmp = QImage();
}

bool LiveInkRenderer::usable(const Viewport& vp, const QSize& pixels, double dpr) const {
    return m_frozenPoint >= 0
        && vp.x == m_vp.x
        && vp.y == m_vp.y
        && vp.zoom == m_vp.zoom
        && pixels == m_pixels
        && m_dpr == dpr;
}

void LiveInkRenderer::advance(const Stroke& stroke, QImage& layer, const Viewport& vp,
                              const QSize& pixels, double dpr) {
    // Con zoom alto (p. ej. 4x-8x), 70 u. mundo equivalen a 280-560 px de pantalla y un trazo
    // normal nunca llegaría a congelarse (cayendo al camino lento O(n) en cada cuadro).
    // Escalamos la cola y el bloque al zoom manteniendo el margen mínimo que puede cambiar
    // al final del trazo (taper <= 8 u. mundo; caligrafía <= 22 u. mundo).
    const double z = std::max(1.0, vp.zoom);
    const double minTailWorld = isCalligraphy(stroke)
        ? 24.0
        : (isFreehandHighlighter(stroke) ? std::max(12.0, stroke.size * 0.75)
                                         : std::max(10.0, stroke.size * 2.4));
    const double kTail = std::max(minTailWorld, 30.0 / z);
    const double kChunk = std::max(6.0, 40.0 / z);
    if (!eligible(stroke) || pixels.isEmpty())
        return;

    const bool stale = m_frozenPoint >= 0
        && (m_frozenPoint >= stroke.points.size() || layer.size() != pixels || vp.x != m_vp.x
            || vp.y != m_vp.y || vp.zoom != m_vp.zoom || layer.devicePixelRatio() != dpr);

    if (isFreehandHighlighter(stroke) || (isUniformMouseInk(stroke) && stroke.opacity >= 0.999 && stroke.color.alpha() == 255)) {
        const auto& pts = stroke.points;
        const qsizetype maxTargetPoint = pts.size() - 9;
        if (maxTargetPoint <= 0)
            return;
        const qsizetype fromPoint = (m_frozenPoint < 0 || stale) ? 0 : m_frozenPoint;
        if (maxTargetPoint <= fromPoint)
            return;

        QVector<double> dist(pts.size(), 0.0);
        const qsizetype distStart = std::max<qsizetype>(1, fromPoint + 1);
        if (!stale && m_frozenPoint >= 0 && fromPoint < m_pointDist.size()) {
            for (qsizetype p = 0; p <= fromPoint; ++p)
                dist[p] = m_pointDist[p];
        } else {
            for (qsizetype p = 1; p <= fromPoint; ++p)
                dist[p] = dist[p - 1] + length(pos(pts[p]) - pos(pts[p - 1]));
        }
        for (qsizetype p = distStart; p < pts.size(); ++p)
            dist[p] = dist[p - 1] + length(pos(pts[p]) - pos(pts[p - 1]));

        const double total = dist.back();
        if (total < kTail + kChunk)
            return;

        qsizetype targetPoint = -1;
        for (qsizetype p = maxTargetPoint; p > fromPoint; --p) {
            if (dist[p] <= total - kTail) {
                targetPoint = p;
                break;
            }
        }
        if (targetPoint <= fromPoint)
            return;
        if (m_frozenPoint >= 0 && !stale && dist[targetPoint] - dist[fromPoint] < kChunk)
            return;

        if (m_frozenPoint < 0 || stale) {
            if (layer.size() != pixels || layer.devicePixelRatio() != dpr) {
                layer = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
                layer.setDevicePixelRatio(dpr);
                layer.fill(Qt::transparent);
            } else if (stale || m_layerDirty) {
                if (!stale && !m_dirtyRect.isEmpty()) {
                    QPainter clr(&layer);
                    clr.setCompositionMode(QPainter::CompositionMode_Clear);
                    clr.fillRect(m_dirtyRect, Qt::transparent);
                } else {
                    layer.fill(Qt::transparent);
                }
            }
            m_dirtyRect = {};
            m_layerDirty = false;
            m_pointDist.clear();
            m_pressHist.clear();
            m_tiltHist.clear();
            m_pressCount = 0;
            m_vp = vp;
            m_pixels = pixels;
            m_dpr = dpr;
        }

        const qsizetype drawStart = (fromPoint > 0) ? (fromPoint - 1) : 0;
        const QPainterPath chunkPath = curveRange(pts, drawStart, targetPoint);
        QPainter lp(&layer);
        lp.setRenderHint(QPainter::Antialiasing, true);
        lp.translate(vp.x, vp.y);
        lp.scale(vp.zoom, vp.zoom);
        lp.setBrush(Qt::NoBrush);
        lp.setPen(isFreehandHighlighter(stroke) ? highlighterMaskPen(stroke)
                                                : uniformMousePen(stroke, vp.zoom));
        lp.drawPath(chunkPath);

        const QRectF chunkBounds = chunkPath.boundingRect();
        if (!chunkBounds.isEmpty()) {
            const double padWorld = stroke.size * 0.6 + 2.0 / z;
            const QRectF expanded = chunkBounds.adjusted(-padWorld, -padWorld, padWorld, padWorld);
            const QRect logicalBounds(0, 0, int(std::ceil(pixels.width() / dpr)) + 1,
                                      int(std::ceil(pixels.height() / dpr)) + 1);
            const QRect screenRect = QRectF(expanded.topLeft() * vp.zoom + QPointF(vp.x, vp.y),
                                            expanded.bottomRight() * vp.zoom + QPointF(vp.x, vp.y))
                                         .adjusted(-4.0, -4.0, 4.0, 4.0)
                                         .toAlignedRect()
                                         .intersected(logicalBounds);
            m_dirtyRect = m_dirtyRect.isEmpty() ? screenRect : m_dirtyRect.united(screenRect);
        }

        m_pointDist.resize(targetPoint + 1);
        for (qsizetype p = 0; p <= targetPoint; ++p)
            m_pointDist[p] = dist[p];
        m_frozenPoint = targetPoint;
        return;
    }

    // Conservar contexto previo a m_frozenPoint para mantener idénticas las tangentes
    // Catmull-Rom y las 3 pasadas [1 2 1]/4 sin recalcular desde el punto 0.
    const qsizetype winStart = (m_frozenPoint > kLiveInkContextPoints && !stale)
        ? (m_frozenPoint - kLiveInkContextPoints)
        : 0;
    const double prefixDist = (winStart > 0 && winStart < m_pointDist.size()) ? m_pointDist[winStart] : 0.0;
    const auto shape = liveShape(stroke, winStart, prefixDist, vp.zoom, nullptr);
    if (shape.samples.size() < 2)
        return;

    const double total = shape.distances.back();
    if (total < kTail + kChunk)
        return;

    const qsizetype maxTargetPoint = stroke.points.size() - 9;
    if (maxTargetPoint <= 0)
        return;

    qsizetype targetPoint = -1;
    for (qsizetype i = shape.samples.size() - 1; i >= 0; --i) {
        if (shape.distances[i] <= total - kTail && shape.samples[i].seg <= maxTargetPoint - 1) {
            targetPoint = shape.samples[i].seg + 1;
            break;
        }
    }
    if (targetPoint <= 0 || targetPoint < winStart)
        return;

    const qsizetype fromPoint = (m_frozenPoint < 0 || stale) ? 0 : m_frozenPoint;
    if (targetPoint <= fromPoint)
        return;

    const qsizetype targetSample = sampleIndexForSourcePoint(shape, winStart, targetPoint);
    const double frozenDistBefore = (fromPoint > 0 && fromPoint < m_pointDist.size())
        ? m_pointDist[fromPoint]
        : 0.0;
    if (m_frozenPoint >= 0 && !stale && shape.distances[targetSample] - frozenDistBefore < kChunk)
        return;

    if (m_frozenPoint < 0 || stale) {
        if (layer.size() != pixels || layer.devicePixelRatio() != dpr) {
            layer = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
            layer.setDevicePixelRatio(dpr);
            layer.fill(Qt::transparent);
        } else if (stale || m_layerDirty) {
            if (!stale && !m_dirtyRect.isEmpty()) {
                QPainter clr(&layer);
                clr.setCompositionMode(QPainter::CompositionMode_Clear);
                clr.fillRect(m_dirtyRect, Qt::transparent);
            } else {
                layer.fill(Qt::transparent);
            }
        }
        m_dirtyRect = {};
        m_layerDirty = false;
        m_pointDist.clear();
        m_pressHist.clear();
        m_tiltHist.clear();
        m_pressCount = 0;
        m_vp = vp;
        m_pixels = pixels;
        m_dpr = dpr;
    }

    const qsizetype fromSample = sampleIndexForSourcePoint(shape, winStart, fromPoint);
    const QPainterPath chunkPath = liveSegmentPath(stroke, shape, fromSample, targetSample, vp.zoom);
    QPainter lp(&layer);
    lp.setRenderHint(QPainter::Antialiasing, true);
    lp.translate(vp.x, vp.y);
    lp.scale(vp.zoom, vp.zoom);
    lp.setPen(Qt::NoPen);
    // Lápiz: la capa guarda solo cobertura (color opaco); la textura se aplica al presentar.
    lp.setBrush(isGrainy(stroke) ? QColor(stroke.color.red(), stroke.color.green(), stroke.color.blue())
                                 : stroke.color);
    lp.drawPath(chunkPath);
    QRectF chunkBounds = chunkPath.boundingRect();
    if (isChalkStroke(stroke)) {
        // Polvo de tiza: motas translúcidas (alfa = fracción de cobertura) sobre la misma capa.
        const QPainterPath dust = chalkDustPath(stroke, shape, fromSample, targetSample);
        QColor dc(stroke.color.red(), stroke.color.green(), stroke.color.blue());
        dc.setAlphaF(kChalkDustAlpha);
        lp.setBrush(dc);
        lp.drawPath(dust);
        chunkBounds = chunkBounds.united(dust.boundingRect());
    }

    if (!chunkBounds.isEmpty()) {
        const QRect logicalBounds(0, 0, int(std::ceil(pixels.width() / dpr)) + 1,
                                  int(std::ceil(pixels.height() / dpr)) + 1);
        const QRect screenRect = QRectF(chunkBounds.topLeft() * vp.zoom + QPointF(vp.x, vp.y),
                                        chunkBounds.bottomRight() * vp.zoom + QPointF(vp.x, vp.y))
                                     .adjusted(-4.0, -4.0, 4.0, 4.0)
                                     .toAlignedRect()
                                     .intersected(logicalBounds);
        m_dirtyRect = m_dirtyRect.isEmpty() ? screenRect : m_dirtyRect.united(screenRect);
    }

    m_pointDist.resize(targetPoint + 1);
    for (qsizetype p = fromPoint; p <= targetPoint; ++p)
        m_pointDist[p] = shape.distances[sampleIndexForSourcePoint(shape, winStart, p)];
    m_frozenPoint = targetPoint;
    // Histograma incremental de la presión calibrada de los puntos ya congelados (asentados:
    // el suavizado solo toca los últimos 8): la mediana del lápiz en vivo pasa a ser O(cola).
    if (isGrainyPencil(stroke)) {
        if (m_pressHist.isEmpty())
            m_pressHist.fill(0, kPressBins);
        if (m_tiltHist.isEmpty())
            m_tiltHist.fill(0, kTiltBins);
        for (; m_pressCount < targetPoint && m_pressCount < stroke.points.size(); ++m_pressCount) {
            const auto& pt = stroke.points[m_pressCount];
            if (stroke.hasHardwarePressure)
                ++m_pressHist[pressBin(calibratedPressure(pt.pressure))];
            ++m_tiltHist[tiltBin(std::hypot(pt.tiltX, pt.tiltY))];
        }
    }
}

QPainterPath LiveInkRenderer::tailPath(const Stroke& stroke, const QVector<StrokePoint>& extra,
                                       double zoom, QPainterPath* dustOut) const {
    if (stroke.points.isEmpty())
        return {};
    const qsizetype fromPoint = std::max<qsizetype>(0, m_frozenPoint);
    const qsizetype winStart = (fromPoint > kLiveInkContextPoints && fromPoint < m_pointDist.size())
        ? (fromPoint - kLiveInkContextPoints)
        : 0;
    const double prefixDist = (winStart > 0 && winStart < m_pointDist.size()) ? m_pointDist[winStart] : 0.0;
    const auto shape = liveShape(stroke, winStart, prefixDist, zoom, extra.isEmpty() ? nullptr : &extra);
    if (shape.samples.isEmpty())
        return {};
    const qsizetype first = sampleIndexForSourcePoint(shape, winStart, fromPoint);
    if (dustOut && isChalkStroke(stroke))
        *dustOut = chalkDustPath(stroke, shape, first, shape.samples.size() - 1);
    return liveSegmentPath(stroke, shape, first, shape.samples.size() - 1, zoom);
}

void LiveInkRenderer::drawTail(QPainter& painter, const Stroke& stroke,
                               const QVector<StrokePoint>& extra) const {
    if (isUniformMouseInk(stroke)) {
        if (stroke.points.isEmpty())
            return;
        const double zoom = painterScale(painter);
        const qsizetype tailStart = (m_frozenPoint > 0) ? (m_frozenPoint - 1) : 0;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(uniformMousePen(stroke, zoom));
        if (extra.isEmpty()) {
            if (stroke.points.size() == 1)
                painter.drawPoint(pos(stroke.points.front()));
            else
                painter.drawPath(curveRange(stroke.points, tailStart, stroke.points.size() - 1));
        } else {
            QVector<StrokePoint> tailPts = stroke.points.mid(std::max<qsizetype>(0, tailStart - 1));
            tailPts += extra;
            const qsizetype relStart = (tailStart > 0) ? 1 : 0;
            painter.drawPath(curveRange(tailPts, relStart, tailPts.size() - 1));
        }
        painter.restore();
        return;
    }
    QPainterPath dust;
    const QPainterPath path = tailPath(stroke, extra, painterScale(painter), &dust);
    if (path.isEmpty())
        return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(stroke.color);
    painter.drawPath(path);
    painter.restore();
}

void LiveInkRenderer::drawLive(QPainter& painter, const Stroke& stroke,
                               const QVector<StrokePoint>& extra, const QImage& layer,
                               const QRect& dirty, bool lightBackground) const {
    if (layer.isNull() || dirty.isEmpty())
        return;
    const double dpr = m_dpr;
    if (isFreehandHighlighter(stroke)) {
        const QRect logical(0, 0, int(std::ceil(m_pixels.width() / dpr)) + 1,
                            int(std::ceil(m_pixels.height() / dpr)) + 1);
        const QRect r = dirty.intersected(logical);
        if (r.isEmpty())
            return;
        const int needW = int(std::ceil(r.width() * dpr));
        const int needH = int(std::ceil(r.height() * dpr));
        if (m_hlTmp.width() < needW || m_hlTmp.height() < needH
            || m_hlTmp.devicePixelRatio() != dpr
            || m_hlTmp.format() != QImage::Format_ARGB32_Premultiplied) {
            m_hlTmp = QImage(std::max(needW, m_hlTmp.width()),
                             std::max(needH, m_hlTmp.height()),
                             QImage::Format_ARGB32_Premultiplied);
            m_hlTmp.setDevicePixelRatio(dpr);
        }
        {
            QPainter tp(&m_hlTmp);
            tp.setRenderHint(QPainter::Antialiasing, true);
            tp.setCompositionMode(QPainter::CompositionMode_Source);
            tp.drawImage(QRectF(0, 0, r.width(), r.height()), layer,
                         QRectF(r.left() * dpr, r.top() * dpr, r.width() * dpr, r.height() * dpr));
            tp.setCompositionMode(QPainter::CompositionMode_SourceOver);
            tp.setClipRect(QRectF(0, 0, r.width(), r.height()));
            tp.translate(-r.topLeft());
            tp.translate(m_vp.x, m_vp.y);
            tp.scale(m_vp.zoom, m_vp.zoom);
            tp.setBrush(Qt::NoBrush);
            tp.setPen(highlighterMaskPen(stroke));
            const qsizetype tailStart = (m_frozenPoint > 0) ? (m_frozenPoint - 1) : 0;
            if (extra.isEmpty()) {
                tp.drawPath(curveRange(stroke.points, tailStart, stroke.points.size() - 1));
            } else {
                QVector<StrokePoint> tailPts = stroke.points.mid(std::max<qsizetype>(0, tailStart - 1));
                tailPts += extra;
                const qsizetype relStart = (tailStart > 0) ? 1 : 0;
                tp.drawPath(curveRange(tailPts, relStart, tailPts.size() - 1));
            }
        }
        painter.save();
        painter.resetTransform();
        painter.setCompositionMode(lightBackground ? QPainter::CompositionMode_Multiply
                                                   : QPainter::CompositionMode_SourceOver);
        painter.setOpacity(highlighterLiveOpacity(stroke));
        painter.drawImage(QPointF(r.topLeft()), m_hlTmp,
                          QRectF(0, 0, r.width() * dpr, r.height() * dpr));
        painter.restore();
        return;
    }
    if (!isGrainy(stroke)) {
        painter.save();
        painter.resetTransform();
        painter.drawImage(QRectF(dirty), layer,
                          QRectF(dirty.left() * dpr, dirty.top() * dpr, dirty.width() * dpr,
                                 dirty.height() * dpr));
        painter.restore();
        drawTail(painter, stroke, extra);
        return;
    }
    // Lápiz: cobertura congelada + cola en una imagen temporal del área sucia, textura
    // (anclada al mundo, igual que drawStroke) y una sola composición con la opacidad final.
    double medianP = 0.72;
    const double* medPtr = nullptr;
    double medianT = 0.0;
    const double* tiltPtr = nullptr;
    if (!m_tiltHist.isEmpty() && m_pressCount > 0) {
        // Mediana de |tilt|: histograma de lo congelado + cola exacta (error < 0.18 grados).
        // Solo importa si algún punto pasa de 35 grados; si no, es 0 como en el trazo final.
        QVector<quint32> h = m_tiltHist;
        qsizetype total = m_pressCount;
        double maxT = 0.0;
        for (int b = kTiltBins - 1; b >= 0 && maxT <= 0.0; --b)
            if (h[b])
                maxT = (b + 1) * 90.0 / kTiltBins;
        for (qsizetype i = m_pressCount; i < stroke.points.size(); ++i, ++total) {
            const double t = std::hypot(stroke.points[i].tiltX, stroke.points[i].tiltY);
            ++h[tiltBin(t)];
            maxT = std::max(maxT, t);
        }
        if (maxT >= 35.0) {
            qsizetype acc = 0;
            const qsizetype target = total / 2;
            int b = 0;
            for (; b < kTiltBins - 1; ++b) {
                acc += h[b];
                if (acc > target)
                    break;
            }
            medianT = (b + 0.5) * 90.0 / kTiltBins;
        }
        tiltPtr = &medianT;
    }
    if (stroke.hasHardwarePressure && !m_pressHist.isEmpty() && m_pressCount > 0) {
        // Mediana = histograma de lo congelado + cola exacta (misma definición que
        // pencilMedianPressure; error < 1/2 bin = 0.0002).
        QVector<quint32> h = m_pressHist;
        qsizetype total = m_pressCount;
        for (qsizetype i = m_pressCount; i < stroke.points.size(); ++i, ++total)
            ++h[pressBin(calibratedPressure(stroke.points[i].pressure))];
        qsizetype acc = 0;
        const qsizetype target = total / 2;
        int b = 0;
        for (; b < kPressBins - 1; ++b) {
            acc += h[b];
            if (acc > target)
                break;
        }
        medianP = (b + 0.5) / kPressBins;
        medPtr = &medianP;
    }
    const QRect logical(0, 0, int(std::ceil(m_pixels.width() / dpr)) + 1,
                        int(std::ceil(m_pixels.height() / dpr)) + 1);
    const QRect r = dirty.intersected(logical);
    if (r.isEmpty())
        return;
    QImage tmp(QSize(int(std::ceil(r.width() * dpr)), int(std::ceil(r.height() * dpr))),
               QImage::Format_ARGB32_Premultiplied);
    tmp.setDevicePixelRatio(dpr);
    tmp.fill(Qt::transparent);
    {
        QPainter tp(&tmp);
        tp.setRenderHint(QPainter::Antialiasing, true);
        tp.setCompositionMode(QPainter::CompositionMode_Source);
        tp.drawImage(QRectF(0, 0, r.width(), r.height()), layer,
                     QRectF(r.left() * dpr, r.top() * dpr, r.width() * dpr, r.height() * dpr));
        tp.setCompositionMode(QPainter::CompositionMode_SourceOver);
        tp.translate(-r.topLeft());
        tp.translate(m_vp.x, m_vp.y);
        tp.scale(m_vp.zoom, m_vp.zoom);
        tp.setPen(Qt::NoPen);
        tp.setBrush(QColor(stroke.color.red(), stroke.color.green(), stroke.color.blue()));
        QPainterPath dust;
        tp.drawPath(tailPath(stroke, extra, m_vp.zoom, &dust));
        if (!dust.isEmpty()) {
            QColor dc(stroke.color.red(), stroke.color.green(), stroke.color.blue());
            dc.setAlphaF(kChalkDustAlpha);
            tp.setBrush(dc);
            tp.drawPath(dust);
        }
        tp.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        tp.fillRect(tp.transform().inverted().mapRect(QRectF(0, 0, r.width(), r.height())),
                    texturedStrokeBrush(stroke, medPtr, tiltPtr));
    }
    painter.save();
    painter.resetTransform();
    painter.setOpacity(std::clamp(stroke.opacity, 0.0, 1.0) * strokeBaseOpacity(stroke, medPtr, tiltPtr));
    painter.drawImage(r.topLeft(), tmp);
    painter.restore();
}

} // namespace finily
