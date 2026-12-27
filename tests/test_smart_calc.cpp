#include "core/Types.h"
#include "core/Utils.h"
#include "engine/InkEngine.h"
#include "engine/SmartCalc.h"

#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>

using namespace finily;

namespace {

constexpr double kPi = 3.14159265358979323846;
int g_nextStrokeId = 0;

Stroke strokeFrom(const QVector<QPointF>& pts, qint64 startMs,
                  ToolType tool = ToolType::Pen, double size = 2.6) {
    Stroke s;
    s.id = QStringLiteral("sc-%1").arg(++g_nextStrokeId);
    s.tool = tool;
    s.size = size;
    for (qsizetype i = 0; i < pts.size(); ++i)
        s.points.push_back({pts[i].x(), pts[i].y(), 0.6,
                            startMs + static_cast<qint64>(i) * 10, 0.0, 0.0});
    s.bounds = computeBounds(s.points, size);
    return s;
}

QVector<QPointF> wavyLine(double x0, double x1, double y0, double angleDeg, double amplitude) {
    QVector<QPointF> pts;
    const double slope = std::tan(angleDeg * kPi / 180.0);
    for (int i = 0; i <= 8; ++i) {
        const double t = i / 8.0;
        const double x = x0 + (x1 - x0) * t;
        pts.append({x, y0 + slope * (x - x0) + amplitude * std::sin(4.0 * kPi * t)});
    }
    return pts;
}

QVector<Stroke> makeEquals(double x0 = 200.0, double len = 40.0,
                           double topY = 100.0, double gap = 13.0, qint64 startMs = 1000) {
    QVector<Stroke> out;
    out.append(strokeFrom({{x0, topY}, {x0 + len, topY}}, startMs));
    out.append(strokeFrom({{x0, topY + gap}, {x0 + len, topY + gap}}, startMs + 200));
    return out;
}

// "3 + 4" escrito a mano alrededor de (100, 100).
QVector<Stroke> makeThreePlusFour(double x = 100.0, double y = 100.0) {
    QVector<Stroke> out;
    out.append(strokeFrom({{x, y - 15}, {x + 20, y - 15}, {x + 8, y},
                           {x + 20, y + 15}, {x, y + 15}}, 0));
    out.append(strokeFrom({{x + 42, y - 12}, {x + 42, y + 12}}, 0));
    out.append(strokeFrom({{x + 30, y}, {x + 54, y}}, 0));
    out.append(strokeFrom({{x + 70, y - 15}, {x + 55, y + 15}, {x + 85, y + 15}}, 0));
    return out;
}

} // namespace

