#include "engine/SmartCalc.h"

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

// --- Umbrales de detección del "=" ---
constexpr double kStraightnessRatio = 0.25;   // desviación máxima / longitud (sin los extremos)
constexpr double kStraightnessSlackPx = 2.5;  // tolerancia absoluta extra (px de pantalla)
constexpr double kEndTrimRatio = 0.15;        // ganchos: se ignora el 15 % de puntos de cada extremo
constexpr double kMinStrokeLength = 6.0;      // px de pantalla
constexpr double kMaxAngleDeg = 26.0;         // inclinación máxima respecto a la horizontal
constexpr double kMaxAngleDiffDeg = 18.0;     // diferencia máxima de inclinación entre ambas barras
constexpr double kMinLengthRatio = 0.32;      // longitud corta / longitud larga
constexpr double kMinOverlapRatio = 0.40;     // solape horizontal / ancho del trazo más corto
constexpr double kMinGapRatio = 0.08;         // separación vertical / longitud media
constexpr double kMaxGapRatio = 1.45;         // separación vertical / longitud media
constexpr double kMinGapPx = 2.0;             // separación vertical mínima (px de pantalla)
constexpr qint64 kMaxStartDelayMs = 2500;     // retardo máximo entre trazos

// --- Umbrales de agrupación de la expresión ---
constexpr double kBandHeightFactor = 3.5;     // alto inicial = 3.5 x alto del "="
constexpr double kBandMinHeight = 48.0;       // ... con mínimo de 48 px de pantalla
constexpr double kBandExpansion = 0.25;       // banda ampliada un 25 % (fracciones/exponentes)
constexpr double kMaxGapLineHeights = 2.4;    // hueco horizontal máximo en alturas de línea
constexpr double kMinLineHeight = 10.0;       // altura de línea mínima (px de pantalla)
constexpr int kHeightSampleCount = 6;         // trazos usados para estimar la altura inicial

constexpr double kRadToDeg = 180.0 / 3.14159265358979323846;

struct StrokeGeometry {
    QRectF raw;        // AABB de los puntos (sin padding)
    QRectF padded;     // AABB con media anchura de trazo
    double chord = 0.0;
    double angleDeg = 0.0;       // |inclinación| respecto a la horizontal [0..90]
    double signedAngleDeg = 0.0; // inclinación con signo (-90..90]
    double centerY = 0.0;        // centro Y del cuerpo (sin ganchos)
    double maxDeviation = 0.0;
    qint64 firstMs = 0;
    qint64 lastMs = 0;
    double height = 0.0;
    int pointsCount = 0;
};

