// Banco de pruebas de escritura ("ink replay").
//
// Genera (o carga de tests/data/*.json) trazos de escritura realistas y los pasa por una
// simulacion del pipeline real del lienzo:
//   VelocityGaussianStabilizer.filter -> append -> InkSmoother.push -> (cada 16 ms) advance +
//   predictedTipPoints + drawLive; al soltar: trimPenHooks / taperPenFlick + drawStroke.
// Mide:
//   (a) vivo vs final fuera de la zona de remate,
//   (b) estabilidad: los pixeles fuera del area sucia (liveDirtyRect) no cambian entre cuadros,
//   (c) prediccion de la punta (media / p95 / sobrepaso en paradas),
//   (d) coste por cuadro con 500 vs 5000 puntos (debe ser ~O(cola), no O(n)),
//   (e) lisura del contorno de la cinta en letras pequenas (sin picos / rizos).
// Los umbrales estan calibrados con el estado de la tinta en el momento de escribir el test
// (ver comentarios de cada seccion: "medido" = valor observado, "umbral" = limite con margen).
//
// Formato de grabacion (tests/data/*.json): [{x,y,pressure,t,tiltX,tiltY}, ...] con t en ms.
// Para regenerar los ejemplos: FINILY_WRITE_INK_FIXTURES=1 ./test_ink_replay
#include "core/Types.h"
#include "engine/InkEngine.h"
#include "engine/LiveStroke.h"

#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>

using namespace finily;

