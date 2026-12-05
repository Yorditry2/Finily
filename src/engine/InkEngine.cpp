#include "InkEngine.h"

#include "core/Utils.h"

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {
namespace {

QPointF pos(const StrokePoint& p) {
    return {p.x, p.y};
}

double dot(QPointF a, QPointF b) {
    return a.x() * b.x() + a.y() * b.y();
}

double length(QPointF p) {
    return std::hypot(p.x(), p.y());
}

double painterScale(const QPainter& painter) {
    const QTransform& t = painter.worldTransform();
    return std::hypot(t.m11(), t.m21());
}

bool isStraightHighlighter(const Stroke& stroke) {
    return stroke.tool == ToolType::Highlighter
        && stroke.tipStyle == 2
        && stroke.points.size() >= 2;
}

double distanceSquared(QPointF p, QPointF a, QPointF b) {
    const QPointF d = b - a;
    const double lenSq = dot(d, d);
    const double t = lenSq > 1e-16 ? std::clamp(dot(p - a, d) / lenSq, 0.0, 1.0) : 0.0;
    return dot(p - a - t * d, p - a - t * d);
}

StrokePoint mix(const StrokePoint& a, const StrokePoint& b, double t) {
    return {
        a.x + (b.x - a.x) * t,
        a.y + (b.y - a.y) * t,
        a.pressure + (b.pressure - a.pressure) * t,
        a.timestampMs + qint64(double(b.timestampMs - a.timestampMs) * t),
        a.tiltX + (b.tiltX - a.tiltX) * t,
        a.tiltY + (b.tiltY - a.tiltY) * t,
    };
}

// Catmull-Rom centripetal (alpha = 0.5) convertido a Bezier. Evita rizos y sobrepasos cuando
// los puntos estan muy desigualmente espaciados. Distancias ~0 o extremos duplicados caen a la
// forma uniforme (b + (c-a)/6, c - (d-b)/6). Compartido por curve() y sampledCurveRange().
void centripetalControls(const QPointF& a, const QPointF& b, const QPointF& c, const QPointF& d,
                         QPointF& c1, QPointF& c2) {
    constexpr double kEps = 1e-9;
    const double l1 = length(b - a);
    const double l2 = length(c - b);
    const double l3 = length(d - c);
    c1 = b + (c - a) / 6.0;
    c2 = c - (d - b) / 6.0;
    if (!isFinite(l1) || !isFinite(l2) || !isFinite(l3) || l2 < kEps)
        return;
    const double d1 = std::sqrt(l1);
    const double d2 = std::sqrt(l2);
    const double d3 = std::sqrt(l3);
    if (d1 > kEps) {
        const double d1s = d1 * d1;
        const double d2s = d2 * d2;
        c1 = (d1s * c - d2s * a + (2.0 * d1s + 3.0 * d1 * d2 + d2s) * b) / (3.0 * d1 * (d1 + d2));
    }
    if (d3 > kEps) {
        const double d3s = d3 * d3;
        const double d2s = d2 * d2;
        c2 = (d3s * b - d2s * d + (2.0 * d3s + 3.0 * d3 * d2 + d2s) * c) / (3.0 * d3 * (d3 + d2));
    }
}

QPainterPath curve(const QVector<StrokePoint>& points) {
    QPainterPath path;
    if (points.isEmpty())
        return path;
    path.moveTo(pos(points.front()));
    for (qsizetype i = 0; i + 1 < points.size(); ++i) {
        const QPointF a = pos(points[std::max<qsizetype>(0, i - 1)]);
        const QPointF b = pos(points[i]);
        const QPointF c = pos(points[i + 1]);
        const QPointF d = pos(points[std::min(i + 2, points.size() - 1)]);
        QPointF c1, c2;
        centripetalControls(a, b, c, d, c1, c2);
        path.cubicTo(c1, c2, c);
    }
    return path;
}

struct InkSample {
    StrokePoint point;
    double speed = 0.0; // World pixels per millisecond, independent of subdivision.
    qsizetype seg = 0;  // Index of the source point this sample starts from.
};

double pointSpeedAt(const QVector<StrokePoint>& points, qsizetype i) {
    // Ventana centrada de +-2 puntos: velocidad estable (sin parpadeo del ancho) y sin retraso.
    const qsizetype before = std::max<qsizetype>(0, i - 2);
    const qsizetype after = std::min(i + 2, points.size() - 1);
    const double elapsed = double(points[after].timestampMs - points[before].timestampMs);
    // Old documents may lack usable timing. Do not invent extreme flicks.
    if (elapsed <= 0.0)
        return 0.0;
    double distance = 0.0;
    for (qsizetype j = before + 1; j <= after; ++j)
        distance += length(pos(points[j]) - pos(points[j - 1]));
    return distance / elapsed;
}

QVector<InkSample> sampledCurveRange(const QVector<StrokePoint>& points, qsizetype startPoint,
                                     double pixelScale = 1.0) {
    QVector<InkSample> samples;
    if (points.isEmpty())
        return samples;
    const qsizetype start = std::clamp<qsizetype>(startPoint, 0, points.size() - 1);
    // ~1.1 px de pantalla por cuerda: sagita < 0.01 px en curvas normales y ~36% menos
    // muestras/vértices cuando el usuario hace zoom alto (3x..8x).
    const double maxChordWorld = std::min(1.5, 1.10 / std::max(pixelScale, 0.5));
    double prevSpeed = pointSpeedAt(points, start);
    samples.append({points[start], prevSpeed, start});
    for (qsizetype i = start; i + 1 < points.size(); ++i) {
        const double nextSpeed = pointSpeedAt(points, i + 1);
        const QPointF a = pos(points[std::max<qsizetype>(0, i - 1)]);
        const QPointF b = pos(points[i]);
        const QPointF c = pos(points[i + 1]);
        const QPointF d = pos(points[std::min(i + 2, points.size() - 1)]);
        QPointF c1, c2;
        centripetalControls(a, b, c, d, c1, c2);
        const double segLen = length(c1 - b) + length(c2 - c1) + length(c - c2);
        const int count = isFinite(segLen) ? std::clamp(int(std::ceil(segLen / maxChordWorld)), 1, 512) : 1;
        for (int j = 1; j <= count; ++j) {
            const double t = double(j) / count;
            const double u = 1.0 - t;
            const QPointF p = u * u * u * b + 3.0 * u * u * t * c1 + 3.0 * u * t * t * c2 + t * t * t * c;
            auto point = mix(points[i], points[i + 1], t);
            const double blend = t * t * (3.0 - 2.0 * t);
            point.pressure = points[i].pressure + (points[i + 1].pressure - points[i].pressure) * blend;
            point.x = p.x();
            point.y = p.y();
            samples.append({point, prevSpeed + (nextSpeed - prevSpeed) * blend, i});
        }
        prevSpeed = nextSpeed;
    }
    return samples;
}

constexpr double kPencilTiltWidthGain = 1.5;   // ancho x(1 + 1.5) = 2.5 con inclinación total
constexpr double kPencilTiltOpacityLoss = 0.45; // opacidad x(1 - 0.45) con inclinación total
constexpr int kTiltBins = 256;                  // histograma de |tilt| en [0, 90) grados
int tiltBin(double tiltDeg) { return std::clamp(int(tiltDeg / 90.0 * kTiltBins), 0, kTiltBins - 1); }

double tiltSmooth01(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// 0 con lápiz casi vertical (< 35°) -> 1 con inclinación fuerte (>= 60°), según la mediana
// de |tilt| del trazo: fija cuánto se aclara y se afloja el grano del lápiz.
double pencilTiltFactor(double medianTiltDeg) {
    return tiltSmooth01((medianTiltDeg - 35.0) / 25.0);
}

double pressureMix(double baseFactor, double dynamicFactor, double sensitivity) {
    return std::lerp(baseFactor, dynamicFactor, std::clamp(sensitivity, 0.0, 1.0));
}

double calibratedPressure(double raw) {
    const double p = std::clamp((raw - 0.02) / 0.85, 0.0, 1.0);
    return std::pow(p, 0.75);
}

// Perfil de presion: remapea la presion calibrada [0,1] con p^gamma.
// Light = identidad (igual al comportamiento previo, asi los documentos existentes no cambian);
// Normal/Firm exigen mas presion para engrosar y ensanchan el rango dinamico.
double profiledPressure(double raw, PressureProfile profile, const PressureCurve& curve = {}) {
    if (profile == PressureProfile::Custom)
        return calibratedPressure(applyPressureCurve(raw, curve));
    const double p = calibratedPressure(raw);
    switch (profile) {
    case PressureProfile::Custom: break;
    case PressureProfile::Normal: return std::pow(p, 1.2);
    case PressureProfile::Firm: return std::pow(p, 1.45);
    case PressureProfile::Light: break;
    }
    return p;
}

// Respuesta de presión más viva: mezcla 35% de una curva en S (más contraste medio) para
// que la pluma/lápiz respondan con mayor expresividad sin cambiar los extremos 0 y 1.
double vividPressure(double pc) {
    pc = std::clamp(pc, 0.0, 1.0);
    return std::lerp(pc, pc * pc * (3.0 - 2.0 * pc), 0.35);
}

// Velocidad de entrada (px mundo/ms) en los primeros ~40 ms / 8 puntos del trazo. Solo depende
// de los primeros puntos (ya existentes en vivo y en el final): determinista. -1 = sin datos.
double inkEntrySpeed(const Stroke& stroke) {
    const auto& p = stroke.points;
    if (p.size() < 3)
        return -1.0;
    const qint64 t0 = p[0].timestampMs;
    double dist = 0.0;
    qint64 elapsed = 0;
    for (qsizetype k = 1; k < std::min<qsizetype>(p.size(), 8); ++k) {
        dist += length(pos(p[k]) - pos(p[k - 1]));
        elapsed = p[k].timestampMs - t0;
        if (elapsed >= 40)
            break;
    }
    return elapsed > 0 ? dist / double(elapsed) : -1.0;
}

struct LiquidShape {
    QVector<InkSample> samples;
    QVector<double> distances;
    QVector<double> radii;
    QVector<QPointF> axisU; // solo Caligrafía: semiejes de la plumilla por muestra
    QVector<QPointF> axisV;
};

// Muestras desde `startPoint`, opcionalmente con puntos provisionales `extra` tras el último
// (sin copiar el trazo: solo se copia la ventana desde un punto de contexto).
QVector<InkSample> sampledWindow(const Stroke& stroke, qsizetype startPoint,
                                 const QVector<StrokePoint>* extra, double pixelScale = 1.0) {
    if (!extra || extra->isEmpty())
        return sampledCurveRange(stroke.points, startPoint, pixelScale);
    const qsizetype ctx = std::max<qsizetype>(0, startPoint - 1);
    QVector<StrokePoint> win = stroke.points.mid(ctx);
    win += *extra;
    auto samples = sampledCurveRange(win, startPoint - ctx, pixelScale);
    for (auto& smp : samples)
        smp.seg += ctx;
    return samples;
}

LiquidShape liquidShapeRange(const Stroke& stroke, qsizetype startPoint,
                             double prefixDistance, double minRadius,
                             const QVector<StrokePoint>* extra = nullptr,
                             double pixelScale = 1.0) {
    const auto samples = sampledWindow(stroke, startPoint, extra, pixelScale);
    if (samples.isEmpty())
        return {};
    QVector<double> distances(samples.size(), 0.0);
    QVector<double> radii(samples.size(), 0.0);
    distances[0] = prefixDistance;
    for (qsizetype i = 1; i < samples.size(); ++i)
        distances[i] = distances[i - 1] + length(pos(samples[i].point) - pos(samples[i - 1].point));
    const double total = distances.back();
    const double taperLength = std::min(8.0, total * 0.35);
    const bool hasFlickTail = (stroke.hasHardwarePressure
                               && stroke.tool == ToolType::Pen
                               && stroke.tipStyle == int(PenTip::Fountain)
                               && stroke.points.size() >= 6
                               && stroke.points.back().pressure <= 0.02);
    const double tailZone = std::min(stroke.size * 6.5, total * 0.35);
    double poolK = 0.0;
    if (stroke.hasHardwarePressure && stroke.tool == ToolType::Pen
        && stroke.tipStyle == int(PenTip::Fountain)) {
        const double s0 = inkEntrySpeed(stroke);
        if (s0 >= 0.0)
            poolK = std::clamp((0.55 - s0) / 0.45, 0.0, 1.0);
    }
    for (qsizetype i = 0; i < samples.size(); ++i) {
        const auto& sample = samples[i];
        const double fast = sample.speed / (sample.speed + 0.7);
        double factor = 0.88;
        if (stroke.tool == ToolType::Ballpoint || stroke.tipStyle == int(PenTip::Ballpoint)) {
            // Bolígrafo: monolínea 100% constante y pareja para ecuaciones, números y tablas.
            factor = 0.88;
            const double ballTaper = std::min(2.0, total * 0.10);
            if (ballTaper > 1e-6) {
                const double edgeDist = std::min(distances[i], total - distances[i]);
                const double t = std::clamp(edgeDist / ballTaper, 0.0, 1.0);
                factor *= 0.88 + 0.12 * t * t * (3.0 - 2.0 * t);
            }
        } else if (stroke.tipStyle == int(PenTip::Pencil)) {
            // Lápiz grafito: sensible a presión calibrada e inclinación (tilt).
            const double p = stroke.hasHardwarePressure ? profiledPressure(sample.point.pressure, stroke.pressureProfile, stroke.pressureCurve) : 0.62;
            // Inclinación (ya suavizada como la presión): al tumbar el lápiz se pinta con el lateral
            // de la mina: hasta 2.5x de ancho a 60° (la cobertura baja en strokeBaseOpacity).
            const double tilt = std::hypot(sample.point.tiltX, sample.point.tiltY);
            const double tiltBoost = 1.0 + kPencilTiltWidthGain * tiltSmooth01((tilt - 15.0) / 45.0);
            const double pFactor = stroke.hasHardwarePressure
                                       ? pressureMix(0.95, 0.48 + 0.76 * vividPressure(p), stroke.pressureSensitivity)
                                       : 0.95;
            const double speedMul = stroke.hasHardwarePressure ? (1.0 - 0.08 * fast) : 1.0;
            factor = pFactor * speedMul * tiltBoost;
            if (taperLength > 1e-6) {
                const double edgeDist = std::min(distances[i], total - distances[i]);
                const double t = std::clamp(edgeDist / taperLength, 0.0, 1.0);
                factor *= 0.42 + 0.58 * t * t * (3.0 - 2.0 * t);
            }
        } else if (stroke.tipStyle == int(PenTip::Chalk)) {
            // Tiza: trazo firme con micro-rugosidad en el borde y respuesta a la sensibilidad 0..1.
            const double p = stroke.hasHardwarePressure ? profiledPressure(sample.point.pressure, stroke.pressureProfile, stroke.pressureCurve) : 0.68;
            const double tilt = std::hypot(sample.point.tiltX, sample.point.tiltY);
            const double tiltBoost = 1.0 + 0.25 * std::clamp((tilt - 15.0) / 35.0, 0.0, 1.0);
            // Ruido de borde anclado SOLO a la distancia absoluta recorrida (no al índice de
            // muestra ni a la ventana): congelar por trozos da lo mismo que el trazo completo.
            const double dd = distances[i];
            const double edgeNoise = 0.75 * std::sin(dd * 2.3) * std::cos(dd * 0.9)
                                   + 0.35 * std::sin(dd * 5.9 + 1.3);
            const double pFactor = stroke.hasHardwarePressure
                                       ? pressureMix(1.00, 0.55 + 0.70 * p, stroke.pressureSensitivity)
                                       : 1.00;
            const double speedMul = stroke.hasHardwarePressure ? (1.0 - 0.12 * fast) : 1.0;
            factor = pFactor * speedMul * tiltBoost * (1.0 + 0.13 * edgeNoise);
            if (taperLength > 1e-6) {
                const double edgeDist = std::min(distances[i], total - distances[i]);
                const double t = std::clamp(edgeDist / taperLength, 0.0, 1.0);
                factor *= 0.55 + 0.45 * t * t * (3.0 - 2.0 * t);
            }
        } else {
            // Pluma estilográfica: con lápiz de presión usa rango expresivo real, velocidad y
            // acumulación inicial; con ratón/touchpad mantiene grosor limpio y uniforme sin
            // bultos por jitter de timestamps.
            if (stroke.hasHardwarePressure) {
                const double pc = vividPressure(profiledPressure(sample.point.pressure, stroke.pressureProfile, stroke.pressureCurve));
                const double speedFactor = (1.0 - 0.22 * fast) * (1.0 + 0.04 * (1.0 - fast));
                factor = pressureMix(0.92, 0.22 + 1.16 * pc, stroke.pressureSensitivity) * speedFactor;
            } else {
                factor = 0.92;
            }
            // Entrada: nace afinada, pero si apoyó despacio (lápiz con presión) la tinta se acumula
            // (ink pooling) en los primeros ~7 px mundo. Solo depende de distancias absolutas y de
            // los primeros puntos, así que vivo == final.
            const double nibTaper = std::min(5.0, total * 0.20);
            const double poolL = std::min(7.0, total * 0.25);
            if (nibTaper > 1e-6) {
                const double floorStart = std::lerp(0.50, 0.82, poolK);
                const double ts = std::clamp(distances[i] / nibTaper, 0.0, 1.0);
                const double te = std::clamp((total - distances[i]) / nibTaper, 0.0, 1.0);
                const double startProfile = floorStart + (1.0 - floorStart) * ts * ts * (3.0 - 2.0 * ts);
                const double endProfile = 0.50 + 0.50 * te * te * (3.0 - 2.0 * te);
                factor *= std::min(startProfile, endProfile);
            }
            if (poolK > 0.0 && poolL > 1e-6 && distances[i] < poolL)
                factor *= 1.0 + 0.16 * poolK * std::sin(3.14159265358979 * distances[i] / poolL);
            if (hasFlickTail && (total - distances[i]) <= tailZone && sample.point.pressure < 0.25) {
                factor *= std::clamp(sample.point.pressure / 0.25, 0.04, 1.0);
            }
        }
        radii[i] = std::max(0.0005, stroke.size * factor / 2.0);
    }
    // Suavizado gaussiano invariante al zoom (en unidades de mundo) para quitar el temblor
    // de presión/velocidad sin depender de la densidad de subdivisión por pixelScale.
    if (radii.size() > 2) {
        const bool isChalk = (stroke.tool == ToolType::Pen && stroke.tipStyle == int(PenTip::Chalk));
        const double sigma = isChalk ? 0.75 : std::clamp(stroke.size * 0.55, 1.4, 2.4);
        const double cutoff = sigma * 2.2;
        const double invTwoSigmaSq = 0.5 / (sigma * sigma);
        constexpr qsizetype kMaxHalfSteps = 48;
        const qsizetype n = radii.size();
        QVector<double> smoothed(n, 0.0);
        smoothed[0] = radii[0];
        smoothed[n - 1] = radii[n - 1];
        for (qsizetype i = 1; i + 1 < n; ++i) {
            const double di = distances[i];
            const double maxD = cutoff;
            if (maxD <= 1e-6) {
                smoothed[i] = radii[i];
                continue;
            }
            const double dsI = 0.5 * (distances[i + 1] - distances[i - 1]);
            const double w0 = std::max(dsI, 1e-4);
            double sum = radii[i] * w0;
            double wSum = w0;
            for (qsizetype j = i - 1, steps = 0; j >= 0 && steps < kMaxHalfSteps; --j, ++steps) {
                const double dd = di - distances[j];
                if (dd > maxD)
                    break;
                const double ds = (j > 0) ? 0.5 * (distances[j + 1] - distances[j - 1])
                                          : (distances[1] - distances[0]);
                const double w = std::exp(-dd * dd * invTwoSigmaSq) * std::max(ds, 1e-4);
                sum += radii[j] * w;
                wSum += w;
            }
            for (qsizetype j = i + 1, steps = 0; j < n && steps < kMaxHalfSteps; ++j, ++steps) {
                const double dd = distances[j] - di;
                if (dd > maxD)
                    break;
                const double ds = (j + 1 < n) ? 0.5 * (distances[j + 1] - distances[j - 1])
                                              : (distances[n - 1] - distances[n - 2]);
                const double w = std::exp(-dd * dd * invTwoSigmaSq) * std::max(ds, 1e-4);
                sum += radii[j] * w;
                wSum += w;
            }
            smoothed[i] = sum / wSum;
        }
        radii = std::move(smoothed);
    }
    // Una línea más fina que ~0.8 px de pantalla se ve gris y sucia: se limita el radio mínimo,
    // excepto en la punta final de la colita rápida de Pluma para que remate fino.
    for (qsizetype i = 0; i < radii.size(); ++i) {
        double localMin = minRadius;
        if (hasFlickTail && (total - distances[i]) <= tailZone && samples[i].point.pressure < 0.25)
            localMin = minRadius * 0.18;
        radii[i] = std::max(radii[i], localMin);
    }
    return {samples, distances, radii, {}, {}};
}

LiquidShape liquidShape(const Stroke& stroke, double minRadius, double pixelScale = 1.0) {
    return liquidShapeRange(stroke, 0, 0.0, minRadius, nullptr, pixelScale);
}

// Envelope of samples first..last. With diskAtFirst the disk at `first` is included;
// otherwise only the pieces that connect first->first+1 ... last (no repeated disk).
QPainterPath liquidEnvelope(const LiquidShape& shape, qsizetype first, qsizetype last, bool diskAtFirst) {
    const auto& samples = shape.samples;
    const auto& radii = shape.radii;
    QPainterPath envelope;
    envelope.setFillRule(Qt::WindingFill);
    first = std::max<qsizetype>(0, first);
    last = std::min(last, samples.size() - 1);
    for (qsizetype i = first; i <= last; ++i) {
        const QPointF center = pos(samples[i].point);
        if (i > first || diskAtFirst)
            envelope.addEllipse(center, radii[i], radii[i]);
        if (i == 0 || i == first)
            continue;
        const QPointF previous = pos(samples[i - 1].point);
        const QPointF delta = center - previous;
        const double d = length(delta);
        const double r0 = radii[i - 1];
        const double r1 = radii[i];
        // A contained/coincident disk already has its complete outer envelope.
        if (d <= std::abs(r1 - r0) + 1e-9)
            continue;
        const QPointF axis = delta / d;
        const QPointF normal(-axis.y(), axis.x());
        const double cosine = std::clamp((r0 - r1) / d, -1.0, 1.0);
        const double sine = std::sqrt(std::max(0.0, 1.0 - cosine * cosine));
        const QPointF n0 = axis * cosine - normal * sine;
        const QPointF n1 = axis * cosine + normal * sine;
        // Same clockwise winding as addEllipse: overlapping loops stay filled.
        envelope.moveTo(previous + n0 * r0);
        envelope.lineTo(center + n0 * r1);
        envelope.lineTo(center + n1 * r1);
        envelope.lineTo(previous + n1 * r0);
        envelope.closeSubpath();
    }
    return envelope;
}

// Misma silueta que liquidEnvelope, pero como "cinta": un solo contorno por tramo suave
// (borde izquierdo hacia delante, derecho de vuelta) en vez de un disco + trapecio por
// muestra. Rellenar cientos de figuras superpuestas es lo caro; una cinta tiene ~2 bordes
// por línea de barrido. Donde la cinta no es fiable (giro brusco, borde interior que se
// pliega, disco contenido en otro) se corta y se ponen discos/trapecios como antes.
QPainterPath liquidRibbon(const LiquidShape& shape, double pixelScale) {
    const auto& samples = shape.samples;
    const auto& radii = shape.radii;
    QPainterPath out;
    out.setFillRule(Qt::WindingFill);
    const qsizetype n = samples.size();
    if (n == 0)
        return out;
    auto disk = [&](qsizetype i) {
        out.addEllipse(pos(samples[i].point), radii[i], radii[i]);
    };
    if (n == 1) {
        disk(0);
        return out;
    }
    struct Seg {
        QPointF a0;
        QPointF a1;
        QPointF b0;
        QPointF b1;
        QPointF n0;
        QPointF n1;
        bool ok = false;
    };
    QVector<Seg> seg(n); // seg[i]: muestra i-1 -> i
    for (qsizetype i = 1; i < n; ++i) {
        const QPointF c0 = pos(samples[i - 1].point);
        const QPointF c1 = pos(samples[i].point);
        const QPointF delta = c1 - c0;
        const double d = length(delta);
        const double r0 = radii[i - 1];
        const double r1 = radii[i];
        if (d <= std::abs(r1 - r0) + 1e-9)
            continue;
        const QPointF axis = delta / d;
        const QPointF normal(-axis.y(), axis.x());
        const double cosine = std::clamp((r0 - r1) / d, -1.0, 1.0);
        const double sine = std::sqrt(std::max(0.0, 1.0 - cosine * cosine));
        Seg sg;
        sg.n0 = axis * cosine - normal * sine;
        sg.n1 = axis * cosine + normal * sine;
        sg.a0 = c0 + sg.n0 * r0;
        sg.a1 = c1 + sg.n0 * r1;
        sg.b0 = c0 + sg.n1 * r0;
        sg.b1 = c1 + sg.n1 * r1;
        // Bordes que avanzan con el trazo; si uno retrocede, el borde se pliega.
        sg.ok = dot(sg.a1 - sg.a0, axis) > 1e-9 && dot(sg.b1 - sg.b0, axis) > 1e-9;
        seg[i] = sg;
    }
    const double scale = std::max(pixelScale, 1e-6);
    // Unir dos tramos con una recta en vez del arco del disco se desvía ~gap²/(8r):
    // se corta la cinta solo si esa desviación pasaría de 0.08 px de pantalla.
    auto smoothJoint = [&](qsizetype i) { // unión en la muestra i entre seg[i] y seg[i+1]
        const Seg& p = seg[i];
        const Seg& q = seg[i + 1];
        const double gap = std::max(length(p.a1 - q.a0), length(p.b1 - q.b0)) * scale;
        const double r = std::max(radii[i] * scale, 1e-6);
        // En curvas más cerradas que el grosor el borde interior retrocede (se pliega) y la
        // cinta dejaría huecos: ahí también se corta.
        const QPointF axis = pos(samples[i + 1].point) - pos(samples[i].point);
        const bool forward = dot(q.a1 - p.a1, axis) > 1e-12 && dot(q.b1 - p.b1, axis) > 1e-12;
        return forward && gap * gap / (8.0 * r) <= 0.08 && gap <= 2.0 * r;
    };
    auto trapezoid = [&](const Seg& sg) {
        out.moveTo(sg.a0);
        out.lineTo(sg.a1);
        out.lineTo(sg.b1);
        out.lineTo(sg.b0);
        out.closeSubpath();
    };
    qsizetype i = 1;
    while (i < n) {
        if (!seg[i].ok) {
            const QPointF c0 = pos(samples[i - 1].point);
            const QPointF c1 = pos(samples[i].point);
            if (length(c1 - c0) > std::abs(radii[i] - radii[i - 1]) + 1e-9)
                trapezoid(seg[i]);
            disk(i - 1);
            disk(i);
            ++i;
            continue;
        }
        qsizetype e = i; // tramo seg[i]..seg[e]
        while (e + 1 < n && seg[e + 1].ok && smoothJoint(e))
            ++e;
        disk(i - 1);
        disk(e);
        if (e == i) {
            trapezoid(seg[i]);
            ++i;
            continue;
        }
        out.moveTo(seg[i].a0);
        for (qsizetype k = i; k <= e; ++k) {
            if (k > i)
                out.lineTo(seg[k].a0);
            out.lineTo(seg[k].a1);
        }
        for (qsizetype k = e; k >= i; --k) {
            out.lineTo(seg[k].b1);
            out.lineTo(seg[k].b0);
        }
        out.closeSubpath();
        i = e + 1;
    }
    return out;
}

// Geometría de la plumilla itálica por muestra. Con startPoint/prefixDistance/extra se calcula
// solo una ventana del trazo (mismos valores que el trazo completo salvo el contexto inicial).
LiquidShape calligraphyShapeRange(const Stroke& stroke, double pixelScale, qsizetype startPoint = 0,
                                  double prefixDistance = 0.0,
                                  const QVector<StrokePoint>* extra = nullptr) {
    const auto samples = sampledWindow(stroke, startPoint, extra, pixelScale);
    const qsizetype n = samples.size();
    if (n == 0)
        return {};

    QVector<double> distances(n, prefixDistance);
    for (qsizetype i = 1; i < n; ++i)
        distances[i] = distances[i - 1] + length(pos(samples[i].point) - pos(samples[i - 1].point));
    const double total = distances.back();

    // Velocidad de salida en los últimos samples (px pantalla/ms) para modular el remate final.
    double endSpeed = 0.0;
    const double scale = std::max(pixelScale, 1e-6);
    if (n >= 2) {
        const qsizetype tailIdx = std::max<qsizetype>(0, n - 6);
        const double dt = double(samples.back().point.timestampMs - samples[tailIdx].point.timestampMs);
        if (dt > 0.0)
            endSpeed = (total - distances[tailIdx]) * scale / dt;
    }

    // Plumilla itálica clásica (-35°): barras verticales gruesas y diagonales ascendentes finas,
    // puramente geométrica sin exigir apretar la tableta.
    constexpr double kNibAngle = -35.0 * std::numbers::pi / 180.0;
    const QPointF nibDir(std::cos(kNibAngle), std::sin(kNibAngle));
    const QPointF nibPerp(-nibDir.y(), nibDir.x());
    const double minWorld = 0.20 / scale;
    const double baseBroad = std::max(minWorld * 2.5, stroke.size * 0.88);
    const double baseThin = std::max(minWorld * 0.85, stroke.size * 0.11);

    auto smoothstep = [](double t) {
        t = std::clamp(t, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    const double fastExit = std::clamp((endSpeed - 0.30) / 1.0, 0.0, 1.0);
    const double entryLen = std::min(3.5, total * 0.12);
    const double exitLen = std::min(14.0 + 8.0 * fastExit, total * (0.30 + 0.08 * fastExit));
    const double exitFloor = 0.22 - 0.12 * fastExit;

    QVector<QPointF> axisU(n);
    QVector<QPointF> axisV(n);
    for (qsizetype i = 0; i < n; ++i) {
        const double startScale = (entryLen > 1e-6) ? (0.84 + 0.16 * smoothstep(distances[i] / entryLen)) : 1.0;
        const double endScale = (exitLen > 1e-6)
            ? (exitFloor + (1.0 - exitFloor) * smoothstep((total - distances[i]) / exitLen))
            : 1.0;
        const double pLife = stroke.hasHardwarePressure
            ? (0.86 + 0.24 * calibratedPressure(samples[i].point.pressure))
            : 1.0;
        const double scaleBroad = startScale * endScale * pLife;
        const double scaleThin = (0.70 + 0.30 * startScale) * (0.35 + 0.65 * endScale);
        axisU[i] = nibDir * (baseBroad * scaleBroad);
        axisV[i] = nibPerp * (baseThin * scaleThin);
    }

    return {samples, distances, {}, axisU, axisV};
}

// Cinta de Caligrafía entre las muestras first..last (por defecto, todas).
QPainterPath calligraphyPath(const LiquidShape& shape, qsizetype first = 0, qsizetype last = -1) {
    const auto& samples = shape.samples;
    const auto& axisU = shape.axisU;
    const auto& axisV = shape.axisV;
    QPainterPath out;
    out.setFillRule(Qt::WindingFill);
    const qsizetype n = samples.size();
    if (n == 0)
        return out;
    first = std::clamp<qsizetype>(first, 0, n - 1);
    last = last < 0 ? n - 1 : std::min(last, n - 1);
    const double total = shape.distances.back();
    const QPointF nibDir(std::cos(-35.0 * std::numbers::pi / 180.0), std::sin(-35.0 * std::numbers::pi / 180.0));

    auto addOrientedEllipse = [&](qsizetype idx) {
        constexpr int kSegs = 20;
        const QPointF c = pos(samples[idx].point);
        const QPointF& u = axisU[idx];
        const QPointF& v = axisV[idx];
        QPolygonF poly;
        poly.reserve(kSegs);
        for (int k = 0; k < kSegs; ++k) {
            const double a = (2.0 * std::numbers::pi * k) / kSegs;
            poly.append(c + u * std::cos(a) + v * std::sin(a));
        }
        out.addPolygon(poly);
        out.closeSubpath();
    };

    if (n == 1 || total - shape.distances.front() <= 1e-6) {
        addOrientedEllipse(first);
        return out;
    }

    auto support = [](QPointF u, QPointF v, QPointF nrm) {
        const double du = dot(u, nrm);
        const double dv = dot(v, nrm);
        const double h = std::hypot(du, dv);
        return (h > 1e-9) ? (u * (du / h) + v * (dv / h)) : u;
    };

    // Tangentes suavizadas y vectores de soporte por muestra.
    QVector<QPointF> tan(n, QPointF(1.0, 0.0));
    QVector<QPointF> side(n);
    for (qsizetype i = 0; i < n; ++i) {
        const qsizetype lo = std::max<qsizetype>(0, i - 2);
        const qsizetype hi = std::min(n - 1, i + 2);
        QPointF d = pos(samples[hi].point) - pos(samples[lo].point);
        double len = length(d);
        if (len <= 1e-9 && i > 0) {
            d = pos(samples[i].point) - pos(samples[i - 1].point);
            len = length(d);
        }
        if (len <= 1e-9 && i + 1 < n) {
            d = pos(samples[i + 1].point) - pos(samples[i].point);
            len = length(d);
        }
        if (len > 1e-9)
            tan[i] = d / len;
        const QPointF nrm(-tan[i].y(), tan[i].x());
        side[i] = support(axisU[i], axisV[i], nrm);
    }

    auto nibCross = [&](const QPointF& t) {
        return t.x() * nibDir.y() - t.y() * nibDir.x();
    };

    auto stepContinuous = [&](qsizetype prevIdx, qsizetype curIdx) {
        const QPointF d = pos(samples[curIdx].point) - pos(samples[prevIdx].point);
        if (length(d) <= 1e-6)
            return false;
        if (dot(tan[prevIdx], tan[curIdx]) < 0.82)
            return false;
        const double c0 = nibCross(tan[prevIdx]);
        const double c1 = nibCross(tan[curIdx]);
        if ((std::abs(c0) > 1e-4 || std::abs(c1) > 1e-4) && (c0 * c1 <= 0.0))
            return false;
        const QPointF lEdge = (pos(samples[curIdx].point) - side[curIdx]) - (pos(samples[prevIdx].point) - side[prevIdx]);
        const QPointF rEdge = (pos(samples[curIdx].point) + side[curIdx]) - (pos(samples[prevIdx].point) + side[prevIdx]);
        return dot(lEdge, d) > 0.0 && dot(rEdge, d) > 0.0;
    };

    // Emitir cintas continuas en sentido horario (+Y abajo) con tapas elípticas suaves de 20 segmentos.
    qsizetype i = first + 1;
    while (i <= last) {
        if (!stepContinuous(i - 1, i)) {
            const QPointF c0 = pos(samples[i - 1].point);
            const QPointF c1 = pos(samples[i].point);
            const QPointF d = c1 - c0;
            const double len = length(d);
            if (len > 1e-6) {
                const QPointF nrm(-d.y() / len, d.x() / len);
                const QPointF s0 = support(axisU[i - 1], axisV[i - 1], nrm);
                const QPointF s1 = support(axisU[i], axisV[i], nrm);
                out.moveTo(c0 - s0);
                out.lineTo(c1 - s1);
                out.lineTo(c1 + s1);
                out.lineTo(c0 + s0);
                out.closeSubpath();
            }
            addOrientedEllipse(i - 1);
            addOrientedEllipse(i);
            ++i;
            continue;
        }
        const qsizetype s = i - 1;
        qsizetype e = i;
        while (e + 1 <= last && stepContinuous(e, e + 1))
            ++e;
        addOrientedEllipse(s);
        addOrientedEllipse(e);
        QPolygonF ribbon;
        ribbon.reserve(int(2 * (e - s + 1)));
        for (qsizetype k = s; k <= e; ++k)
            ribbon.append(pos(samples[k].point) - side[k]);
        for (qsizetype k = e; k >= s; --k)
            ribbon.append(pos(samples[k].point) + side[k]);
        out.addPolygon(ribbon);
        out.closeSubpath();
        i = e + 1;
    }
    return out;
}

QPainterPath calligraphyRibbon(const Stroke& stroke, double pixelScale) {
    return calligraphyPath(calligraphyShapeRange(stroke, pixelScale));
}

double screenMinRadius(double zoom) {
    return zoom > 1e-6 ? 0.25 / zoom : 0.0005;
}

quint64 computeRelativeStrokeHash(const Stroke& s) {
    quint64 h = 14695981039346656037ULL;
    auto mixInt = [&](quint64 v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    auto safeRound = [](double v) -> quint64 {
        return isFinite(v) ? quint64(std::llround(v)) : 0ULL;
    };
    mixInt(quint64(s.tool));
    mixInt(quint64(s.tipStyle));
    mixInt(quint64(s.linePattern));
    mixInt(quint64(s.pressureProfile));
    if (s.pressureProfile == PressureProfile::Custom) {
        mixInt(safeRound(double(s.pressureCurve.minP) * 1000.0));
        mixInt(safeRound(double(s.pressureCurve.maxP) * 1000.0));
        mixInt(safeRound(double(s.pressureCurve.gamma) * 1000.0));
    }
    mixInt(safeRound(s.pressureSensitivity * 100.0));
    mixInt(quint64(s.hasHardwarePressure));
    mixInt(safeRound(s.size * 1000.0));
    mixInt(quint64(s.points.size()));
    if (!s.points.isEmpty()) {
        const double x0 = s.points.front().x;
        const double y0 = s.points.front().y;
        qint64 prevTs = s.points.front().timestampMs;
        for (const auto& p : s.points) {
            mixInt(safeRound((p.x - x0) * 100.0));
            mixInt(safeRound((p.y - y0) * 100.0));
            mixInt(safeRound(p.pressure * 1000.0));
            mixInt(safeRound(p.tiltX * 100.0));
            mixInt(safeRound(p.tiltY * 100.0));
            mixInt(quint64(p.timestampMs) - quint64(prevTs));
            prevTs = p.timestampMs;
        }
    }
    return h == 0 ? 1 : h;
}

constexpr double kChalkDustAlpha = 0.30;

// Polvo de tiza: motas diminutas deterministas alrededor del borde de la cinta. Cada mota se
// ancla a un "cubo" de distancia absoluta a lo largo del trazo (distances[] ya incluye el
// prefijo de la ventana), su posición se interpola entre las muestras vecinas y su aspecto
// sale de un hash del cubo; no depende del índice de muestra ni de la ventana. Así el polvo
// de las muestras (first, last] es idéntico al generado con el trazo completo, y congelar por
// trozos coincide con el dibujo final. Solo usa las muestras i-1 e i.
QPainterPath chalkDustPath(const Stroke& stroke, const LiquidShape& shape, qsizetype first,
                           qsizetype last) {
    QPainterPath out;
    const auto& smp = shape.samples;
    if (smp.size() < 2)
        return out;
    const double ds = std::max(1.1, stroke.size * 0.45);
    auto hash = [](quint32 a, quint32 salt) {
        quint32 h = a * 0x9E3779B1u ^ (salt * 0x85EBCA6Bu);
        h ^= h >> 15;
        h *= 0x2C1B3C6Du;
        h ^= h >> 12;
        h *= 0x297A2D39u;
        h ^= h >> 15;
        return h;
    };
    auto unit = [](quint32 h) { return double(h & 0xFFFFu) / 65535.0; };
    for (qsizetype i = std::max<qsizetype>(first + 1, 1); i <= std::min(last, smp.size() - 1); ++i) {
        const double d0 = shape.distances[i - 1];
        const double d1 = shape.distances[i];
        const qint64 b0 = qint64(std::floor(d0 / ds));
        const qint64 b1 = qint64(std::floor(d1 / ds));
        if (b1 == b0 || d1 - d0 < 1e-9)
            continue;
        const QPointF p0 = pos(smp[i - 1].point);
        const QPointF p1 = pos(smp[i].point);
        const QPointF dir = (p1 - p0) / length(p1 - p0);
        const QPointF normal(-dir.y(), dir.x());
        for (qint64 b = b0 + 1; b <= std::min(b1, b0 + 8); ++b) {
            const double t = std::clamp((double(b) * ds - d0) / (d1 - d0), 0.0, 1.0);
            const QPointF c = p0 + (p1 - p0) * t;
            const double r = shape.radii[i - 1] + (shape.radii[i] - shape.radii[i - 1]) * t;
            const quint32 h = hash(quint32(b & 0x7FFFFFFF), 0x51u);
            if (unit(h >> 3) > 0.78)
                continue; // huecos: el polvo no es continuo
            const double u = unit(h >> 7);
            const double side = (h & 1u) ? 1.0 : -1.0;
            const double off = r * 0.92 + stroke.size * 0.30 * u * u;
            const double mr = std::max(0.22, stroke.size * (0.04 + 0.08 * unit(h >> 11)));
            out.addEllipse(c + normal * (side * off), mr, mr);
        }
    }
    return out;
}

QPainterPath cachedLiquidPath(const Stroke& stroke, double zoom) {
    const bool isCalligraphy = (stroke.tool == ToolType::Pen && stroke.tipStyle == int(PenTip::Calligraphy));
    const double minRad = screenMinRadius(zoom);
    // Miniaturas o zoom extremo (< 0.4): nunca contaminar la caché de pantalla del trazo
    if (zoom < 0.4) {
        if (isCalligraphy)
            return calligraphyRibbon(stroke, zoom);
        const auto shape = liquidShape(stroke, minRad, zoom);
        return liquidRibbon(shape, zoom);
    }
    const int detailBucket = std::clamp(int(std::floor(std::log2(std::max(1.0, zoom)) * 2.0)), 0, 12);
    quint64 h = computeRelativeStrokeHash(stroke);
    h ^= quint64(std::llround(minRad * 50.0)) + 0x9e3779b97f4a7c15ULL;
    h ^= quint64(detailBucket) * 0x517cc1b727220a95ULL;
    h *= 1099511628211ULL;
    if (h == 0)
        h = 1;
    const QPointF origin = pos(stroke.points.front());
    if (stroke.cachedShapeHash == h && !stroke.cachedPath.isEmpty()) {
        const QPointF delta = origin - stroke.cachedOrigin;
        if (std::abs(delta.x()) > 1e-6 || std::abs(delta.y()) > 1e-6) {
            stroke.cachedPath.translate(delta);
            stroke.cachedOrigin = origin;
        }
        return stroke.cachedPath;
    }
    if (isCalligraphy) {
        stroke.cachedPath = calligraphyRibbon(stroke, zoom);
    } else {
        const auto shape = liquidShape(stroke, minRad, zoom);
        stroke.cachedPath = liquidRibbon(shape, zoom);
    }
    stroke.cachedOrigin = origin;
    stroke.cachedShapeHash = h;
    return stroke.cachedPath;
}

const QPainterPath& cachedCurvePath(const Stroke& stroke) {
    const quint64 h = computeRelativeStrokeHash(stroke);
    const QPointF origin = pos(stroke.points.front());
    if (stroke.cachedShapeHash == h && !stroke.cachedPath.isEmpty()) {
        const QPointF delta = origin - stroke.cachedOrigin;
        if (std::abs(delta.x()) > 1e-6 || std::abs(delta.y()) > 1e-6) {
            stroke.cachedPath.translate(delta);
            stroke.cachedOrigin = origin;
        }
        return stroke.cachedPath;
    }
    stroke.cachedPath = curve(stroke.points);
    stroke.cachedOrigin = origin;
    stroke.cachedShapeHash = h;
    return stroke.cachedPath;
}

// Presión calibrada mediana del trazo (lápiz): fija la opacidad y la cobertura del grano.
double pencilMedianPressure(const Stroke& stroke, const double* medOverride = nullptr) {
    if (medOverride)
        return *medOverride;
    double medP = 0.72;
    if (stroke.hasHardwarePressure && !stroke.points.isEmpty()) {
        QVector<double> ps;
        ps.reserve(stroke.points.size());
        for (const auto& pt : stroke.points)
            ps.append(calibratedPressure(pt.pressure));
        std::nth_element(ps.begin(), ps.begin() + ps.size() / 2, ps.end());
        medP = ps[ps.size() / 2];
    }
    return medP;
}

// Mediana de |tilt| (grados) del trazo (lápiz). Con tilt máximo < 35° la mediana no importa.
double pencilMedianTilt(const Stroke& stroke, const double* tiltOverride = nullptr) {
    if (tiltOverride)
        return *tiltOverride;
    double maxT = 0.0;
    for (const auto& pt : stroke.points)
        maxT = std::max(maxT, std::hypot(pt.tiltX, pt.tiltY));
    if (maxT < 35.0)
        return 0.0;
    QVector<double> ts;
    ts.reserve(stroke.points.size());
    for (const auto& pt : stroke.points)
        ts.append(std::hypot(pt.tiltX, pt.tiltY));
    std::nth_element(ts.begin(), ts.begin() + ts.size() / 2, ts.end());
    return ts[ts.size() / 2];
}

// Textura tileable cacheada para puntas granuladas (2 = Lápiz grafito, 3 = Tiza).
QBrush texturedStrokeBrush(const Stroke& stroke, const double* medOverride = nullptr,
                           const double* tiltOverride = nullptr) {
    if (stroke.tool != ToolType::Pen || (stroke.tipStyle != 2 && stroke.tipStyle != 3))
        return QBrush(stroke.color);
    static QMutex cacheMutex;
    static QHash<quint64, QBrush> cache;
    QMutexLocker locker(&cacheMutex);
    // Lápiz: 4 niveles de cobertura según la presión mediana (más presión = grano más cubierto).
    // La inclinación fuerte (sombreado con el lateral) afloja el grano: menos cobertura.
    int level = 2;
    if (stroke.tipStyle == 2) {
        const double lv = (stroke.hasHardwarePressure ? pencilMedianPressure(stroke, medOverride) * 3.0 : 2.0)
                          - 1.5 * pencilTiltFactor(pencilMedianTilt(stroke, tiltOverride));
        level = std::clamp(int(std::lround(lv)), 0, 3);
    }
    const quint64 key = (quint64(level) << 40) | (quint64(stroke.tipStyle) << 32) | quint64(stroke.color.rgba());
    if (auto it = cache.constFind(key); it != cache.constEnd())
        return *it;
    if (cache.size() >= 64)
        cache.clear();

    constexpr int kTex = 128;
    QImage img(kTex, kTex, QImage::Format_ARGB32_Premultiplied);
    auto hash2 = [](int x, int y, quint32 seed) -> double {
        quint32 h = quint32(x) * 374761393u + quint32(y) * 668265263u + seed * 1442695041u;
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= (h >> 16);
        return double(h & 0xFFFFu) / 65535.0;
    };
    const int baseR = stroke.color.red();
    const int baseG = stroke.color.green();
    const int baseB = stroke.color.blue();
    const int baseA = stroke.color.alpha();
    const bool isChalk = (stroke.tipStyle == 3);

    for (int y = 0; y < kTex; ++y) {
        auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < kTex; ++x) {
            const double fine = hash2(x, y, isChalk ? 7u : 3u);
            const double coarse = hash2(x / 2, y / 2, isChalk ? 19u : 11u);
            double mask = 1.0;
            if (isChalk) {
                // Tiza: polvo fino y núcleo brillante con micro-poros (sin manchas grandes).
                const double n = 0.85 * fine + 0.15 * coarse;
                if (n < 0.12)
                    mask = 0.24 + n * 2.0;
                else if (n < 0.37)
                    mask = 0.58 + (n - 0.12) * 0.96;
                else
                    mask = 0.85 + (n - 0.37) * 0.24;
            } else {
                // Grafito: grano de papel visible y seco, distinto de la tiza porosa.
                // Grafito sobre papel: grano fino + fibra suave (ruido de valor tileable de
                // celdas 8x8) y umbral de cobertura según la presión (nivel 0..3).
                const int cx = x >> 3, cy = y >> 3;
                const double fx = (x & 7) / 8.0, fy = (y & 7) / 8.0;
                const double sx = fx * fx * (3.0 - 2.0 * fx), sy = fy * fy * (3.0 - 2.0 * fy);
                auto cell = [&](int ax, int ay) { return hash2(ax & 15, ay & 15, 29u); };
                const double fibre = std::lerp(std::lerp(cell(cx, cy), cell(cx + 1, cy), sx),
                                               std::lerp(cell(cx, cy + 1), cell(cx + 1, cy + 1), sx), sy);
                const double n = 0.48 * fine + 0.22 * coarse + 0.30 * fibre;
                const double cover = 0.50 + 0.12 * level;
                const double t = std::clamp((cover - n) / 0.5 + 0.5, 0.0, 1.0);
                mask = 0.28 + 0.72 * t * t * (3.0 - 2.0 * t);
            }
            const int a = std::clamp(int(std::lround(baseA * mask)), 0, 255);
            const int pr = (baseR * a + 127) / 255;
            const int pg = (baseG * a + 127) / 255;
            const int pb = (baseB * a + 127) / 255;
            row[x] = qRgba(pr, pg, pb, a);
        }
    }
    QBrush brush(img);
    const double scale = isChalk ? 0.36 : 0.40;
    brush.setTransform(QTransform::fromScale(scale, scale));
    cache.insert(key, brush);
    return brush;
}

// Opacidad propia de la punta (lápiz: según la presión mediana del trazo; tiza: 0.94).
double strokeBaseOpacity(const Stroke& stroke, const double* medOverride = nullptr,
                         const double* tiltOverride = nullptr) {
    if (stroke.tool == ToolType::Highlighter)
        return 1.0;
    if (stroke.tipStyle == int(PenTip::Pencil)) {
        const double medP = pencilMedianPressure(stroke, medOverride);
        const double tf = pencilTiltFactor(pencilMedianTilt(stroke, tiltOverride));
        return pressureMix(0.78, 0.45 + 0.48 * medP, stroke.pressureSensitivity)
               * (1.0 - kPencilTiltOpacityLoss * tf);
    }
    if (stroke.tipStyle == int(PenTip::Chalk))
        return 0.94;
    return 1.0;
}

void drawLiquidInk(QPainter& painter, const Stroke& stroke) {
    // One fill composites opacity exactly once, including tight cursive crossings.
    const QPainterPath path = cachedLiquidPath(stroke, painterScale(painter));
    if (stroke.tool == ToolType::Pen && stroke.tipStyle == 3) {
        // Polvo: motas por segmento (mismo generador que la tinta en vivo), con la textura de
        // la tiza y una fracción de la opacidad.
        const double zoom = painterScale(painter);
        const auto shape = liquidShape(stroke, screenMinRadius(zoom), zoom);
        const QPainterPath dust = chalkDustPath(stroke, shape, 0, shape.samples.size() - 1);
        painter.save();
        painter.setOpacity(painter.opacity() * kChalkDustAlpha);
        painter.setPen(Qt::NoPen);
        painter.setBrush(texturedStrokeBrush(stroke));
        painter.drawPath(dust);
        painter.restore();
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(texturedStrokeBrush(stroke));
    painter.drawPath(path);
}

void arrowHead(QPainter& painter, QPointF tip, QPointF previous, double size, QColor color) {
    QPointF v = tip - previous;
    const double n = length(v);
    if (n < 1e-8)
        return;
    v /= n;
    const QPointF normal(-v.y(), v.x());
    const double h = std::max(8.0, size * 4.0);
    const double w = h * 0.48;
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPolygon(QPolygonF{tip, tip - v * h + normal * w,
                                  tip - v * (h * 0.70), tip - v * h - normal * w});
}

} // namespace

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

QBrush cachedDotTileBrush(int tilePx, QColor color, double dotRadiusPx) {
    static QMutex cacheMutex;
    static QHash<quint64, QBrush> cache;
    QMutexLocker locker(&cacheMutex);
    const int radiusTenths = std::clamp(int(std::lround(dotRadiusPx * 10.0)), 4, 40);
    const quint64 key = (quint64(tilePx) << 40)
        | (quint64(radiusTenths) << 32)
        | quint64(color.rgba());
    if (auto it = cache.constFind(key); it != cache.constEnd())
        return *it;
    if (cache.size() >= 32)
        cache.clear();

    QImage tile(tilePx, tilePx, QImage::Format_ARGB32_Premultiplied);
    tile.fill(Qt::transparent);
    QPainter tp(&tile);
    tp.setRenderHint(QPainter::Antialiasing, true);
    tp.setPen(Qt::NoPen);
    tp.setBrush(color);
    const double r = radiusTenths / 10.0;
    const double center = tilePx * 0.5;
    tp.drawEllipse(QPointF(center, center), r, r);
    tp.end();

    QBrush brush(tile);
    cache.insert(key, brush);
    return brush;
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
    const double minTailWorld = isCalligraphy(stroke) ? 24.0 : 10.0;
    const double kTail = std::max(minTailWorld, 30.0 / z);
    const double kChunk = std::max(6.0, 40.0 / z);
    if (!eligible(stroke) || pixels.isEmpty())
        return;

    const bool stale = m_frozenPoint >= 0
        && (m_frozenPoint >= stroke.points.size() || layer.size() != pixels || vp.x != m_vp.x
            || vp.y != m_vp.y || vp.zoom != m_vp.zoom || layer.devicePixelRatio() != dpr);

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
                               const QRect& dirty) const {
    if (layer.isNull() || dirty.isEmpty())
        return;
    const double dpr = m_dpr;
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

void VelocityGaussianStabilizer::reset() {
    m_recent.clear();
}

void VelocityGaussianStabilizer::setStrength(double s) {
    m_strength = isFinite(s) ? std::clamp(s, 0.0, 1.0) : 0.0;
    reset();
}

StrokePoint VelocityGaussianStabilizer::filter(const StrokePoint& point) {
    StrokePoint out = point;
    const double pressure = isFinite(point.pressure) ? std::clamp(point.pressure, 0.0, 1.0) : 0.5;
    out.pressure = pressure; // sin EMA: el suavizado centrado (sin retraso) lo hace InkSmoother
    if (!isFinite(out.tiltX))
        out.tiltX = 0.0;
    if (!isFinite(out.tiltY))
        out.tiltY = 0.0;
    if (!isFinite(point.x) || !isFinite(point.y)) {
        if (!m_recent.isEmpty()) {
            out.x = m_recent.back().x;
            out.y = m_recent.back().y;
        } else {
            out.x = isFinite(point.x) ? point.x : 0.0;
            out.y = isFinite(point.y) ? point.y : 0.0;
        }
        return out;
    }
    if (m_strength == 0.0)
        return out;
    m_recent.append(out);
    while (m_recent.size() > 5)
        m_recent.removeFirst();
    if (m_recent.size() < 2)
        return out;
    const auto& prev = m_recent[m_recent.size() - 2];
    const double dt = std::max(1.0, double(point.timestampMs - prev.timestampMs));
    const double rawVelocity = length(pos(out) - pos(prev)) / dt;
    const double velocity = isFinite(rawVelocity) ? rawVelocity : 0.0;
    // At handwriting speed the window collapses to the current sample. A bounded
    // time window avoids the accumulating phase lag that closes small cursive loops.
    const double sigma = std::max(0.05, 3.0 * m_strength * std::exp(-velocity * velocity / 0.09));
    double sum = 0.0;
    double x = 0.0;
    double y = 0.0;
    for (qsizetype i = 0; i < m_recent.size(); ++i) {
        const auto& p = m_recent[i];
        const double sampleAge = double(m_recent.size() - 1 - i);
        const double elapsedMs = double(point.timestampMs - p.timestampMs);
        const double age = std::max(sampleAge, elapsedMs);
        const double w = std::exp(-0.5 * age * age / (sigma * sigma));
        x += p.x * w;
        y += p.y * w;
        sum += w;
    }
    if (sum > 0.0 && isFinite(x) && isFinite(y) && isFinite(sum)) {
        out.x = x / sum;
        out.y = y / sum;
    }
    return out;
}

QRectF computeBounds(const QVector<StrokePoint>& points, double padding) {
    if (points.isEmpty())
        return {};
    double l = points.front().x;
    double r = l;
    double t = points.front().y;
    double b = t;
    for (const auto& p : points) {
        l = std::min(l, p.x);
        r = std::max(r, p.x);
        t = std::min(t, p.y);
        b = std::max(b, p.y);
    }
    padding = std::max(0.0, padding);
    return QRectF(QPointF(l - padding, t - padding), QPointF(r + padding, b + padding));
}

static double strokeHitPad(const Stroke& stroke) {
    if (stroke.tool == ToolType::Pen && stroke.tipStyle == 2)
        return 0.75;
    if (stroke.tool == ToolType::Pen && stroke.tipStyle == 3)
        return 0.80;
    return 0.7;
}

bool hitTestStroke(const Stroke& stroke, const QPointF& p, double radius) {
    if (stroke.points.isEmpty())
        return false;
    radius = std::max(0.0, radius) + std::max(0.0, stroke.size) * strokeHitPad(stroke);
    const QRectF bounds = stroke.bounds.isEmpty() ? computeBounds(stroke.points) : stroke.bounds;
    if (!bounds.adjusted(-radius, -radius, radius, radius).contains(p))
        return false;
    if (stroke.points.size() == 1)
        return distanceSquared(p, pos(stroke.points[0]), pos(stroke.points[0])) <= radius * radius;
    if (isStraightHighlighter(stroke))
        return distanceSquared(p, pos(stroke.points.front()), pos(stroke.points.back())) <= radius * radius;
    for (qsizetype i = 1; i < stroke.points.size(); ++i) {
        if (distanceSquared(p, pos(stroke.points[i - 1]), pos(stroke.points[i])) <= radius * radius)
            return true;
    }
    return false;
}

std::optional<QVector<Stroke>> eraseStrokePartially(const Stroke& stroke, const QPointF& center,
                                                    double radius) {
    if (!hitTestStroke(stroke, center, radius))
        return std::nullopt;
    QVector<Stroke> result;
    if (stroke.points.size() == 1)
        return result;
    const double pad = strokeHitPad(stroke);
    const double r = std::max(0.0, radius) + std::max(0.0, stroke.size) * pad;
    QVector<StrokePoint> current;
    bool touched = false;
    auto flush = [&] {
        if (current.size() < 2) {
            current.clear();
            return;
        }
        Stroke s = stroke;
        s.id = freshId();
        s.points = current;
        s.bounds = computeBounds(s.points, s.size * pad);
        s.cachedPath = QPainterPath{};
        s.cachedOrigin = QPointF{};
        s.cachedShapeHash = 0;
        result.append(s);
        current.clear();
    };
    auto append = [&](const StrokePoint& p) {
        if (current.isEmpty() || length(pos(p) - pos(current.back())) > 1e-8)
            current.append(p);
    };
    auto processSegment = [&](const StrokePoint& a, const StrokePoint& b) {
        const QPointF d = pos(b) - pos(a);
        const QPointF f = pos(a) - center;
        const double aa = dot(d, d);
        const double bb = 2.0 * dot(f, d);
        const double cc = dot(f, f) - r * r;
        if (aa < 1e-16) {
            if (cc <= 0.0) {
                touched = true;
                flush();
            } else {
                append(a);
                append(b);
            }
            return;
        }
        const double disc = bb * bb - 4.0 * aa * cc;
        if (disc < 0.0) {
            append(a);
            append(b);
            return;
        }
        const double sqrtDisc = std::sqrt(disc);
        const double lo = std::max(0.0, (-bb - sqrtDisc) / (2.0 * aa));
        const double hi = std::min(1.0, (-bb + sqrtDisc) / (2.0 * aa));
        if (hi - lo < 1e-10 || hi < 0.0 || lo > 1.0) {
            append(a);
            append(b);
            return;
        }
        touched = true;
        if (lo > 0.0) {
            append(a);
            append(mix(a, b, lo));
        }
        flush();
        if (hi < 1.0) {
            append(mix(a, b, hi));
            append(b);
        }
    };

    if (isStraightHighlighter(stroke)) {
        processSegment(stroke.points.front(), stroke.points.back());
    } else {
        for (qsizetype i = 1; i < stroke.points.size(); ++i)
            processSegment(stroke.points[i - 1], stroke.points[i]);
    }
    flush();
    if (!touched)
        return std::nullopt;
    return result;
}

void drawStroke(QPainter& painter, const Stroke& stroke, bool lightBackground) {
    if (stroke.points.isEmpty() || stroke.tool == ToolType::Eraser || stroke.tool == ToolType::Hand)
        return;
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    const bool multiplyHl = (stroke.tool == ToolType::Highlighter && lightBackground);
    painter.setCompositionMode(multiplyHl ? QPainter::CompositionMode_Multiply
                                          : QPainter::CompositionMode_SourceOver);
    const double tipBaseOp = strokeBaseOpacity(stroke);
    const double baseOp = (stroke.tool == ToolType::Highlighter
                               ? (stroke.opacity >= 0.99 ? 0.24 : 1.0)
                               : tipBaseOp);
    painter.setOpacity(std::clamp(stroke.opacity, 0.0, 1.0) * baseOp);
    const double size = std::max(0.01, stroke.size);
    if ((stroke.tool == ToolType::Pen || stroke.tool == ToolType::Ballpoint)
        && stroke.linePattern == LinePattern::Solid) {
        drawLiquidInk(painter, stroke);
    } else {
        const Qt::PenCapStyle cap = (stroke.tool == ToolType::Highlighter
                                     && (stroke.tipStyle == 0 || stroke.tipStyle == 2))
                                        ? Qt::FlatCap
                                        : Qt::RoundCap;
        QPen pen(stroke.color, size, Qt::SolidLine, cap, Qt::RoundJoin);
        if (stroke.linePattern == LinePattern::Dashed)
            pen.setDashPattern({4.0, 2.5});
        if (stroke.linePattern == LinePattern::Dotted)
            pen.setDashPattern({0.01, 2.2});
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        if (stroke.points.size() == 1)
            painter.drawPoint(pos(stroke.points.front()));
        else if (isStraightHighlighter(stroke))
            painter.drawLine(pos(stroke.points.front()), pos(stroke.points.back()));
        else
            painter.drawPath(cachedCurvePath(stroke));
        if (stroke.linePattern == LinePattern::Arrow || stroke.linePattern == LinePattern::DoubleArrow) {
            const auto& p = stroke.points;
            qsizetype last = p.size() - 2;
            while (last >= 0 && length(pos(p.back()) - pos(p[last])) < 1e-6)
                --last;
            if (last >= 0)
                arrowHead(painter, pos(p.back()), pos(p[last]), size, stroke.color);
            if (stroke.linePattern == LinePattern::DoubleArrow) {
                qsizetype first = 1;
                while (first < p.size() && length(pos(p.front()) - pos(p[first])) < 1e-6)
                    ++first;
                if (first < p.size())
                    arrowHead(painter, pos(p.front()), pos(p[first]), size, stroke.color);
            }
        }
    }
    painter.restore();
}

void drawBackgroundTemplate(QPainter& painter, BackgroundTemplate tpl, const ThemeConfig& theme,
                            const Viewport& vp, const QRectF& rect, double templateScale,
                            const QRectF& sheetRect) {
    if (tpl == BackgroundTemplate::Blank || !isFinite(vp.zoom) || !(vp.zoom > 0.0) || rect.isEmpty()
        || !isFinite(rect.left()) || !isFinite(rect.top())
        || !isFinite(rect.width()) || !isFinite(rect.height())) {
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    const double clampedScale = isFinite(templateScale) ? templateScale : 1.0;
    double step = std::clamp(32.0 * clampedScale, 12.0, 96.0);
    while (step * vp.zoom < 16.0)
        step *= 2.0;

    const double w = rect.width();
    const double h = rect.height();
    auto estimatePrimitives = [&](double candidateStep) -> double {
        const double cols = w / candidateStep + 1.0;
        const double rows = h / candidateStep + 1.0;
        switch (tpl) {
        case BackgroundTemplate::Dots:
            return cols * rows;
        case BackgroundTemplate::Engineering: {
            const double minor = candidateStep * 0.5;
            double count = (w / (minor * 5.0) + 1.0) + (h / (minor * 5.0) + 1.0);
            if (minor * vp.zoom >= 8.0)
                count += (w / minor + 1.0) + (h / minor + 1.0);
            return count;
        }
        case BackgroundTemplate::Isometric: {
            const double dx = candidateStep * 0.86602540378;
            const double slope = 0.57735026919;
            const double diagSpan = h + slope * w;
            return (w / dx + 2.0) + 2.0 * (diagSpan / candidateStep + 2.0);
        }
        case BackgroundTemplate::Grid:
        case BackgroundTemplate::TwoColumn:
            return cols + rows;
        case BackgroundTemplate::Ruled:
        case BackgroundTemplate::Cornell:
        case BackgroundTemplate::School:
            return rows;
        case BackgroundTemplate::Blank:
            return 0.0;
        }
        return cols + rows;
    };
    constexpr double kMaxTemplatePrimitives = 60000.0;
    while (estimatePrimitives(step) > kMaxTemplatePrimitives && isFinite(step * 2.0))
        step *= 2.0;

    QColor color = theme.patternColor;
    if ((tpl == BackgroundTemplate::Ruled || tpl == BackgroundTemplate::School)
        && theme.id == ThemeId::PaperLight) {
        color = QColor(137, 181, 231, 150);
    }
    QPen pen(color);
    pen.setCosmetic(true);
    pen.setWidthF(1.0);
    painter.setPen(pen);
    const double left = std::floor(rect.left() / step) * step;
    const double top = std::floor(rect.top() / step) * step;
    const QColor marginColor = theme.isDark ? QColor(248, 113, 113, 95) : QColor(220, 38, 38, 105);

    if (tpl == BackgroundTemplate::Dots) {
        const auto* engine = painter.paintEngine();
        if (engine && engine->type() == QPaintEngine::Raster) {
            const double dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
            const int tilePx = std::clamp(int(std::lround(step * vp.zoom * dpr)), 16, 256);
            const double dotRadiusPx = std::max(0.8, 1.0 * (double(tilePx) / std::max(1e-6, step * vp.zoom)));
            QBrush brush = cachedDotTileBrush(tilePx, color, dotRadiusPx);
            QTransform bt;
            bt.scale(step / double(tilePx), step / double(tilePx));
            bt.translate(-tilePx * 0.5, -tilePx * 0.5);
            brush.setTransform(bt);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.fillRect(rect, brush);
        } else {
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            const double radius = 1.0 / vp.zoom;
            for (double x = left; x <= rect.right(); x += step) {
                for (double y = top; y <= rect.bottom(); y += step)
                    painter.drawEllipse(QPointF(x, y), radius, radius);
            }
        }
    } else if (tpl == BackgroundTemplate::Engineering) {
        const double minor = step * 0.5;
        if (minor * vp.zoom >= 8.0) {
            QColor minorCol = color;
            minorCol.setAlpha(std::max(10, int(color.alpha() * 0.5)));
            QPen minorPen(minorCol);
            minorPen.setCosmetic(true);
            minorPen.setWidthF(1.0);
            painter.setPen(minorPen);
            const double mLeft = std::floor(rect.left() / minor) * minor;
            const double mTop = std::floor(rect.top() / minor) * minor;
            for (double y = mTop; y <= rect.bottom(); y += minor)
                painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
            for (double x = mLeft; x <= rect.right(); x += minor)
                painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        }
        const double major = minor * 5.0;
        QColor majorCol = color;
        majorCol.setAlpha(std::min(255, int(color.alpha() * 2.1 + 18)));
        QPen majorPen(majorCol);
        majorPen.setCosmetic(true);
        majorPen.setWidthF(1.3);
        painter.setPen(majorPen);
        const double jLeft = std::floor(rect.left() / major) * major;
        const double jTop = std::floor(rect.top() / major) * major;
        for (double y = jTop; y <= rect.bottom(); y += major)
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        for (double x = jLeft; x <= rect.right(); x += major)
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    } else if (tpl == BackgroundTemplate::Isometric) {
        painter.setClipRect(rect, Qt::IntersectClip);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const double dx = step * 0.86602540378;
        const double slope = 0.57735026919; // tan(30°)
        const double vLeft = std::floor(rect.left() / dx) * dx;
        for (double x = vLeft; x <= rect.right() + 1.0; x += dx)
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        const double cMin1 = std::floor((rect.top() - slope * rect.right()) / step) * step;
        const double cMax1 = std::ceil((rect.bottom() - slope * rect.left()) / step) * step;
        for (double c = cMin1; c <= cMax1; c += step)
            painter.drawLine(QPointF(rect.left(), slope * rect.left() + c),
                             QPointF(rect.right(), slope * rect.right() + c));
        const double cMin2 = std::floor((rect.top() + slope * rect.left()) / step) * step;
        const double cMax2 = std::ceil((rect.bottom() + slope * rect.right()) / step) * step;
        for (double c = cMin2; c <= cMax2; c += step)
            painter.drawLine(QPointF(rect.left(), -slope * rect.left() + c),
                             QPointF(rect.right(), -slope * rect.right() + c));
    } else if (tpl == BackgroundTemplate::Cornell) {
        const bool hasSheet = !sheetRect.isEmpty();
        const double cueX = hasSheet ? (sheetRect.left() + sheetRect.width() * 0.27) : 240.0;
        const double topY = hasSheet ? (sheetRect.top() + sheetRect.height() * 0.11) : 88.0;
        const double botY = hasSheet ? (sheetRect.bottom() - sheetRect.height() * 0.14) : 680.0;
        for (double y = top; y <= rect.bottom(); y += step) {
            if (y > topY && y < botY)
                painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        }
        QPen divPen(marginColor);
        divPen.setCosmetic(true);
        divPen.setWidthF(1.3);
        painter.setPen(divPen);
        if (cueX >= rect.left() && cueX <= rect.right()) {
            const double yA = std::max(rect.top(), topY);
            const double yB = std::min(rect.bottom(), botY);
            if (yB > yA)
                painter.drawLine(QPointF(cueX, yA), QPointF(cueX, yB));
        }
        if (topY >= rect.top() && topY <= rect.bottom())
            painter.drawLine(QPointF(rect.left(), topY), QPointF(rect.right(), topY));
        if (botY >= rect.top() && botY <= rect.bottom())
            painter.drawLine(QPointF(rect.left(), botY), QPointF(rect.right(), botY));
    } else if (tpl == BackgroundTemplate::TwoColumn) {
        QColor gridCol = color;
        gridCol.setAlpha(std::max(8, int(color.alpha() * 0.65)));
        QPen gridPen(gridCol);
        gridPen.setCosmetic(true);
        gridPen.setWidthF(1.0);
        painter.setPen(gridPen);
        for (double y = top; y <= rect.bottom(); y += step)
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        for (double x = left; x <= rect.right(); x += step)
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        const double midX = !sheetRect.isEmpty() ? sheetRect.center().x() : 640.0;
        if (midX >= rect.left() && midX <= rect.right()) {
            QColor divCol = theme.accent;
            divCol.setAlpha(theme.isDark ? 120 : 110);
            QPen divPen(divCol);
            divPen.setCosmetic(true);
            divPen.setWidthF(1.5);
            divPen.setStyle(Qt::DashLine);
            painter.setPen(divPen);
            painter.drawLine(QPointF(midX, rect.top()), QPointF(midX, rect.bottom()));
        }
    } else if (tpl == BackgroundTemplate::School) {
        const bool hasSheet = !sheetRect.isEmpty();
        const double marginX = hasSheet ? (sheetRect.left() + sheetRect.width() * 0.13) : 140.0;
        const double headerY = hasSheet ? (sheetRect.top() + sheetRect.height() * 0.10) : 88.0;
        for (double y = top; y <= rect.bottom(); y += step) {
            if (y > headerY + 6.0)
                painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        }
        QPen marginPen(marginColor);
        marginPen.setCosmetic(true);
        marginPen.setWidthF(1.3);
        painter.setPen(marginPen);
        if (marginX >= rect.left() && marginX <= rect.right())
            painter.drawLine(QPointF(marginX, rect.top()), QPointF(marginX, rect.bottom()));
        if (headerY >= rect.top() && headerY <= rect.bottom()) {
            painter.drawLine(QPointF(rect.left(), headerY), QPointF(rect.right(), headerY));
            const double secondY = headerY + 4.0 / std::max(0.4, vp.zoom);
            painter.drawLine(QPointF(rect.left(), secondY), QPointF(rect.right(), secondY));
        }
    } else {
        for (double y = top; y <= rect.bottom(); y += step)
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        if (tpl == BackgroundTemplate::Grid) {
            for (double x = left; x <= rect.right(); x += step)
                painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        }
    }
    painter.restore();
}

double inkPressureFactor(double pressure, PressureProfile profile) {
    const double s = (profile == PressureProfile::Light)
                         ? 0.35
                         : (profile == PressureProfile::Firm ? 0.85 : 0.50); // Normal y Custom: 0.50
    return pressureMix(0.95, 0.20 + 1.18 * std::clamp(pressure, 0.0, 1.0), s);
}

} // namespace finily