bool geometryOf(const Stroke& stroke, StrokeGeometry& out, bool allowDot = false) {
    if (stroke.points.isEmpty() || (!allowDot && stroke.points.size() < 2))
        return false;

    StrokeGeometry g;
    double minX = 0.0, maxX = 0.0, minY = 0.0, maxY = 0.0;
    for (const StrokePoint& p : stroke.points) {
        if (!std::isfinite(p.x) || !std::isfinite(p.y))
            return false;
        if (g.pointsCount == 0) {
            minX = maxX = p.x;
            minY = maxY = p.y;
            g.firstMs = g.lastMs = p.timestampMs;
        } else {
            minX = std::min(minX, p.x);
            maxX = std::max(maxX, p.x);
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
            g.firstMs = std::min(g.firstMs, p.timestampMs);
            g.lastMs = std::max(g.lastMs, p.timestampMs);
        }
        ++g.pointsCount;
    }
    g.raw = QRectF(minX, minY, maxX - minX, maxY - minY);
    g.centerY = g.raw.center().y();

    const double pad = std::max(0.0, stroke.size);
    g.padded = g.raw.adjusted(-pad, -pad, pad, pad);
    g.height = std::max(g.raw.height(), stroke.size);

    if (g.pointsCount < 2) {
        out = g;
        return allowDot;
    }

    // Eje principal (PCA) sobre los puntos centrales: los ganchos de inicio/fin del
    // lápiz no deben inclinar la raya ni contar como curvatura.
    const qsizetype n = stroke.points.size();
    const qsizetype trim = (n >= 5) ? std::max<qsizetype>(1, qsizetype(n * kEndTrimRatio)) : 0;
    double cx = 0.0, cy = 0.0;
    for (qsizetype i = trim; i < n - trim; ++i) {
        cx += stroke.points[i].x;
        cy += stroke.points[i].y;
    }
    const double m = double(n - 2 * trim);
    cx /= m;
    cy /= m;
    g.centerY = cy;
    double sxx = 0.0, syy = 0.0, sxy = 0.0;
    for (qsizetype i = trim; i < n - trim; ++i) {
        const double ddx = stroke.points[i].x - cx, ddy = stroke.points[i].y - cy;
        sxx += ddx * ddx;
        syy += ddy * ddy;
        sxy += ddx * ddy;
    }
    const double theta = 0.5 * std::atan2(2.0 * sxy, sxx - syy);
    double ux = std::cos(theta), uy = std::sin(theta);
    if (ux < 0.0) {
        ux = -ux;
        uy = -uy;
    }
    double tMin = 0.0, tMax = 0.0;
    bool firstT = true;
    for (const StrokePoint& p : stroke.points) {
        const double t = (p.x - cx) * ux + (p.y - cy) * uy;
        if (firstT) {
            tMin = tMax = t;
            firstT = false;
        } else {
            tMin = std::min(tMin, t);
            tMax = std::max(tMax, t);
        }
    }
    g.chord = tMax - tMin;
    if (!(g.chord > 0.0)) {
        out = g;
        return allowDot;
    }
    g.signedAngleDeg = std::atan2(uy, ux) * kRadToDeg;
    g.angleDeg = std::abs(g.signedAngleDeg);
    for (qsizetype i = trim; i < n - trim; ++i) {
        const double ddx = stroke.points[i].x - cx, ddy = stroke.points[i].y - cy;
        g.maxDeviation = std::max(g.maxDeviation, std::abs(-ddx * uy + ddy * ux));
    }

    out = g;
    return true;
}