namespace {

// ---------------------------------------------------------------- generador determinista
struct Rng {
    uint64_t s = 0x9E3779B97F4A7C15ULL;
    explicit Rng(uint64_t seed = 1) { s ^= seed * 0xD1B54A32D192ED03ULL; next(); next(); }
    uint32_t next() {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;   // xorshift64
        return uint32_t(s >> 16);
    }
    double uni() { return double(next() & 0xFFFFFF) / double(0x1000000); }          // [0,1)
    double sym() { return uni() * 2.0 - 1.0; }                                       // [-1,1)
};

struct GenOpts {
    double xh = 13.5;          // altura de x en px a zoom 1 (~3.6 mm): letras e/l/o pequenas
    double vBase = 0.18;       // px/ms en tramos rectos (0.18 = lento, 0.9 = rapido)
    double noise = 0.3;        // ruido de sensor +-px
    double jitterMs = 1.0;     // jitter de timestamps +-ms
    bool hooks = true;         // ganchos de inicio / fin
    int reps = 3;              // repeticiones de la palabra (un solo trazo continuo)
    uint64_t seed = 7;
    QPointF origin{30.0, 60.0};
};

// Palabra cursiva sintetica en unidades de xh (baseline y=0, arriba = negativo).
QPainterPath cursivePath(const QString& word, const GenOpts& o) {
    // waypoints por letra: Catmull-Rom uniforme -> Bezier
    struct L { QVector<QPointF> pts; double adv; };
    const QMap<QChar, L> letters = {
        {'h', {{{0, 0}, {0.2, -1.2}, {0.45, -2.3}, {0.55, -2.1}, {0.3, -0.8}, {0.2, 0.0},
                {0.45, -0.7}, {0.9, -1.0}, {1.25, -0.6}, {1.3, 0.0}}, 1.3}},
        {'o', {{{1.6, -0.3}, {1.8, -0.8}, {2.15, -1.0}, {2.5, -0.55}, {2.3, 0.0}, {1.95, -0.4},
                {2.05, -0.9}, {2.5, -1.0}, {2.9, -1.0}}, 1.6}},
        {'l', {{{3.2, -1.2}, {3.45, -2.3}, {3.7, -2.25}, {3.5, -1.2}, {3.25, -0.1}, {3.5, 0.0},
                {3.9, -0.5}}, 1.0}},
        {'a', {{{4.2, -0.9}, {3.95, -1.0}, {3.8, -0.5}, {4.15, 0.0}, {4.55, -0.5}, {4.55, -1.0},
                {4.55, -0.3}, {4.8, 0.0}, {5.2, -0.3}}, 1.3}},
        {'e', {{{0.0, -0.5}, {0.5, -0.7}, {0.6, -1.0}, {0.2, -1.0}, {-0.1, -0.5}, {0.2, 0.0},
                {0.6, -0.1}, {0.9, -0.4}}, 0.9}},
    };
    QVector<QPointF> wp;
    double xoff = 0;
    for (const QChar c : word) {
        if (!letters.contains(c))
            continue;
        const L& l = letters[c];
        // 'e' usa coordenadas locales; las demas ya estan en la palabra "hola"
        const double dx = (c == 'e') ? xoff : 0.0;
        for (const QPointF& p : l.pts)
            wp.push_back({p.x() + dx, p.y()});
        if (c == 'e')
            xoff += 1.1;
    }
    QPainterPath path;
    auto sc = [&](QPointF p) { return QPointF(o.origin.x() + p.x() * o.xh, o.origin.y() + p.y() * o.xh); };
    path.moveTo(sc(wp.front()));
    for (qsizetype i = 0; i + 1 < wp.size(); ++i) {
        const QPointF p0 = sc(wp[std::max<qsizetype>(0, i - 1)]);
        const QPointF p1 = sc(wp[i]);
        const QPointF p2 = sc(wp[i + 1]);
        const QPointF p3 = sc(wp[std::min<qsizetype>(wp.size() - 1, i + 2)]);
        path.cubicTo(p1 + (p2 - p0) / 6.0, p2 - (p3 - p1) / 6.0, p2);
    }
    return path;
}

// Muestrea a 200 Hz con velocidad dependiente de la curvatura, presion con arranque/levantado,
// ruido de sensor y jitter de reloj. `truth` recibe la posicion sin ruido de cada muestra.
QVector<StrokePoint> sampleCurve(const QPainterPath& path, const GenOpts& o) {
    Rng rng(o.seed);
    const double len = path.length();
    auto at = [&](double s) { return path.pointAtPercent(std::clamp(s / len, 0.0, 1.0)); };
    auto speedAt = [&](double s) {
        const QPointF a = at(s - 1.0), b = at(s), c = at(s + 1.0);
        const QPointF d1 = b - a, d2 = c - b;
        const double cross = d1.x() * d2.y() - d1.y() * d2.x();
        const double kappa = std::abs(cross) / std::max(1e-6, std::hypot(d1.x(), d1.y()) * std::hypot(d2.x(), d2.y())); // ~rad/px
        return o.vBase * std::clamp(1.0 / (1.0 + 6.0 * kappa), 0.3, 1.0);
    };
    // duracion total aproximada para la rampa de presion
    double tTotal = 0;
    for (double s = 0; s < len; s += 1.0)
        tTotal += 1.0 / speedAt(s);
    QVector<StrokePoint> out;
    double s = 0, t = 0;
    const double dtStep = 5.0; // 200 Hz
    while (s < len) {
        QPointF p = at(s);
        const double rampIn = std::clamp(t / 80.0, 0.0, 1.0);
        const double rampOut = std::clamp((tTotal - t) / 80.0, 0.0, 1.0);
        double pr = (0.55 + 0.2 * std::sin(2.0 * M_PI * t / 300.0)) * std::min(rampIn, rampOut);
        pr = std::clamp(pr, 0.04, 1.0);
        StrokePoint sp;
        sp.x = p.x() + o.noise * rng.sym();
        sp.y = p.y() + o.noise * rng.sym();
        sp.pressure = std::clamp(pr + 0.01 * rng.sym(), 0.02, 1.0);
        sp.timestampMs = qint64(std::llround(1000.0 + t + o.jitterMs * rng.sym()));
        sp.tiltX = 8.0 + 2.0 * rng.sym();
        sp.tiltY = -4.0 + 2.0 * rng.sym();
        if (!out.isEmpty() && sp.timestampMs <= out.back().timestampMs)
            sp.timestampMs = out.back().timestampMs + 1;
        out.push_back(sp);
        s += speedAt(s) * dtStep;
        t += dtStep;
    }
    if (o.hooks && out.size() > 6) {
        // gancho de inicio: el lapiz toca, da un tiron de 2-3 px en direccion equivocada con
        // poca presion y luego arranca.
        const StrokePoint first = out.front();
        const QPointF dir = QPointF(out[3].x - first.x, out[3].y - first.y);
        const double dl = std::max(1e-3, std::hypot(dir.x(), dir.y()));
        QVector<StrokePoint> pre;
        for (int k = 3; k >= 1; --k) {
            StrokePoint h = first;
            h.x = first.x - dir.x() / dl * 1.2 * k + (-dir.y() / dl) * 0.9 * k;
            h.y = first.y - dir.y() / dl * 1.2 * k + (dir.x() / dl) * 0.9 * k;
            h.pressure = 0.04 + 0.03 * (3 - k);
            h.timestampMs = first.timestampMs - 4 * k;
            pre.push_back(h);
        }
        for (const auto& h : out) pre.push_back(h);
        out = pre;
        // gancho de fin: 3 muestras que doblan ~70 grados mientras la presion cae.
        const StrokePoint last = out.back();
        const StrokePoint prev = out[out.size() - 2];
        const double ang = std::atan2(last.y - prev.y, last.x - prev.x) + 1.2;
        for (int k = 1; k <= 3; ++k) {
            StrokePoint h = last;
            h.x = last.x + std::cos(ang) * 1.6 * k;
            h.y = last.y + std::sin(ang) * 1.6 * k;
            h.pressure = std::max(0.02, last.pressure * (1.0 - 0.3 * k));
            h.timestampMs = last.timestampMs + 5 * k;
            out.push_back(h);
        }
    }
    return out;
}

// "hola" repetida en un solo trazo: encadena traslaciones de la palabra.
QVector<StrokePoint> genHola(const GenOpts& o) {
    QVector<StrokePoint> all;
    qint64 tOff = 0;
    for (int r = 0; r < std::max(1, o.reps); ++r) {
        GenOpts oo = o;
        oo.origin = QPointF(o.origin.x() + r * 5.6 * o.xh, o.origin.y());
        oo.seed = o.seed + uint64_t(r);
        oo.hooks = o.hooks && (r == 0 || r == o.reps - 1);
        auto part = sampleCurve(cursivePath(QStringLiteral("hola"), oo), oo);
        if (r > 0 && !part.isEmpty()) {
            tOff = all.back().timestampMs + 5 - part.front().timestampMs;
            // sin gancho en union: continua el trazo
        }
        for (auto p : part) {
            p.timestampMs += tOff;
            all.push_back(p);
        }
    }
    return all;
}

// Letras pequenas sueltas: "eee" (3.6 mm) a velocidad lenta.
QVector<StrokePoint> genSmallE(const GenOpts& o) {
    GenOpts oo = o;
    oo.hooks = false;
    QPainterPath path;
    QPainterPath one = cursivePath(QStringLiteral("e"), oo);
    path = one;
    for (int i = 1; i < 4; ++i) {
        QTransform tr;
        tr.translate(i * 1.1 * oo.xh, 0);
        path.connectPath(tr.map(one));
    }
    return sampleCurve(path, oo);
}

// Linea rapida que se detiene en seco y se queda quieta `holdMs` con ruido de sensor.
// `stopPoint` y `stopT` devuelven donde y cuando paro.
QVector<StrokePoint> genFastStop(QPointF* stopPoint, qint64* stopT, double xh = 13.5) {
    Rng rng(99);
    QVector<StrokePoint> out;
    const double v = 1.2; // px/ms
    double t = 0, x = 30;
    while (x < 230) {
        StrokePoint sp;
        sp.x = x + 0.3 * rng.sym();
        sp.y = 40 + 8.0 * std::sin(x * 0.05) * 0.0 + 0.3 * rng.sym();
        sp.pressure = 0.6;
        sp.timestampMs = qint64(std::llround(1000.0 + t));
        out.push_back(sp);
        x += v * 5.0;
        t += 5.0;
    }
    const QPointF stop(x, 40);
    *stopPoint = stop;
    *stopT = qint64(std::llround(1000.0 + t));
    for (int i = 0; i < 20; ++i) { // 100 ms quieto
        StrokePoint sp;
        sp.x = stop.x() + 0.3 * rng.sym();
        sp.y = stop.y() + 0.3 * rng.sym();
        sp.pressure = 0.6;
        sp.timestampMs = qint64(std::llround(1000.0 + t));
        out.push_back(sp);
        t += 5.0;
    }
    Q_UNUSED(xh);
    return out;
}

// Garabato de bucles (tipo "eeee") con n puntos: para medir escalado con la longitud del trazo.
QVector<StrokePoint> genLoops(int n) {
    QVector<StrokePoint> out;
    out.reserve(n);
    Rng rng(5);
    for (int i = 0; i < n; ++i) {
        const double w = 0.45;
        StrokePoint sp;
        sp.x = 20.0 + 0.35 * i + 7.0 * std::sin(w * i) + 0.3 * rng.sym();
        sp.y = 40.0 + 7.0 * std::cos(w * i) + 0.3 * rng.sym();
        sp.pressure = 0.5 + 0.2 * std::sin(i * 0.05);
        sp.timestampMs = 1000 + qint64(i) * 5;
        sp.tiltX = 6; sp.tiltY = -3;
        out.push_back(sp);
    }
    return out;
}

// ---------------------------------------------------------------- grabaciones JSON
QVector<StrokePoint> loadRecording(const QString& path) {
    QVector<StrokePoint> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const auto doc = QJsonDocument::fromJson(f.readAll());
    for (const auto& v : doc.array()) {
        const auto o = v.toObject();
        StrokePoint p;
        p.x = o["x"].toDouble();
        p.y = o["y"].toDouble();
        p.pressure = o["pressure"].toDouble(0.5);
        p.timestampMs = qint64(o["t"].toDouble());
        p.tiltX = o["tiltX"].toDouble();
        p.tiltY = o["tiltY"].toDouble();
        out.push_back(p);
    }
    return out;
}

bool saveRecording(const QString& path, const QVector<StrokePoint>& pts) {
    QJsonArray arr;
    auto r3 = [](double v) { return std::round(v * 1000.0) / 1000.0; };
    for (const auto& p : pts)
        arr.push_back(QJsonObject{{"x", r3(p.x)}, {"y", r3(p.y)}, {"pressure", r3(p.pressure)},
                                  {"t", double(p.timestampMs)}, {"tiltX", r3(p.tiltX)},
                                  {"tiltY", r3(p.tiltY)}});
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    return true;
}

// ---------------------------------------------------------------- replay
struct Tool {
    const char* name;
    ToolType tool;
    int tip;
};
const Tool kTools[] = {
    {"Fountain", ToolType::Pen, int(PenTip::Fountain)},
    {"Ballpoint", ToolType::Pen, int(PenTip::Ballpoint)},
    {"Pencil", ToolType::Pen, int(PenTip::Pencil)},
    {"Calligraphy", ToolType::Pen, int(PenTip::Calligraphy)},
    {"Chalk", ToolType::Pen, int(PenTip::Chalk)},
};

struct ReplayOpts {
    Tool tool = kTools[0];
    double size = 3.0;
    double stabilizer = 0.45;      // preset medio (sigma 1.6, radio 5)
    double zoom = 1.0;
    bool prediction = true;
    bool collectStability = true;  // compara cuadros consecutivos
};

struct ReplayResult {
    Stroke live;            // trazo al soltar, antes de trim/taper
    Stroke finalStroke;     // tras trimPenHooks / taperPenFlick
    QImage lastFrame;       // ultimo cuadro en vivo
    QVector<StrokePoint> lastPredicted; // puntos predichos del ultimo cuadro
    QSize pixels;
    int frames = 0;
    bool eligible = false;
    // (b)
    qint64 stabilityChangedPixels = 0;
    qint64 stabilityChangedFrames = 0;
    double allowedAreaSum = 0;    // fraccion media de imagen permitida a cambiar (sanidad)
    qint64 diffFrames = 0;        // cuadros consecutivos que si cambiaron algo
    // (c)
    QVector<double> predErr;      // |pred - real(t+16)|
    QVector<double> baseErr;      // |ultimo punto - real(t+16)|
    QVector<double> accelErr;     // idem, solo en fases de aceleracion
    int accelEmpty = 0;           // cuadros en aceleracion sin ninguna prediccion
    QVector<double> accelLag;     // fraccion del avance real no cubierta (>0 = va por detras)
    QVector<double> steadyErr;    // idem, resto (no aceleracion)
    int predictedFrames = 0;
    double maxOvershoot = 0;      // solo con stopPoint
};

QPointF interpAt(const QVector<StrokePoint>& raw, double t) {
    if (raw.isEmpty()) return {};
    if (t <= raw.front().timestampMs) return {raw.front().x, raw.front().y};
    for (qsizetype i = 1; i < raw.size(); ++i) {
        if (raw[i].timestampMs >= t) {
            const auto& a = raw[i - 1];
            const auto& b = raw[i];
            const double u = (t - a.timestampMs) / std::max<double>(1.0, double(b.timestampMs - a.timestampMs));
            return {a.x + (b.x - a.x) * u, a.y + (b.y - a.y) * u};
        }
    }
    return {raw.back().x, raw.back().y};
}

QSize pixelsFor(const QVector<StrokePoint>& raw, double zoom, double pad = 40) {
    double r = 0, b = 0;
    for (const auto& p : raw) { r = std::max(r, p.x); b = std::max(b, p.y); }
    return QSize(int(std::ceil(r * zoom + pad)), int(std::ceil(b * zoom + pad)));
}

Stroke makeStroke(const ReplayOpts& o) {
    Stroke s;
    s.id = QStringLiteral("replay");
    s.tool = o.tool.tool;
    s.tipStyle = o.tool.tip;
    s.color = QColor(QStringLiteral("#1d1d1f"));
    s.size = o.size;
    s.hasHardwarePressure = true;
    s.pressureSensitivity = 0.5;
    s.pressureProfile = PressureProfile::Light;
    return s;
}

int smootherRadius(double stabilizer) { return 3 + int(std::lround(5.0 * stabilizer)); }
double smootherSigma(double stabilizer) {
    return std::array<double, 3>{0.6, 1.6, 3.0}[size_t(stabilizerPresetIndex(stabilizer))];
}

bool grayDiffers(QRgb a, QRgb b, int thr) { return std::abs(qGray(a) - qGray(b)) > thr; }

ReplayResult replay(const QVector<StrokePoint>& raw, const ReplayOpts& o,
                    std::optional<QPointF> stopPoint = std::nullopt, qint64 stopT = 0) {
    ReplayResult res;
    const Viewport vp{0.0, 0.0, o.zoom};
    res.pixels = pixelsFor(raw, o.zoom);

    VelocityGaussianStabilizer stab;
    stab.setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);
    InkSmoother smoother;
    smoother.reset(smootherSigma(o.stabilizer) / o.zoom, smootherRadius(o.stabilizer),
                   InkSmoother::kMinStepPx / o.zoom);
    LiveInkRenderer renderer;
    QImage layer;
    renderer.reset(layer);