class TestSmartCalc : public QObject {
    Q_OBJECT

private slots:
    void detectsEqualsAtHighZoom() {
        // Con zoom ×6.4 un "=" de ~45 px en pantalla mide ~7 unidades del documento.
        const double z = 6.4;
        QVector<Stroke> strokes = makeThreePlusFour(100.0 / z, 100.0 / z);
        for (Stroke& st : strokes)
            for (StrokePoint& p : st.points) {
                p.x = 100.0 / z + (p.x - 100.0 / z) / z;
                p.y = 100.0 / z + (p.y - 100.0 / z) / z;
            }
        strokes.append(strokeFrom({{200.0 / z, 95.0 / z}, {245.0 / z, 96.0 / z}}, 5000, ToolType::Pen, 0.5));
        strokes.append(strokeFrom({{201.0 / z, 107.0 / z}, {246.0 / z, 107.5 / z}}, 5300, ToolType::Pen, 0.5));
        QVERIFY(!detectEqualsSign(strokes).found);            // sin escala: demasiado corto
        const EqualsSignMatch eq = detectEqualsSign(strokes, 1.0 / z);
        QVERIFY2(eq.found, qPrintable(eq.rejectReason));
        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq, {}, 1.0 / z);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 4);
    }

    void toleratesPenHooks() {
        // Raya con gancho al final (típico al levantar el lápiz).
        QVector<Stroke> strokes;
        QVector<QPointF> top, bottom;
        for (int i = 0; i <= 20; ++i) {
            top.append({200.0 + i * 2.0, 100.0});
            bottom.append({200.0 + i * 2.0, 113.0});
        }
        top.append({241.0, 97.0});
        top.append({240.0, 94.0});
        bottom.prepend({199.0, 117.0});
        strokes.append(strokeFrom(top, 1000));
        strokes.append(strokeFrom(bottom, 1300));
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY2(eq.found, qPrintable(eq.rejectReason));
    }

    void detectsValidEqualsSign() {
        const QVector<Stroke> strokes = makeEquals();
        const EqualsSignMatch m = detectEqualsSign(strokes);
        QVERIFY(m.found);
        QCOMPARE(m.topStrokeId, strokes[0].id);
        QCOMPARE(m.bottomStrokeId, strokes[1].id);
        QVERIFY(m.bounds.left() < 200.0 && m.bounds.right() > 240.0);
        QVERIFY(m.bounds.top() < 100.0 && m.bounds.bottom() > 113.0);
    }

    void detectsEqualsWithWavesAndSlightTilt() {
        QVector<Stroke> strokes;
        strokes.append(strokeFrom(wavyLine(200, 240, 100, 10.0, 1.2), 1000));
        strokes.append(strokeFrom(wavyLine(200, 240, 113, 10.0, 1.2), 1300));
        const EqualsSignMatch m = detectEqualsSign(strokes);
        QVERIFY(m.found);
        QCOMPARE(m.topStrokeId, strokes[0].id);
        QCOMPARE(m.bottomStrokeId, strokes[1].id);
    }

    void detectsWhenBottomStrokeDrawnFirst() {
        QVector<Stroke> strokes;
        strokes.append(strokeFrom({{200, 113}, {240, 113}}, 1000));
        strokes.append(strokeFrom({{200, 100}, {240, 100}}, 1300));
        const EqualsSignMatch m = detectEqualsSign(strokes);
        QVERIFY(m.found);
        QCOMPARE(m.topStrokeId, strokes[1].id);
        QCOMPARE(m.bottomStrokeId, strokes[0].id);
    }

    void ignoresSingleStroke() {
        const QVector<Stroke> strokes = makeEquals().mid(0, 1);
        QVERIFY(!detectEqualsSign(strokes).found);
        QVERIFY(!detectEqualsSign({}).found);
    }

    void ignoresVerticalLines() {
        const QVector<Stroke> strokes = {
            strokeFrom({{210, 85}, {210, 125}}, 1000),
            strokeFrom({{230, 85}, {230, 125}}, 1300),
        };
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void ignoresCrossedLines() {
        const QVector<Stroke> strokes = {
            strokeFrom({{200, 90}, {240, 130}}, 1000),
            strokeFrom({{200, 130}, {240, 90}}, 1300),
        };
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void ignoresFarApartVerticalLines() {
        QVector<Stroke> strokes = makeEquals();
        strokes[1] = strokeFrom({{200, 260}, {240, 260}}, 1300);
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void ignoresVeryDifferentLengths() {
        QVector<Stroke> strokes = makeEquals();
        strokes[1] = strokeFrom({{200, 113}, {210, 113}}, 1300);
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void ignoresNoHorizontalOverlap() {
        QVector<Stroke> strokes = makeEquals();
        strokes[1] = strokeFrom({{300, 113}, {340, 113}}, 1300);
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void ignoresLateSecondStroke() {
        QVector<Stroke> strokes;
        strokes.append(strokeFrom({{200, 100}, {240, 100}}, 1000));
        strokes.append(strokeFrom({{200, 113}, {240, 113}}, 5000)); // 3 s después
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void ignoresHighlighterStrokes() {
        QVector<Stroke> strokes;
        strokes.append(strokeFrom({{200, 100}, {240, 100}}, 1000, ToolType::Highlighter, 12.0));
        strokes.append(strokeFrom({{200, 113}, {240, 113}}, 1300, ToolType::Highlighter, 12.0));
        QVERIFY(!detectEqualsSign(strokes).found);

        strokes[0].tool = ToolType::Pen; // ambos deben ser Pluma
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void ignoresTooCloseLines() {
        QVector<Stroke> strokes = makeEquals(200, 40, 100, 2.0);
        QVERIFY(!detectEqualsSign(strokes).found);
    }

    void acceptsBallpointInkForEqualsAndExpression() {
        // El "=" dibujado con Bolígrafo también se reconoce.
        QVector<Stroke> strokes;
        strokes.append(strokeFrom({{200, 100}, {240, 100}}, 1000, ToolType::Ballpoint));
        strokes.append(strokeFrom({{200, 113}, {240, 113}}, 1300, ToolType::Ballpoint));
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);
        QCOMPARE(eq.topStrokeId, strokes[0].id);
        QCOMPARE(eq.bottomStrokeId, strokes[1].id);

        // La expresión a la izquierda también puede ser Bolígrafo…
        QVector<Stroke> ballpointExpr = makeThreePlusFour();
        for (Stroke& s : ballpointExpr)
            s.tool = ToolType::Ballpoint;
        QVector<Stroke> allBallpoint = ballpointExpr;
        allBallpoint.append(strokeFrom({{200, 100}, {240, 100}}, 1000, ToolType::Ballpoint));
        allBallpoint.append(strokeFrom({{200, 113}, {240, 113}}, 1300, ToolType::Ballpoint));
        const EqualsSignMatch eq2 = detectEqualsSign(allBallpoint);
        QVERIFY(eq2.found);
        const CalcExpressionGroup g2 = groupExpressionLeftOf(allBallpoint, eq2);
        QVERIFY(g2.found);
        QCOMPARE(g2.strokeIds.size(), 4);

        // …y se permite mezclar Pluma y Bolígrafo en la misma expresión.
        QVector<Stroke> mixed = makeThreePlusFour();
        mixed.append(strokeFrom({{200, 100}, {240, 100}}, 1000, ToolType::Ballpoint));
        mixed.append(strokeFrom({{200, 113}, {240, 113}}, 1300, ToolType::Pen));
        const EqualsSignMatch eqMixed = detectEqualsSign(mixed);
        QVERIFY(eqMixed.found);
        const CalcExpressionGroup gMixed = groupExpressionLeftOf(mixed, eqMixed);
        QVERIFY(gMixed.found);
        QCOMPARE(gMixed.strokeIds.size(), 4);
    }

    void groupsExpressionToLeftOfEquals() {
        QVector<Stroke> strokes = makeThreePlusFour();
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);

        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 4);
        for (int i = 0; i < 4; ++i)
            QVERIFY(g.strokeIds.contains(strokes[i].id));
        QVERIFY(!g.strokeIds.contains(eq.topStrokeId));
        QVERIFY(!g.strokeIds.contains(eq.bottomStrokeId));
        QVERIFY(g.bounds.right() < eq.bounds.center().x());
    }

    void excludesFarLeftTextOnSameLine() {
        QVector<Stroke> strokes = makeThreePlusFour();
        strokes.append(strokeFrom({{-500, 90}, {-470, 90}, {-470, 115}, {-500, 115}}, 0));
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);

        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 4);
        QVERIFY(!g.strokeIds.contains(strokes[4].id));
    }

    void excludesTextAboveAndBelow() {
        QVector<Stroke> strokes = makeThreePlusFour();
        strokes.append(strokeFrom({{150, 5}, {185, 5}}, 0));
        strokes.append(strokeFrom({{150, 300}, {185, 300}}, 0));
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);

        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 4);
        QVERIFY(!g.strokeIds.contains(strokes[4].id));
        QVERIFY(!g.strokeIds.contains(strokes[5].id));
    }

    void groupsFractionCompletely() {
        QVector<Stroke> strokes;
        strokes.append(strokeFrom({{175, 72}, {175, 92}}, 0)); // numerador
        strokes.append(strokeFrom({{161, 101}, {195, 101}}, 0)); // barra
        strokes.append(strokeFrom({{170, 116}, {170, 136}}, 0)); // denominador
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);

        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 3);
        for (int i = 0; i < 3; ++i)
            QVERIFY(g.strokeIds.contains(strokes[i].id));
    }

    void excludesStrokeRightOfEquals() {
        QVector<Stroke> strokes = makeThreePlusFour();
        strokes += makeEquals();
        strokes.append(strokeFrom({{280, 90}, {310, 120}}, 2000)); // resultado a la derecha
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(!eq.found); // el nuevo trazo ya no es parte del "="
        const EqualsSignMatch manual = detectEqualsSign(strokes.mid(0, strokes.size() - 1));
        QVERIFY(manual.found);

        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, manual);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 4);
        QVERIFY(!g.strokeIds.contains(strokes.last().id));
    }

    void respectsExcludeIds() {
        QVector<Stroke> strokes = makeThreePlusFour();
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);

        const QSet<QString> excluded{strokes[0].id, strokes[1].id};
        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq, excluded);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 2);
        QVERIFY(!g.strokeIds.contains(strokes[0].id));
        QVERIFY(!g.strokeIds.contains(strokes[1].id));
        QVERIFY(g.strokeIds.contains(strokes[2].id));
        QVERIFY(g.strokeIds.contains(strokes[3].id));
    }

    void noEqualsMeansNoGroup() {
        const QVector<Stroke> strokes = makeEquals();
        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, EqualsSignMatch{});
        QVERIFY(!g.found);
        QVERIFY(g.strokeIds.isEmpty());
        QCOMPARE(g.lineHeight, 0.0);
    }

    void boundsCoverAcceptedExpression() {
        QVector<Stroke> strokes = makeThreePlusFour();
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        const QRectF first = computeBounds(strokes[0].points, strokes[0].size);
        const QRectF fourth = computeBounds(strokes[3].points, strokes[3].size);
        QVERIFY(g.bounds.contains(first));
        QVERIFY(g.bounds.contains(fourth));
        QVERIFY(g.bounds.right() < eq.bounds.center().x());
    }

    void lineHeightNeverBelowMinimum() {
        QVector<Stroke> strokes;
        strokes.append(strokeFrom({{180, 100}, {190, 100}}, 0)); // trazo muy plano
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);

        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 1);
        QCOMPARE(g.lineHeight, 10.0);
    }

    void emptyStrokeListsAreSafe() {
        QVERIFY(!detectEqualsSign({}).found);
        const EqualsSignMatch eq = detectEqualsSign(makeEquals());
        QVERIFY(eq.found);
        const CalcExpressionGroup g = groupExpressionLeftOf({}, eq);
        QVERIFY(!g.found);
    }

    void includesSinglePointDecimalDot() {
        QVector<Stroke> strokes = makeThreePlusFour();
        // Punto decimal de 1 solo punto entre el 3 y el +.
        strokes.append(strokeFrom({{125.0, 112.0}}, 0));
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);
        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        QCOMPARE(g.strokeIds.size(), 5);
        QVERIFY(g.strokeIds.contains(strokes[4].id));
    }

    void acceptsSlightlyTiltedAndAsymmetricEqualsButRejectsNonParallel() {
        QVector<Stroke> asymmetric;
        asymmetric.append(strokeFrom({{200, 100}, {220, 100}}, 1000)); // 20 px
        asymmetric.append(strokeFrom({{200, 112}, {245, 112}}, 1300)); // 45 px -> ratio 0.44
        QVERIFY2(detectEqualsSign(asymmetric).found,
                 qPrintable(detectEqualsSign(asymmetric).rejectReason));

        QVector<Stroke> tilted;
        tilted.append(strokeFrom(wavyLine(200, 240, 100, 22.0, 0.5), 1000));
        tilted.append(strokeFrom(wavyLine(200, 240, 114, 22.0, 0.5), 1300));
        QVERIFY2(detectEqualsSign(tilted).found,
                 qPrintable(detectEqualsSign(tilted).rejectReason));

        QVector<Stroke> vShaped;
        vShaped.append(strokeFrom(wavyLine(200, 240, 100, 15.0, 0.2), 1000));
        vShaped.append(strokeFrom(wavyLine(200, 240, 118, -15.0, 0.2), 1300));
        QVERIFY(!detectEqualsSign(vShaped).found);

        // "=" rápido y asimétrico (ratio ~0.35 con leve curvatura) se acepta; 0.25 sigue rechazado.
        QVector<Stroke> fastAsym;
        fastAsym.append(strokeFrom(wavyLine(200, 240, 100, 0.0, 4.0), 1000)); // 40 px
        fastAsym.append(strokeFrom({{200, 113}, {214, 113}}, 1300));          // 14 px -> ratio 0.35
        QVERIFY2(detectEqualsSign(fastAsym).found,
                 qPrintable(detectEqualsSign(fastAsym).rejectReason));
        QVector<Stroke> tooAsym;
        tooAsym.append(strokeFrom({{200, 100}, {240, 100}}, 1000));
        tooAsym.append(strokeFrom({{200, 113}, {210, 113}}, 1300)); // ratio 0.25
        QVERIFY(!detectEqualsSign(tooAsym).found);
    }

    void lineHeightIgnoresSmallOperatorStrokes() {
        QVector<Stroke> strokes;
        // Dos dígitos altos (30 px) y un signo "x" pequeño (8 px).
        strokes.append(strokeFrom({{100, 85}, {100, 115}}, 0));
        strokes.append(strokeFrom({{120, 96}, {128, 104}}, 0));
        strokes.append(strokeFrom({{128, 96}, {120, 104}}, 0));
        strokes.append(strokeFrom({{145, 85}, {145, 115}}, 0));
        strokes += makeEquals();
        const EqualsSignMatch eq = detectEqualsSign(strokes);
        QVERIFY(eq.found);
        const CalcExpressionGroup g = groupExpressionLeftOf(strokes, eq);
        QVERIFY(g.found);
        QVERIFY2(g.lineHeight >= 28.0,
                 qPrintable(QStringLiteral("lineHeight demasiado bajo: %1").arg(g.lineHeight)));
    }

    void groupsTallFractionAndSinWithDotAndModerateGap() {
        // Fracción alta cuyo numerador y denominador sobresalen verticalmente de la banda estándar.
        QVector<Stroke> frac;
        frac.append(strokeFrom({{120, 10}, {120, 42}}, 0));   // numerador muy alto
        frac.append(strokeFrom({{95, 102}, {150, 102}}, 0));  // barra horizontal de fracción
        frac.append(strokeFrom({{120, 165}, {120, 198}}, 0)); // denominador muy bajo
        frac += makeEquals(180.0, 36.0, 96.0, 12.0, 1000);
        const EqualsSignMatch eqFrac = detectEqualsSign(frac);
        QVERIFY2(eqFrac.found, qPrintable(eqFrac.rejectReason));
        const CalcExpressionGroup gFrac = groupExpressionLeftOf(frac, eqFrac);
        QVERIFY(gFrac.found);
        QCOMPARE(gFrac.strokeIds.size(), 3);

        // "sin 30" con el punto de la 'i' ligeramente alto y hueco moderado hacia '='.
        QVector<Stroke> sinStrokes;
        sinStrokes.append(strokeFrom({{80, 92}, {92, 92}, {80, 114}, {92, 114}}, 0)); // s
        sinStrokes.append(strokeFrom({{102, 92}, {102, 114}}, 0));                    // i (palo)
        const Stroke iDot = strokeFrom({{102, 80}}, 0);                               // i (punto)
        sinStrokes.append(iDot);
        sinStrokes.append(strokeFrom({{112, 92}, {112, 114}, {124, 92}, {124, 114}}, 0)); // n
        sinStrokes.append(strokeFrom({{140, 88}, {156, 88}, {148, 114}}, 0));             // 3
        sinStrokes.append(strokeFrom({{164, 88}, {178, 88}, {178, 114}, {164, 114}, {164, 88}}, 0)); // 0
        sinStrokes += makeEquals(225.0, 36.0, 96.0, 12.0, 1000); // hueco ~47 px (< 2.4 * lineHeight)
        const EqualsSignMatch eqSin = detectEqualsSign(sinStrokes);
        QVERIFY2(eqSin.found, qPrintable(eqSin.rejectReason));
        const CalcExpressionGroup gSin = groupExpressionLeftOf(sinStrokes, eqSin);
        QVERIFY(gSin.found);
        QCOMPARE(gSin.strokeIds.size(), 6);
        QVERIFY(gSin.strokeIds.contains(iDot.id));
    }
};

QTEST_MAIN(TestSmartCalc)
#include "test_smart_calc.moc"
