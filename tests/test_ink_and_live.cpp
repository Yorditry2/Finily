#include "TestHelpers.h"
#include "core/Types.h"
#include "core/TouchGestures.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/InkEngine.h"
#include "engine/LiveStroke.h"

#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QTransform>
#include <QtTest/QtTest>

#include <cmath>
#include <limits>

using namespace finily;

class TestInkAndLive : public QObject {
    Q_OBJECT

private slots:
    void touchPinchKeepsAnchorAndRejectsInvalidGesture() {
        const Viewport start{100.0, 50.0, 1.0};
        const Viewport zoomed = touchPinchViewport(start, QPointF(200.0, 150.0), 100.0,
                                                  QPointF(220.0, 170.0), 200.0);
        QCOMPARE(zoomed.zoom, 2.0);
        QCOMPARE(zoomed.x, 20.0);
        QCOMPARE(zoomed.y, -30.0);

        const Viewport panned = touchPinchViewport(start, QPointF(200.0, 150.0), 100.0,
                                                   QPointF(210.0, 170.0), 100.0);
        QCOMPARE(panned.x, 110.0);
        QCOMPARE(panned.y, 70.0);
        QCOMPARE(touchPinchViewport(start, QPointF(200.0, 150.0), 0.0,
                                    QPointF(220.0, 170.0), 200.0).zoom, start.zoom);
    }

    void inkSmootherPreservesEndpointsAndSharpCorner() {
        Stroke stroke;
        stroke.tool = ToolType::Pen;
        // L-shape with 90-degree corner at (50, 0).
        for (int i = 0; i <= 10; ++i) {
            stroke.points.push_back({double(i) * 5.0, 0.0, 0.5, i * 5, 0.0, 0.0});
        }
        for (int i = 1; i <= 10; ++i) {
            stroke.points.push_back({50.0, double(i) * 5.0, 0.5, 50 + i * 5, 0.0, 0.0});
        }

        InkSmoother smoother;
        smoother.reset(8.0, InkSmoother::kMaxRadius);
        Stroke live;
        for (const auto& pt : stroke.points) {
            live.points.push_back(pt);
            smoother.push(live);
        }

        QCOMPARE(live.points.front().x, 0.0);
        QCOMPARE(live.points.front().y, 0.0);
        QCOMPARE(live.points.back().x, 50.0);
        QCOMPARE(live.points.back().y, 50.0);
        // Corner at index 10 should remain sharp (< 2.5 px drift).
        const double cornerDrift = std::hypot(live.points[10].x - 50.0, live.points[10].y - 0.0);
        QVERIFY2(cornerDrift < 2.5,
                 qPrintable(QString("Corner drift too large: %1").arg(cornerDrift)));
    }

    static QImage renderStroke(const Stroke& stroke, const QSize& size = QSize(400, 200)) {
        QImage img(size, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter painter(&img);
        drawStroke(painter, stroke, true);
        painter.end();
        return img;
    }
    static QRect inkBounds(const QImage& img) {
        QRect r;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                if (qAlpha(img.pixel(x, y)) > 8)
                    r = r.united(QRect(x, y, 1, 1));
        return r;
    }
    static qint64 inkArea(const QImage& img) {
        qint64 a = 0;
        for (int y = 0; y < img.height(); ++y)
            for (int x = 0; x < img.width(); ++x)
                a += qAlpha(img.pixel(x, y));
        return a;
    }

    void centripetalCurveDoesNotOvershootUnevenPoints() {
        Stroke stroke;
        stroke.tool = ToolType::Ballpoint;
        stroke.size = 2.0;
        // Spacing 100 px then 1 px then 100 px: uniform Catmull-Rom loops out here.
        const double xs[] = {20, 120, 121, 221, 222, 322};
        const double ys[] = {100, 100, 110, 110, 100, 100};
        for (int i = 0; i < 6; ++i)
            stroke.points.push_back({xs[i], ys[i], 0.5, i * 10, 0.0, 0.0});
        const QRect b = inkBounds(renderStroke(stroke));
        QVERIFY(!b.isEmpty());
        QVERIFY2(b.top() >= 92 && b.bottom() <= 118,
                 qPrintable(QString("overshoot: top=%1 bottom=%2").arg(b.top()).arg(b.bottom())));
        QVERIFY(b.left() >= 15 && b.right() <= 328);
        // Duplicate points must not produce NaN/empty geometry.
        Stroke dup = stroke;
        dup.points.insert(1, dup.points[1]);
        QVERIFY(!inkBounds(renderStroke(dup)).isEmpty());
    }

    void inkSmootherPressureHasNoLag() {
        InkSmoother smoother;
        smoother.reset(8.0, InkSmoother::kMaxRadius);
        Stroke live;
        const int n = 41;
        for (int i = 0; i < n; ++i) {
            live.points.push_back({double(i) * 2.0, 0.0, i < 20 ? 0.2 : 0.8, i * 5, 0.0, 0.0});
            smoother.push(live);
        }
        // Step at index 20: centered smoothing crosses the midpoint at ~20, not later.
        QVERIFY(live.points[14].pressure < 0.3);
        QVERIFY(live.points[26].pressure > 0.7);
        QVERIFY(live.points[19].pressure < 0.5);
        QVERIFY(live.points[20].pressure > 0.5);
        QCOMPARE(live.points.back().pressure, 0.8);
        // Disabled sigma: only light centered smoothing, still no lag.
        InkSmoother off;
        off.reset(0.0, InkSmoother::kMaxRadius);
        Stroke s2;
        for (int i = 0; i < n; ++i) {
            s2.points.push_back({double(i) * 2.0, 0.0, i < 20 ? 0.2 : 0.8, i * 5, 0.0, 0.0});
            off.push(s2);
        }
        QVERIFY(s2.points[19].pressure < 0.5);
        QVERIFY(s2.points[20].pressure > 0.5);
        QCOMPARE(s2.points[10].x, 20.0);
    }

    void stabilizerPassesRawPressure() {
        VelocityGaussianStabilizer stab;
        stab.setStrength(0.5);
        stab.filter({0.0, 0.0, 0.2, 0, 0.0, 0.0});
        QCOMPARE(stab.filter({1.0, 0.0, 0.9, 5, 0.0, 0.0}).pressure, 0.9);
    }

    void pressureProfilesGiveDifferentWidths() {
        auto area = [](PressureProfile profile, PenTip tip) {
            Stroke stroke;
            stroke.tool = ToolType::Pen;
            stroke.tipStyle = int(tip);
            stroke.size = 10.0;
            stroke.hasHardwarePressure = true;
            stroke.pressureSensitivity = 1.0;
            stroke.pressureProfile = profile;
            for (int i = 0; i <= 40; ++i)
                stroke.points.push_back({20.0 + i * 8.0, 100.0, 0.5, i * 5, 0.0, 0.0});
            return inkArea(renderStroke(stroke));
        };
        for (PenTip tip : {PenTip::Fountain, PenTip::Pencil}) {
            const qint64 light = area(PressureProfile::Light, tip);
            const qint64 normal = area(PressureProfile::Normal, tip);
            const qint64 firm = area(PressureProfile::Firm, tip);
            QVERIFY(light > normal);
            QVERIFY(normal > firm);
        }
    }

    void eraseStrokePartiallySplitsLine() {
        Stroke stroke;
        stroke.id = "s1";
        stroke.tool = ToolType::Pen;
        stroke.size = 2.0;
        stroke.points = {
            {0.0, 0.0, 0.5, 0, 0.0, 0.0},
            {100.0, 0.0, 0.5, 100, 0.0, 0.0},
        };
        stroke.bounds = computeBounds(stroke.points, stroke.size);

        const auto result = eraseStrokePartially(stroke, QPointF(50.0, 0.0), 10.0);
        QVERIFY(result.has_value());
        QCOMPARE(result->size(), 2);
        QVERIFY(result->at(0).points.back().x < 42.0);
        QVERIFY(result->at(1).points.front().x > 58.0);
    }

    void liveStrokePredictsTipAndCapsStep() {
        // Velocidad constante 1 px/ms: la punta se adelanta ~1 cuadro (16 ms) en línea recta.
        Stroke pen = test::makeLineStroke(QPointF(0.0, 0.0), QPointF(30.0, 0.0), 3);
        const auto tip = predictTip(pen, 1.0);
        QVERIFY(tip.has_value());
        QVERIFY(std::abs((tip->x - 30.0) - 11.2) < 0.5); // 70% de 16 px a alta velocidad
        QVERIFY(std::abs(tip->y) < 1e-6);
        QCOMPARE(tip->timestampMs, qint64(46));

        // predictedTipPoints devuelve solo los puntos extra y no toca el trazo.
        const auto extra = predictedTipPoints(pen, 1.0);
        QCOMPARE(extra.size(), 2);
        QCOMPARE(pen.points.size(), 4);
        QVERIFY(extra[0].x > 30.0 && extra[0].x < extra[1].x);
        QCOMPARE(withPredictedTip(pen, 1.0).points.size(), 6);

        // Distancia máxima en pantalla: tope escalado con la velocidad, máx 24 px (zoom 2 -> 12 mundo).
        Stroke fast = test::makeLineStroke(QPointF(0.0, 0.0), QPointF(90.0, 0.0), 3);
        const auto capped = predictTip(fast, 2.0);
        QVERIFY(capped.has_value());
        QVERIFY(std::abs((capped->x - 90.0) - 12.0) < 1e-6);

        // Highlighter, trazos cortos, tiempos detenidos, inversiones y zoom inválido: sin predicción.
        Stroke hl = pen;
        hl.tool = ToolType::Highlighter;
        QVERIFY(!predictTip(hl, 1.0).has_value());

        Stroke twoPts = test::makeLineStroke(QPointF(0.0, 0.0), QPointF(10.0, 0.0), 1);
        QVERIFY(!predictTip(twoPts, 1.0).has_value());

        Stroke stalled = pen;
        stalled.points.back().timestampMs = 200;
        QVERIFY(!predictTip(stalled, 1.0).has_value());

        Stroke reversed = pen;
        reversed.points.back().x = 15.0;
        QVERIFY(!predictTip(reversed, 1.0).has_value());
        QVERIFY(!predictTip(pen, 0.0).has_value());

        // Parada brusca: iba a 1 px/ms y el último tramo casi no avanza -> sin overshoot.
        Stroke stopping;
        stopping.tool = ToolType::Pen;
        stopping.size = 2.5;
        stopping.points = {{0, 0, 0.5, 0, 0, 0}, {10, 0, 0.5, 10, 0, 0}, {20, 0, 0.5, 20, 0, 0},
                           {30, 0, 0.5, 30, 0, 0}, {30.5, 0, 0.5, 40, 0, 0}, {30.6, 0, 0.5, 50, 0, 0}};
        const auto stop = predictTip(stopping, 1.0);
        QVERIFY(!stop.has_value() || stop->x - 30.6 < 1.0);

        // Frenado fuerte (v 1 -> 0.3 px/ms): no se predice.
        Stroke braking = stopping;
        braking.points = {{0, 0, 0.5, 0, 0, 0}, {10, 0, 0.5, 10, 0, 0}, {20, 0, 0.5, 20, 0, 0},
                          {23, 0, 0.5, 30, 0, 0}, {26, 0, 0.5, 40, 0, 0}};
        QVERIFY(!predictTip(braking, 1.0).has_value());

        // Curva cerrada (círculo r = 6 px a 0.6 px/ms): la predicción se amortigua mucho
        // frente a la recta tangente (que daría ~9.6 px).
        Stroke circle;
        circle.tool = ToolType::Pen;
        circle.size = 2.5;
        for (int i = 0; i < 12; ++i) {
            const double ang = i * 0.1;
            circle.points.push_back({6.0 * std::cos(ang), 6.0 * std::sin(ang), 0.5, i * 10, 0, 0});
        }
        const auto curved = predictTip(circle, 1.0);
        QVERIFY(!curved.has_value() || std::hypot(curved->x - circle.points.back().x,
                                                 curved->y - circle.points.back().y) < 5.0);

        // Aceleración: arrancando (0.5 -> 1 px/ms) predice más lejos que a velocidad constante.
        Stroke accel;
        accel.tool = ToolType::Pen;
        accel.size = 2.5;
        double x = 0.0;
        for (int i = 0; i < 6; ++i) {
            accel.points.push_back({x, 0, 0.5, i * 10, 0, 0});
            x += 5.0 + i;
        }
        const auto acc = predictTip(accel, 1.0);
        QVERIFY(acc.has_value());
        QVERIFY(acc->x - accel.points.back().x > 10.0); // medido 10.99; antes bajado a 7.7 (iba corta)

        // Rampa de velocidad (a = 0.02 px/ms^2, muestras cada 8 ms): cubre >= 65% del avance real
        // a 16 ms (antes 63%) y a v ~ 1.0 px/ms mas que a velocidad constante (11.2 px).
        Stroke ramp;
        ramp.tool = ToolType::Pen;
        ramp.size = 2.5;
        for (int t = 0; t <= 64; t += 8)
            ramp.points.push_back({0.5 * 0.02 * t * t, 0, 0.5, t, 0, 0});
        const auto rp = predictTip(ramp, 1.0);
        QVERIFY(rp.has_value());
        const double trueAdv = 0.5 * 0.02 * 80.0 * 80.0 - ramp.points.back().x;
        QVERIFY2((rp->x - ramp.points.back().x) / trueAdv >= 0.65,
                 qPrintable(QString::number((rp->x - ramp.points.back().x) / trueAdv)));
    }

    void liveStrokeTrimsPenHooks() {
        Stroke s;
        s.tool = ToolType::Pen;
        s.hasHardwarePressure = true;
        for (int i = 0; i <= 15; ++i) {
            s.points.push_back({double(i) * 3.0, 0.0, 0.7, i * 5, 0.0, 0.0});
        }
        // Append a short sharp 90-degree lift hook with falling pressure.
        s.points.push_back({45.0, 4.0, 0.15, 80, 0.0, 0.0});

        Stroke noHw = s;
        noHw.hasHardwarePressure = false;
        QVERIFY(!trimPenHooks(noHw, 1.0));
        QCOMPARE(noHw.points.size(), 17);

        QVERIFY(trimPenHooks(s, 1.0));
        QCOMPARE(s.points.size(), 16);
        QCOMPARE(s.points.back().x, 45.0);
        QCOMPARE(s.points.back().y, 0.0);
    }

    void liveStrokeTapersPenFlick() {
        Stroke flick;
        flick.tool = ToolType::Pen;
        flick.size = 4.0;
        flick.hasHardwarePressure = true;
        flick.points = {
            {0.0, 0.0, 0.8, 0, 0.0, 0.0},
            {10.0, 0.0, 0.8, 10, 0.0, 0.0},
            {20.0, 0.0, 0.8, 20, 0.0, 0.0},
            {30.0, 0.0, 0.8, 30, 0.0, 0.0},
            {40.0, 0.0, 0.8, 40, 0.0, 0.0},
            {60.0, 0.0, 0.8, 48, 0.0, 0.0},
            {80.0, 0.0, 0.8, 56, 0.0, 0.0},
            {100.0, 0.0, 0.8, 64, 0.0, 0.0},
        };

        QVERIFY(taperPenFlick(flick, 1.0));
        QVERIFY(flick.points.back().pressure < 0.2);
        QCOMPARE(flick.points.front().pressure, 0.8);

        // Slow lift (< 0.5 px/ms) keeps round tip untouched.
        Stroke slow;
        slow.tool = ToolType::Pen;
        slow.size = 4.0;
        slow.hasHardwarePressure = true;
        slow.points = {
            {0.0, 0.0, 0.8, 0, 0.0, 0.0},
            {10.0, 0.0, 0.8, 10, 0.0, 0.0},
            {20.0, 0.0, 0.8, 20, 0.0, 0.0},
            {30.0, 0.0, 0.8, 30, 0.0, 0.0},
            {40.0, 0.0, 0.8, 40, 0.0, 0.0},
            {42.0, 0.0, 0.8, 50, 0.0, 0.0},
            {44.0, 0.0, 0.8, 60, 0.0, 0.0},
            {46.0, 0.0, 0.8, 70, 0.0, 0.0},
        };
        QVERIFY(!taperPenFlick(slow, 1.0));
        QCOMPARE(slow.points.back().pressure, 0.8);
    }

    void drawStrokePreservesWidthUnderRotation() {
        Stroke stroke = test::makeLineStroke(
            QPointF(0.0, 0.0), QPointF(80.0, 0.0), 8, 6.0, ToolType::Pen, Qt::white);
        stroke.tipStyle = 1;

        QImage img(160, 160, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);
        {
            QPainter p(&img);
            QTransform xf;
            xf.translate(40.0, 40.0);
            xf.rotate(45.0);
            p.setWorldTransform(xf);
            drawStroke(p, stroke, false);
        }

        int litPixels = 0;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                if (qRed(row[x]) > 128) {
                    ++litPixels;
                }
            }
        }
        QVERIFY(litPixels > 100);