    Stroke stroke = makeStroke(o);
    stroke.points.append(stab.filter(raw.front()));
    smoother.push(stroke);
    bool pending = false;

    QImage prev;
    QRectF prevDirty;
    QImage frame(res.pixels, QImage::Format_ARGB32_Premultiplied);

    auto doFrame = [&](qint64 frameT) {
        Q_UNUSED(frameT);
        if (stroke.points.size() < 2)
            return;
        if (pending) {
            renderer.advance(stroke, layer, vp, res.pixels, 1.0);
            pending = false;
        }
        const QVector<StrokePoint> predicted =
            o.prediction ? predictedTipPoints(stroke, o.zoom) : QVector<StrokePoint>();
        frame.fill(Qt::white);
        {
            QPainter p(&frame);
            p.setRenderHint(QPainter::Antialiasing, true);
            if (LiveInkRenderer::eligible(stroke) && renderer.usable(vp, res.pixels, 1.0)) {
                renderer.drawLive(p, stroke, predicted, layer, QRect(QPoint(0, 0), res.pixels));
            } else {
                Stroke tmp = stroke;
                tmp.points += predicted;
                drawStroke(p, tmp, false);
            }
        }
        ++res.frames;
        res.lastPredicted = predicted;
        // (c) prediccion
        if (o.prediction) {
            const auto& last = stroke.points.back();
            const QPointF truth = interpAt(raw, double(last.timestampMs) + 16.0);
            if (last.timestampMs + 16 <= raw.back().timestampMs) {
                const QPointF tip = predicted.isEmpty() ? QPointF(last.x, last.y)
                                                        : QPointF(predicted.back().x, predicted.back().y);
                if (!predicted.isEmpty()) ++res.predictedFrames;
                res.predErr.push_back(std::hypot(tip.x() - truth.x(), tip.y() - truth.y()));
                res.baseErr.push_back(std::hypot(last.x - truth.x(), last.y - truth.y()));
                // fase de aceleracion: velocidad en [t, t+16] >= 1.3x la de [t-16, t], y con avance real
                const QPointF prior = interpAt(raw, double(last.timestampMs) - 16.0);
                const double dBack = std::hypot(last.x - prior.x(), last.y - prior.y());
                const double dFwd = std::hypot(truth.x() - last.x, truth.y() - last.y);
                const double err = res.predErr.back();
                if (dFwd > 8.0 && dBack > 1.0 && dFwd >= 1.3 * dBack) {
                    res.accelErr.push_back(err);
                    const double ux = (truth.x() - last.x) / dFwd, uy = (truth.y() - last.y) / dFwd;
                    const double adv = (tip.x() - last.x) * ux + (tip.y() - last.y) * uy;
                    res.accelLag.push_back((dFwd - adv) / dFwd);
                    if (predicted.isEmpty()) ++res.accelEmpty;
                } else {
                    res.steadyErr.push_back(err);
                }
            }
            if (stopPoint && last.timestampMs >= stopT - 60) {
                // proyeccion sobre la direccion del movimiento (+x): positivo = pasa de la parada
                const QPointF tip = predicted.isEmpty() ? QPointF(last.x, last.y)
                                                        : QPointF(predicted.back().x, predicted.back().y);
                res.maxOvershoot = std::max(res.maxOvershoot, tip.x() - stopPoint->x());
            }
        }
        // (b) estabilidad: todo lo que cambia entre cuadros debe caer dentro del area sucia
        // (rect de la cola del cuadro anterior U del actual) + margen.
        const QRectF dirty = liveDirtyRect(stroke, o.zoom);
        if (o.collectStability && !prev.isNull()) {
            const QRect allowed = prevDirty.united(dirty).adjusted(-6, -6, 6, 6).toAlignedRect();
            qint64 changed = 0, inside = 0;
            res.allowedAreaSum += double(allowed.intersected(frame.rect()).width()) * allowed.intersected(frame.rect()).height()
                                  / (double(frame.width()) * frame.height());
            for (int y = 0; y < frame.height(); ++y) {
                const QRgb* a = reinterpret_cast<const QRgb*>(prev.constScanLine(y));
                const QRgb* b = reinterpret_cast<const QRgb*>(frame.constScanLine(y));
                for (int x = 0; x < frame.width(); ++x)
                    if (grayDiffers(a[x], b[x], 2))
                        allowed.contains(x, y) ? ++inside : ++changed;
            }
            if (inside) ++res.diffFrames;
            res.stabilityChangedPixels += changed;
            if (changed) ++res.stabilityChangedFrames;
        }
        prev = frame;
        prevDirty = dirty;
    };

