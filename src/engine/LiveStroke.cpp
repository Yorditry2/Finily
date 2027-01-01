#include "engine/LiveStroke.h"

#include "engine/InkEngine.h"

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

constexpr qint64 kMaxHookMs = 35; // duración máxima de un gancho recortable

constexpr double kTailLength = 90.0; // unidades del mundo que pueden cambiar al final
constexpr double kHorizonMs = 16.0;      // cuánto adelantar la punta (~1 cuadro de pantalla)
constexpr double kFitWindowMs = 40.0;    // historia usada en el ajuste por mínimos cuadrados
constexpr double kStaleMs = 80.0;        // más viejo que esto: lápiz detenido, no se predice
constexpr double kFitPathPx = 10.0;      // recorrido (px de pantalla) que abarca la ventana de ajuste
constexpr double kFitMinMs = 16.0;       // ventana mínima de ajuste
constexpr double kFastFraction = 0.70;   // fracción del horizonte que se predice a >= 0.9 px/ms
constexpr double kCapMinPx = 6.0;        // tope de la predicción (px de pantalla) a velocidad baja
constexpr double kCapMaxPx = 24.0;       // ... y a velocidad alta
constexpr double kAccelBoundGain = 0.6;    // holgura extra de la cota al acelerar
constexpr double kAccelFractionRelief = 1.0; // fracción del recorte de kFastFraction que se perdona al acelerar
constexpr double kAccelWeight = 0.8;         // peso de la aceleración cuadrática (el resto se funde con la lineal)
constexpr double kRecentMs = 8.0;        // ventana de la velocidad reciente
constexpr double kRecentSlack = 1.25;    // holgura de la cota de velocidad reciente
constexpr double kStopLo = 0.15;         // último intervalo / ajuste: <= esto = parada
constexpr double kFlickTip = 0.2;        // el remate se afila hasta aquí: a cero, la punta se veía retroceder
constexpr double kLiftWindowMs = 50.0;   // presión reciente con la que se compara la de ahora
constexpr double kLiftLo = 0.65;         // por debajo de esta parte de ella: levantando, sin adelanto
constexpr double kLiftHi = 0.95;         // por encima: escribiendo, adelanto completo
constexpr double kStopHi = 0.45;         // >= esto: sin efecto
constexpr double kMinSpeedPxMs = 0.04;   // por debajo (px de pantalla/ms) no se predice

