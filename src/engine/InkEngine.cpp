#include "InkEngine.h"
#include "InkInternal.h"

#include "core/Utils.h"

#include <clipper2/clipper.h>

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QPaintDevice>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>

#include <QSemaphore>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <numbers>

namespace finily {

int strokeDetailBucket(double zoom) {
    return std::clamp(int(std::floor(std::log2(std::clamp(zoom, 0.125, 32.0)) * 2.0)) + 6, 0, 16);
}

namespace {

using namespace ink_detail;

double dot(QPointF a, QPointF b) {
    return a.x() * b.x() + a.y() * b.y();
}

bool isStraightHighlighter(const Stroke& stroke) {
    return stroke.tool == ToolType::Highlighter
        && stroke.tipStyle == 2
        && stroke.contours.isEmpty()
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

} // namespace

namespace ink_detail {
QPainterPath curveRange(const QVector<StrokePoint>& points, qsizetype fromIdx, qsizetype toIdx) {
    QPainterPath path;
    if (points.isEmpty())
        return path;
    fromIdx = std::clamp<qsizetype>(fromIdx, 0, points.size() - 1);
    toIdx = std::clamp<qsizetype>(toIdx, fromIdx, points.size() - 1);
    path.moveTo(pos(points[fromIdx]));
    for (qsizetype i = fromIdx; i < toIdx; ++i) {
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

} // namespace ink_detail

namespace {
QPainterPath curve(const QVector<StrokePoint>& points) {
    return curveRange(points, 0, points.size() - 1);
}

constexpr double kOutlineTolerance = 0.02; // en unidades de la hoja: 0,16 px a 8 aumentos
constexpr int kOutlineDecimals = 3;

void addContour(QPainterPath& path, const Clipper2Lib::PathD& contour) {
    QPolygonF polygon;
    polygon.reserve(qsizetype(contour.size()));
    for (const auto& p : contour)
        polygon.append({p.x, p.y});
    path.addPolygon(polygon);
    path.closeSubpath();
}

// Área que cubre un resaltado. Rellenarla cuesta decenas de veces menos que pasar una pluma ancha por
// cientos de puntos, y no hay que rehacerla al cambiar el zoom.
QPainterPath highlightOutline(const Stroke& stroke) {
    using namespace Clipper2Lib;
    QPainterPath out;
    if (!stroke.contours.isEmpty()) {
        for (qsizetype c = 0; c < stroke.contours.size(); ++c) {
            const qsizetype end = c + 1 < stroke.contours.size() ? stroke.contours[c + 1] : stroke.points.size();
            PathD contour;
            for (qsizetype i = stroke.contours[c]; i < end; ++i)
                contour.emplace_back(stroke.points[i].x, stroke.points[i].y);
            addContour(out, contour);
        }
        return out;
    }
    PathD spine;
    if (isStraightHighlighter(stroke)) {
        spine = {{stroke.points.front().x, stroke.points.front().y}, {stroke.points.back().x, stroke.points.back().y}};
    } else {
        constexpr double kFlatten = 16.0; // Qt aplana las curvas pensando en píxeles
        const QTransform zoom = QTransform::fromScale(kFlatten, kFlatten);
        const auto lines = curve(stroke.points).toSubpathPolygons(zoom);
        if (!lines.isEmpty())
            for (const QPointF& p : lines.first())
                if (std::abs(p.x()) < 1e9 && std::abs(p.y()) < 1e9) // descarta también NaN; Clipper usa enteros
                    spine.emplace_back(p.x() / kFlatten, p.y() / kFlatten);
        spine = RamerDouglasPeucker(spine, kOutlineTolerance);
    }
    // El lápiz apoyado sin moverse repite el punto y Qt devuelve un recorrido vacío, con el que Clipper
    // se cae: es un punto redondo.
    if (spine.empty()) {
        const QPointF at = pos(stroke.points.front());
        if (std::abs(at.x()) < 1e9 && std::abs(at.y()) < 1e9)
            out.addEllipse(at, stroke.size / 2.0, stroke.size / 2.0);
        return out;
    }
    const double radius = std::max(0.01, stroke.size) / 2.0;
    const auto inflate = [&](const PathD& path, EndType cap) {
        return InflatePaths(PathsD{path}, radius, JoinType::Round, cap, 2.0, kOutlineDecimals, kOutlineTolerance);
    };
    PathsD area;
    constexpr size_t kChunk = 32; // por tramos: un garabato repasado sobre sí mismo cuesta 8 veces menos
    if (stroke.tipStyle != 1 || spine.size() <= kChunk + 1) {
        area = inflate(spine, stroke.tipStyle == 1 ? EndType::Round : EndType::Butt);
    } else {
        for (size_t i = 0; i + 1 < spine.size(); i += kChunk) {
            const PathD part(spine.begin() + std::ptrdiff_t(i),
                             spine.begin() + std::ptrdiff_t(std::min(spine.size(), i + kChunk + 1)));
            for (PathD& contour : inflate(part, EndType::Round))
                area.push_back(std::move(contour));
        }
        area = Union(area, FillRule::NonZero, kOutlineDecimals);
    }
    for (const PathD& contour : SimplifyPaths(area, kOutlineTolerance / 2.0))
        addContour(out, contour);
    return out;
}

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

constexpr double kPencilTiltOpacityLoss = 0.45; // opacidad x(1 - 0.45) con inclinación total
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

} // namespace

namespace ink_detail {
double calibratedPressure(double raw) {
    const double p = std::clamp((raw - 0.02) / 0.85, 0.0, 1.0);
    return std::pow(p, 0.75);
}

} // namespace ink_detail

namespace {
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

// Respuesta de presión calibrada: curva en S (30%) para un contraste expresivo y natural.
double vividPressure(double pc) {
    pc = std::clamp(pc, 0.0, 1.0);
    return std::lerp(pc, pc * pc * (3.0 - 2.0 * pc), 0.30);
}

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

} // namespace

namespace ink_detail {
LiquidShape liquidShapeRange(const Stroke& stroke, qsizetype startPoint,
                             double prefixDistance, double minRadius,
                             const QVector<StrokePoint>* extra,
                             double pixelScale) {
    const auto samples = sampledWindow(stroke, startPoint, extra, pixelScale);
    if (samples.isEmpty())
        return {};
    QVector<double> distances(samples.size(), 0.0);
    QVector<double> radii(samples.size(), 0.0);
    distances[0] = prefixDistance;
    for (qsizetype i = 1; i < samples.size(); ++i)
        distances[i] = distances[i - 1] + length(pos(samples[i].point) - pos(samples[i - 1].point));
    const double total = distances.back();
    const double taperLength = std::min(stroke.size * 2.0, total * 0.30);
    const bool fluid = stroke.fluid && stroke.hasHardwarePressure && stroke.tool == ToolType::Pen
        && stroke.tipStyle == int(PenTip::Fountain);
    const bool hasFlickTail = (!fluid && stroke.hasHardwarePressure
                               && stroke.tool == ToolType::Pen
                               && stroke.tipStyle == int(PenTip::Fountain)
                               && stroke.points.size() >= 6
                               && stroke.points.back().pressure <= 0.02);
    const double tailZone = std::min(stroke.size * 3.5, total * 0.24);
    for (qsizetype i = 0; i < samples.size(); ++i) {
        const auto& sample = samples[i];
        const double fast = sample.speed / (sample.speed + 0.7);
        double factor = 0.84;
        if (stroke.tool == ToolType::Ballpoint || stroke.tipStyle == int(PenTip::Ballpoint)) {
            // Bolígrafo: trazo firme y limpio con leve respuesta orgánica a la presión (sin puntas romas).
            if (stroke.hasHardwarePressure) {
                const double rawP = std::clamp(
                    profiledPressure(sample.point.pressure, stroke.pressureProfile, stroke.pressureCurve),
                    0.0, 1.0);
                const double dynamic = 0.64 + 0.34 * std::pow(rawP, 0.85);
                factor = pressureMix(0.86, dynamic,
                                     std::clamp(stroke.pressureSensitivity, 0.0, 1.0) * 0.65);
            } else {
                factor = 0.86;
            }
            const double ballTaper = std::min(stroke.size * 0.65, total * 0.08);
            if (ballTaper > 1e-6) {
                const double edgeDist = std::min(distances[i], total - distances[i]);
                const double t = std::clamp(edgeDist / ballTaper, 0.0, 1.0);
                factor *= 0.86 + 0.14 * t * t * (3.0 - 2.0 * t);
            }
        } else if (stroke.tipStyle == int(PenTip::Pencil)) {
            // Lápiz grafito: sensible a presión calibrada e inclinación (tilt).
            const double p = stroke.hasHardwarePressure ? profiledPressure(sample.point.pressure, stroke.pressureProfile, stroke.pressureCurve) : 0.62;
            // Inclinación (ya suavizada como la presión): solo ensancha al tumbar claramente (> 42°),
            // manteniendo trazos nítidos en ángulos normales de escritura (30°–42°).
            const double tilt = std::hypot(sample.point.tiltX, sample.point.tiltY);
            const double tiltBoost = 1.0 + 1.15 * tiltSmooth01((tilt - 42.0) / 30.0);
            const double pFactor = stroke.hasHardwarePressure
                                       ? pressureMix(0.88, 0.50 + 0.68 * vividPressure(p), stroke.pressureSensitivity)
                                       : 0.88;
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
                                       ? pressureMix(0.92, 0.54 + 0.64 * p, stroke.pressureSensitivity)
                                       : 0.92;
            const double speedMul = stroke.hasHardwarePressure ? (1.0 - 0.12 * fast) : 1.0;
            factor = pFactor * speedMul * tiltBoost * (1.0 + 0.13 * edgeNoise);
            if (taperLength > 1e-6) {
                const double edgeDist = std::min(distances[i], total - distances[i]);
                const double t = std::clamp(edgeDist / taperLength, 0.0, 1.0);
                factor *= 0.55 + 0.45 * t * t * (3.0 - 2.0 * t);
            }
        } else if (fluid) {
            // Pluma: grosor proporcional a la presión, sin remates añadidos. Con la presión habitual
            // (~0.70) sale el grosor elegido; «Suave» y «Firme» acercan o alejan el contraste.
            const double p = stroke.pressureProfile == PressureProfile::Custom
                ? applyPressureCurve(sample.point.pressure, stroke.pressureCurve)
                : sample.point.pressure;
            const double direct = 1.40 * std::clamp(p, 0.20, 1.0);
            const double contrast = std::clamp(stroke.pressureSensitivity, 0.0, 1.0) / kPressurePresetValues[1];
            factor = std::max(0.12, std::lerp(0.98, direct, contrast));
        } else {
            // Pluma anterior (apuntes ya guardados y ratón): respuesta natural estilo OpenBoard —
            // fluida en presiones medias y afilada de verdad al apoyar/soltar suave.
            if (stroke.hasHardwarePressure) {
                const double rawLinear = std::clamp((sample.point.pressure - 0.02) / 0.84, 0.0, 1.0);
                double pNorm = rawLinear;
                if (stroke.pressureProfile == PressureProfile::Custom)
                    pNorm = applyPressureCurve(sample.point.pressure, stroke.pressureCurve);
                else if (stroke.pressureProfile == PressureProfile::Normal)
                    pNorm = std::pow(rawLinear, 1.25);
                else if (stroke.pressureProfile == PressureProfile::Firm)
                    pNorm = std::pow(rawLinear, 1.50);
                const double curved = 1.0 - std::pow(1.0 - pNorm, 1.80);
                const double speedFactor = 1.0 - 0.05 * fast;
                const double dynamic = 0.16 + 0.92 * curved;
                const double effSens = std::min(1.0, std::clamp(stroke.pressureSensitivity, 0.0, 1.0) * 1.10);
                factor = pressureMix(0.90, dynamic, effSens) * speedFactor;
            } else {
                factor = 0.90;
            }
            const double entryTaper = std::min(stroke.size * 0.80, total * 0.10);
            const double exitTaper = std::min(stroke.size * 1.10, total * 0.14);
            double profileMul = 1.0;
            if (entryTaper > 1e-6) {
                const double ts = std::clamp(distances[i] / entryTaper, 0.0, 1.0);
                profileMul = std::min(profileMul, 0.80 + 0.20 * ts * ts * (3.0 - 2.0 * ts));
            }
            if (exitTaper > 1e-6) {
                const double te = std::clamp((total - distances[i]) / exitTaper, 0.0, 1.0);
                profileMul = std::min(profileMul, 0.62 + 0.38 * te * te * (3.0 - 2.0 * te));
            }
            factor *= profileMul;
            if (hasFlickTail && (total - distances[i]) <= tailZone && sample.point.pressure < 0.22) {
                factor *= std::clamp(sample.point.pressure / 0.22, 0.08, 1.0);
            }
        }
        if (stroke.downstrokeContrast
            && stroke.tool == ToolType::Pen
            && stroke.tipStyle != int(PenTip::Ballpoint)
            && stroke.tipStyle != int(PenTip::Calligraphy)
            && stroke.tipStyle != int(PenTip::Chalk)
            && samples.size() >= 2) {
            const auto& pA = samples[std::max<qsizetype>(0, i - 1)].point;
            const auto& pB = samples[std::min<qsizetype>(samples.size() - 1, i + 1)].point;
            const double dx = pB.x - pA.x;
            const double dy = pB.y - pA.y;
            const double len = std::hypot(dx, dy);
            if (len > 1e-6) {
                constexpr double kAxisX = -0.374606593415912;
                constexpr double kAxisY = 0.9271838545667874;
                const double proj = (dx * kAxisX + dy * kAxisY) / len; // +1 bajando natural, -1 subiendo natural
                factor *= (proj >= 0.0) ? (1.0 + 0.22 * proj) : (1.0 + 0.16 * proj);
            }
        }
        if (fluid)
            factor = std::min(factor, 1.36); // dentro de strokeBoundsPadding
        radii[i] = std::max(0.0005, stroke.size * factor / 2.0);
    }
    // Suavizado gaussiano invariante al zoom (en unidades de mundo) para quitar el temblor
    // de presión/velocidad sin depender de la densidad de subdivisión por pixelScale.
    if (radii.size() > 2) {
        const bool isChalk = (stroke.tool == ToolType::Pen && stroke.tipStyle == int(PenTip::Chalk));
        const double sigma = isChalk ? std::clamp(stroke.size * 0.25, 0.2, 0.75)
                                     : std::clamp(stroke.size * 0.65, 0.24, 2.5);
        const double cutoff = sigma * 2.4;
        const double invTwoSigmaSq = 0.5 / (sigma * sigma);
        constexpr qsizetype kMaxHalfSteps = 96;
        const qsizetype n = radii.size();
        QVector<double> smoothed(n, 0.0);
        smoothed[0] = radii[0];
        smoothed[n - 1] = radii[n - 1];
        for (qsizetype i = 1; i + 1 < n; ++i) {
            const double di = distances[i];
            // Pluma: la ventana se cierra hacia los extremos. Si no, el grosor salta entre la punta (sin
            // suavizar) y su vecina, y se ve una bolita.
            const double maxD = fluid ? std::min({cutoff, di, total - di}) : cutoff;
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
        if (hasFlickTail && (total - distances[i]) <= tailZone && samples[i].point.pressure < 0.22)
            localMin = minRadius * 0.22;
        radii[i] = std::max(radii[i], localMin);
    }
    return {samples, distances, radii, {}, {}};
}

} // namespace ink_detail

namespace {
LiquidShape liquidShape(const Stroke& stroke, double minRadius, double pixelScale = 1.0) {
    return liquidShapeRange(stroke, 0, 0.0, minRadius, nullptr, pixelScale);
}

// Misma silueta que liquidEnvelope, pero como "cinta": un solo contorno por tramo suave
// (borde izquierdo hacia delante, derecho de vuelta) en vez de un disco + trapecio por
// muestra. Rellenar cientos de figuras superpuestas es lo caro; una cinta tiene ~2 bordes
// por línea de barrido. Donde la cinta no es fiable (giro brusco, borde interior que se
// pliega, disco contenido en otro) se corta y se ponen discos/trapecios como antes.
} // namespace

namespace ink_detail {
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

} // namespace ink_detail

namespace {
// Geometría de la plumilla itálica por muestra. Con startPoint/prefixDistance/extra se calcula
// solo una ventana del trazo (mismos valores que el trazo completo salvo el contexto inicial).
} // namespace

namespace ink_detail {
LiquidShape calligraphyShapeRange(const Stroke& stroke, double pixelScale, qsizetype startPoint,
                                  double prefixDistance,
                                  const QVector<StrokePoint>* extra) {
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
    const double baseBroad = std::max(minWorld * 2.2, stroke.size * 0.60);
    const double baseThin = std::max(minWorld * 0.65, stroke.size * 0.13);

    auto smoothstep = [](double t) {
        t = std::clamp(t, 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    const double fastExit = std::clamp((endSpeed - 0.30) / 1.0, 0.0, 1.0);
    const double entryLen = std::min(std::max(stroke.size * 0.9, 0.5), total * 0.12);
    const double exitLen = std::min(std::max(stroke.size * (2.4 + 1.2 * fastExit), 1.2),
                                    total * (0.28 + 0.08 * fastExit));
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
QPainterPath calligraphyPath(const LiquidShape& shape, qsizetype first, qsizetype last) {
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

} // namespace ink_detail

namespace {
QPainterPath calligraphyRibbon(const Stroke& stroke, double pixelScale) {
    return calligraphyPath(calligraphyShapeRange(stroke, pixelScale));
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
    mixInt(quint64(s.downstrokeContrast));
    mixInt(quint64(s.fluid));
    mixInt(safeRound(s.size * 1000.0));
    mixInt(quint64(s.points.size()));
    for (const int start : s.contours)
        mixInt(quint64(start));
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

// Polvo de tiza: motas diminutas deterministas alrededor del borde de la cinta. Cada mota se
// ancla a un "cubo" de distancia absoluta a lo largo del trazo (distances[] ya incluye el
// prefijo de la ventana), su posición se interpola entre las muestras vecinas y su aspecto
// sale de un hash del cubo; no depende del índice de muestra ni de la ventana. Así el polvo
// de las muestras (first, last] es idéntico al generado con el trazo completo, y congelar por
// trozos coincide con el dibujo final. Solo usa las muestras i-1 e i.
} // namespace

namespace ink_detail {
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

} // namespace ink_detail

namespace {
QPainterPath cachedLiquidPath(const Stroke& stroke, double zoom) {
    const bool isCalligraphy = (stroke.tool == ToolType::Pen && stroke.tipStyle == int(PenTip::Calligraphy));
    const int detailBucket = strokeDetailBucket(zoom);
    const double bucketZoom = std::pow(2.0, double(detailBucket - 6) * 0.5);
    const double minRad = screenMinRadius(bucketZoom);
    quint64 h = computeRelativeStrokeHash(stroke);
    h ^= (quint64(detailBucket) + 1ULL) * 0x517cc1b727220a95ULL + 0x9e3779b97f4a7c15ULL;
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
        stroke.cachedPath = calligraphyRibbon(stroke, bucketZoom);
    } else {
        const auto shape = liquidShape(stroke, minRad, bucketZoom);
        stroke.cachedPath = liquidRibbon(shape, bucketZoom);
    }
    stroke.cachedOrigin = origin;
    stroke.cachedShapeHash = h;
    return stroke.cachedPath;
}

// Recorrido del trazo; en el resaltador continuo, el área que cubre.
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
    stroke.cachedPath = canTrimHighlight(stroke) ? highlightOutline(stroke) : curve(stroke.points);
    stroke.cachedOrigin = origin;
    stroke.cachedShapeHash = h;
    return stroke.cachedPath;
}

// Presión calibrada mediana del trazo (lápiz): fija la opacidad y la cobertura del grano.
} // namespace

namespace ink_detail {
double pencilMedianPressure(const Stroke& stroke, const double* medOverride) {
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

} // namespace ink_detail

namespace {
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
} // namespace

namespace ink_detail {
QBrush texturedStrokeBrush(const Stroke& stroke, const double* medOverride,
                           const double* tiltOverride) {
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
double strokeBaseOpacity(const Stroke& stroke, const double* medOverride,
                         const double* tiltOverride) {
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

bool isUniformMouseInk(const Stroke& s) {
    return !s.hasHardwarePressure
        && s.linePattern == LinePattern::Solid
        && (s.tool == ToolType::Ballpoint
            || (s.tool == ToolType::Pen
                && (s.tipStyle == int(PenTip::Ballpoint)
                    || s.tipStyle == int(PenTip::Fountain))));
}

QPen uniformMousePen(const Stroke& stroke, double zoom) {
    const double widthFactor =
        (stroke.tool == ToolType::Ballpoint || stroke.tipStyle == int(PenTip::Ballpoint)) ? 0.86 : 0.90;
    const double w = std::max(0.85 / std::max(zoom, 1e-4), stroke.size * widthFactor);
    return QPen(stroke.color, w, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
}

// Trazo tan fino en pantalla que se dibuja como línea en vez de rellenar su contorno.
} // namespace ink_detail

namespace {
bool isHairlineInk(const Stroke& stroke, double zoom) {
    return stroke.tipStyle != int(PenTip::Calligraphy)
        && stroke.tipStyle != int(PenTip::Chalk)
        && stroke.size * zoom < 1.6
        && stroke.points.size() >= 2;
}

void drawLiquidInk(QPainter& painter, const Stroke& stroke) {
    const double zoom = painterScale(painter);
    if (isUniformMouseInk(stroke) && !stroke.points.isEmpty()) {
        painter.setPen(uniformMousePen(stroke, zoom));
        painter.setBrush(Qt::NoBrush);
        if (stroke.points.size() == 1)
            painter.drawPoint(pos(stroke.points.front()));
        else
            painter.drawPath(cachedCurvePath(stroke));
        return;
    }
    if (isHairlineInk(stroke, zoom)) {
        QPen fastPen(texturedStrokeBrush(stroke),
                     std::max(0.85 / std::max(zoom, 1e-4), stroke.size * 0.78),
                     Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(fastPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(cachedCurvePath(stroke));
        return;
    }
    // One fill composites opacity exactly once, including tight cursive crossings.
    const QPainterPath path = cachedLiquidPath(stroke, zoom);
    if (stroke.tool == ToolType::Pen && stroke.tipStyle == 3 && stroke.size * zoom >= 1.2) {
        // Polvo: motas por segmento (mismo generador que la tinta en vivo), con la textura de
        // la tiza y una fracción de la opacidad.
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

double oneEuroAlpha(double cutoffHz, double dtSec) {
    const double tau = 1.0 / (2.0 * std::numbers::pi * std::max(cutoffHz, 1e-4));
    return 1.0 / (1.0 + tau / std::max(dtSec, 1e-4));
}

} // namespace

void VelocityGaussianStabilizer::reset() {
    m_hasState = false;
    m_lastX = 0.0;
    m_lastY = 0.0;
    m_dxFilt = 0.0;
    m_dyFilt = 0.0;
    m_lastTs = 0;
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
        if (m_hasState) {
            out.x = m_lastX;
            out.y = m_lastY;
        } else {
            out.x = isFinite(point.x) ? point.x : 0.0;
            out.y = isFinite(point.y) ? point.y : 0.0;
        }
        return out;
    }
    if (m_strength == 0.0)
        return out;
    if (!m_hasState) {
        m_lastX = out.x;
        m_lastY = out.y;
        m_dxFilt = 0.0;
        m_dyFilt = 0.0;
        m_lastTs = out.timestampMs;
        m_hasState = true;
        return out;
    }
    const double dtMs = double(out.timestampMs - m_lastTs);
    double dtSec = 0.016;
    if (dtMs > 250.0) {
        m_dxFilt = 0.0;
        m_dyFilt = 0.0;
    } else {
        dtSec = std::clamp(dtMs / 1000.0, 0.002, 0.25);
    }
    constexpr double dCutoff = 6.0;
    const double alphaD = oneEuroAlpha(dCutoff, dtSec);
    const double rawDx = (out.x - m_lastX) / dtSec;
    const double rawDy = (out.y - m_lastY) / dtSec;
    m_dxFilt += alphaD * (rawDx - m_dxFilt);
    m_dyFilt += alphaD * (rawDy - m_dyFilt);
    const double speed = std::hypot(m_dxFilt, m_dyFilt);
    const double tau0Sec = 0.08 * m_strength * m_strength;
    const double minCutoff = 1.0 / (2.0 * std::numbers::pi * std::max(tau0Sec, 1e-4));
    const double beta = std::lerp(0.06, 0.012, m_strength);
    const double cutoff = minCutoff + beta * speed;
    const double alpha = oneEuroAlpha(cutoff, dtSec);
    out.x = m_lastX + alpha * (out.x - m_lastX);
    out.y = m_lastY + alpha * (out.y - m_lastY);
    m_lastX = out.x;
    m_lastY = out.y;
    m_lastTs = out.timestampMs;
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
    if (!stroke.contours.isEmpty()) {
        const double reach = std::max(0.0, radius);
        if (!stroke.bounds.isEmpty() && !stroke.bounds.adjusted(-reach, -reach, reach, reach).contains(p))
            return false;
        const QPainterPath& area = cachedCurvePath(stroke);
        if (area.contains(p))
            return true;
        for (const QPolygonF& edge : area.toSubpathPolygons())
            for (qsizetype i = 1; i < edge.size(); ++i)
                if (distanceSquared(p, edge[i - 1], edge[i]) <= reach * reach)
                    return true;
        return false;
    }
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

bool canTrimHighlight(const Stroke& stroke) {
    return stroke.tool == ToolType::Highlighter && stroke.linePattern == LinePattern::Solid
        && stroke.points.size() >= 2;
}

std::optional<QVector<Stroke>> trimHighlight(const Stroke& stroke, const QPointF& from, const QPointF& to,
                                             double radius) {
    using namespace Clipper2Lib;
    const double reach = radius + stroke.size;
    if (!canTrimHighlight(stroke) || radius <= 0.0
        || (!stroke.bounds.isEmpty()
            && !stroke.bounds.adjusted(-reach, -reach, reach, reach)
                    .intersects(QRectF(from, to).normalized().adjusted(-reach, -reach, reach, reach))))
        return std::nullopt;
    PathsD area;
    for (const QPolygonF& polygon : cachedCurvePath(stroke).toSubpathPolygons()) {
        PathD contour;
        for (const QPointF& p : polygon)
            contour.emplace_back(p.x(), p.y());
        area.push_back(std::move(contour));
    }
    PathD track{{from.x(), from.y()}};
    if (from != to)
        track.emplace_back(to.x(), to.y());
    const PathsD eraser = InflatePaths(PathsD{track}, radius, JoinType::Round, EndType::Round, 2.0,
                                       kOutlineDecimals, kOutlineTolerance);
    if (std::abs(Area(Intersect(area, eraser, FillRule::EvenOdd, kOutlineDecimals))) < 1e-3)
        return std::nullopt;

    ClipperD clipper(kOutlineDecimals);
    clipper.AddSubject(area);
    clipper.AddClip(eraser);
    PolyTreeD tree;
    clipper.Execute(ClipType::Difference, FillRule::EvenOdd, tree);

    QVector<Stroke> pieces;
    const double crumb = 0.01 * stroke.size * stroke.size; // migas que ya no se ven como resaltado
    const auto addPiece = [&](const PolyPathD& outer, const auto& self) -> void {
        Stroke piece = stroke;
        piece.points.clear();
        piece.contours.clear();
        const auto addEdge = [&](const PathD& edge) {
            const PathD clean = SimplifyPath(edge, kOutlineTolerance / 4.0);
            if (clean.size() < 3)
                return;
            piece.contours.append(int(piece.points.size()));
            for (const auto& p : clean)
                piece.points.append({p.x, p.y, 0.5, stroke.points.front().timestampMs, 0.0, 0.0});
        };
        addEdge(outer.Polygon());
        const bool visible = !piece.points.isEmpty() && std::abs(Area(outer.Polygon())) > crumb;
        for (const auto& hole : outer) {
            if (visible)
                addEdge(hole->Polygon());
            for (const auto& island : *hole)
                self(*island, self);
        }
        if (!visible)
            return;
        piece.id = freshId();
        piece.bounds = computeBounds(piece.points, strokeBoundsPadding(piece));
        dropStrokePathCache(piece);
        pieces.append(piece);
    };
    for (const auto& outer : tree)
        addPiece(*outer, addPiece);
    return pieces;
}

std::optional<QVector<Stroke>> eraseStrokePartially(const Stroke& stroke, const QPointF& center,
                                                    double radius) {
    if (canTrimHighlight(stroke))
        return trimHighlight(stroke, center, center, radius);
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

    for (qsizetype i = 1; i < stroke.points.size(); ++i)
        processSegment(stroke.points[i - 1], stroke.points[i]);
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
    painter.setOpacity(painter.opacity() * std::clamp(stroke.opacity, 0.0, 1.0) * baseOp);
    const double size = std::max(0.01, stroke.size);
    if ((stroke.tool == ToolType::Pen || stroke.tool == ToolType::Ballpoint)
        && stroke.linePattern == LinePattern::Solid) {
        drawLiquidInk(painter, stroke);
    } else if (canTrimHighlight(stroke)) {
        painter.fillPath(cachedCurvePath(stroke), stroke.color);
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

void dropStrokePathCache(const Stroke& stroke) {
    if (stroke.cachedShapeHash == 0)
        return;
    stroke.cachedPath = QPainterPath();
    stroke.cachedOrigin = {};
    stroke.cachedShapeHash = 0;
}

void prepareStrokePaths(const QVector<const Stroke*>& strokes, double zoom) {
    constexpr qsizetype kWorthThreads = 1500; // puntos; por debajo cuesta más repartir que calcular
    constexpr int kMaxHelpers = 3;
    qsizetype points = 0;
    for (const Stroke* s : strokes)
        points += s->points.size();
    if (points < kWorthThreads)
        return;
    std::atomic<qsizetype> next{0};
    const auto work = [&] {
        for (qsizetype i = next++; i < strokes.size(); i = next++) {
            const Stroke& s = *strokes[i];
            const bool highlight = canTrimHighlight(s);
            if (s.points.size() < 2 || s.linePattern != LinePattern::Solid
                || (!highlight && s.tool != ToolType::Pen && s.tool != ToolType::Ballpoint))
                continue;
            if (highlight || isUniformMouseInk(s) || isHairlineInk(s, zoom))
                cachedCurvePath(s);
            else
                cachedLiquidPath(s, zoom);
        }
    };
    // Si no hay hilos libres lo hace todo este: nunca espera a trabajos ajenos.
    QSemaphore done;
    int helpers = 0;
    const int wanted = std::min(kMaxHelpers, QThread::idealThreadCount() - 1);
    while (helpers < wanted && QThreadPool::globalInstance()->tryStart([&] { work(); done.release(); }))
        ++helpers;
    work();
    done.acquire(helpers);
}

} // namespace finily