        // Scan perpendicular to the 45-degree diagonal through midpoint (68, 68).
        int perpWidth = 0;
        for (int dx = -10; dx <= 10; ++dx) {
            const int x = 68 + dx;
            const int y = 68 - dx;
            if (qRed(img.pixel(x, y)) > 128) {
                ++perpWidth;
            }
        }
        QVERIFY(perpWidth >= 3);
    }

    void straightHighlighterHitTestAndPartialErase() {
        Stroke hl;
        hl.id = QStringLiteral("hl1");
        hl.tool = ToolType::Highlighter;
        hl.tipStyle = 2;
        hl.size = 12.0;
        hl.color = QColor("#fde047");
        hl.points = {
            {0.0, 0.0, 0.5, 0, 0.0, 0.0},
            {50.0, 80.0, 0.5, 10, 0.0, 0.0},
            {100.0, 0.0, 0.5, 20, 0.0, 0.0},
        };
        hl.bounds = computeBounds(hl.points, hl.size);

        QVERIFY(hitTestStroke(hl, QPointF(50.0, 0.0), 4.0));
        QVERIFY(!hitTestStroke(hl, QPointF(50.0, 80.0), 4.0));
        QVERIFY(!eraseStrokePartially(hl, QPointF(50.0, 80.0), 4.0).has_value());

        const auto split = eraseStrokePartially(hl, QPointF(50.0, 0.0), 10.0);
        QVERIFY(split.has_value());
        QCOMPARE(split->size(), 2);
        QCOMPARE(split->at(0).tool, ToolType::Highlighter);
        QCOMPARE(split->at(0).tipStyle, 2);
        // El corte llega justo hasta el borde del borrador: 50 ± 8 en los bordes de una franja de 12.
        double left = 0.0, right = 100.0;
        for (const Stroke& piece : *split)
            for (const StrokePoint& p : piece.points)
                (p.x < 50.0 ? left : right) = p.x < 50.0 ? std::max(left, p.x) : std::min(right, p.x);
        QVERIFY(std::abs(left - 42.0) < 0.05);
        QVERIFY(std::abs(right - 58.0) < 0.05);
    }

    // Apoyar el resaltador sin moverlo repite el mismo punto: cerraba el programa.
    void highlighterRestingInPlaceIsADot() {
        for (const int tip : {0, 1, 2}) {
            for (const double drift : {0.0, 1e-9, 1e-5, 6e-4, 0.01}) {
                Stroke hl = test::makeLineStroke({30.0, 30.0}, {30.0 + drift, 30.0}, 4, 16.0,
                                                 ToolType::Highlighter, Qt::green);
                hl.tipStyle = tip;
                QImage image(60, 60, QImage::Format_ARGB32_Premultiplied);
                image.fill(Qt::white);
                QPainter p(&image);
                drawStroke(p, hl, true);
                p.end();
                if (tip == 1)
                    QVERIFY(image.pixel(30, 30) != QColor(Qt::white).rgb());
                trimHighlight(hl, {30.0, 30.0}, {30.0, 30.0}, 3.0);
            }
        }
    }

    // Rozar el borde de un resaltado ancho recorta el borde y no parte la franja.
    void highlighterEdgeCanBeTrimmed() {
        Stroke hl = test::makeLineStroke({0.0, 0.0}, {200.0, 0.0}, 20, 20.0, ToolType::Highlighter, Qt::green);
        hl.tipStyle = 1;
        hl.opacity = 0.5;
        const auto render = [](const QVector<Stroke>& strokes) {
            QImage image(240, 60, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::white);
            QPainter p(&image);
            p.translate(20, 30);
            for (const Stroke& s : strokes)
                drawStroke(p, s, true);
            return image;
        };
        const QRgb paper = QColor(Qt::white).rgb();
        const QRgb green = render({hl}).pixel(120, 30);
        QVERIFY(green != paper);

        const auto trimmed = trimHighlight(hl, {-20.0, -10.0}, {220.0, -10.0}, 4.0);
        QVERIFY(trimmed.has_value());
        QCOMPARE(trimmed->size(), 1);
        const QImage edge = render(*trimmed);
        for (int x = 25; x < 215; ++x) {
            QCOMPARE(edge.pixel(x, 22), paper); // y = -8: borrado
            QCOMPARE(edge.pixel(x, 26), green); // y = -4: intacto
            QCOMPARE(edge.pixel(x, 38), green);
        }

        // Un toque en el centro deja un hueco; el hueco se conserva al guardar y no se puede tocar.
        const auto holed = trimHighlight(trimmed->first(), {100.0, 3.0}, {100.0, 3.0}, 2.0);
        QVERIFY(holed.has_value());
        QCOMPARE(holed->size(), 1);
        QCOMPARE(holed->first().contours.size(), 2);
        QCOMPARE(render(*holed).pixel(120, 33), paper);
        QVERIFY(!hitTestStroke(holed->first(), {100.0, 3.0}, 1.0));
        QVERIFY(hitTestStroke(holed->first(), {60.0, 3.0}, 1.0));
        bool valid = true;
        PageData page;
        page.strokes = *holed;
        const PageData loaded = deserializePage(serializePage(page, valid), {});
        QVERIFY(valid);
        QCOMPARE(loaded.strokes.size(), 1);
        QCOMPARE(loaded.strokes.first().contours, holed->first().contours);
        QCOMPARE(render(loaded.strokes), render(*holed));

        QVERIFY(!trimHighlight(hl, {100.0, 40.0}, {120.0, 40.0}, 4.0).has_value());
        const auto gone = trimHighlight(hl, {-20.0, 0.0}, {220.0, 0.0}, 30.0);
        QVERIFY(gone.has_value() && gone->isEmpty());
    }

    void eraseStrokePartiallyDropsOnePointFragmentsAndClearsCache() {
        Stroke stroke = test::makeLineStroke(QPointF(0.0, 0.0), QPointF(100.0, 0.0), 4, 2.0);
        QImage canvas(120, 40, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);
        {
            QPainter p(&canvas);
            drawStroke(p, stroke, false);
        }
        QVERIFY(!stroke.cachedPath.isEmpty());
        QVERIFY(stroke.cachedShapeHash != 0);

        const auto midSplit = eraseStrokePartially(stroke, QPointF(50.0, 0.0), 10.0);
        QVERIFY(midSplit.has_value());
        QCOMPARE(midSplit->size(), 2);
        for (const Stroke& frag : *midSplit) {
            QVERIFY(frag.points.size() >= 2);
            QVERIFY(frag.cachedPath.isEmpty());
            QCOMPARE(frag.cachedShapeHash, quint64(0));
            QCOMPARE(frag.cachedOrigin, QPointF());
            QVERIFY(frag.id != stroke.id);
        }

        // Grazing cut leaving only a sub-epsilon 1-point stub at (0, 0) drops that fragment.
        const auto grazedLong = eraseStrokePartially(stroke, QPointF(11.4 + 5e-9, 0.0), 10.0);
        QVERIFY(grazedLong.has_value());
        QCOMPARE(grazedLong->size(), 1);
        QVERIFY(grazedLong->at(0).points.size() >= 2);
        QVERIFY(grazedLong->at(0).points.front().x > 20.0);
        QVERIFY(grazedLong->at(0).cachedPath.isEmpty());
        QCOMPARE(grazedLong->at(0).cachedShapeHash, quint64(0));

        Stroke shortStroke = test::makeLineStroke(QPointF(0.0, 0.0), QPointF(10.0, 0.0), 1, 2.0);
        const auto grazedShort = eraseStrokePartially(shortStroke, QPointF(11.4 + 5e-9, 0.0), 10.0);
        QVERIFY(grazedShort.has_value());
        QVERIFY(grazedShort->isEmpty());
    }

    void velocityGaussianStabilizerGuardsNonFinitePoints() {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();

        VelocityGaussianStabilizer stab;
        stab.setStrength(nan);
        const StrokePoint first = stab.filter({nan, inf, nan, 0, inf, -inf});
        QVERIFY(std::isfinite(first.x));
        QVERIFY(std::isfinite(first.y));
        QVERIFY(std::isfinite(first.pressure));
        QVERIFY(std::isfinite(first.tiltX));
        QVERIFY(std::isfinite(first.tiltY));
        QCOMPARE(first.x, 0.0);
        QCOMPARE(first.y, 0.0);

        stab.setStrength(0.6);
        const StrokePoint valid = stab.filter({25.0, -12.0, 0.7, 10, 10.0, -10.0});
        QCOMPARE(valid.x, 25.0);
        QCOMPARE(valid.y, -12.0);

        const StrokePoint bad = stab.filter({nan, inf, nan, 20, nan, inf});
        QVERIFY(std::isfinite(bad.x));
        QVERIFY(std::isfinite(bad.y));
        QVERIFY(std::isfinite(bad.pressure));
        QCOMPARE(bad.x, 25.0);
        QCOMPARE(bad.y, -12.0);
        QCOMPARE(bad.tiltX, 0.0);
        QCOMPARE(bad.tiltY, 0.0);

        const StrokePoint next = stab.filter({30.0, -10.0, 0.8, 30, 5.0, -5.0});
        QVERIFY(std::isfinite(next.x));
        QVERIFY(std::isfinite(next.y));
        QVERIFY(next.pressure >= 0.0 && next.pressure <= 1.0);
    }

    void liveInkRendererDetectsDprMismatch() {
        Stroke stroke = test::makeLineStroke(QPointF(0.0, 0.0), QPointF(190.0, 0.0), 19, 3.0);
        stroke.tipStyle = 1;
        QVERIFY(LiveInkRenderer::eligible(stroke));

        LiveInkRenderer renderer;
        const Viewport vp{0.0, 0.0, 1.0};
        const QSize pixels(400, 120);
        QImage layer;
        QVERIFY(!renderer.usable(vp, pixels, 1.0));

        renderer.advance(stroke, layer, vp, pixels, 1.0);
        QVERIFY(renderer.usable(vp, pixels, 1.0));
        QVERIFY(!renderer.usable(vp, pixels, 2.0));
        QVERIFY(!renderer.usable(Viewport{1.0, 0.0, 1.0}, pixels, 1.0));
        QVERIFY(!renderer.usable(vp, QSize(401, 120), 1.0));

        renderer.advance(stroke, layer, vp, pixels, 2.0);
        QCOMPARE(layer.devicePixelRatio(), 2.0);
        QVERIFY(renderer.usable(vp, pixels, 2.0));
        QVERIFY(!renderer.usable(vp, pixels, 1.0));
    }

    // Umbral documentado: tras escribir en vivo (advance en cada punto + drawLive) el trazo debe
    // coincidir con drawStroke del mismo trazo: como mucho 0.5% de los píxeles con tinta
    // difieren en gris > 48/255 respecto a todo su vecindario 3x3 (tolera 1 px de antialiasing): < 0.5% y área total +-1.5%
    // (medido: ~0.1% y +0.6..0.8%; lápiz y caligrafía dan 0%). Fuera de la zona de remate (60 uds
    // del final) tras soltar (trimPenHooks + taperPenFlick) el umbral es el mismo (+-3% de área).
    static Stroke liveTestStroke(int tip, ToolType tool = ToolType::Pen) {
        Stroke s;
        s.id = QStringLiteral("live_cmp");
        s.tool = tool;
        s.tipStyle = tip;
        s.color = QColor(QStringLiteral("#1d4ed8"));
        s.size = 4.0;
        s.hasHardwarePressure = true;
        s.pressureSensitivity = 0.7;
        for (int i = 0; i < 220; ++i) {
            const double x = 20.0 + i * 4.0;
            const double y = 140.0 + 40.0 * std::sin(i * 0.09);
            const double pressure = 0.35 + 0.45 * (0.5 + 0.5 * std::cos(i * 0.07));
            s.points.push_back({x, y, pressure, i * 8, 8.0, -4.0});
        }
        return s;
    }

    static double liveVsFinalMismatch(const Stroke& finalStroke, const Stroke& liveSource,
                                      const QRectF& ignore, double* inkOut = nullptr,
                                      double* areaRatioOut = nullptr) {
        const Viewport vp{0.0, 0.0, 1.0};
        const QSize pixels(1000, 300);
        LiveInkRenderer renderer;
        QImage layer;
        Stroke partial = liveSource;
        partial.points.clear();
        for (const auto& pt : liveSource.points) {
            partial.points.push_back(pt);
            renderer.advance(partial, layer, vp, pixels, 1.0);
        }
        if (!renderer.usable(vp, pixels, 1.0))
            return 1.0;
        QImage live(pixels, QImage::Format_ARGB32_Premultiplied);
        live.fill(Qt::white);
        {
            QPainter p(&live);
            renderer.drawLive(p, liveSource, {}, layer, QRect(QPoint(0, 0), pixels));
        }
        QImage ref(pixels, QImage::Format_ARGB32_Premultiplied);
        ref.fill(Qt::white);
        {
            QPainter p(&ref);
            drawStroke(p, finalStroke, false);
        }
        // Tolerante a 1 px (antialiasing de bordes): un píxel es "malo" si su gris en vivo
        // difiere en > 48 de TODOS los vecinos 3x3 del final (y viceversa).
        auto gray = [&](const QImage& im, int x, int y) {
            x = std::clamp(x, 0, pixels.width() - 1);
            y = std::clamp(y, 0, pixels.height() - 1);
            return qGray(im.pixel(x, y));
        };
        auto farFromAll = [&](const QImage& from, const QImage& to, int x, int y) {
            const int v = gray(from, x, y);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (std::abs(v - gray(to, x + dx, y + dy)) <= 48)
                        return false;
            return true;
        };
        int ink = 0, bad = 0;
        double covLive = 0, covRef = 0;
        for (int y = 0; y < pixels.height(); ++y)
            for (int x = 0; x < pixels.width(); ++x) {
                if (ignore.contains(x, y))
                    continue;
                if (gray(live, x, y) < 250 || gray(ref, x, y) < 250)
                    ++ink;
                covLive += 255 - gray(live, x, y);
                covRef += 255 - gray(ref, x, y);
                if (farFromAll(live, ref, x, y) || farFromAll(ref, live, x, y)) {
                    ++bad;
                }
            }
        if (inkOut)
            *inkOut = ink;
        if (areaRatioOut)
            *areaRatioOut = covRef > 0 ? covLive / covRef : 0.0;
        return ink > 0 ? double(bad) / ink : 1.0;
    }

    void liveFrameMatchesFinalStrokeForEachFrozenTip_data() {
        QTest::addColumn<int>("tip");
        QTest::addColumn<int>("tool");
        QTest::newRow("fountain") << int(PenTip::Fountain) << int(ToolType::Pen);
        QTest::newRow("ballpoint") << int(PenTip::Ballpoint) << int(ToolType::Ballpoint);
        QTest::newRow("pencil") << int(PenTip::Pencil) << int(ToolType::Pen);
        QTest::newRow("calligraphy") << int(PenTip::Calligraphy) << int(ToolType::Pen);
        QTest::newRow("chalk") << int(PenTip::Chalk) << int(ToolType::Pen);
    }

    static Stroke tiltedPencil(double tx, double ty) {
        Stroke s = liveTestStroke(int(PenTip::Pencil));
        for (auto& p : s.points) { p.tiltX = tx; p.tiltY = ty; }
        return s;
    }

    void pencilStrongTiltWidensAndLightens() {
        const QSize sz(1000, 260);
        const QImage flat = renderStroke(tiltedPencil(0, 0), sz);
        const QImage tilted = renderStroke(tiltedPencil(50, 20), sz);
        const qint64 aF = inkArea(flat), aT = inkArea(tilted);
        auto bbArea = [](const QRect& r) { return r.width() * r.height(); };
        const QRect bF = inkBounds(flat), bT = inkBounds(tilted);
        qInfo() << "tilt area flat/tilted" << aF << aT << "bounds" << bF << bT;
        QVERIFY(bbArea(bT) > bbArea(bF));
        // lighter: mean alpha over covered pixels drops
        auto meanA = [](const QImage& im) {
            double sum = 0; qint64 n = 0;
            for (int y = 0; y < im.height(); ++y)
                for (int x = 0; x < im.width(); ++x) {
                    const int a = qAlpha(im.pixel(x, y));
                    if (a > 8) { sum += a; ++n; }
                }
            return n ? sum / n : 0.0;
        };
        QVERIFY2(meanA(tilted) < meanA(flat), "tilted pencil must be lighter");
    }

    // Primer punto con presion ~0 (tabletas que lo mandan asi) y luego 0.5: el inicio no debe quedar
    // como mancha ni como hilo; se compara contra el mismo trazo con presion 0.5 desde el principio.
    static Stroke startStroke(int tip, ToolType tool, double firstPressure, int zeros = 1) {
        Stroke s;
        s.id = QStringLiteral("start");
        s.tool = tool;
        s.tipStyle = tip;
        s.color = QColor(Qt::black);
        s.size = 4.0;
        s.hasHardwarePressure = true;
        s.pressureSensitivity = 0.7;
        InkSmoother smoother; // mismo camino que la entrada real
        smoother.reset(3.0, InkSmoother::kMaxRadius, InkSmoother::kMinStepPx);
        for (int i = 0; i < 40; ++i) {
            const double p = i < zeros ? firstPressure : 0.5;
            smoother.add(s, {20.0 + i * 4.0, 50.0, p, i * 8, 0.0, 0.0});
        }
        return s;
    }

    void strokeStartWithZeroPressureFirstPointIsClean_data() {
        QTest::addColumn<int>("tip");
        QTest::addColumn<int>("tool");
        QTest::newRow("fountain") << int(PenTip::Fountain) << int(ToolType::Pen);
        QTest::newRow("ballpoint") << int(PenTip::Ballpoint) << int(ToolType::Ballpoint);
        QTest::newRow("pencil") << int(PenTip::Pencil) << int(ToolType::Pen);
    }

    void strokeStartWithZeroPressureFirstPointIsClean() {
        QFETCH(int, tip);
        QFETCH(int, tool);
        const QSize sz(260, 100);
        // ink in the first 24 px of the stroke (x in [20,44)): sum of alpha per column
        auto startInk = [&](const Stroke& st) {
            const QImage img = renderStroke(st, sz);
            double a = 0; int x0 = 20;
            for (int y = 0; y < img.height(); ++y)
                for (int x = x0; x < x0 + 24; ++x) a += qAlpha(img.pixel(x, y));
            return a;
        };
        const double ref = startInk(startStroke(tip, ToolType(tool), 0.5, 0));
        const double a = startInk(startStroke(tip, ToolType(tool), 0.0, 1));
        const double b = startInk(startStroke(tip, ToolType(tool), 0.0, 3));
        qInfo() << "start ink ref/zero1/zero3" << ref << a << b << "ratio" << a / ref << b / ref;
        QVERIFY2(a / ref > 0.80, qPrintable(QString("thread: %1").arg(a / ref)));
        QVERIFY2(b / ref > 0.80, qPrintable(QString("thread3: %1").arg(b / ref)));
        QVERIFY2(a / ref < 1.25, qPrintable(QString("blob: %1").arg(a / ref)));
        // live == final also with the zero-pressure start
        const Stroke st = startStroke(tip, ToolType(tool), 0.0, 1);
        double ink = 0, area = 0;
        const double mismatch = liveVsFinalMismatch(st, st, QRectF(), &ink, &area);
        QVERIFY2(mismatch < 0.005, qPrintable(QString::number(mismatch)));
    }

    void pencilSmallTiltUnchanged() {
        const QSize sz(1000, 260);
        QCOMPARE(inkArea(renderStroke(tiltedPencil(0, 0), sz)),
                 inkArea(renderStroke(tiltedPencil(8, -4), sz)));
    }

    void pencilLiveMatchesFinalWithStrongVaryingTilt() {
        Stroke s = tiltedPencil(0, 0);
        for (int i = 0; i < s.points.size(); ++i) {
            s.points[i].tiltX = 55.0 * std::sin(i * 0.05);
            s.points[i].tiltY = 25.0 * std::cos(i * 0.03);
        }
        double ink = 0, area = 0;
        const double mismatch = liveVsFinalMismatch(s, s, QRectF(), &ink, &area);
        qInfo() << "tilt live-vs-final" << mismatch << area;
        QVERIFY2(mismatch < 0.005, qPrintable(QString::number(mismatch)));
        QVERIFY2(std::abs(area - 1.0) < 0.03, qPrintable(QString::number(area)));
    }

    void liveFrameMatchesFinalStrokeForEachFrozenTip() {
        QFETCH(int, tip);
        QFETCH(int, tool);
        const Stroke s = liveTestStroke(tip, ToolType(tool));
        QVERIFY(LiveInkRenderer::eligible(s));
        double ink = 0, area = 0;
        const double mismatch = liveVsFinalMismatch(s, s, QRectF(), &ink, &area);
        qInfo() << "live-vs-final mismatch" << tip << mismatch << "area ratio" << area;
        QVERIFY2(mismatch < 0.005, qPrintable(QString::number(mismatch)));
        QVERIFY2(std::abs(area - 1.0) < 0.015, qPrintable(QString::number(area)));
    }

    void liveFrameMatchesFinalWithSlowEntryPooling() {
        Stroke s = liveTestStroke(int(PenTip::Fountain));
        for (int i = 0; i < s.points.size(); ++i)
            s.points[i].timestampMs = i < 10 ? i * 40 : 360 + (i - 9) * 8;
        double area = 0;
        const double mismatch = liveVsFinalMismatch(s, s, QRectF(), nullptr, &area);
        qInfo() << "pooling live-vs-final" << mismatch << area;
        QVERIFY2(mismatch < 0.005, qPrintable(QString::number(mismatch)));
        QVERIFY2(std::abs(area - 1.0) < 0.015, qPrintable(QString::number(area)));
    }

    void liveFrameMatchesCommittedStrokeOutsideReleaseZone() {
        const Stroke live = liveTestStroke(int(PenTip::Fountain));
        Stroke committed = live;
        trimPenHooks(committed, 1.0);
        taperPenFlick(committed, 1.0);
        const QPointF end(live.points.back().x, live.points.back().y);
        const QRectF zone(end.x() - 60.0, 0.0, 200.0, 300.0);
        double area = 0;
        const double mismatch = liveVsFinalMismatch(committed, live, zone, nullptr, &area);
        qInfo() << "release mismatch outside end zone" << mismatch << "area ratio" << area;
        QVERIFY2(mismatch < 0.005, qPrintable(QString::number(mismatch)));
        QVERIFY2(std::abs(area - 1.0) < 0.015, qPrintable(QString::number(area)));
    }

    void liveInkRendererIncrementalMatchesFullStrokeAndReusesLayer() {
        Stroke full;
        full.id = QStringLiteral("long_pen");
        full.tool = ToolType::Pen;
        full.tipStyle = 1;
        full.color = QColor(QStringLiteral("#38bdf8"));
        full.size = 4.0;
        full.hasHardwarePressure = true;
        full.pressureSensitivity = 0.7;
        for (int i = 0; i < 260; ++i) {
            const double x = 20.0 + i * 4.2;
            const double y = 160.0 + 36.0 * std::sin(i * 0.11);
            const double pressure = 0.35 + 0.50 * (0.5 + 0.5 * std::cos(i * 0.08));
            full.points.push_back({x, y, pressure, i * 5, 10.0, -5.0});
        }

        const Viewport vp{0.0, 0.0, 1.0};
        const QSize pixels(1200, 320);
        LiveInkRenderer renderer;
        QImage layer;

        Stroke partial = full;
        partial.points.clear();
        for (qsizetype i = 0; i < full.points.size(); ++i) {
            partial.points.push_back(full.points[i]);
            if (i % 4 == 0 || i + 1 == full.points.size())
                renderer.advance(partial, layer, vp, pixels, 1.0);
        }
        QVERIFY(renderer.usable(vp, pixels, 1.0));
        QVERIFY(renderer.frozenPointIndex() > 200);

        QImage incrementalImg(pixels, QImage::Format_ARGB32_Premultiplied);
        incrementalImg.fill(Qt::transparent);
        {
            QPainter p(&incrementalImg);
            p.drawImage(QPointF(0, 0), layer);
            renderer.drawTail(p, full);
        }

        QImage fullImg(pixels, QImage::Format_ARGB32_Premultiplied);
        fullImg.fill(Qt::transparent);
        {
            QPainter p(&fullImg);
            drawStroke(p, full, false);
        }

        int fullInk = 0;
        int incInk = 0;
        int strayInc = 0;
        int missingInc = 0;
        auto hasNeighborInk = [&](const QImage& img, int x, int y) {
            for (int dy = -1; dy <= 1; ++dy) {
                const int yy = y + dy;
                if (yy < 0 || yy >= pixels.height())
                    continue;
                const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(yy));
                for (int dx = -1; dx <= 1; ++dx) {
                    const int xx = x + dx;
                    if (xx >= 0 && xx < pixels.width() && qAlpha(row[xx]) > 16)
                        return true;
                }
            }
            return false;
        };
        for (int y = 0; y < pixels.height(); ++y) {
            const QRgb* a = reinterpret_cast<const QRgb*>(fullImg.constScanLine(y));
            const QRgb* b = reinterpret_cast<const QRgb*>(incrementalImg.constScanLine(y));
            for (int x = 0; x < pixels.width(); ++x) {
                const int aa = qAlpha(a[x]);
                const int ab = qAlpha(b[x]);
                if (aa > 24)
                    ++fullInk;
                if (ab > 24)
                    ++incInk;
                if (ab > 128 && !hasNeighborInk(fullImg, x, y))
                    ++strayInc;
                if (aa > 128 && !hasNeighborInk(incrementalImg, x, y))
                    ++missingInc;
            }
        }
        QVERIFY(fullInk > 500);
        QVERIFY(std::abs(fullInk - incInk) < fullInk / 12);
        QCOMPARE(strayInc, 0);
        QCOMPARE(missingInc, 0);

        // Comparar también contra LiveInkRenderer en una sola pasada (sin ventana incremental).
        LiveInkRenderer singleShot;
        QImage singleLayer;
        singleShot.advance(full, singleLayer, vp, pixels, 1.0);
        QImage singleImg(pixels, QImage::Format_ARGB32_Premultiplied);
        singleImg.fill(Qt::transparent);
        {
            QPainter p(&singleImg);
            p.drawImage(QPointF(0, 0), singleLayer);
            singleShot.drawTail(p, full);
        }
        int incVsSingleMismatch = 0;
        for (int y = 0; y < pixels.height(); ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(singleImg.constScanLine(y));
            const QRgb* b = reinterpret_cast<const QRgb*>(incrementalImg.constScanLine(y));
            for (int x = 0; x < pixels.width(); ++x) {
                if (std::abs(qAlpha(s[x]) - qAlpha(b[x])) > 24)
                    ++incVsSingleMismatch;
            }
        }
        QVERIFY(incVsSingleMismatch < incInk / 40);

        // reset(layer) debe reutilizar la asignación de memoria limpiando solo el área sucia.
        renderer.reset(layer);
        QCOMPARE(layer.size(), pixels);
        QVERIFY(!renderer.usable(vp, pixels, 1.0));
        for (int y = 0; y < pixels.height(); ++y) {
            const QRgb* row = reinterpret_cast<const QRgb*>(layer.constScanLine(y));
            for (int x = 0; x < pixels.width(); ++x)
                QCOMPARE(qAlpha(row[x]), 0);
        }

        // Un trazo largo de 1000 puntos mantiene drawTail acotado en O(1) sobre la cola.
        Stroke huge = full;
        huge.points.clear();
        for (int i = 0; i < 1000; ++i)
            huge.points.push_back({10.0 + i * 2.0, 140.0 + 18.0 * std::sin(i * 0.1), 0.6, i * 4, 0.0, 0.0});
        renderer.advance(huge, layer, vp, QSize(2200, 320), 1.0);
        QImage tailOut(QSize(2200, 320), QImage::Format_ARGB32_Premultiplied);
        tailOut.fill(Qt::transparent);
        QElapsedTimer timer;
        timer.start();
        {
            QPainter p(&tailOut);
            for (int i = 0; i < 60; ++i)
                renderer.drawTail(p, huge);
        }
        QVERIFY(timer.elapsed() < 500);
    }

    void dotsTemplateRasterAlignsToWorldGrid() {
        const ThemeConfig theme = getThemeConfig(ThemeId::DarkBoard);
        QImage img(320, 240, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);
        {
            QPainter p(&img);
            drawBackgroundTemplate(p, BackgroundTemplate::Dots, theme, Viewport{0.0, 0.0, 1.0},
                                   QRectF(0, 0, 320, 240), 1.0);
        }
        QVERIFY(img.pixelColor(64, 64) != QColor(Qt::black));
        QCOMPARE(img.pixelColor(48, 48), QColor(Qt::black));

        img.fill(Qt::black);
        {
            QPainter p(&img);
            p.translate(13.0, 17.0);
            p.scale(1.37, 1.37);
            const QRectF vis((-13.0) / 1.37, (-17.0) / 1.37, 320.0 / 1.37, 240.0 / 1.37);
            drawBackgroundTemplate(p, BackgroundTemplate::Dots, theme, Viewport{13.0, 17.0, 1.37},
                                   vis, 1.0);
        }
        const QPoint dotPt(qRound(64.0 * 1.37 + 13.0), qRound(64.0 * 1.37 + 17.0));
        const QPoint gapPt(qRound(48.0 * 1.37 + 13.0), qRound(48.0 * 1.37 + 17.0));
        QVERIFY(img.pixelColor(dotPt) != QColor(Qt::black));
        QCOMPARE(img.pixelColor(gapPt), QColor(Qt::black));
    }

    void backgroundTemplateExtremeZoomOutStaysBounded() {
        const ThemeConfig theme = getThemeConfig(ThemeId::DarkBoard);
        QImage img(256, 256, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);

        {
            QPainter p(&img);
            drawBackgroundTemplate(p, BackgroundTemplate::Grid, theme, Viewport{0.0, 0.0, 0.0},
                                   QRectF(0, 0, 256, 256), 1.0);
            drawBackgroundTemplate(
                p, BackgroundTemplate::Grid, theme,
                Viewport{0.0, 0.0, std::numeric_limits<double>::quiet_NaN()},
                QRectF(0, 0, 256, 256), 1.0);
        }
        QCOMPARE(img.pixelColor(128, 128), QColor(Qt::black));

        const Viewport extremeOut{0.0, 0.0, 1e-4};
        const QRectF hugeWorld(-1e7, -1e7, 2e7, 2e7);
        QElapsedTimer timer;
        timer.start();
        for (BackgroundTemplate tpl : {
                 BackgroundTemplate::Dots,
                 BackgroundTemplate::Grid,
                 BackgroundTemplate::Engineering,
                 BackgroundTemplate::Isometric,
             }) {
            QPainter p(&img);
            drawBackgroundTemplate(p, tpl, theme, extremeOut, hugeWorld, 1.0);
        }
        QVERIFY(timer.elapsed() < 1000);
    }

    void utilsTextFontAndMultilineTextBounds() {
        QCOMPARE(textFont(-20.0).pixelSize(), 1);
        QCOMPARE(textFont(0.0).pixelSize(), 1);
        QCOMPARE(textFont(0.4).pixelSize(), 1);
        QCOMPARE(textFont(18.0).pixelSize(), 18);

        const TextItem single = test::makeText(QPointF(16.0, 16.0), QStringLiteral("Linea"), 20.0);
        const TextItem multi =
            test::makeText(QPointF(16.0, 16.0), QStringLiteral("Linea 1\nLinea 2\nLinea 3"), 20.0);
        QVERIFY(multi.bounds.height() > single.bounds.height() * 2.0);
        QVERIFY(multi.bounds.width() >= single.bounds.width());

        QImage img(260, 160, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::black);
        {
            QPainter p(&img);
            drawTextItem(p, multi);
        }

        const int splitY = qRound(single.bounds.bottom()) + 4;
        bool topDrawn = false;
        bool bottomDrawn = false;
        for (int y = 0; y < img.height(); ++y) {
            const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                if (qRed(row[x]) > 128) {
                    if (y < splitY) {
                        topDrawn = true;
                    } else {
                        bottomDrawn = true;
                    }
                }
            }
        }
        QVERIFY(topDrawn);
        QVERIFY(bottomDrawn);
    }

    void highlighterTipStyle1RendersWithRoundCaps() {
        auto renderHl = [](int tipStyle) {
            Stroke hl = test::makeLineStroke(
                QPointF(20.0, 30.0), QPointF(80.0, 30.0), 4, 16.0, ToolType::Highlighter, Qt::yellow);
            hl.tipStyle = tipStyle;
            hl.opacity = 1.0;

            QImage img(100, 60, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            drawStroke(p, hl, false);
            return img;
        };

        const QImage flatImg = renderHl(0);  // Biselado (FlatCap)
        const QImage roundImg = renderHl(1); // Redondo (RoundCap)

        // FlatCap stops at x=20, whereas RoundCap extends semicircularly to x=12..20.
        QCOMPARE(qAlpha(flatImg.pixel(14, 30)), 0);
        QVERIFY(qAlpha(roundImg.pixel(14, 30)) > 0);
        // Outside circle of radius 8 around (20, 30): dist((13, 23), (20, 30)) = sqrt(98) > 8.
        QCOMPARE(qAlpha(roundImg.pixel(13, 23)), 0);
    }

    void ballpointHasControlledSubtlePressureAndNoFlick() {
        auto renderBall = [](double pressure, bool fast) {
            Stroke s;
            s.tool = ToolType::Pen;
            s.tipStyle = int(PenTip::Ballpoint);
            s.size = 4.0;
            s.color = Qt::white;
            s.hasHardwarePressure = true;
            s.pressureSensitivity = 1.0;
            for (int i = 0; i <= 10; ++i) {
                s.points.push_back({10.0 + i * 8.0, 30.0, pressure, i * (fast ? 3 : 25), 0.0, 0.0});
            }
            QImage img(110, 60, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            drawStroke(p, s, false);
            return img;
        };

        auto litCount = [](const QImage& img) {
            int cnt = 0;
            for (int y = 0; y < img.height(); ++y) {
                const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    if (qAlpha(row[x]) > 128)
                        ++cnt;
                }
            }
            return cnt;
        };

        const int lowP = litCount(renderBall(0.10, false));
        const int highP = litCount(renderBall(0.95, true));
        QVERIFY(lowP > 150);
        QVERIFY2(highP > lowP,
                 qPrintable(QString("Expected subtle pressure response: low=%1 high=%2").arg(lowP).arg(highP)));
        QVERIFY2(highP <= lowP * 1.30,
                 qPrintable(QString("Ballpoint too pressure-sensitive: low=%1 high=%2").arg(lowP).arg(highP)));
    }

    void fountainPenFlickTapersAndPreservesShortDots() {
        // Un punto o tilde muy corto (< 8 px) jamás debe recortarse ni llevar colita.
        Stroke dot;
        dot.tool = ToolType::Pen;
        dot.tipStyle = int(PenTip::Fountain);
        dot.size = 2.4;
        dot.hasHardwarePressure = true;
        dot.points = {
            {10.0, 10.0, 0.7, 0, 0.0, 0.0},
            {10.5, 10.2, 0.7, 3, 0.0, 0.0},
            {11.0, 10.5, 0.7, 6, 0.0, 0.0},
            {11.4, 10.8, 0.7, 9, 0.0, 0.0},
            {11.8, 11.0, 0.7, 12, 0.0, 0.0},
            {12.1, 11.2, 0.7, 15, 0.0, 0.0},
        };
        QVERIFY(!trimPenHooks(dot, 1.0));
        QVERIFY(!taperPenFlick(dot, 1.0));
        QCOMPARE(dot.points.size(), 6);

        // Con ratón (hasHardwarePressure=false) no se afila nada.
        Stroke mouseFlick;
        mouseFlick.tool = ToolType::Pen;
        mouseFlick.tipStyle = int(PenTip::Fountain);
        mouseFlick.size = 4.0;
        mouseFlick.color = Qt::white;
        mouseFlick.hasHardwarePressure = false;
        mouseFlick.points = {
            {10.0, 30.0, 0.55, 0, 0.0, 0.0},
            {20.0, 30.0, 0.55, 8, 0.0, 0.0},
            {30.0, 30.0, 0.55, 16, 0.0, 0.0},
            {45.0, 30.0, 0.55, 24, 0.0, 0.0},
            {60.0, 30.0, 0.55, 32, 0.0, 0.0},
            {80.0, 30.0, 0.55, 40, 0.0, 0.0},
            {100.0, 30.0, 0.55, 48, 0.0, 0.0},
        };
        QVERIFY(!taperPenFlick(mouseFlick, 1.0));
        QCOMPARE(mouseFlick.points.size(), 7);
        QCOMPARE(mouseFlick.points.back().pressure, 0.55);

        // Con lápiz de presión (hasHardwarePressure=true) un trazo rápido sale afilado, sin alargarse.
        Stroke flick = mouseFlick;
        flick.hasHardwarePressure = true;
        QVERIFY(taperPenFlick(flick, 1.0));
        QCOMPARE(flick.points.size(), 7);
        QCOMPARE(flick.points.back().x, 100.0);
        QVERIFY(flick.points.back().pressure < 0.55 * 0.3);

        QImage img(140, 60, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        {
            QPainter p(&img);
            drawStroke(p, flick, false);
        }
        auto colHeight = [&](int x) {
            int h = 0;
            for (int y = 0; y < img.height(); ++y) {
                if (qAlpha(img.pixel(x, y)) > 64)
                    ++h;
            }
            return h;
        };
        const int bodyH = colHeight(30);
        const int tipH = colHeight(qRound(flick.points.back().x) - 1);
        QVERIFY(bodyH >= 3);
        QVERIFY(tipH < bodyH);
    }

    // Cobertura (suma de alfa) de la columna x: ancho subpíxel del trazo horizontal.
    static double columnWidth(const QImage& img, int x) {
        double sum = 0.0;
        for (int y = 0; y < img.height(); ++y)
            sum += qAlpha(img.pixel(x, y)) / 255.0;
        return sum;
    }

    static Stroke straightFountain(double entrySpeed, double cruiseSpeed) {
        Stroke s;
        s.tool = ToolType::Pen;
        s.tipStyle = int(PenTip::Fountain);
        s.size = 6.0;
        s.color = Qt::white;
        s.hasHardwarePressure = true;
        double x = 10.0;
        qint64 t = 0;
        for (int i = 0; i < 60; ++i) {
            s.points.push_back({x, 30.0, 0.5, t, 0.0, 0.0});
            const double v = i < 8 ? entrySpeed : cruiseSpeed;
            x += 2.0;
            t += qint64(std::llround(2.0 / v));
        }
        return s;
    }

    static QImage renderFountain(const Stroke& s) {
        QImage img(140, 60, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        drawStroke(p, s, false);
        return img;
    }

    void fountainSlowEntryHasNoArtificialBlob() {
        // Ni la entrada lenta ni la rápida deben generar bultos o gotas artificiales al inicio.
        const QImage slow = renderFountain(straightFountain(0.1, 0.5));
        const QImage fast = renderFountain(straightFountain(0.5, 0.5));
        const double slowStart = columnWidth(slow, 14), slowMid = columnWidth(slow, 70);
        const double fastStart = columnWidth(fast, 14), fastMid = columnWidth(fast, 70);
        qInfo() << "entry slow" << slowStart << slowMid << "fast" << fastStart << fastMid;
        QVERIFY(slowStart <= slowMid * 1.02);
        QVERIFY(fastStart <= fastMid * 1.02);
    }

    void fountainFastWritingThinsModerately() {
        const double slow = columnWidth(renderFountain(straightFountain(0.3, 0.3)), 70);
        const double fast = columnWidth(renderFountain(straightFountain(2.5, 2.5)), 70);
        qInfo() << "speed thinning" << slow << fast;
        QVERIFY(fast < slow);
        QVERIFY(fast >= slow * 0.75);
    }

    void calligraphyNibThickVerticalThinDiagonalWithoutPressure() {
        auto makeCalligraphy = [](QPointF a, QPointF b) {
            Stroke s = test::makeLineStroke(a, b, 14, 6.0, ToolType::Pen, Qt::white);
            s.tipStyle = int(PenTip::Calligraphy);
            s.hasHardwarePressure = false; // No depende de hardware pressure
            return s;
        };

        auto renderStroke = [](const Stroke& s) {
            QImage img(160, 160, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            drawStroke(p, s, false);
            return img;
        };

        auto countInk = [](const QImage& img) {
            int lit = 0;
            for (int y = 0; y < img.height(); ++y) {
                const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    if (qAlpha(row[x]) > 128)
                        ++lit;
                }
            }
            return lit;
        };

        // Ambas líneas miden 80 px de longitud: vertical (90°) vs diagonal ascendente (-35°).
        const Stroke vert = makeCalligraphy(QPointF(80.0, 30.0), QPointF(80.0, 110.0));
        const double rad = -35.0 * 3.14159265358979323846 / 180.0;
        const Stroke diag = makeCalligraphy(
            QPointF(30.0, 110.0),
            QPointF(30.0 + 80.0 * std::cos(rad), 110.0 + 80.0 * std::sin(rad)));

        const int vertLit = countInk(renderStroke(vert));
        const int diagLit = countInk(renderStroke(diag));
        QVERIFY2(vertLit * 2 > diagLit * 5,
                 qPrintable(QString("Expected vertical calligraphy (%1) > 2.5x diagonal (%2)")
                                .arg(vertLit)
                                .arg(diagLit)));

        // Un trazo horizontal debe ser más grueso al inicio/cuerpo que en su salida afilada.
        const Stroke horiz = makeCalligraphy(QPointF(20.0, 80.0), QPointF(140.0, 80.0));
        const QImage hImg = renderStroke(horiz);
        auto colHeight = [&](int x) {
            int h = 0;
            for (int y = 0; y < hImg.height(); ++y) {
                if (qAlpha(hImg.pixel(x, y)) > 64)
                    ++h;
            }
            return h;
        };
        const int startH = colHeight(35);
        const int exitH = colHeight(136);
        QVERIFY(startH >= 4);
        QVERIFY2(startH > exitH,
                 qPrintable(QString("Expected start thickness (%1) > exit tail (%2)").arg(startH).arg(exitH)));

        // Plumilla ahora usa LiveInkRenderer con su propia geometría (no la circular).
        QVERIFY(LiveInkRenderer::eligible(vert));
    }

    void penTipPresetsMapCleanly() {
        QCOMPARE(int(PenTip::Count), 5);
        QCOMPARE(pressurePresetIndex(kPressurePresetValues[0]), 0);
        QCOMPARE(pressurePresetIndex(kPressurePresetValues[1]), 1);
        QCOMPARE(pressurePresetIndex(kPressurePresetValues[2]), 2);
        QCOMPARE(stabilizerPresetIndex(kStabilizerPresetValues[0]), 0);
        QCOMPARE(stabilizerPresetIndex(kStabilizerPresetValues[1]), 1);
        QCOMPARE(stabilizerPresetIndex(kStabilizerPresetValues[2]), 2);
    }

    void highZoomLiveInkFreezesAndKeepsDirtyRectBounded() {
        // Trazo típico al escribir con zoom 5x: 200 px de pantalla = 40 u. mundo.
        // Antes, kTail + kChunk = 70 u. mundo impedía congelar nunca y kTailLength = 90 u. mundo
        // ensuciaba 450+ px de pantalla en cada evento.
        Stroke stroke;
        stroke.tool = ToolType::Pen;
        stroke.tipStyle = int(PenTip::Fountain);
        stroke.size = 1.5;
        stroke.color = Qt::black;
        stroke.opacity = 1.0;
        for (int i = 0; i <= 40; ++i)
            stroke.points.push_back({10.0 + double(i), 20.0, 0.5, i * 5, 0.0, 0.0});

        const Viewport vp{0.0, 0.0, 5.0};
        const QSize pixels(800, 600);
        QImage layer;
        LiveInkRenderer live;
        live.advance(stroke, layer, vp, pixels, 1.0);
        QVERIFY2(live.usable(vp, pixels, 1.0),
                 "LiveInkRenderer should freeze strokes during high-zoom writing");
        QVERIFY(live.frozenPointIndex() > 0);

        const QRectF dirtyWorld = liveDirtyRect(stroke, vp.zoom);
        const double dirtyScreenW = dirtyWorld.width() * vp.zoom;
        QVERIFY2(dirtyScreenW < 220.0,
                 qPrintable(QString("High-zoom dirty rect too wide in screen px: %1").arg(dirtyScreenW)));
        QVERIFY(dirtyWorld.contains(QPointF(stroke.points.back().x, stroke.points.back().y)));
    }

    void mouseFountainWithJitteryTimestampsStaysUniform() {
        Stroke s;
        s.tool = ToolType::Pen;
        s.tipStyle = int(PenTip::Fountain);
        s.size = 6.0;
        s.color = Qt::white;
        s.hasHardwarePressure = false;
        qint64 t = 0;
        for (int i = 0; i < 45; ++i) {
            s.points.push_back({10.0 + i * 2.5, 30.0, 0.5, t, 0.0, 0.0});
            // Alternating coalesced/quantized mouse intervals: 1 ms, 16 ms, 1 ms, 16 ms...
            t += (i % 2 == 0) ? 1 : 16;
        }

        const QImage img = renderFountain(s);
        double minW = std::numeric_limits<double>::max();
        double maxW = 0.0;
        for (int x = 25; x <= 105; ++x) {
            const double w = columnWidth(img, x);
            minW = std::min(minW, w);
            maxW = std::max(maxW, w);
        }
        QVERIFY(minW > 4.0);
        QVERIFY2(maxW / minW < 1.06,
                 qPrintable(QString("Mouse fountain width oscillated: min=%1 max=%2 ratio=%3")
                                .arg(minW)
                                .arg(maxW)
                                .arg(maxW / minW)));
    }

    void inkSmootherSmoothsMouseOnePxStaircase() {
        Stroke live;
        live.tool = ToolType::Pen;
        live.hasHardwarePressure = false;

        InkSmoother smoother;
        smoother.reset(3.0, InkSmoother::kMaxRadius, InkSmoother::kMinStepPx);

        double x = 0.0;
        double y = 0.0;
        qint64 t = 0;
        smoother.add(live, {x, y, 0.5, t, 0.0, 0.0});
        for (int step = 0; step < 30; ++step) {
            if (step % 2 == 0)
                x += 1.0;
            else
                y += 1.0;
            t += 8;
            smoother.add(live, {x, y, 0.5, t, 0.0, 0.0});
        }

        QCOMPARE(live.points.front().x, 0.0);
        QCOMPARE(live.points.front().y, 0.0);
        QCOMPARE(live.points.back().x, x);
        QCOMPARE(live.points.back().y, y);

        // Raw 1px staircase (0,0)->(1,0)->(1,1)->(2,1)... alternates symmetrically at
        // perpendicular distance 0.5 / sqrt(2) ~= 0.3536 from its centerline x - y == 0.5.
        // Interior smoothed points should collapse cleanly onto that centerline.
        double maxDev = 0.0;
        for (qsizetype i = 4; i + 4 < live.points.size(); ++i) {
            const double dev = std::abs((live.points[i].x - live.points[i].y) - 0.5) / std::sqrt(2.0);
            maxDev = std::max(maxDev, dev);
        }
        QVERIFY2(maxDev < 0.12,
                 qPrintable(QString("1px mouse staircase not smoothed enough: maxDev=%1").arg(maxDev)));
    }

    void normalSpeedReleaseDoesNotMutateStroke() {
        // Escritura a velocidad normal (~0.45 px/ms): taperPenFlick no debe añadir ni alterar puntos.
        Stroke s;
        s.tool = ToolType::Pen;
        s.tipStyle = int(PenTip::Fountain);
        s.size = 2.4;
        s.hasHardwarePressure = true;
        for (int i = 0; i < 12; ++i)
            s.points.push_back({double(i) * 4.5, 20.0, 0.6, qint64(i) * 10, 0.0, 0.0});
        const qsizetype origSize = s.points.size();
        QVERIFY(!taperPenFlick(s, 1.0));
        QCOMPARE(s.points.size(), origSize);
        QCOMPARE(s.points.back().pressure, 0.6);
    }

    void startTurnIsNeverTrimmedByHookFilter() {
        // Arranque en ángulo agudo (80°) con baja presión inicial: no se debe recortar el primer segmento.
        Stroke s;
        s.tool = ToolType::Pen;
        s.hasHardwarePressure = true;
        s.points.push_back({0.0, 0.0, 0.2, 0, 0.0, 0.0});
        s.points.push_back({0.5, 3.0, 0.25, 5, 0.0, 0.0});
        const double rad = -10.0 * 3.14159265358979323846 / 180.0;
        for (int i = 1; i <= 15; ++i) {
            s.points.push_back({0.5 + double(i) * 3.0 * std::cos(rad),
                                3.0 + double(i) * 3.0 * std::sin(rad),
                                0.7, 5 + i * 5, 0.0, 0.0});
        }
        const qsizetype origSize = s.points.size();
        QVERIFY(!trimPenHooks(s, 1.0));
        QCOMPARE(s.points.size(), origSize);
        QCOMPARE(s.points.front().x, 0.0);
        QCOMPARE(s.points.front().y, 0.0);
    }

    void liveInkRendererFreehandHighlighterMatchesDrawStroke() {
        for (const int tip : {0, 1}) {
            for (const bool lightBg : {false, true}) {
                Stroke s;
                s.id = QStringLiteral("hl-%1-%2").arg(tip).arg(int(lightBg));
                s.tool = ToolType::Highlighter;
                s.tipStyle = tip;
                s.linePattern = LinePattern::Solid;
                s.color = QColor("#FACC15");
                s.size = 16.0;
                s.opacity = 0.28;
                for (int i = 0; i < 40; ++i) {
                    const double t = double(i) / 39.0;
                    s.points.push_back({16.0 + t * 220.0,
                                        60.0 + std::sin(t * 4.5) * 18.0,
                                        0.5, qint64(i) * 8, 0.0, 0.0});
                }
                QVERIFY(LiveInkRenderer::eligible(s));

                const QSize canvasSize(280, 140);
                const Viewport vp{0.0, 0.0, 1.0};
                QImage layer(canvasSize, QImage::Format_ARGB32_Premultiplied);
                layer.fill(Qt::transparent);
                LiveInkRenderer live;
                live.reset(layer);

                Stroke progressive = s;
                progressive.points.clear();
                for (qsizetype i = 0; i < s.points.size(); ++i) {
                    progressive.points.append(s.points[i]);
                    if (progressive.points.size() >= 2)
                        live.advance(progressive, layer, vp, canvasSize, 1.0);
                }
                QVERIFY(live.frozenPointIndex() > 0);
                QVERIFY(live.usable(vp, canvasSize, 1.0));

                const QColor bg = lightBg ? Qt::white : QColor("#18181B");
                QImage liveImg(canvasSize, QImage::Format_ARGB32_Premultiplied);
                liveImg.fill(bg);
                {
                    QPainter p(&liveImg);
                    live.drawLive(p, progressive, {}, layer, QRect(QPoint(0, 0), canvasSize), lightBg);
                }

                QImage refImg(canvasSize, QImage::Format_ARGB32_Premultiplied);
                refImg.fill(bg);
                {
                    QPainter p(&refImg);
                    drawStroke(p, s, lightBg);
                }

                qint64 totalDiff = 0;
                int maxChannelDiff = 0;
                int diffPx = 0;
                int minX = 9999, maxX = -1;
                for (int y = 0; y < canvasSize.height(); ++y) {
                    for (int x = 0; x < canvasSize.width(); ++x) {
                        const QRgb a = liveImg.pixel(x, y);
                        const QRgb b = refImg.pixel(x, y);
                        const int d = std::max({std::abs(qRed(a) - qRed(b)),
                                                std::abs(qGreen(a) - qGreen(b)),
                                                std::abs(qBlue(a) - qBlue(b))});
                        if (d > 2) {
                            ++diffPx;
                            minX = std::min(minX, x);
                            maxX = std::max(maxX, x);
                        }
                        totalDiff += d;
                        maxChannelDiff = std::max(maxChannelDiff, d);
                    }
                }
                const double meanDiff = double(totalDiff) / double(canvasSize.width() * canvasSize.height());
                QVERIFY2(meanDiff < 0.25 && maxChannelDiff <= 20 && diffPx < 80,
                         qPrintable(QString("tip=%1 light=%2 mean=%3 max=%4 diffPx=%5")
                                        .arg(tip).arg(lightBg).arg(meanDiff).arg(maxChannelDiff).arg(diffPx)));
            }
        }
    }

    void refineStrokePreservesCornersAndSmoothsJitter() {
        Stroke s;
        s.tool = ToolType::Pen;
        // Tramo recto con micro-temblor en y + esquina de 90 grados en (20, 0) + tramo vertical.
        s.points = {
            {0.0, 0.0, 0.5, 0, 0.0, 0.0},
            {5.0, 1.2, 0.5, 5, 0.0, 0.0},
            {10.0, -1.2, 0.5, 10, 0.0, 0.0},
            {15.0, 1.0, 0.5, 15, 0.0, 0.0},
            {20.0, 0.0, 0.5, 20, 0.0, 0.0}, // esquina aguda ~90 deg
            {20.0, 8.0, 0.5, 25, 0.0, 0.0},
            {20.0, 16.0, 0.5, 30, 0.0, 0.0}
        };
        QVERIFY(refineStrokePreservingCorners(s));
        // Extremos y esquina aguda quedan intactos.
        QCOMPARE(s.points.front().x, 0.0);
        QCOMPARE(s.points.front().y, 0.0);
        QCOMPARE(s.points[4].x, 20.0);
        QCOMPARE(s.points[4].y, 0.0);
        QCOMPARE(s.points.back().x, 20.0);
        QCOMPARE(s.points.back().y, 16.0);
        // El micro-temblor interior se redujo.
        QVERIFY(std::abs(s.points[1].y) < 1.2);
        QVERIFY(std::abs(s.points[2].y) < 1.2);
    }

    // Pluma: la punta llega siempre al lápiz y, salvo los últimos puntos, lo trazado no se mueve.
    void fluidPenOnlyMovesItsTip() {
        Stroke s;
        FluidPen pen;
        pen.reset(FluidPen::kSpacingPx);
        QVector<StrokePoint> before;
        for (int i = 0; i < 80; ++i) {
            const double a = i * 0.15;
            const StrokePoint p{40.0 * std::cos(a) + i * 2.0, 40.0 * std::sin(a), 0.3 + 0.4 * std::abs(std::sin(a)),
                                i * 8, 0.0, 0.0};
            pen.add(s, p);
            QCOMPARE(s.points.back().x, p.x);
            QCOMPARE(s.points.back().y, p.y);
            for (qsizetype k = 0; k + 4 < before.size(); ++k) {
                QCOMPARE(s.points[k].x, before[k].x);
                QCOMPARE(s.points[k].pressure, before[k].pressure);
            }
            before = s.points;
        }
    }

    void downstrokeContrastThickensDownwardStrokes() {
        auto strokeArea = [](bool down, bool contrast) {
            Stroke s;
            s.tool = ToolType::Pen;
            s.tipStyle = int(PenTip::Fountain);
            s.size = 5.0;
            s.color = Qt::white;
            s.hasHardwarePressure = true;
            s.downstrokeContrast = contrast;
            for (int i = 0; i < 16; ++i) {
                const double y = down ? (10.0 + i * 4.0) : (70.0 - i * 4.0);
                s.points.push_back({40.0, y, 0.5, i * 10, 0.0, 0.0});
            }
            QImage img(80, 90, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            drawStroke(p, s, false);
            int px = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x)
                    if (qAlpha(img.pixel(x, y)) > 0)
                        ++px;
            return px;
        };
        const int upArea = strokeArea(false, true);
        const int downArea = strokeArea(true, true);
        QVERIFY(downArea > upArea);
    }

    void oneEuroStabilizerSmoothsSlowJitterAndTracksFastMotion() {
        VelocityGaussianStabilizer slowStab;
        slowStab.setStrength(0.6);
        double slowJitterSum = 0.0;
        for (int i = 0; i < 30; ++i) {
            const double rawY = (i % 2 == 0) ? 1.5 : -1.5;
            const StrokePoint out = slowStab.filter({double(i) * 0.4, rawY, 0.37, i * 10, 0.0, 0.0});
            QCOMPARE(out.pressure, 0.37);
            if (i >= 5)
                slowJitterSum += std::abs(out.y);
        }
        const double meanSlowAbsY = slowJitterSum / 25.0;
        QVERIFY2(meanSlowAbsY < 1.1,
                 qPrintable(QString("Slow jitter not smoothed enough: %1").arg(meanSlowAbsY)));

        VelocityGaussianStabilizer fastStab;
        fastStab.setStrength(0.6);
        double fastLag = 0.0;
        for (int i = 0; i < 20; ++i) {
            const double rawX = double(i) * 12.0; // ~1.2 px/ms = 1200 px/s
            const StrokePoint out = fastStab.filter({rawX, 0.0, 0.82, i * 10, 0.0, 0.0});
            QCOMPARE(out.pressure, 0.82);
            fastLag = rawX - out.x;
        }
        QVERIFY2(fastLag < 10.0,
                 qPrintable(QString("Fast motion lag too high: %1").arg(fastLag)));
    }

    void liveStrokeTrimsSharpLowPressureEntryHook() {
        Stroke s;
        s.tool = ToolType::Pen;
        s.hasHardwarePressure = true;
        // Micro-gancho de entrada (> 115°, <= 2 px, <= 15 ms, presión < 0.20 * typical)
        s.points.push_back({1.2, -1.4, 0.05, 0, 0.0, 0.0});
        s.points.push_back({0.6, -0.7, 0.08, 4, 0.0, 0.0});
        s.points.push_back({0.0, 0.0, 0.65, 8, 0.0, 0.0});
        for (int i = 1; i <= 15; ++i)
            s.points.push_back({double(i) * 3.0, 0.0, 0.70, 8 + i * 5, 0.0, 0.0});

        const qsizetype origSize = s.points.size();
        QVERIFY(trimPenHooks(s, 1.0));
        QCOMPARE(s.points.size(), origSize - 2);
        QCOMPARE(s.points.front().x, 0.0);
        QCOMPARE(s.points.front().y, 0.0);
    }

    void refineStrokePreservesDenseCornersAndLoopArea() {
        // 1. Esquina de 90° muestreada densamente (~1 px) con pequeño ruido
        Stroke corner;
        corner.tool = ToolType::Pen;
        for (int i = 0; i < 15; ++i)
            corner.points.push_back({double(i), (i % 2 == 0) ? 0.35 : -0.35, 0.5, i * 5, 0.0, 0.0});
        corner.points.push_back({15.0, 0.0, 0.5, 75, 0.0, 0.0}); // vértice exacto
        for (int i = 1; i <= 15; ++i)
            corner.points.push_back({15.0 + ((i % 2 == 0) ? 0.35 : -0.35), double(i), 0.5, 75 + i * 5, 0.0, 0.0});

        QVERIFY(refineStrokePreservingCorners(corner, 1.0));
        const double vertexDrift = std::hypot(corner.points[15].x - 15.0, corner.points[15].y - 0.0);
        QVERIFY2(vertexDrift < 0.8,
                 qPrintable(QString("Dense corner drifted: %1").arg(vertexDrift)));

        // 2. Bucle circular pequeño (r=12) con ruido radial: suaviza sin colapsar su radio
        Stroke loop;
        loop.tool = ToolType::Pen;
        constexpr int kN = 40;
        for (int i = 0; i < kN; ++i) {
            const double ang = (2.0 * 3.14159265358979323846 * i) / kN;
            const double r = 12.0 + ((i % 2 == 0) ? 0.4 : -0.4);
            loop.points.push_back({r * std::cos(ang), r * std::sin(ang), 0.5, i * 5, 0.0, 0.0});
        }
        QVERIFY(refineStrokePreservingCorners(loop, 1.0));
        double meanRadius = 0.0;
        for (qsizetype i = 1; i + 1 < loop.points.size(); ++i)
            meanRadius += std::hypot(loop.points[i].x, loop.points[i].y);
        meanRadius /= double(loop.points.size() - 2);
        QVERIFY2(meanRadius > 11.4,
                 qPrintable(QString("Loop collapsed too much: meanR=%1").arg(meanRadius)));
    }

    void fountainNormalExitTapersVisuallyWithoutMutatingPoints() {
        Stroke s;
        s.tool = ToolType::Pen;
        s.tipStyle = int(PenTip::Fountain);
        s.size = 4.5;
        s.color = Qt::white;
        s.hasHardwarePressure = true;
        s.pressureSensitivity = 0.7;
        for (int i = 0; i < 20; ++i)
            s.points.push_back({10.0 + i * 4.5, 30.0, 0.6, qint64(i) * 12, 0.0, 0.0});

        const qsizetype origLen = s.points.size();
        QVERIFY(!taperPenFlick(s, 1.0));
        QCOMPARE(s.points.size(), origLen);

        QImage img(120, 60, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        {
            QPainter p(&img);
            drawStroke(p, s, false);
        }
        const double midW = columnWidth(img, 50);
        const double tipW = columnWidth(img, qRound(s.points.back().x));
        QVERIFY(midW > 2.5);
        QVERIFY2(tipW < midW * 0.75,
                 qPrintable(QString("Expected tapered normal exit: mid=%1 tip=%2").arg(midW).arg(tipW)));
    }

    // Repartir los contornos entre núcleos (o tirarlos y rehacerlos) no puede cambiar un solo píxel.
    void preparedPathsDrawExactlyTheSame() {
        QVector<Stroke> strokes;
        for (int k = 0; k < 60; ++k) {
            Stroke s;
            s.tool = k % 7 == 0 ? ToolType::Ballpoint : ToolType::Pen;
            s.tipStyle = k % 5;
            s.color = QColor("#2563EB");
            s.size = 1.2 + (k % 4) * 0.9;
            s.hasHardwarePressure = k % 3 != 0;
            s.downstrokeContrast = k % 2;
            for (int i = 0; i < 60; ++i)
                s.points.push_back({10.0 + i * 6.0, 12.0 + k * 6.0 + 8.0 * std::sin(i * 0.4 + k),
                                    0.3 + 0.3 * std::sin(i * 0.2), qint64(i) * 6, 5.0, -8.0});
            strokes.append(s);
        }
        const auto render = [&](double zoom) {
            QImage img(500, 500, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::white);
            QPainter p(&img);
            p.scale(zoom, zoom);
            for (const Stroke& s : std::as_const(strokes))
                drawStroke(p, s, true);
            return img;
        };
        QVector<const Stroke*> all;
        for (const Stroke& s : std::as_const(strokes))
            all.append(&s);
        for (const double zoom : {0.4, 1.0, 1.7, 3.3}) {
            for (const Stroke* s : all)
                dropStrokePathCache(*s);
            const QImage oneByOne = render(zoom);
            for (const Stroke* s : all) {
                dropStrokePathCache(*s);
                QVERIFY(s->cachedPath.isEmpty());
            }
            prepareStrokePaths(all, zoom);
            for (const Stroke* s : all)
                QVERIFY(!s->cachedPath.isEmpty());
            QCOMPARE(render(zoom), oneByOne);
        }
    }

    void allPenTipsShareConsistentNominalWidth() {
        auto measureWidth = [](PenTip tip, double size, bool vertical, double tiltDeg, double zoom) {
            Stroke s;
            s.tool = ToolType::Pen;
            s.tipStyle = int(tip);
            s.size = size;
            s.color = Qt::white;
            s.hasHardwarePressure = true;
            s.pressureSensitivity = 0.7;
            s.downstrokeContrast = true;
            const double tx = tiltDeg / std::sqrt(2.0);
            const double ty = tiltDeg / std::sqrt(2.0);
            for (int i = 0; i <= 30; ++i) {
                const double d = 10.0 + double(i) * 3.0;
                s.points.push_back({vertical ? 50.0 : d,
                                    vertical ? d : 50.0,
                                    0.55, qint64(i) * 8, tx, ty});
            }
            const int dim = int(std::ceil(120.0 * zoom));
            QImage img(dim, dim, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            {
                QPainter p(&img);
                p.scale(zoom, zoom);
                drawStroke(p, s, false);
            }
            const int mid = int(std::lround(55.0 * zoom));
            double sum = 0.0;
            if (vertical) {
                for (int x = 0; x < img.width(); ++x)
                    sum += qAlpha(img.pixel(x, mid)) / 255.0;
            } else {
                for (int y = 0; y < img.height(); ++y)
                    sum += qAlpha(img.pixel(mid, y)) / 255.0;
            }
            return sum / zoom;
        };

        const double fountainH = measureWidth(PenTip::Fountain, 4.0, false, 0.0, 1.0);
        const double ballpointH = measureWidth(PenTip::Ballpoint, 4.0, false, 0.0, 1.0);
        const double pencil30H = measureWidth(PenTip::Pencil, 4.0, false, 30.0, 1.0);
        const double calligV = measureWidth(PenTip::Calligraphy, 4.0, true, 0.0, 1.0);
        const double calligH = measureWidth(PenTip::Calligraphy, 4.0, false, 0.0, 1.0);
        const double calligMean = 0.5 * (calligV + calligH);

        qInfo() << "nominal width @4.0:" << "fountain=" << fountainH
                << "ballpoint=" << ballpointH << "pencil30=" << pencil30H
                << "calligV=" << calligV << "calligH=" << calligH << "calligMean=" << calligMean;

        QVERIFY2(ballpointH >= fountainH * 0.72 && ballpointH <= fountainH * 1.25,
                 qPrintable(QString("ballpoint=%1 fountain=%2").arg(ballpointH).arg(fountainH)));
        QVERIFY2(pencil30H >= fountainH * 0.65 && pencil30H <= fountainH * 1.25,
                 qPrintable(QString("pencil30=%1 fountain=%2").arg(pencil30H).arg(fountainH)));
        QVERIFY2(calligMean >= fountainH * 0.60 && calligMean <= fountainH * 1.30,
                 qPrintable(QString("calligMean=%1 fountain=%2").arg(calligMean).arg(fountainH)));
        QVERIFY2(calligV <= fountainH * 1.45,
                 qPrintable(QString("calligV=%1 fountain=%2 (still bloated!)").arg(calligV).arg(fountainH)));

        // Fine stroke 0.35 at 600% zoom must render cleanly and visibly thinner than 1.0.
        const double fine035 = measureWidth(PenTip::Fountain, 0.35, false, 0.0, 6.0);
        const double fine100 = measureWidth(PenTip::Fountain, 1.0, false, 0.0, 6.0);
        QVERIFY(fine035 > 0.15);
        QVERIFY2(fine035 < fine100 * 0.55,
                 qPrintable(QString("fine035=%1 fine100=%2").arg(fine035).arg(fine100)));
    }

    void smallOvalLetterStaysSmoothWithoutPolygonalKinks() {
        constexpr double rx = 6.5;
        constexpr double ry = 9.0;
        constexpr int kN = 48;
        Stroke s;
        s.tool = ToolType::Pen;
        s.tipStyle = int(PenTip::Ballpoint);
        s.hasHardwarePressure = true;

        VelocityGaussianStabilizer stab;
        stab.setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);
        InkSmoother smoother;
        smoother.reset(0.85, 3, InkSmoother::kMinStepPx);

        for (int i = 0; i < kN; ++i) {
            const double ang = (2.0 * 3.14159265358979323846 * i) / kN;
            const double jitter = (i % 2 == 0) ? 0.25 : -0.25;
            const StrokePoint raw{(rx + jitter) * std::cos(ang),
                                  (ry + jitter) * std::sin(ang),
                                  0.5, qint64(i) * 6, 0.0, 0.0};
            const StrokePoint filtered = stab.filter(raw);
            if (i == 0) {
                s.points.append(filtered);
                smoother.push(s);
            } else {
                smoother.add(s, filtered);
            }
        }
        QVERIFY(refineStrokePreservingCorners(s, 1.0));

        double maxTurnDeg = 0.0;
        const auto& pts = s.points;
        for (qsizetype i = 1; i + 1 < pts.size(); ++i) {
            const double ax = pts[i].x - pts[i - 1].x;
            const double ay = pts[i].y - pts[i - 1].y;
            const double bx = pts[i + 1].x - pts[i].x;
            const double by = pts[i + 1].y - pts[i].y;
            const double la = std::hypot(ax, ay);
            const double lb = std::hypot(bx, by);
            if (la < 0.4 || lb < 0.4)
                continue;
            const double c = std::clamp((ax * bx + ay * by) / (la * lb), -1.0, 1.0);
            maxTurnDeg = std::max(maxTurnDeg, std::acos(c) * 180.0 / 3.14159265358979323846);
        }
        QVERIFY2(maxTurnDeg < 38.0,
                 qPrintable(QString("Small oval kinked: maxTurnDeg=%1").arg(maxTurnDeg)));

        double normRadiusSum = 0.0;
        for (const auto& pt : pts)
            normRadiusSum += std::hypot(pt.x / rx, pt.y / ry);
        const double meanNormR = normRadiusSum / double(pts.size());
        QVERIFY2(meanNormR >= 0.93,
                 qPrintable(QString("Small oval shrank too much: meanNormR=%1").arg(meanNormR)));
    }

    void fountainPressureExpressiveDynamicRange() {
        auto makeStrokeWithPressure = [](double p) {
            Stroke s;
            s.tool = ToolType::Pen;
            s.tipStyle = int(PenTip::Fountain);
            s.size = 6.0;
            s.color = Qt::white;
            s.hasHardwarePressure = true;
            s.pressureSensitivity = 0.78;
            for (int i = 0; i < 60; ++i)
                s.points.push_back({10.0 + i * 2.0, 30.0, p, qint64(i) * 8, 0.0, 0.0});
            return s;
        };
        const double lightW = columnWidth(renderFountain(makeStrokeWithPressure(0.12)), 70);
        const double firmW = columnWidth(renderFountain(makeStrokeWithPressure(0.80)), 70);
        QVERIFY2(lightW > 0.8, qPrintable(QString("lightW too faint: %1").arg(lightW)));
        QVERIFY2(lightW < firmW * 0.65,
                 qPrintable(QString("fountain contrast too flat: light=%1 firm=%2").arg(lightW).arg(firmW)));
    }

    void predictedTipScalesWithMonitorHorizon() {
        Stroke pen;
        pen.tool = ToolType::Pen;
        pen.hasHardwarePressure = true;
        for (int i = 0; i < 6; ++i)
            pen.points.push_back({10.0 + i * 8.0, 30.0, 0.5, qint64(i) * 8, 0.0, 0.0});
        const auto h9 = predictedTipPoints(pen, 1.0, 9.0);
        const auto h16 = predictedTipPoints(pen, 1.0, 16.0);
        QVERIFY(!h9.isEmpty() && !h16.isEmpty());
        const double lastX = pen.points.back().x;
        QVERIFY(h9.back().x > lastX);
        QVERIFY(h9.back().x < h16.back().x);
    }

    void fountainHasCleanCapsAndNoTurnaroundBlob() {
        const Stroke mid = straightFountain(0.4, 0.4);
        const QImage midImg = renderFountain(mid);
        const double startW = columnWidth(midImg, qRound(mid.points.front().x));
        const double midW = columnWidth(midImg, 70);
        const double endW = columnWidth(midImg, qRound(mid.points.back().x));
        QVERIFY2(startW >= midW * 0.50,
                 qPrintable(QString("Entry cap too needle-like: start=%1 mid=%2").arg(startW).arg(midW)));
        QVERIFY2(endW >= midW * 0.50,
                 qPrintable(QString("Exit cap too needle-like: end=%1 mid=%2").arg(endW).arg(midW)));

        const double slowW = columnWidth(renderFountain(straightFountain(0.05, 0.05)), 70);
        const double fastW = columnWidth(renderFountain(straightFountain(2.5, 2.5)), 70);
        QVERIFY2(slowW <= fastW * 1.08,
                 qPrintable(QString("Turnaround speed blob too big: slow=%1 fast=%2").arg(slowW).arg(fastW)));
    }

    void trimPenHooksCatchesSixPxHighAngleLiftHook() {
        Stroke hook;
        hook.tool = ToolType::Pen;
        hook.hasHardwarePressure = true;
        for (int i = 0; i <= 12; ++i)
            hook.points.push_back({10.0, double(i) * 4.0, 0.85, i * 8, 0.0, 0.0});
        // Real ~6 px ~150 deg Wacom lift hook: p drops 0.75 -> 0.57 -> 0.33 in 16 ms.
        hook.points.back().pressure = 0.75;
        hook.points.push_back({11.5, 45.4, 0.57, 104, 0.0, 0.0});
        hook.points.push_back({13.0, 42.8, 0.33, 112, 0.0, 0.0});
        const qsizetype beforeHook = hook.points.size();
        QVERIFY(trimPenHooks(hook, 1.0));
        QVERIFY(hook.points.size() < beforeHook);
        QCOMPARE(hook.points.back().y, 48.0);

        // Steady-pressure 150 deg corner must NOT be trimmed.
        Stroke corner = hook;
        corner.points.clear();
        for (int i = 0; i <= 12; ++i)
            corner.points.push_back({10.0, double(i) * 4.0, 0.85, i * 8, 0.0, 0.0});
        corner.points.push_back({11.5, 45.4, 0.84, 104, 0.0, 0.0});
        corner.points.push_back({13.0, 42.8, 0.82, 112, 0.0, 0.0});
        const qsizetype beforeCorner = corner.points.size();
        QVERIFY(!trimPenHooks(corner, 1.0));
        QCOMPARE(corner.points.size(), beforeCorner);
    }

    void inkSmootherPressureSmoothsFastStems() {
        InkSmoother smoother;
        smoother.reset(1.15, 3);
        Stroke live;
        live.tool = ToolType::Pen;
        live.hasHardwarePressure = true;
        double rawVarSum = 0.0;
        for (int i = 0; i < 20; ++i) {
            const double p = (i % 2 == 0) ? 0.62 : 0.78;
            rawVarSum += (p - 0.70) * (p - 0.70);
            live.points.push_back({10.0, double(i) * 30.0, p, i * 8, 0.0, 0.0});
            smoother.push(live);
        }
        double smoothVarSum = 0.0;
        int cnt = 0;
        for (qsizetype i = 3; i + 3 < live.points.size(); ++i) {
            const double d = live.points[i].pressure - 0.70;
            smoothVarSum += d * d;
            ++cnt;
        }
        const double rawVar = rawVarSum / 20.0;
        const double smoothVar = smoothVarSum / double(cnt);
        QVERIFY2(smoothVar < rawVar * 0.50,
                 qPrintable(QString("Fast stem pressure variance not reduced enough: raw=%1 smooth=%2")
                                .arg(rawVar).arg(smoothVar)));
        QCOMPARE(live.points.back().pressure, 0.78);
    }

    void fountainLightReleaseTapersNaturallyLikeOpenBoard() {
        auto makeStrokeWithPressure = [](double p) {
            Stroke s;
            s.tool = ToolType::Pen;
            s.tipStyle = int(PenTip::Fountain);
            s.size = 6.0;
            s.color = Qt::white;
            s.hasHardwarePressure = true;
            s.pressureSensitivity = 0.78;
            for (int i = 0; i < 60; ++i)
                s.points.push_back({10.0 + i * 2.0, 30.0, p, qint64(i) * 8, 0.0, 0.0});
            return s;
        };
        const double lightW = columnWidth(renderFountain(makeStrokeWithPressure(0.14)), 70);
        const double midW = columnWidth(renderFountain(makeStrokeWithPressure(0.50)), 70);
        const double firmW = columnWidth(renderFountain(makeStrokeWithPressure(0.85)), 70);
        QVERIFY2(lightW > 0.8, qPrintable(QString("lightW too faint: %1").arg(lightW)));
        QVERIFY2(lightW < firmW * 0.48,
                 qPrintable(QString("light release too blunt: light=%1 firm=%2").arg(lightW).arg(firmW)));
        QVERIFY2(midW >= firmW * 0.78,
                 qPrintable(QString("mid pressure feels too heavy: mid=%1 firm=%2").arg(midW).arg(firmW)));
    }

    void refineStrokeDoesNotPinSmoothSmallLetterLoop() {
        // Curva superior suave tipo 'e' (~25 px de alto, giro ~95° repartido en ~4 px con ±0.3 px de ruido).
        Stroke loop;
        loop.tool = ToolType::Pen;
        constexpr int kN = 28;
        double rawJitter = 0.0;
        for (int i = 0; i < kN; ++i) {
            const double ang = -3.14159265358979323846 * 0.15
                - (3.14159265358979323846 * 1.10 * i) / (kN - 1);
            const double rx = 7.5;
            const double ry = 10.0;
            const double j = (i % 2 == 0) ? 0.30 : -0.30;
            rawJitter += std::abs(j);
            loop.points.push_back({(rx + j) * std::cos(ang), (ry + j) * std::sin(ang), 0.7, i * 8, 0.0, 0.0});
        }
        const QVector<StrokePoint> orig = loop.points;
        QVERIFY(refineStrokePreservingCorners(loop, 1.0));
        double smoothedErr = 0.0;
        double maxTopShift = 0.0;
        for (qsizetype i = 4; i + 4 < kN; ++i) {
            const double nr = std::hypot(loop.points[i].x / 7.5, loop.points[i].y / 10.0);
            smoothedErr += std::abs(nr - 1.0) * 8.75;
            maxTopShift = std::max(maxTopShift, std::hypot(loop.points[i].x - orig[i].x, loop.points[i].y - orig[i].y));
        }
        QVERIFY2(maxTopShift > 0.05, "Expected top of smooth 'e' loop to be smoothed without false pinning");
        QVERIFY2(smoothedErr < rawJitter * 0.55,
                 qPrintable(QString("Loop jitter not smoothed enough: smoothed=%1 raw=%2").arg(smoothedErr).arg(rawJitter)));

        // Horquilla real de 155° (tipo base de 'n' / 'r'): el vértice debe quedar preservado.
        Stroke hairpin;
        hairpin.tool = ToolType::Pen;
        for (int i = 0; i <= 10; ++i)
            hairpin.points.push_back({0.0, double(i) * 2.0, 0.7, i * 8, 0.0, 0.0});
        const double ang = (-90.0 + 25.0) * 3.14159265358979323846 / 180.0; // gira 155° hacia arriba-derecha
        for (int i = 1; i <= 10; ++i)
            hairpin.points.push_back({double(i) * 2.0 * std::cos(ang),
                                      20.0 + double(i) * 2.0 * std::sin(ang),
                                      0.7, 80 + i * 8, 0.0, 0.0});
        QVERIFY(refineStrokePreservingCorners(hairpin, 1.0));
        const double apexDrift = std::hypot(hairpin.points[10].x - 0.0, hairpin.points[10].y - 20.0);
        QVERIFY2(apexDrift < 0.25,
                 qPrintable(QString("Real 155deg hairpin drifted too far: %1").arg(apexDrift)));
    }
};

QTEST_MAIN(TestInkAndLive)
#include "test_ink_and_live.moc"