double smooth01(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

bool predictable(const Stroke& s) {
    return (s.tool == ToolType::Pen || s.tool == ToolType::Ballpoint) && s.points.size() >= 3;
}

double segLen(const StrokePoint& a, const StrokePoint& b) {
    return std::hypot(b.x - a.x, b.y - a.y);
}

double angleBetween(double ax, double ay, double bx, double by) {
    const double la = std::hypot(ax, ay);
    const double lb = std::hypot(bx, by);
    if (la < 1e-9 || lb < 1e-9) {
        return 0.0;
    }
    return std::acos(std::clamp((ax * bx + ay * by) / (la * lb), -1.0, 1.0));
}

// Primer índice (contando desde 0) hasta el cual sobra el inicio de `pts` (micro-gancho de apoyo), o 0.
qsizetype entryHookEnd(const QVector<StrokePoint>& pts, double maxEntryHook, double total) {
    const qsizetype n = pts.size();
    double typical = 0.0;
    {
        QVector<double> pr;
        pr.reserve(n);
        for (const auto& p : pts)
            pr.append(p.pressure);
        std::nth_element(pr.begin(), pr.begin() + n / 2, pr.end());
        typical = pr[n / 2];
    }
    if (typical < 0.05)
        return 0;

    qsizetype best = 0;
    double bestAngle = 0.0;
    double hook = 0.0;
    for (qsizetype k = 1; k <= n - 3; ++k) {
        hook += segLen(pts[k - 1], pts[k]);
        if (hook > maxEntryHook || hook > total * 0.12)
            break;
        const qint64 hookMs = std::llabs(pts[k].timestampMs - pts[0].timestampMs);
        if (hookMs > 16)
            break;
        const double win = std::max(hook * 2.5, maxEntryHook * 1.5);
        qsizetype j = k;
        double walked = 0.0;
        double half = -1.0;
        qsizetype mid = k;
        while (j + 1 < n && walked < win) {
            walked += segLen(pts[j], pts[j + 1]);
            ++j;
            if (half < 0.0 && walked >= win * 0.5) {
                half = walked;
                mid = j;
            }
        }
        if (walked < win * 0.8 || mid == k || mid == j)
            continue;
        const double inX = pts[k].x - pts[0].x;
        const double inY = pts[k].y - pts[0].y;
        const double outX = pts[mid].x - pts[k].x;
        const double outY = pts[mid].y - pts[k].y;
        const double out1X = pts[j].x - pts[mid].x;
        const double out1Y = pts[j].y - pts[mid].y;
        const double corner = angleBetween(inX, inY, outX, outY);
        const double bend = angleBetween(outX, outY, out1X, out1Y);
        const double inChord = std::hypot(inX, inY);
        const double outChord = std::hypot(pts[j].x - pts[k].x, pts[j].y - pts[k].y);
        double pressure = 0.0;
        for (qsizetype i = 0; i < k; ++i)
            pressure += pts[i].pressure;
        pressure /= double(k);
        const bool sharp =
            corner > 1.95 && bend < corner * 0.30 && outChord > walked * 0.9;
        if (sharp && inChord > hook * 0.8 && pressure < typical * 0.22 && corner > bestAngle) {
            best = k;
            bestAngle = corner;
        }
    }
    return best;
}

// Primer índice (contando desde 0) a partir del cual sobra el final de `pts`, o -1.
qsizetype hookStart(const QVector<StrokePoint>& pts, double maxHook, double total) {
    const qsizetype n = pts.size();
    double typical = 0.0; // presión típica: mediana del trazo
    {
        QVector<double> pr;
        pr.reserve(n);
        for (const auto& p : pts) {
            pr.append(p.pressure);
        }
        std::nth_element(pr.begin(), pr.begin() + n / 2, pr.end());
        typical = pr[n / 2];
    }
    if (typical < 0.05) {
        return -1;
    }

    qsizetype best = -1;
    double bestAngle = 0.0;
    double hook = 0.0;
    for (qsizetype k = n - 2; k >= 1; --k) {
        hook += segLen(pts[k], pts[k + 1]);
        if (hook > maxHook || hook > total * 0.18) {
            break;
        }
        // Con tiempos fiables, un gancho real dura pocos ms: un tramo de > 60 ms es escritura
        // deliberada (un trazo lento que gira), no ruido del sensor.
        const qint64 hookMs = std::llabs(pts[n - 1].timestampMs - pts[k].timestampMs);
        if (hookMs > kMaxHookMs) {
            break;
        }
        // Dirección de entrada: una ventana del doble del gancho antes de k, en dos mitades.
        const double win = std::max(hook * 2.0, maxHook);
        qsizetype j = k;
        double walked = 0.0;
        double half = -1.0;
        qsizetype mid = k;
        while (j > 0 && walked < win) {
            walked += segLen(pts[j - 1], pts[j]);
            --j;
            if (half < 0 && walked >= win / 2) {
                half = walked;
                mid = j;
            }
        }
        if (walked < win * 0.8 || mid == k || mid == j) {
            continue;
        }
        const double inX = pts[k].x - pts[mid].x;
        const double inY = pts[k].y - pts[mid].y;
        const double in0X = pts[mid].x - pts[j].x;
        const double in0Y = pts[mid].y - pts[j].y;
        const double outX = pts[n - 1].x - pts[k].x;
        const double outY = pts[n - 1].y - pts[k].y;
        const double corner = angleBetween(inX, inY, outX, outY);
        const double bend = angleBetween(in0X, in0Y, inX, inY); // curvatura previa (no cortar curvas)
        // El gancho es casi recto (no un rizo) y nace con la presión ya cayendo.
        const double chord = std::hypot(outX, outY);
        double pressure = 0.0;
        for (qsizetype i = k + 1; i < n; ++i) {
            pressure += pts[i].pressure;
        }
        pressure /= double(n - k - 1);
        const double inChord = std::hypot(pts[k].x - pts[j].x, pts[k].y - pts[j].y);
        const bool sharp =
            corner > 1.35 && bend < corner * 0.32 && inChord > walked * 0.9;
        const bool pressureFalling = (pressure < typical * 0.50)
            || (pts.back().pressure < typical * 0.50
                && pressure < typical * 0.65
                && pts.back().pressure < pts[k].pressure * 0.72);
        if (sharp && chord > hook * 0.8 && pressureFalling && corner > bestAngle) {
            best = k;
            bestAngle = corner;
        }
    }
    return best >= 0 ? best + 1 : -1; // se conserva el vértice k
}

} // namespace