    qint64 nextFrame = raw.front().timestampMs + 16;
    for (qsizetype i = 1; i < raw.size(); ++i) {
        while (raw[i].timestampMs > nextFrame) {
            doFrame(nextFrame);
            nextFrame += 16;
        }
        const StrokePoint pt = stab.filter(raw[i]);
        const auto& last = stroke.points.back();
        if (std::hypot(pt.x - last.x, pt.y - last.y) <= 0.001 && std::abs(pt.pressure - last.pressure) <= 0.001
            && std::abs(pt.tiltX - last.tiltX) <= 0.01 && std::abs(pt.tiltY - last.tiltY) <= 0.01)
            continue;
        smoother.add(stroke, pt);
        pending = true;
    }
    doFrame(nextFrame);

    // soltar: igual que CanvasInput (punto final al mismo sitio se descarta)
    res.eligible = LiveInkRenderer::eligible(stroke);
    res.live = stroke;
    res.lastFrame = frame;
    res.finalStroke = stroke;
    if (res.finalStroke.tool == ToolType::Pen && res.finalStroke.tipStyle != int(PenTip::Ballpoint)
        && res.finalStroke.tipStyle != int(PenTip::Calligraphy))
        trimPenHooks(res.finalStroke, o.zoom);
    if (res.finalStroke.tool == ToolType::Pen && res.finalStroke.tipStyle == int(PenTip::Fountain))
        taperPenFlick(res.finalStroke, o.zoom);
    return res;
}