double medianOf(QVector<double> values) {
    if (values.isEmpty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const qsizetype n = values.size();
    if (n % 2 == 1)
        return values[n / 2];
    return 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

// Estima la altura típica de dígitos/letras ignorando operadores pequeños (×, -, %, puntos)
// para que no achiquen ni el hueco máximo permitido ni el tamaño visual del resultado.
double representativeBodyHeight(const QVector<double>& heights) {
    if (heights.isEmpty())
        return 0.0;
    double maxH = 0.0;
    for (double h : heights)
        maxH = std::max(maxH, h);
    QVector<double> body;
    body.reserve(heights.size());
    const double cutoff = 0.45 * maxH;
    for (double h : heights) {
        if (h >= cutoff)
            body.append(h);
    }
    return medianOf(body.isEmpty() ? heights : body);
}

struct Candidate {
    const Stroke* stroke = nullptr;
    QRectF rect;
    double height = 0.0;
};

// La calculadora admite tanto la Pluma como el Bolígrafo; el resto de
// herramientas (resaltador, láser, figuras…) nunca forman parte de una expresión.
bool isCalcInkTool(ToolType tool) {
    return tool == ToolType::Pen || tool == ToolType::Ballpoint;
}

} // namespace

EqualsSignMatch detectEqualsSign(const QVector<Stroke>& strokes, double worldPerScreenPx) {
    EqualsSignMatch match;
    const double px = (std::isfinite(worldPerScreenPx) && worldPerScreenPx > 0.0) ? worldPerScreenPx : 1.0;
    const auto reject = [&match](const QString& reason) {
        match.rejectReason = reason;
        return match;
    };
    if (strokes.size() < 2)
        return reject(QStringLiteral("solo %1 trazo(s), se necesitan 2").arg(strokes.size()));

    // Orden = orden de dibujo: los dos últimos trazos deben ser tinta (Pluma o Bolígrafo).
    const Stroke& first = strokes[strokes.size() - 2];
    const Stroke& second = strokes[strokes.size() - 1];
    if (!isCalcInkTool(first.tool) || !isCalcInkTool(second.tool))
        return reject(QStringLiteral("tool %1/%2 no es tinta (Pen/Ballpoint)")
                          .arg(int(first.tool)).arg(int(second.tool)));

    StrokeGeometry g1, g2;
    if (!geometryOf(first, g1))
        return reject(QStringLiteral("geometría inválida en barra 1 (%1 puntos)")
                          .arg(first.points.size()));
    if (!geometryOf(second, g2))
        return reject(QStringLiteral("geometría inválida en barra 2 (%1 puntos)")
                          .arg(second.points.size()));

    const auto barRejection = [px](const StrokeGeometry& g, int index) {
        if (g.chord < kMinStrokeLength * px)
            return QStringLiteral("barra%1: length %2 < %3")
                .arg(index).arg(g.chord, 0, 'f', 1).arg(kMinStrokeLength * px, 0, 'f', 1);
        const double straightness =
            std::max(0.0, g.maxDeviation - kStraightnessSlackPx * px) / g.chord;
        if (straightness > kStraightnessRatio)
            return QStringLiteral("barra%1: straightness %2 > %3")
                .arg(index).arg(straightness, 0, 'f', 2)
                .arg(kStraightnessRatio, 0, 'f', 2);
        if (g.angleDeg > kMaxAngleDeg)
            return QStringLiteral("barra%1: angle %2 > %3")
                .arg(index).arg(g.angleDeg, 0, 'f', 1).arg(kMaxAngleDeg, 0, 'f', 0);
        return QString();
    };
    const QString badBar1 = barRejection(g1, 1);
    if (!badBar1.isEmpty())
        return reject(badBar1);
    const QString badBar2 = barRejection(g2, 2);
    if (!badBar2.isEmpty())
        return reject(badBar2);

    const double angleDiff = std::abs(g1.signedAngleDeg - g2.signedAngleDeg);
    if (angleDiff > kMaxAngleDiffDeg)
        return reject(QStringLiteral("angleDiff %1 > %2")
                          .arg(angleDiff, 0, 'f', 1)
                          .arg(kMaxAngleDiffDeg, 0, 'f', 0));

    const double shorter = std::min(g1.chord, g2.chord);
    const double longer = std::max(g1.chord, g2.chord);
    if (shorter / longer < kMinLengthRatio)
        return reject(QStringLiteral("lengthRatio %1 < %2")
                          .arg(shorter / longer, 0, 'f', 2)
                          .arg(kMinLengthRatio, 0, 'f', 2));

    const double overlap = std::min(g1.raw.right(), g2.raw.right())
                           - std::max(g1.raw.left(), g2.raw.left());
    const double shorterWidth = std::min(g1.raw.width(), g2.raw.width());
    if (shorterWidth <= 0.0 || overlap < kMinOverlapRatio * shorterWidth)
        return reject(QStringLiteral("overlapRatio %1 < %2 (overlap %3, ancho %4)")
                          .arg(shorterWidth > 0.0 ? overlap / shorterWidth : 0.0, 0, 'f', 2)
                          .arg(kMinOverlapRatio, 0, 'f', 2)
                          .arg(overlap, 0, 'f', 1).arg(shorterWidth, 0, 'f', 1));

    const double meanLength = 0.5 * (g1.chord + g2.chord);
    const double vGap = std::abs(g1.centerY - g2.centerY);
    const double vGapRatio = meanLength > 0.0 ? vGap / meanLength : 0.0;
    if (!(vGap > kMinGapPx * px && vGap >= kMinGapRatio * meanLength
          && vGap <= kMaxGapRatio * meanLength)) {
        if (vGap <= kMinGapPx * px)
            return reject(QStringLiteral("vgap %1 <= %2")
                              .arg(vGap, 0, 'f', 1).arg(kMinGapPx * px, 0, 'f', 1));
        if (vGapRatio < kMinGapRatio)
            return reject(QStringLiteral("vgap ratio %1 < %2")
                              .arg(vGapRatio, 0, 'f', 2).arg(kMinGapRatio, 0, 'f', 2));
        return reject(QStringLiteral("vgap ratio %1 > %2")
                          .arg(vGapRatio, 0, 'f', 2).arg(kMaxGapRatio, 0, 'f', 2));
    }

    const StrokeGeometry* earlier = &g1;
    const StrokeGeometry* later = &g2;
    if (later->firstMs < earlier->firstMs)
        std::swap(earlier, later);
    const qint64 delay = later->firstMs - earlier->lastMs;
    if (delay > kMaxStartDelayMs)
        return reject(QStringLiteral("gap %1ms > %2ms").arg(delay).arg(kMaxStartDelayMs));

    match.found = true;
    if (g1.centerY <= g2.centerY) {
        match.topStrokeId = first.id;
        match.bottomStrokeId = second.id;
    } else {
        match.topStrokeId = second.id;
        match.bottomStrokeId = first.id;
    }
    match.bounds = g1.padded | g2.padded;
    return match;
}

CalcExpressionGroup groupExpressionLeftOf(const QVector<Stroke>& strokes,
                                          const EqualsSignMatch& eq,
                                          const QSet<QString>& excludeIds,
                                          double worldPerScreenPx) {
    CalcExpressionGroup group;
    const double px = (std::isfinite(worldPerScreenPx) && worldPerScreenPx > 0.0) ? worldPerScreenPx : 1.0;
    if (!eq.found || eq.bounds.isEmpty())
        return group;

    const double eqHeight = std::max(eq.bounds.height(), 0.0);
    const double bandHeight = std::max(kBandHeightFactor * eqHeight, kBandMinHeight * px)
                              * (1.0 + kBandExpansion);
    const double halfBand = 0.5 * bandHeight;
    const double eqCenterY = eq.bounds.center().y();
    const double eqCenterX = eq.bounds.center().x();
    const double eqLeft = eq.bounds.left();

    QSet<QString> blocked = excludeIds;
    blocked.insert(eq.topStrokeId);
    blocked.insert(eq.bottomStrokeId);

    QVector<Candidate> candidates;
    for (const Stroke& stroke : strokes) {
        if (!isCalcInkTool(stroke.tool) || blocked.contains(stroke.id))
            continue;
        StrokeGeometry g;
        if (!geometryOf(stroke, g, /*allowDot=*/true))
            continue;
        const double cy = g.raw.center().y();
        const bool centerInBand = (cy >= eqCenterY - halfBand && cy <= eqCenterY + halfBand);
        // Un trazo alto (p. ej. una S mayúscula, signo √ o barra vertical) puede tener
        // su centro ligeramente desplazado pero cruzar la zona central del "=".
        const bool spansCore = (g.raw.top() <= eqCenterY + 0.35 * halfBand
                                && g.raw.bottom() >= eqCenterY - 0.35 * halfBand);
        if (!centerInBand && !spansCore)
            continue;
        if (g.raw.right() >= eqCenterX)
            continue;
        candidates.append({&stroke, g.padded, g.height});
    }
    if (candidates.isEmpty())
        return group;

    // La altura de línea inicial se estima con los trazos más cercanos al "=";
    // se usa sólo como escala del hueco máximo, no como resultado final.
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.rect.right() > b.rect.right();
    });
    QVector<double> sample;
    const qsizetype sampleCount = std::min<qsizetype>(kHeightSampleCount, candidates.size());
    for (qsizetype i = 0; i < sampleCount; ++i)
        sample.append(candidates[i].height);
    const double initialLineHeight = std::max({kMinLineHeight * px, representativeBodyHeight(sample), eqHeight});
    const double maxGap = kMaxGapLineHeights * initialLineHeight;

    double front = eqLeft; // borde izquierdo de la zona ya aceptada
    QSet<QString> accepted;
    QRectF united;
    QVector<double> acceptedHeights;
    for (const Candidate& c : candidates) {
        const double gap = front - c.rect.right();
        if (gap > maxGap)
            break; // primer hueco grande: cortamos la línea
        accepted.insert(c.stroke->id);
        acceptedHeights.append(c.height);
        united = united.isValid() ? (united | c.rect) : c.rect;
        front = std::min(front, c.rect.left());
    }
    if (accepted.isEmpty())
        return group;

    // Construir lista de trazos candidatos adicionales (mismo lado izquierdo del '=')
    // para recuperar numeradores/denominadores altos y puntos de 'i'/'j' o tildes.
    QVector<Candidate> extras;
    for (const Stroke& stroke : strokes) {
        if (!isCalcInkTool(stroke.tool) || blocked.contains(stroke.id) || accepted.contains(stroke.id))
            continue;
        StrokeGeometry g;
        if (!geometryOf(stroke, g, /*allowDot=*/true))
            continue;
        if (g.raw.right() >= eqCenterX)
            continue;
        extras.append({&stroke, g.raw, g.height});
    }

    // Pasada A: barras de fracción aceptadas atraen su numerador/denominador alineado en X.
    bool addedAny = true;
    while (addedAny) {
        addedAny = false;
        QVector<QRectF> bars;
        for (const Stroke& stroke : strokes) {
            if (!accepted.contains(stroke.id))
                continue;
            StrokeGeometry g;
            if (!geometryOf(stroke, g, /*allowDot=*/true))
                continue;
            if (g.raw.width() >= std::max(12.0 * px, 2.2 * g.raw.height()))
                bars.append(g.raw);
        }
        if (bars.isEmpty())
            break;
        for (const Candidate& e : extras) {
            if (accepted.contains(e.stroke->id))
                continue;
            for (const QRectF& bar : bars) {
                const bool xAligned = (e.rect.right() >= bar.left() - 6.0 * px)
                                   && (e.rect.left() <= bar.right() + 6.0 * px);
                if (!xAligned)
                    continue;
                const double reach = std::clamp(bar.width() * 1.4,
                                                2.2 * initialLineHeight,
                                                4.5 * initialLineHeight);
                const double vGap = std::max({0.0, e.rect.top() - bar.bottom(), bar.top() - e.rect.bottom()});
                if (vGap <= reach) {
                    accepted.insert(e.stroke->id);
                    acceptedHeights.append(e.height);
                    const QRectF padded = e.rect.adjusted(-e.stroke->size, -e.stroke->size,
                                                          e.stroke->size, e.stroke->size);
                    united = united | padded;
                    addedAny = true;
                    break;
                }
            }
        }
    }

    // Pasada B: puntos/acentos pequeños justo encima de trazos aceptados (p. ej. punto de 'i' en sin(30)).
    QVector<QRectF> acceptedRaw;
    for (const Stroke& stroke : strokes) {
        if (!accepted.contains(stroke.id))
            continue;
        StrokeGeometry g;
        if (geometryOf(stroke, g, /*allowDot=*/true))
            acceptedRaw.append(g.raw);
    }
    for (const Candidate& e : extras) {
        if (accepted.contains(e.stroke->id))
            continue;
        if (std::max(e.rect.width(), e.rect.height()) > 0.45 * initialLineHeight)
            continue;
        const double dotCx = e.rect.center().x();
        for (const QRectF& sRect : acceptedRaw) {
            if (dotCx >= sRect.left() - 4.0 * px && dotCx <= sRect.right() + 4.0 * px
                && sRect.top() >= e.rect.bottom() - 0.35 * initialLineHeight
                && (sRect.top() - e.rect.bottom()) <= 0.75 * initialLineHeight) {
                accepted.insert(e.stroke->id);
                const QRectF padded = e.rect.adjusted(-e.stroke->size, -e.stroke->size,
                                                      e.stroke->size, e.stroke->size);
                united = united | padded;
                break;
            }
        }
    }

    group.found = true;
    group.strokeIds = accepted;
    group.bounds = united;
    group.lineHeight = std::max(kMinLineHeight * px, representativeBodyHeight(acceptedHeights));
    return group;
}

} // namespace finily