QVector<StrokePoint> predictedTipPoints(const Stroke& stroke, double zoom, double horizonMs) {
    QVector<StrokePoint> out;
    if (!predictable(stroke) || zoom <= 0.0) {
        return out;
    }
    const double horizon = std::clamp(horizonMs, 4.0, 20.0);
    const auto& pts = stroke.points;
    const qsizetype n = pts.size();
    const auto& last = pts.back();
    // Velocidad reciente medida directamente (sin ajuste): el último intervalo y una ventana
    // de >= 8 ms. El ajuste de 40 ms va con retraso al frenar; la medida reciente lo acota
    // y detecta paradas en seco con 1-2 muestras.
    double vLastInt = 0.0;
    double vRecent = 0.0;
    {
        const double dtl = double(last.timestampMs - pts[n - 2].timestampMs);
        vLastInt = dtl > 0.0 ? segLen(pts[n - 2], last) / dtl : 0.0;
        qsizetype j = n - 2;
        while (j > 0 && last.timestampMs - pts[j].timestampMs < kRecentMs) {
            --j;
        }
        const double dtr = double(last.timestampMs - pts[j].timestampMs);
        vRecent = dtr > 0.0 ? segLen(pts[j], last) / dtr : 0.0;
    }
    // Historia del ajuste: ~14 px de recorrido (a velocidad alta una ventana de 40 ms abarcaría
    // curvas enteras y llegaría tarde a los giros), entre 16 y 40 ms; mínimo 3 puntos.
    const double fitWindowMs = std::clamp(kFitPathPx / std::max(vRecent * zoom, 1e-3), kFitMinMs, kFitWindowMs);
    // Con tiempos parados o muy viejos no se adivina.
    qsizetype k = n - 3;
    while (k > 0 && last.timestampMs - pts[k - 1].timestampMs <= fitWindowMs) {
        --k;
    }
    if (last.timestampMs - pts[k].timestampMs > kStaleMs || last.timestampMs <= pts[k].timestampMs) {
        return out;
    }
    // Ajuste por mínimos cuadrados anclado en el último punto: d(t) = v t + c t^2 (t <= 0).
    double s2 = 0, s3 = 0, s4 = 0, bx = 0, by = 0, cx = 0, cy = 0;
    for (qsizetype i = k; i < n - 1; ++i) {
        const double t = double(pts[i].timestampMs - last.timestampMs);
        const double dx = pts[i].x - last.x;
        const double dy = pts[i].y - last.y;
        const double t2 = t * t;
        s2 += t2;
        s3 += t2 * t;
        s4 += t2 * t2;
        bx += t * dx;
        by += t * dy;
        cx += t2 * dx;
        cy += t2 * dy;
    }
    if (s2 < 1e-9) {
        return out;
    }
    double vx = bx / s2;
    double vy = by / s2;
    const double lvx = vx; // velocidad lineal pura (para validar la dirección)
    const double lvy = vy;
    double ax = 0.0; // aceleración (2c)
    double ay = 0.0;
    const double det = s2 * s4 - s3 * s3;
    const double span = double(last.timestampMs - pts[k].timestampMs);
    if (span >= 16.0 && det > 1e-6 * s2 * s4) {
        const double qvx = (bx * s4 - cx * s3) / det;
        const double qvy = (by * s4 - cy * s3) / det;
        const double qcx = (s2 * cx - s3 * bx) / det;
        const double qcy = (s2 * cy - s3 * by) / det;
        // La aceleración estimada con 3-5 puntos es ruidosa: se mezcla a medias con la lineal.
        vx = 0.5 * (vx + qvx);
        vy = 0.5 * (vy + qvy);
        ax = 2.0 * qcx * kAccelWeight;
        ay = 2.0 * qcy * kAccelWeight;
    }
    const double speed = std::hypot(vx, vy);
    if (speed < 1e-9) {
        return out;
    }
    // Cota por velocidad reciente (con holgura por el ruido de tiempos/posición).
    // Aceleración sostenida (la velocidad crece a lo largo del horizonte): la velocidad reciente
    // y la fracción de horizonte van por detrás, así que se relajan (no hay riesgo de parada).
    const double accelAlong = (ax * vx + ay * vy) / std::max(speed, 1e-9);
    const double accelGain = smooth01((accelAlong * horizon / std::max(speed, 1e-9) - 0.10) / 0.40);
    const double bound = kRecentSlack * (1.0 + kAccelBoundGain * accelGain)
                         * std::max(vRecent, std::min(vLastInt * 2.0, vRecent * 1.5));
    const double boundScale = std::clamp(bound / speed, 0.0, 1.0);
    // Parada: el último intervalo es mucho más lento que el ajuste.
    const double stopScale = smooth01((vLastInt / speed - kStopLo) / (kStopHi - kStopLo));
    const double speedScale = boundScale * stopScale;
    const double screenSpeed = speed * speedScale * zoom; // px/ms
    if (screenSpeed < kMinSpeedPxMs) {
        return out;
    }
    // El último tramo debe ir en la dirección del movimiento ajustado (si no, hay un giro/rebote).
    const auto& prev = pts[n - 2];
    const double sx = last.x - prev.x;
    const double sy = last.y - prev.y;
    const double sl = std::hypot(sx, sy);
    if (sl < 1e-9) {
        return out;
    }
    const double lspeed = std::hypot(lvx, lvy);
    if (lspeed < 1e-9) {
        return out;
    }
    const double align = std::min((sx * vx + sy * vy) / (sl * speed),
                                  (sx * lvx + sy * lvy) / (sl * lspeed));
    if (align <= 0.5) {
        return out;
    }
    // Frenado: velocidad al final del horizonte frente a la actual (proyectada sobre la dirección).
    const double hx = vx + ax * horizon;
    const double hy = vy + ay * horizon;
    const double ratio = (hx * vx + hy * vy) / (speed * speed);
    if (ratio <= 0.5) {
        return out; // desacelera fuerte o invierte: no se predice (evita rebasar la parada)
    }
    double damp = smooth01((ratio - 0.5) / 0.35) * smooth01((align - 0.5) / 0.4) * speedScale;
    // Poca velocidad: se desvanece la predicción para no temblar al arrancar/parar.
    damp *= smooth01((screenSpeed - kMinSpeedPxMs) / 0.20);
    // Curvas cerradas: giro previsto durante el horizonte (rad).
    const double turn = std::abs(vx * ay - vy * ax) / (speed * speed) * horizon;
    damp *= 1.0 - smooth01((turn - 0.30) / 0.70);
    if (damp <= 0.0) {
        return out;
    }
    // Distancia máxima (mundo): escala con la velocidad (lo que recorre el lápiz en un horizonte,
    // con holgura) entre kCapMinPx y kCapMaxPx de pantalla; ya no depende del grosor.
    const double cap = std::clamp(screenSpeed * horizon * 1.25, kCapMinPx, kCapMaxPx) / zoom;
    auto at = [&](double tau) {
        return QPointF(vx * tau + 0.5 * ax * tau * tau, vy * tau + 0.5 * ay * tau * tau);
    };
    // A velocidad alta el error de dirección/frenado crece con la distancia predicha (y una parada
    // en seco sobrepasa más): se adelanta menos de horizonte completo.
    damp *= 1.0 - (1.0 - kFastFraction) * (1.0 - kAccelFractionRelief * accelGain)
                * smooth01((screenSpeed - 0.30) / 0.60);
    // Presión en caída: el lápiz se está levantando. El adelanto se recoge antes, para que al soltar
    // la tinta ya esté donde se queda y no dé un salto atrás.
    double peak = last.pressure;
    for (qsizetype i = n - 2; i >= 0 && last.timestampMs - pts[i].timestampMs <= kLiftWindowMs; --i)
        peak = std::max(peak, pts[i].pressure);
    if (peak > 0.0)
        damp *= smooth01((last.pressure / peak - kLiftLo) / (kLiftHi - kLiftLo));
    QPointF end = at(horizon) * damp;
    const double len = std::hypot(end.x(), end.y());
    if (len * zoom < 0.5) {
        return out;
    }
    const double scale = len > cap ? cap / len : 1.0;
    for (const double tau : {horizon * 0.5, horizon}) {
        const QPointF d = at(tau) * (damp * scale);
        StrokePoint p = last;
        p.x += d.x();
        p.y += d.y();
        p.timestampMs = last.timestampMs + qint64(std::lround(tau));
        out.append(p);
    }
    return out;
}