double percentile(QVector<double> v, double q) {
    if (v.isEmpty()) return 0;
    std::sort(v.begin(), v.end());
    return v[qsizetype(std::clamp(q, 0.0, 1.0) * double(v.size() - 1))];
}
double mean(const QVector<double>& v) {
    if (v.isEmpty()) return 0;
    double s = 0;
    for (double d : v) s += d;
    return s / double(v.size());
}

// (a) % de pixeles con tinta que difieren > 48/255 de todo su vecindario 3x3 (tolera 1 px de
// antialiasing), ignorando `ignore`. Mismo criterio que test_ink_and_live.cpp.
double liveVsFinal(const ReplayResult& r, const QVector<QRectF>& ignores, double zoom = 1.0, double* areaRatio = nullptr) {
    QImage ref(r.pixels, QImage::Format_ARGB32_Premultiplied);
    ref.fill(Qt::white);
    {
        QPainter p(&ref);
        p.setRenderHint(QPainter::Antialiasing, true);
        drawStroke(p, r.finalStroke, false);
    }
    const QImage& live = r.lastFrame;
    auto gray = [&](const QImage& im, int x, int y) {
        x = std::clamp(x, 0, im.width() - 1);
        y = std::clamp(y, 0, im.height() - 1);
        return qGray(im.pixel(x, y));
    };
    auto far = [&](const QImage& from, const QImage& to, int x, int y) {
        const int v = gray(from, x, y);
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                if (std::abs(v - gray(to, x + dx, y + dy)) <= 48)
                    return false;
        return true;
    };
    Q_UNUSED(zoom);
    int ink = 0, bad = 0;
    double covLive = 0, covRef = 0;
    for (int y = 0; y < live.height(); ++y)
        for (int x = 0; x < live.width(); ++x) {
            if (std::any_of(ignores.begin(), ignores.end(), [&](const QRectF& z) { return z.contains(x, y); }))
                continue;
            covLive += 1.0 - gray(live, x, y) / 255.0;
            covRef += 1.0 - gray(ref, x, y) / 255.0;
            if (gray(live, x, y) < 250 || gray(ref, x, y) < 250) {
                ++ink;
                if (far(live, ref, x, y) || far(ref, live, x, y))
                    ++bad;
            }
        }
    if (qEnvironmentVariableIsSet("FINILY_INK_DEBUG"))
        qInfo() << "ink" << ink << "bad" << bad << "ignore" << ignores << "img" << live.size();
    if (areaRatio)
        *areaRatio = covRef > 0 ? covLive / covRef : 1.0;
    return ink ? double(bad) / double(ink) : 0.0;
}

// zona de remate: bounding box de los ultimos/primeros `len` px del trazo, con margen.
// Zona de remate final = ultimos `len` px + los puntos predichos del ultimo cuadro; la inicial
// = primeros len/2 px (trimPenHooks solo quita ganchos de unos pocos px).
QRectF endZones(const Stroke& s, double len, double pad, QRectF* startZone,
                const QVector<StrokePoint>& predicted = {}) {
    auto zone = [&](bool fromEnd) {
        const auto& pts = s.points;
        double acc = 0;
        QRectF r;
        qsizetype i = fromEnd ? pts.size() - 1 : 0;
        const qsizetype step = fromEnd ? -1 : 1;
        r = QRectF(pts[i].x, pts[i].y, 0, 0);
        while (i + step >= 0 && i + step < pts.size() && acc < (fromEnd ? len : len * 0.5)) {
            acc += std::hypot(pts[i + step].x - pts[i].x, pts[i + step].y - pts[i].y);
            i += step;
            r = r.united(QRectF(pts[i].x, pts[i].y, 0, 0));
        }
        if (fromEnd)
            for (const auto& q : predicted)
                r = r.united(QRectF(q.x, q.y, 0, 0));
        return r.adjusted(-pad, -pad, pad, pad);
    };
    if (startZone) *startZone = zone(false);
    return zone(true);
}

// ---------------------------------------------------------------- tabla resumen
QStringList g_table;
void row(const QString& line) { g_table << line; }

} // namespace