std::optional<StrokePoint> predictTip(const Stroke& stroke, double zoom) {
    const auto pts = predictedTipPoints(stroke, zoom);
    if (pts.isEmpty()) {
        return std::nullopt;
    }
    return pts.back();
}

QRectF liveDirtyRect(const Stroke& stroke, double zoom) {
    if (stroke.points.isEmpty()) {
        return {};
    }
    // QRectF::united() ignora rectángulos vacíos, así que se acumula min/max manualmente.
    double l = stroke.points.back().x;
    double r = l;
    double t = stroke.points.back().y;
    double b = t;
    auto add = [&](double x, double y) {
        l = std::min(l, x);
        r = std::max(r, x);
        t = std::min(t, y);
        b = std::max(b, y);
    };
    // A zoom alto, kTailLength fijo en mundo ensucia cientos de px en cada evento de lápiz
    // (ahogando la captura de pantalla en Meet). Escalarlo al zoom manteniendo el margen
    // real que puede cambiar en el extremo final del trazo.
    const bool isCalligraphy =
        (stroke.tool == ToolType::Pen && stroke.tipStyle == int(PenTip::Calligraphy));
    const double minTailWorld = isCalligraphy ? 26.0 : std::max(12.0, stroke.size * 3.5);
    const double tailLength = std::max(minTailWorld, kTailLength / std::max(1.0, zoom));
    double walked = 0.0;
    for (qsizetype i = stroke.points.size() - 1; i >= 0; --i) {
        add(stroke.points[i].x, stroke.points[i].y);
        if (i + 1 < stroke.points.size()) {
            walked += std::hypot(stroke.points[i + 1].x - stroke.points[i].x,
                                 stroke.points[i + 1].y - stroke.points[i].y);
        }
        // >= 10 puntos: el suavizado centrado (hasta radius = 8) y su vecina Catmull-Rom
        // pueden desplazar los últimos puntos del tramo activo.
        if (walked >= tailLength && stroke.points.size() - i >= 10) {
            break;
        }
    }
    for (const auto& tip : predictedTipPoints(stroke, zoom)) {
        add(tip.x, tip.y);
    }
    const double pad = stroke.size * 1.5 + 3.0 + 1.0 / std::max(zoom, 1e-6);
    return QRectF(QPointF(l - pad, t - pad), QPointF(r + pad, b + pad));
}

Stroke withPredictedTip(const Stroke& stroke, double zoom) {
    Stroke copy = stroke;
    copy.points += predictedTipPoints(stroke, zoom);
    return copy;
}

bool trimPenHooks(Stroke& stroke, double zoom) {
    if (!stroke.hasHardwarePressure || stroke.points.size() < 8 || zoom <= 0.0) {
        return false;
    }
    const qint64 duration = stroke.points.back().timestampMs - stroke.points.front().timestampMs;
    if (duration < 20) {
        return false;
    }
    double total = 0.0;
    for (qsizetype i = 1; i < stroke.points.size(); ++i) {
        total += segLen(stroke.points[i - 1], stroke.points[i]);
    }
    const double maxHook = 7.0 / std::max(zoom, 1e-6); // ~7 px de pantalla
    if (total * zoom < 8.0 || total < maxHook * 3.5) { // puntos y tildes no se recortan
        return false;
    }
    bool trimmed = false;
    if (stroke.points.size() >= 10 && total * zoom >= 12.0) {
        const double maxEntryHook = 2.5 / std::max(zoom, 1e-6);
        if (const qsizetype cutEntry = entryHookEnd(stroke.points, maxEntryHook, total); cutEntry > 0) {
            stroke.points.erase(stroke.points.begin(), stroke.points.begin() + cutEntry);
            trimmed = true;
        }
    }
    if (stroke.points.size() >= 8) {
        double postTotal = 0.0;
        for (qsizetype i = 1; i < stroke.points.size(); ++i)
            postTotal += segLen(stroke.points[i - 1], stroke.points[i]);
        if (postTotal * zoom >= 8.0 && postTotal >= maxHook * 3.5) {
            if (const qsizetype cut = hookStart(stroke.points, maxHook, postTotal); cut > 0) {
                stroke.points.resize(cut);
                trimmed = true;
            }
        }
    }
    return trimmed;
}

bool taperPenFlick(Stroke& stroke, double zoom) {
    if (!stroke.hasHardwarePressure) {
        return false;
    }
    auto& pts = stroke.points;
    if (pts.size() < 6 || zoom <= 0.0) {
        return false;
    }
    const qint64 totalDuration = pts.back().timestampMs - pts.front().timestampMs;
    if (totalDuration < 20) {
        return false;
    }
    double baseTotal = 0.0;
    for (qsizetype i = 1; i < pts.size(); ++i) {
        baseTotal += segLen(pts[i - 1], pts[i]);
    }
    if (baseTotal * zoom < 8.0) {
        return false;
    }
    // Velocidad al soltar (px de pantalla/ms) en los últimos ~30 ms.
    const qint64 tEnd = pts.back().timestampMs;
    qsizetype j = pts.size() - 1;
    while (j > 0 && tEnd - pts[j - 1].timestampMs <= 30) {
        --j;
    }
    const qint64 dt = tEnd - pts[j].timestampMs;
    if (dt < 6 || pts.size() - 1 - j < 2) {
        return false;
    }
    double travel = 0.0;
    for (qsizetype k = j + 1; k < pts.size(); ++k) {
        travel += std::hypot(pts[k].x - pts[k - 1].x, pts[k].y - pts[k - 1].y);
    }
    const double speed = travel * zoom / double(dt);
    // < 0.52 px/ms: escritura normal sin alterar el trazo. >= ~1.42 px/ms: remate completo.
    const double k = std::clamp((speed - 0.52) / 0.90, 0.0, 1.0);
    if (k <= 0.0) {
        return false;
    }

    QVector<double> dist(pts.size(), 0.0);
    for (qsizetype i = 1; i < pts.size(); ++i) {
        dist[i] = dist[i - 1] + std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
    }
    const double total = dist.back();
    const double taper = std::min({k * stroke.size * 3.0, k * 18.0 / zoom, total * 0.24});
    if (taper * zoom < 2.0) {
        return false;
    }
    QVector<double> pressures;
    pressures.reserve(pts.size());
    for (const auto& p : pts) {
        pressures.append(p.pressure);
    }
    std::nth_element(pressures.begin(), pressures.begin() + pressures.size() / 2, pressures.end());
    const double median = pressures[pressures.size() / 2];
    bool changed = false;
    for (qsizetype i = pts.size() - 1; i >= 0 && total - dist[i] <= taper; --i) {
        const double t = std::clamp((total - dist[i]) / taper, 0.0, 1.0);
        const double s = t * t * (3.0 - 2.0 * t);
        const double cap = median * (kFlickTip + (1.0 - kFlickTip) * s);
        if (pts[i].pressure > cap) {
            pts[i].pressure = cap;
            changed = true;
        }
    }
    return changed;
}

bool InkSmoother::add(Stroke& stroke, const StrokePoint& pt) {
    auto& pts = stroke.points;
    const qsizetype n = pts.size();
    if (m_minStep > 0.0 && n >= 2) {
        const bool consistent = m_raw.size() == n && m_rawPressure.size() == n && m_rawTilt.size() == n;
        const QPointF a = consistent ? m_raw[n - 2] : QPointF(pts[n - 2].x, pts[n - 2].y);
        if (std::hypot(pt.x - a.x(), pt.y - a.y()) < m_minStep) {
            pts.back() = pt; // la punta sigue al lápiz; el ancla (penúltimo) no se mueve
            if (consistent) {
                m_raw.removeLast();
                m_rawPressure.removeLast();
                m_rawTilt.removeLast();
            }
            push(stroke);
            return false;
        }
    }
    pts.append(pt);
    push(stroke);
    return true;
}

void InkSmoother::reset(double sigmaWorld, int radius, double minStepWorld) {
    m_raw.clear();
    m_rawPressure.clear();
    m_rawTilt.clear();
    m_minStep = minStepWorld;
    m_sigma = sigmaWorld;
    m_radius = std::clamp(radius, 1, kMaxRadius);
}