class TestInkReplay : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        if (qEnvironmentVariableIsSet("FINILY_WRITE_INK_FIXTURES")) {
            const QString dir = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/data/";
            QDir().mkpath(dir);
            GenOpts slow; slow.reps = 2; slow.vBase = 0.14; slow.seed = 11;
            GenOpts fast; fast.reps = 2; fast.vBase = 0.8; fast.seed = 23; fast.xh = 16.0;
            QVERIFY(saveRecording(dir + "hola_lento.json", genHola(slow)));
            QVERIFY(saveRecording(dir + "hola_rapido.json", genHola(fast)));
        }
    }

    // ----------------------------------------------------------------- (a) + (b) + (c)
    // (a) vivo vs final: umbral 0.5% (igual que test_ink_and_live) y area +-3%.
    // (b) estabilidad: 0 pixeles cambiados fuera del area sucia + 6 px de margen.
    // (c) prediccion: umbrales mas abajo.
    void replayMatrix_data() {
        QTest::addColumn<int>("toolIdx");
        QTest::addColumn<int>("scenario");   // 0 lento, 1 rapido, 2 grabado lento, 3 grabado rapido
        for (int t = 0; t < 5; ++t)
            for (int s = 0; s < 4; ++s)
                QTest::newRow(qPrintable(QString("%1/%2").arg(kTools[t].name).arg(
                    QStringList{"lento", "rapido", "rec-lento", "rec-rapido"}[s]))) << t << s;
    }

    void replayMatrix() {
        QFETCH(int, toolIdx);
        QFETCH(int, scenario);
        const Tool& tool = kTools[toolIdx];
        QVector<StrokePoint> raw;
        GenOpts g;
        switch (scenario) {
        case 0: g.vBase = 0.14; raw = genHola(g); break;
        case 1: g.vBase = 0.8; g.xh = 16.0; g.seed = 23; raw = genHola(g); break;
        case 2: raw = loadRecording(QFINDTESTDATA("data/hola_lento.json")); break;
        default: raw = loadRecording(QFINDTESTDATA("data/hola_rapido.json")); break;
        }
        QVERIFY2(raw.size() > 40, "grabacion vacia (regenera con FINILY_WRITE_INK_FIXTURES=1)");

        ReplayOpts o;
        o.tool = tool;
        const ReplayResult r = replay(raw, o);
        QVERIFY(r.frames > 10);

        QRectF startZone;
        const QRectF endZone = endZones(r.finalStroke, 60.0, 8.0, &startZone, r.lastPredicted);
        if (qEnvironmentVariableIsSet("FINILY_INK_DUMP")) {
            const QString d = qEnvironmentVariable("FINILY_INK_DUMP") + QString("/%1_%2_").arg(tool.name).arg(scenario);
            r.lastFrame.save(d + "live.png");
            QImage ref(r.pixels, QImage::Format_ARGB32_Premultiplied);
            ref.fill(Qt::white);
            { QPainter p(&ref); p.setRenderHint(QPainter::Antialiasing, true); drawStroke(p, r.finalStroke, false); }
            ref.save(d + "final.png");
        }
        double area = 1.0;
        const double mism = liveVsFinal(r, {endZone, startZone}, 1.0, &area);
        const double meanE = mean(r.predErr), p95E = percentile(r.predErr, 0.95);
        const double meanB = mean(r.baseErr), p95B = percentile(r.baseErr, 0.95);

        if (!r.accelErr.isEmpty())
            row(QString("  ACCEL %1 | %2 | n %3 | err mean %4 p95 %5 | lag medio %6 (frac. del avance real no cubierta) | sin pred %9 | resto n %7 mean %8")
                    .arg(tool.name, -11).arg(QStringList{"lento", "rapido", "rec-lento", "rec-rapido"}[scenario], -10)
                    .arg(r.accelErr.size()).arg(mean(r.accelErr), 0, 'f', 2).arg(percentile(r.accelErr, 0.95), 0, 'f', 2)
                    .arg(mean(r.accelLag), 0, 'f', 2).arg(r.steadyErr.size()).arg(mean(r.steadyErr), 0, 'f', 2).arg(r.accelEmpty));
        row(QString("%1 | %2 | pts %3 | frames %4 | vivo-final %5% area %6 | estab %7px/%8cuadros (zona sucia media %14%, cuadros con cambio %15) | pred mean %9 p95 %10 (base %11/%12) | elegible %13")
                .arg(tool.name, -11).arg(QStringList{"lento", "rapido", "rec-lento", "rec-rapido"}[scenario], -10)
                .arg(raw.size()).arg(r.frames)
                .arg(mism * 100.0, 0, 'f', 2).arg(area, 0, 'f', 3)
                .arg(r.stabilityChangedPixels).arg(r.stabilityChangedFrames)
                .arg(meanE, 0, 'f', 2).arg(p95E, 0, 'f', 2).arg(meanB, 0, 'f', 2).arg(p95B, 0, 'f', 2)
                .arg(r.eligible ? "si" : "no")
                .arg(100.0 * r.allowedAreaSum / std::max(1, r.frames - 1), 0, 'f', 0).arg(r.diffFrames));

        // (a)
        QVERIFY2(mism < kMismatchMax, qPrintable(QString("vivo vs final: %1% > %2%").arg(mism * 100).arg(kMismatchMax * 100)));
        QVERIFY2(std::abs(area - 1.0) < kAreaTol, qPrintable(QString("area vivo/final = %1").arg(area)));
        // (b)
        QVERIFY2(r.stabilityChangedPixels <= kStabilityMaxPixels,
                 qPrintable(QString("%1 pixeles congelados cambiaron en %2 cuadros")
                                .arg(r.stabilityChangedPixels).arg(r.stabilityChangedFrames)));
        // (c) la prediccion no empeora el error respecto a no predecir y queda bajo umbral
        const bool fast = (scenario == 1 || scenario == 3);
        QVERIFY2(meanE < (fast ? kPredMeanMaxFast : kPredMeanMax), qPrintable(QString("pred mean %1 px").arg(meanE)));
        QVERIFY2(p95E < (fast ? kPredP95MaxFast : kPredP95Max), qPrintable(QString("pred p95 %1 px").arg(p95E)));
        QVERIFY2(meanE <= meanB * kPredVsBase, qPrintable(QString("pred %1 peor que sin predecir %2").arg(meanE).arg(meanB)));
    }

    // ----------------------------------------------------------------- (c) sobrepaso en paradas
    void predictionOvershootAtStops_data() { toolRows(); }
    void predictionOvershootAtStops() {
        QPointF stop; qint64 stopT = 0;
        const auto raw = genFastStop(&stop, &stopT);
        QFETCH(int, toolIdx);
        {
            const Tool& tool = kTools[toolIdx];
            ReplayOpts o; o.tool = tool; o.collectStability = false;
            const ReplayResult r = replay(raw, o, stop, stopT);
            row(QString("%1 | parada rapida (1.2 px/ms) | sobrepaso max %2 px | cuadros predichos %3/%4")
                    .arg(tool.name, -11).arg(r.maxOvershoot, 0, 'f', 2).arg(r.predictedFrames).arg(r.frames));
            QVERIFY2(r.maxOvershoot < kOvershootMax,
                     qPrintable(QString("%1: sobrepaso %2 px > %3").arg(tool.name).arg(r.maxOvershoot).arg(kOvershootMax)));
        }
    }

    // ----------------------------------------------------------------- (d) rendimiento
    // Tiempo mediano de un cuadro (advance + predictedTipPoints + drawLive del area sucia) con
    // el trazo en 500 vs 5000 puntos. Si la tinta en vivo es O(cola) el cociente ~1; umbral 3x.
    // Chalk tambien es elegible (polvo por motas ancladas a la distancia): mismo umbral.
    void frameCostScalesWithTail_data() { toolRows(); }
    void frameCostScalesWithTail() {
        QFETCH(int, toolIdx);
        {
            const Tool& tool = kTools[toolIdx];
            double ms[2] = {0, 0};
            const int ns[2] = {500, 5000};
            for (int k = 0; k < 2; ++k)
                ms[k] = medianFrameMs(tool, ns[k]);
            const double ratio = ms[1] / std::max(1e-6, ms[0]);
            row(QString("%1 | cuadro n=500 %2 ms | n=5000 %3 ms | x%4")
                    .arg(tool.name, -11).arg(ms[0], 0, 'f', 3).arg(ms[1], 0, 'f', 3).arg(ratio, 0, 'f', 2));
            // Pencil medido x4.1 (0.34 -> 1.4 ms): defecto real, no es O(cola); umbral provisional 5.5.
            const double lim = tool.tip == int(PenTip::Pencil) ? kScaleMaxPencil : kScaleMax;
            QVERIFY2(ratio < lim, qPrintable(QString("%1: escala x%2 (500->5000 pts) > x%3")
                                                           .arg(tool.name).arg(ratio).arg(lim)));
        }
    }

    // ----------------------------------------------------------------- (e) lisura de la cinta
    // Contorno de la cinta (cachedPath tras drawStroke) en "eee" a 3.6 mm: cuenta vertices con
    // giro > 100 grados entre segmentos de > 0.15 px (picos/rizos) fuera de los remates.
    void ribbonSmoothnessSmallLetters_data() { toolRows(); }
    void ribbonSmoothnessSmallLetters() {
        GenOpts g; g.vBase = 0.22;
        const auto raw = genSmallE(g);
        QFETCH(int, toolIdx);
        {
            const Tool& tool = kTools[toolIdx];
            if (tool.tip == int(PenTip::Chalk) || tool.tip == int(PenTip::Pencil))
                QSKIP("sin contorno de cinta propio (textura / halo)");
            ReplayOpts o; o.tool = tool; o.size = 3.0; o.collectStability = false;
            const ReplayResult r = replay(raw, o);
            drawToScratch(r.finalStroke, r.pixels);
            const QPainterPath pp = r.finalStroke.cachedPath.simplified();
            int spikes = 0, verts = 0;
            double maxTurnDeg = 0;
            const auto polys = pp.toSubpathPolygons();
            for (const QPolygonF& poly : polys) {
                // quitar duplicados casi coincidentes
                QVector<QPointF> v;
                for (const QPointF& p : poly)
                    if (v.isEmpty() || std::hypot(p.x() - v.back().x(), p.y() - v.back().y()) > 0.15)
                        v.push_back(p);
                for (qsizetype i = 1; i + 1 < v.size(); ++i) {
                    const QPointF a = v[i] - v[i - 1], b = v[i + 1] - v[i];
                    const double turn = std::abs(std::atan2(a.x() * b.y() - a.y() * b.x(), a.x() * b.x() + a.y() * b.y()));
                    ++verts;
                    maxTurnDeg = std::max(maxTurnDeg, turn * 180.0 / M_PI);
                    if (turn * 180.0 / M_PI > 100.0) {
                        ++spikes;
                        if (qEnvironmentVariableIsSet("FINILY_INK_DEBUG"))
                            qInfo() << tool.name << "spike" << v[i] << turn * 180.0 / M_PI;
                    }
                }
            }
            // centerline: giro maximo entre segmentos reales del trazo final
            double maxCenterTurn = 0;
            const auto& pts = r.finalStroke.points;
            for (qsizetype i = 1; i + 1 < pts.size(); ++i) {
                const QPointF a(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
                const QPointF b(pts[i + 1].x - pts[i].x, pts[i + 1].y - pts[i].y);
                if (std::hypot(a.x(), a.y()) < 0.3 || std::hypot(b.x(), b.y()) < 0.3) continue;
                if (qEnvironmentVariableIsSet("FINILY_INK_DEBUG") && std::abs(std::atan2(a.x() * b.y() - a.y() * b.x(), a.x() * b.x() + a.y() * b.y())) * 180.0 / M_PI > 100)
                    qInfo() << tool.name << "turn at" << i << "/" << pts.size() << pts[i].x << pts[i].y << "seg" << a << b << "p" << pts[i].pressure;
                maxCenterTurn = std::max(maxCenterTurn, std::abs(std::atan2(a.x() * b.y() - a.y() * b.x(), a.x() * b.x() + a.y() * b.y())) * 180.0 / M_PI);
            }
            row(QString("%1 | 'eee' 3.6mm | contorno: %2 vert, picos>100deg %3, giro max %4 deg | eje: giro max %5 deg | pts %6")
                    .arg(tool.name, -11).arg(verts).arg(spikes).arg(maxTurnDeg, 0, 'f', 0).arg(maxCenterTurn, 0, 'f', 0).arg(pts.size()));
            QVERIFY2(!polys.isEmpty(), "sin contorno cacheado");
            QVERIFY2(spikes <= (tool.tip == int(PenTip::Calligraphy) ? kRibbonSpikesChisel : kRibbonSpikesMax), qPrintable(QString("%1: %2 picos en el contorno").arg(tool.name).arg(spikes)));
        }
    }

    // ----------------------------------------------------------------- (f) inversiones del eje
    // En "eee" lento (0.14 px/ms, 3.6 mm) el ruido del sensor (+-0.3 px) tras el suavizado
    // dejaba segmentos de 0.3-0.8 px que invertian el eje hasta 170 grados (zigzag subpixel).
    // Se cuentan los giros > 120 grados entre segmentos consecutivos > 0.05 px del trazo final.
    void axisInversionsSlowSmallLetters_data() { toolRows(); }
    void axisInversionsSlowSmallLetters() {
        QFETCH(int, toolIdx);
        const Tool& tool = kTools[toolIdx];
        GenOpts g; g.vBase = 0.14;
        const auto raw = genSmallE(g);
        ReplayOpts o; o.tool = tool; o.collectStability = false;
        const ReplayResult r = replay(raw, o);
        const auto& pts = r.live.points;   // antes de remates: solo el efecto del suavizado
        int inversions = 0;
        double minSeg = 1e9;
        for (qsizetype i = 2; i < pts.size(); ++i) {
            const double ax = pts[i - 1].x - pts[i - 2].x, ay = pts[i - 1].y - pts[i - 2].y;
            const double bx = pts[i].x - pts[i - 1].x, by = pts[i].y - pts[i - 1].y;
            const double la = std::hypot(ax, ay), lb = std::hypot(bx, by);
            minSeg = std::min({minSeg, la, lb});
            if (la < 0.05 || lb < 0.05)
                continue;
            const double deg = std::acos(std::clamp((ax * bx + ay * by) / (la * lb), -1.0, 1.0)) * 180.0 / M_PI;
            if (deg > 120.0) {
                ++inversions;
            }
        }
        row(QString("%1 | eee lento | puntos %2 (de %3 muestras) | inversiones >120 grados: %4")
                .arg(tool.name, -11).arg(pts.size()).arg(raw.size()).arg(inversions));
        QVERIFY2(inversions <= kInversionsMax, qPrintable(QString("%1: %2 inversiones > 120 grados").arg(tool.name).arg(inversions)));
    }

    void cleanupTestCase() {
        qInfo().noquote() << "\n==== ink replay: resumen ====";
        for (const QString& l : g_table)
            qInfo().noquote() << l;
        qInfo().noquote() << "=============================";
    }

private:
    static void toolRows() {
        QTest::addColumn<int>("toolIdx");
        for (int t = 0; t < 5; ++t)
            QTest::newRow(kTools[t].name) << t;
    }
    // ---- umbrales (calibrados; ver notas "medido" en el informe del test) ----
    static constexpr double kMismatchMax = 0.005;      // (a) 0.5%
    static constexpr double kAreaTol = 0.03;           // (a) +-3% de cobertura
    static constexpr qint64 kStabilityMaxPixels = 0;   // (b)
    // (c) medido lento: media 1.08-1.11 px / p95 2.1 (sin predecir 1.40 / 2.7); rapido (0.8 px/ms,
    // 13 px por cuadro): media 7.6-7.8 / p95 12.9 (sin predecir 7.9 / 13.4: la prediccion apenas
    // ayuda a alta velocidad).
    static constexpr double kPredMeanMax = 1.6;
    static constexpr double kPredP95Max = 3.2;
    static constexpr double kPredMeanMaxFast = 6.6;   // medido 5.8 (rapido) / 5.85 (rec-rapido); antes 7.6-7.8
    static constexpr double kPredP95MaxFast = 12.0;   // medido 11.1 / 8.8; antes 12.9
    static constexpr double kPredVsBase = 1.05;        // (c) no peor que no predecir (+5%)
    static constexpr double kOvershootMax = 3.0;       // (c) medido 1.4 px (antes 6.9)
    static constexpr double kScaleMax = 2.5;           // (d) medido ~x1.0 (margen para jitter de VMs CI; O(n) sería ~x10)
    static constexpr double kScaleMaxPencil = 2.5;     // medido x0.98 (antes x4.1: mediana O(n))
    static constexpr int kInversionsMax = 0;           // (f) medido 0 con kMinStepPx 0.7 (antes 57)
    static constexpr int kRibbonSpikesMax = 6;         // (e) medido 4 (un cusp por ojo de 'e' + remate)
    static constexpr int kRibbonSpikesChisel = 22;     // (e) pluma de cincel: esquinas legitimas, medido 16

    static void drawToScratch(const Stroke& s, QSize px) {
        QImage im(px, QImage::Format_ARGB32_Premultiplied);
        im.fill(Qt::white);
        QPainter p(&im);
        p.setRenderHint(QPainter::Antialiasing, true);
        drawStroke(p, s, false);
    }

    static double medianFrameMs(const Tool& tool, int n) {
        const QVector<StrokePoint> raw = genLoops(n + 400);
        const Viewport vp{0.0, 0.0, 1.0};
        const QSize pixels = pixelsFor(raw, 1.0);
        ReplayOpts o; o.tool = tool;
        Stroke stroke = makeStroke(o);
        InkSmoother smoother;
        smoother.reset(smootherSigma(o.stabilizer), smootherRadius(o.stabilizer), InkSmoother::kMinStepPx);
        LiveInkRenderer renderer;
        QImage layer;
        renderer.reset(layer);
        VelocityGaussianStabilizer stab;
        stab.setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);
        QImage frame(pixels, QImage::Format_ARGB32_Premultiplied);
        frame.fill(Qt::white);
        const bool eligible = [&] { Stroke t = stroke; t.points.resize(2); return LiveInkRenderer::eligible(t); }();
        const int perFrame = 3; // ~3 muestras por cuadro de 16 ms a 200 Hz
        QVector<double> times;
        qsizetype i = 0;
        auto push = [&](qsizetype k) {
            smoother.add(stroke, stab.filter(raw[k]));
        };
        for (; i < n; ++i) {
            push(i);
            if (i % perFrame == perFrame - 1 && eligible)
                renderer.advance(stroke, layer, vp, pixels, 1.0);
        }
        const int measured = 60;
        for (int f = 0; f < measured; ++f) {
            QElapsedTimer t;
            t.start();
            for (int k = 0; k < perFrame; ++k, ++i)
                push(i);
            const QRectF d = liveDirtyRect(stroke, 1.0);
            const QRect dirty = d.adjusted(-6, -6, 6, 6).toAlignedRect().intersected(QRect(QPoint(0, 0), pixels));
            if (eligible) {
                renderer.advance(stroke, layer, vp, pixels, 1.0);
                const auto pred = predictedTipPoints(stroke, 1.0);
                QPainter p(&frame);
                p.setClipRect(dirty);
                p.fillRect(dirty, Qt::white);
                renderer.drawLive(p, stroke, pred, layer, dirty);
            } else {
                const auto pred = predictedTipPoints(stroke, 1.0);
                Stroke tmp = stroke; // el camino real tambien anexa y quita (O(n) igualmente)
                tmp.points += pred;
                QPainter p(&frame);
                p.fillRect(dirty, Qt::white);
                drawStroke(p, tmp, false);
            }
            times.push_back(double(t.nsecsElapsed()) / 1e6);
        }
        std::sort(times.begin(), times.end());
        return times[times.size() / 2];
    }
};

QTEST_MAIN(TestInkReplay)
#include "test_ink_replay.moc"