// Suavizado centrado de presion (sin retraso), misma ventana y pesos gaussianos por distancia
// recorrida que la posicion. Sin sigma (<= 0) se aplica una ventana ligera de radio 2 con pesos
// por indice para quitar ruido sin desplazar la presion. El ultimo punto conserva la presion cruda.
// La inclinacion (tiltX/tiltY) se suaviza igual que la presion (mismos pesos) para que el ancho
// del lapiz no tiemble; con tilt 0 constante (raton) el resultado es exactamente 0.
void InkSmoother::smoothPressure(QVector<StrokePoint>& pts) {
    const qsizetype n = m_raw.size();
    const bool light = m_sigma <= 0.0;
    const int radius = std::min(m_radius, light ? 2 : 4);
    const double idxSigma = light ? 1.0 : std::clamp(1.15 + 0.22 * double(radius), 1.25, 2.0);
    for (qsizetype i = std::max<qsizetype>(1, n - 1 - radius); i < n; ++i) {
        const qsizetype r = std::min<qsizetype>({qsizetype(radius), i, n - 1 - i});
        if (r <= 0) {
            pts[i].pressure = m_rawPressure[i];
            pts[i].tiltX = m_rawTilt[i].x();
            pts[i].tiltY = m_rawTilt[i].y();
            continue;
        }
        double sp = m_rawPressure[i];
        double stx = m_rawTilt[i].x();
        double sty = m_rawTilt[i].y();
        double sw = 1.0;
        for (int side : {-1, 1}) {
            for (qsizetype d = 1; d <= r; ++d) {
                const double w = std::exp(-0.5 * double(d * d) / (idxSigma * idxSigma));
                sp += m_rawPressure[i + side * d] * w;
                stx += m_rawTilt[i + side * d].x() * w;
                sty += m_rawTilt[i + side * d].y() * w;
                sw += w;
            }
        }
        pts[i].pressure = sp / sw;
        pts[i].tiltX = stx / sw;
        pts[i].tiltY = sty / sw;
    }
}

// Inicio de trazo: muchas tabletas mandan el primer punto con presión ~0 (o un salto) antes de
// la presión real. Los puntos iniciales con presión < kStartPressureMin se sustituyen por la del
// primer punto con presión >= umbral dentro de los primeros kStartWindowMs; así no sale un hilo
// finísimo ni una mancha al arrancar. Se aplica a los datos crudos del suavizador (igual en vivo
// y al soltar). Solo con presión de hardware.
void InkSmoother::repairStartPressure(Stroke& stroke) {
    if (!stroke.hasHardwarePressure) {
        return;
    }
    const auto& pts = stroke.points;
    const qsizetype n = m_rawPressure.size();
    if (n < 2 || n != pts.size() || m_rawPressure[0] >= kStartPressureMin) {
        return;
    }
    const qint64 t0 = pts[0].timestampMs;
    const qsizetype last = n - 1;
    // Solo cuando el último punto es el primero válido: los anteriores (todos bajos) se reparan.
    if (m_rawPressure[last] < kStartPressureMin || pts[last].timestampMs - t0 > kStartWindowMs) {
        return;
    }
    for (qsizetype i = 1; i < last; ++i) {
        if (m_rawPressure[i] >= kStartPressureMin) {
            return; // ya hubo un punto válido: reparado antes
        }
    }
    for (qsizetype i = 0; i < last; ++i) {
        m_rawPressure[i] = m_rawPressure[last];
        stroke.points[i].pressure = m_rawPressure[last];
    }
}

void InkSmoother::push(Stroke& stroke) {
    auto& pts = stroke.points;
    if (pts.isEmpty()) {
        m_raw.clear();
        m_rawPressure.clear();
        m_rawTilt.clear();
        return;
    }
    // Si el trazo fue reescrito por fuera (p. ej. Shift), reconstruir desde pts.
    if (m_raw.size() != pts.size() - 1 || m_rawPressure.size() != m_raw.size()
        || m_rawTilt.size() != m_raw.size()) {
        m_raw.clear();
        m_rawPressure.clear();
        m_rawTilt.clear();
        for (qsizetype i = 0; i + 1 < pts.size(); ++i) {
            m_raw.append({pts[i].x, pts[i].y});
            m_rawPressure.append(pts[i].pressure);
            m_rawTilt.append({pts[i].tiltX, pts[i].tiltY});
        }
    }
    m_raw.append({pts.back().x, pts.back().y});
    m_rawPressure.append(pts.back().pressure);
    m_rawTilt.append({pts.back().tiltX, pts.back().tiltY});
    const qsizetype n = m_raw.size();
    repairStartPressure(stroke);
    smoothPressure(pts);
    if (m_sigma <= 0.0) {
        return;
    }
    for (qsizetype i = std::max<qsizetype>(1, n - 1 - m_radius); i < n; ++i) {
        const qsizetype r = std::min<qsizetype>({qsizetype(m_radius), i, n - 1 - i});
        if (r <= 0) {
            pts[i].x = m_raw[i].x();
            pts[i].y = m_raw[i].y();
            continue;
        }

        // Proteger esquinas agudas reduciendo sigma según el giro entre entrante y saliente,
        // ignorando micro-escalones ruidosos del sensor y curvas suaves pequeñas (como 'o'/'a'/'e').
        double localSigma = m_sigma;
        const QPointF vIn = m_raw[i] - m_raw[i - 1];
        const QPointF vOut = m_raw[i + 1] - m_raw[i];
        const double lIn = std::hypot(vIn.x(), vIn.y());
        const double lOut = std::hypot(vOut.x(), vOut.y());
        double cornerCos = 1.0;
        if (!stroke.hasHardwarePressure) {
            const double minCornerStep = m_minStep > 0.0 ? m_minStep * 2.5 : 2.2;
            if (lIn > minCornerStep && lOut > minCornerStep)
                cornerCos = (vIn.x() * vOut.x() + vIn.y() * vOut.y()) / (lIn * lOut);
        } else {
            const double smallStep = (m_minStep > 0.0) ? (m_minStep * 2.5) : 1.8;
            const bool hasAdj = (lIn > 1e-6 && lOut > 1e-6);
            const double cosAdj = hasAdj
                ? std::clamp((vIn.x() * vOut.x() + vIn.y() * vOut.y()) / (lIn * lOut), -1.0, 1.0)
                : 1.0;
            bool hasChord = false;
            double cosChord = 1.0;
            if (r >= 2) {
                const double targetChord = std::max(localSigma * 1.6, m_minStep * 3.5);
                auto findAnchor = [&](int dir) {
                    qsizetype idx = i;
                    double walked = 0.0;
                    for (qsizetype d = 1; d <= r; ++d) {
                        const qsizetype prevIdx = idx;
                        idx = i + dir * d;
                        walked += std::hypot(m_raw[idx].x() - m_raw[prevIdx].x(),
                                             m_raw[idx].y() - m_raw[prevIdx].y());
                        if (walked >= targetChord)
                            break;
                    }
                    return m_raw[idx];
                };
                const QPointF cIn = m_raw[i] - findAnchor(-1);
                const QPointF cOut = findAnchor(1) - m_raw[i];
                const double lcIn = std::hypot(cIn.x(), cIn.y());
                const double lcOut = std::hypot(cOut.x(), cOut.y());
                if (lcIn > 1e-6 && lcOut > 1e-6) {
                    cosChord = std::clamp((cIn.x() * cOut.x() + cIn.y() * cOut.y()) / (lcIn * lcOut), -1.0, 1.0);
                    hasChord = true;
                }
            }
            if (hasChord) {
                // Con micro-pasos ruidosos solo manda la cuerda; con pasos normales ambos deben girar fuerte.
                cornerCos = (lIn < smallStep || lOut < smallStep)
                    ? cosChord
                    : std::max(cosAdj, cosChord);
            } else if (lIn > smallStep && lOut > smallStep) {
                cornerCos = cosAdj;
            }
        }
        if (cornerCos < 0.30) {
            const double sharpness = std::clamp((0.30 - cornerCos) / 0.35, 0.0, 1.0);
            localSigma *= (1.0 - 0.92 * sharpness);
        }
        if (!stroke.hasHardwarePressure && m_minStep > 0.0) {
            localSigma = std::max(localSigma, std::min(m_sigma, m_minStep * 0.85));
        }
        if (localSigma <= 1e-6) {
            pts[i].x = m_raw[i].x();
            pts[i].y = m_raw[i].y();
            continue;
        }

        // Ventana simétrica para no arrastrar puntos cercanos a los extremos hacia adentro.
        double sx = m_raw[i].x();
        double sy = m_raw[i].y();
        double sw = 1.0;
        for (int side : {-1, 1}) {
            double s = 0.0;
            for (qsizetype d = 1; d <= r; ++d) {
                const QPointF a = m_raw[i + side * (d - 1)];
                const QPointF b = m_raw[i + side * d];
                s += std::hypot(b.x() - a.x(), b.y() - a.y());
                const double w = std::exp(-0.5 * s * s / (localSigma * localSigma));
                sx += b.x() * w;
                sy += b.y() * w;
                sw += w;
            }
        }
        pts[i].x = sx / sw;
        pts[i].y = sy / sw;
    }
}

bool refineStrokePreservingCorners(Stroke& stroke, double zoom) {
    auto& pts = stroke.points;
    const qsizetype n = pts.size();
    if (n < 5)
        return false;

    const double chordTarget = 4.0 / std::max(zoom, 0.25);
    const double chordTarget2 = 2.0 / std::max(zoom, 0.25);
    QVector<bool> pinned(n, false);
    QVector<double> cosChord4(n, 1.0);
    QVector<double> cosChord2(n, 1.0);
    pinned[0] = true;
    pinned[n - 1] = true;

    for (qsizetype i = 1; i + 1 < n; ++i) {
        const double ax = pts[i].x - pts[i - 1].x;
        const double ay = pts[i].y - pts[i - 1].y;
        const double bx = pts[i + 1].x - pts[i].x;
        const double by = pts[i + 1].y - pts[i].y;
        const double la = std::hypot(ax, ay);
        const double lb = std::hypot(bx, by);
        if (la < 1e-6 || lb < 1e-6) {
            pinned[i] = true;
            continue;
        }
        const double cosAdj = (ax * bx + ay * by) / (la * lb);
        if (la >= chordTarget * 0.8 && lb >= chordTarget * 0.8 && cosAdj < 0.25)
            pinned[i] = true;

        auto walkCos = [&](double target) {
            auto walkAnchor = [&](int dir) {
                qsizetype idx = i;
                double walked = 0.0;
                while (true) {
                    const qsizetype nextIdx = idx + dir;
                    if (nextIdx < 0 || nextIdx >= n)
                        break;
                    walked += segLen(pts[idx], pts[nextIdx]);
                    idx = nextIdx;
                    if (walked >= target)
                        break;
                }
                return QPointF(pts[idx].x, pts[idx].y);
            };
            const QPointF pPrev = walkAnchor(-1);
            const QPointF pNext = walkAnchor(1);
            const double cxIn = pts[i].x - pPrev.x();
            const double cyIn = pts[i].y - pPrev.y();
            const double cxOut = pNext.x() - pts[i].x;
            const double cyOut = pNext.y() - pts[i].y;
            const double lcIn = std::hypot(cxIn, cyIn);
            const double lcOut = std::hypot(cxOut, cyOut);
            return (lcIn > 1e-6 && lcOut > 1e-6)
                ? std::clamp((cxIn * cxOut + cyIn * cyOut) / (lcIn * lcOut), -1.0, 1.0)
                : 1.0;
        };
        cosChord4[i] = walkCos(chordTarget);
        cosChord2[i] = walkCos(chordTarget2);
    }

    // Solo fijar esquinas reales (>110° en 4 px o vértice agudo ~90° localizado en 2 px),
    // nunca curvas suaves de letras pequeñas ('e', 'o', 's', 'a').
    auto isTrueCorner = [&](qsizetype idx) {
        return cosChord4[idx] < -0.20 || (cosChord4[idx] < 0.25 && cosChord2[idx] < 0.35);
    };
    for (qsizetype i = 1; i + 1 < n; ++i) {
        if (!isTrueCorner(i))
            continue;
        qsizetype j = i;
        qsizetype minIdx = i;
        while (j + 1 < n - 1 && isTrueCorner(j + 1)) {
            ++j;
            if (cosChord4[j] < cosChord4[minIdx])
                minIdx = j;
        }
        pinned[minIdx] = true;
        i = j;
    }

    auto taubinStep = [&](const QVector<StrokePoint>& src, double weight) {
        QVector<StrokePoint> dst = src;
        for (qsizetype i = 1; i + 1 < n; ++i) {
            if (pinned[i])
                continue;
            const double dPrev = std::max(segLen(src[i - 1], src[i]), 1e-4);
            const double dNext = std::max(segLen(src[i], src[i + 1]), 1e-4);
            const double denom = dPrev + dNext;
            const double avgX = (dNext * src[i - 1].x + dPrev * src[i + 1].x) / denom;
            const double avgY = (dNext * src[i - 1].y + dPrev * src[i + 1].y) / denom;
            dst[i].x = src[i].x + weight * (avgX - src[i].x);
            dst[i].y = src[i].y + weight * (avgY - src[i].y);
        }
        return dst;
    };

    QVector<StrokePoint> work = pts;
    for (int pass = 0; pass < 2; ++pass) {
        work = taubinStep(work, 0.33);
        work = taubinStep(work, -0.34);
    }

    pts = std::move(work);
    return true;
}


void FluidPen::reset(double spacingWorld) {
    *this = {};
    m_spacing = spacingWorld;
}

void FluidPen::add(Stroke& stroke, const StrokePoint& pt) {
    auto& pts = stroke.points;
    if (m_received == 0 || pts.isEmpty()) {
        pts = {pt};
        m_control = pt;
        m_received = 1;
        return;
    }
    pts.resize(pts.size() - m_tipPoints);
    const StrokePoint from = pts.back();
    const auto blend = [](const StrokePoint& a, const StrokePoint& b, double t) {
        return StrokePoint{std::lerp(a.x, b.x, t), std::lerp(a.y, b.y, t), std::lerp(a.pressure, b.pressure, t),
                           a.timestampMs + qint64(std::llround(double(b.timestampMs - a.timestampMs) * t)),
                           std::lerp(a.tiltX, b.tiltX, t), std::lerp(a.tiltY, b.tiltY, t)};
    };
    // Curva desde lo último trazado hasta `end`, saliendo hacia el último punto recibido.
    const auto curveTo = [&](const StrokePoint& end, int maxSteps) {
        const StrokePoint start = pts.back();
        const double len = segLen(start, m_control) + segLen(m_control, end);
        const int steps = std::clamp(int(std::ceil(len / (m_spacing * 0.3))), 2, maxSteps);
        for (int i = 1; i <= steps; ++i) {
            const double t = double(i) / steps;
            const double u = 1.0 - t;
            StrokePoint p = blend(start, end, t);
            p.x = u * u * start.x + 2.0 * u * t * m_control.x + t * t * end.x;
            p.y = u * u * start.y + 2.0 * u * t * m_control.y + t * t * end.y;
            pts.append(p);
        }
    };
    // Suma la distancia de cada aviso, no el avance: escribiendo despacio se toman más puntos.
    m_travel += segLen(from, pt);
    if (m_travel > m_spacing) {
        m_travel = 0.0;
        StrokePoint end = blend(m_control, pt, 0.5);
        if (m_received == 1) {
            pts.append(end);
        } else {
            end.pressure = pt.pressure;
            curveTo(end, 12);
        }
        m_control = pt;
        m_received = 2;
    }
    const qsizetype fixed = pts.size();
    if (m_received == 1 || segLen(m_control, pt) < m_spacing * 0.05)
        pts.append(pt);
    else
        curveTo(pt, 4); // la punta también es curva: con una recta quedaba un quiebre al final
    m_tipPoints = pts.size() - fixed;
}
} // namespace finily
