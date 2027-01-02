#include "TestHelpers.h"
#include "core/ShapeProtocols.h"
#include "core/Types.h"
#include "engine/GeometryEngine.h"
#include "engine/SmartGuides.h"

#include <QColor>
#include <QElapsedTimer>
#include <QImage>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace finily;

namespace {

bool hasGuideKind(const QVector<SmartGuide>& guides, SmartGuideKind kind,
                  const QString& expectedLabel = QString()) {
    return std::any_of(guides.begin(), guides.end(), [&](const SmartGuide& g) {
        if (g.kind != kind)
            return false;
        return expectedLabel.isNull() || g.label == expectedLabel;
    });
}

} // namespace

class TestSmartGuides : public QObject {
    Q_OBJECT

private slots:
    void parallelToArbitraryDiagonalAngles() {
        const auto degToRad = [](double d) { return d * std::numbers::pi / 180.0; };

        for (double deg : {33.0, -58.0}) {
            const QPointF u(std::cos(degToRad(deg)), std::sin(degToRad(deg)));
            const ShapeItem ref = test::makeShape(ShapeKind::Line, {QPointF(0.0, 0.0), u * 160.0});
            const QPointF anchor(220.0, 140.0);
            // Desviación angular de +1.8° (dentro de ±3.5°) y longitud distinta (110 != 160)
            const double slightlyOff = degToRad(deg + 1.8);
            const QPointF raw = anchor + QPointF(std::cos(slightlyOff), std::sin(slightlyOff)) * 110.0;

            const SnapResult snap = snapPointWithGuides(raw, anchor, {ref}, {}, 1.0, true);
            const QPointF d = snap.point - anchor;
            const double len = std::hypot(d.x(), d.y());
            QVERIFY(len > 100.0);
            const double cross = std::abs(d.x() * u.y() - d.y() * u.x()) / len;
            QVERIFY2(cross < 1e-6, "El punto imantado debe ser exactamente paralelo a la diagonal");
            QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::Parallel, QStringLiteral("∥")));
            QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::ReferenceEdge));
        }
    }

    void parallelWithEqualLengthSnapsExactLength() {
        const double rad = 33.0 * std::numbers::pi / 180.0;
        const QPointF u(std::cos(rad), std::sin(rad));
        const double refLen = 140.0;
        const ShapeItem ref = test::makeShape(ShapeKind::Line, {QPointF(0.0, 0.0), u * refLen});

        const QPointF anchor(100.0, 220.0);
        const double radOff = 34.2 * std::numbers::pi / 180.0;
        // Longitud 143.5 está dentro de 7.0 / zoom respecto a 140.0
        const QPointF raw = anchor + QPointF(std::cos(radOff), std::sin(radOff)) * 143.5;

        const SnapResult snap = snapPointWithGuides(raw, anchor, {ref}, {}, 1.0, true);
        const QPointF d = snap.point - anchor;
        const double snappedLen = std::hypot(d.x(), d.y());
        QVERIFY(std::abs(snappedLen - refLen) < 1e-6);
        const double cross = std::abs(d.x() * u.y() - d.y() * u.x()) / snappedLen;
        QVERIFY(cross < 1e-6);
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::Parallel, QStringLiteral("∥ =")));
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::ReferenceEdge));

        // También en sentido opuesto (-u) debe igualar longitud con "∥ ="
        const QPointF rawNeg = anchor - QPointF(std::cos(radOff), std::sin(radOff)) * 136.0;
        const SnapResult snapNeg = snapPointWithGuides(rawNeg, anchor, {ref}, {}, 1.0, true);
        QVERIFY(std::abs(std::hypot(snapNeg.point.x() - anchor.x(),
                                    snapNeg.point.y() - anchor.y()) - refLen) < 1e-6);
        QVERIFY(hasGuideKind(snapNeg.guides, SmartGuideKind::Parallel, QStringLiteral("∥ =")));

        // Arista horizontal sin igualdad de longitud: debe ganar el cardinal limpio "0°"
        const ShapeItem horiz = test::makeShape(ShapeKind::Line, {QPointF(0.0, 0.0), QPointF(100.0, 0.0)});
        const SnapResult card = snapPointWithGuides(QPointF(280.0, 202.0), QPointF(100.0, 200.0), {horiz}, {}, 1.0, true);
        QCOMPARE(card.point.y(), 200.0);
        QVERIFY(hasGuideKind(card.guides, SmartGuideKind::Angle, QStringLiteral("0°")));

        // Arista horizontal CON igualdad de longitud (100 ± 7): debe ganar "∥ ="
        const SnapResult horizEq = snapPointWithGuides(QPointF(203.0, 201.0), QPointF(100.0, 200.0), {horiz}, {}, 1.0, true);
        QCOMPARE(horizEq.point, QPointF(200.0, 200.0));
        QVERIFY(hasGuideKind(horizEq.guides, SmartGuideKind::Parallel, QStringLiteral("∥ =")));
    }

    void parallelRayComposedWithVertexXYAlignment() {
        const double rad = 35.0 * std::numbers::pi / 180.0;
        const QPointF u(std::cos(rad), std::sin(rad));
        const ShapeItem diag = test::makeShape(ShapeKind::Line, {QPointF(20.0, 40.0), QPointF(20.0, 40.0) + u * 200.0});
        // Vértice externo para nivelar Y del extremo final
        const ShapeItem levelTarget = test::makeShape(ShapeKind::Line, {QPointF(400.0, 260.0), QPointF(460.0, 260.0)});

        const QPointF anchor(120.0, 120.0);
        // Queremos que el rayo paralelo desde anchor llegue a y = 260.0:
        const double tExact = (260.0 - anchor.y()) / u.y();
        // Desplazamos levemente raw (~3 px fuera de y=260 y 1° de ángulo)
        const QPointF raw = anchor + u * (tExact - 4.0) + QPointF(1.0, -1.0);

        const SnapResult snap = snapPointWithGuides(raw, anchor, {diag, levelTarget}, {}, 1.0, true);
        QVERIFY(std::abs(snap.point.y() - 260.0) < 1e-6);
        const QPointF d = snap.point - anchor;
        const double cross = std::abs(d.x() * u.y() - d.y() * u.x()) / std::hypot(d.x(), d.y());
        QVERIFY(cross < 1e-6);
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::Parallel, QStringLiteral("∥")));
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::Align));
    }

    void fineAngleStep30And45And60() {
        const QPointF anchor(100.0, 100.0);

        // Sin Mayús, una diagonal cercana a 45° queda donde se puso
        {
            const double rad = 46.5 * std::numbers::pi / 180.0;
            const QPointF raw = anchor + QPointF(std::cos(rad), std::sin(rad)) * 120.0;
            const SnapResult snap = snapPointWithGuides(raw, anchor, {}, {}, 1.0, true);
            QCOMPARE(snap.point, raw);
            const QPointF d = snapPointWithGuides(raw, anchor, {}, {}, 1.0, true, {}, true).point - anchor;
            QVERIFY(std::abs(d.x() - d.y()) < 1e-6);
        }

        // Shift (fineAngleStep = true): múltiplos de 15°, probamos 30° y 60°
        {
            const double rad30 = 33.0 * std::numbers::pi / 180.0;
            const QPointF raw30 = anchor + QPointF(std::cos(rad30), std::sin(rad30)) * 120.0;
            const SnapResult snap30 = snapPointWithGuides(raw30, anchor, {}, {}, 1.0, true, {}, true);
            const QPointF d30 = snap30.point - anchor;
            const double angle30 = std::atan2(d30.y(), d30.x()) * 180.0 / std::numbers::pi;
            QVERIFY(std::abs(angle30 - 30.0) < 1e-6);
            QVERIFY(hasGuideKind(snap30.guides, SmartGuideKind::Angle, QStringLiteral("30°")));

            const double rad60 = 56.0 * std::numbers::pi / 180.0;
            const QPointF raw60 = anchor + QPointF(std::cos(rad60), std::sin(rad60)) * 120.0;
            const SnapResult snap60 = snapPointWithGuides(raw60, anchor, {}, {}, 1.0, true, {}, true);
            const QPointF d60 = snap60.point - anchor;
            const double angle60 = std::atan2(d60.y(), d60.x()) * 180.0 / std::numbers::pi;
            QVERIFY(std::abs(angle60 - 60.0) < 1e-6);
            QVERIFY(hasGuideKind(snap60.guides, SmartGuideKind::Angle, QStringLiteral("60°")));
        }
    }

    void perpendicularToTiltedDiagonal() {
        const double rad = 28.0 * std::numbers::pi / 180.0;
        const QPointF u(std::cos(rad), std::sin(rad));
        const QPointF n(-u.y(), u.x());
        const ShapeItem diag = test::makeShape(ShapeKind::Line, {QPointF(0.0, 0.0), u * 180.0});

        const QPointF anchor = u * 90.0 + n * 35.0; // Fuera de la arista para verificar conector Extension
        const double radPerpOff = (28.0 + 91.8) * std::numbers::pi / 180.0;
        const QPointF raw = anchor + QPointF(std::cos(radPerpOff), std::sin(radPerpOff)) * 120.0;

        const SnapResult snap = snapPointWithGuides(raw, anchor, {diag}, {}, 1.0, true);
        const QPointF d = snap.point - anchor;
        const double dotVal = std::abs(d.x() * u.x() + d.y() * u.y());
        QVERIFY(dotVal < 1e-5);
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::Angle, QStringLiteral("⊥ 90°")));
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::Extension));
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::ReferenceEdge));
    }

    void collinearExtensionSnapsOutsideSegment() {
        const double rad = 25.0 * std::numbers::pi / 180.0;
        const QPointF u(std::cos(rad), std::sin(rad));
        const QPointF n(-u.y(), u.x());
        const QPointF p1(10.0, 20.0);
        const QPointF p2 = p1 + u * 120.0;
        const ShapeItem seg = test::makeShape(ShapeKind::Line, {p1, p2});

        // 150 px más allá de p2, desviado 3.5 px en perpendicular (< 6.0 / zoom)
        const QPointF raw = p2 + u * 150.0 + n * 3.5;
        const SnapResult snap = snapPointWithGuides(raw, std::nullopt, {seg}, {}, 1.0, true);
        const double perpDist = std::abs((snap.point.x() - p1.x()) * n.x()
                                         + (snap.point.y() - p1.y()) * n.y());
        QVERIFY(perpDist < 1e-6);
        QVERIFY(hasGuideKind(snap.guides, SmartGuideKind::Extension));
    }

    void strictIntersectionBeatsMidpointAndExcludesSharedEndpoints() {
        const ShapeItem l1 = test::makeShape(ShapeKind::Line, {QPointF(0.0, 0.0), QPointF(100.0, 100.0)});
        const ShapeItem l2 = test::makeShape(ShapeKind::Line, {QPointF(0.0, 100.0), QPointF(100.0, 0.0)});
        // Línea horizontal casi pasando por (50,50) cuyo punto medio está en (54, 50)
        const ShapeItem l3 = test::makeShape(ShapeKind::Line, {QPointF(4.0, 50.0), QPointF(104.0, 50.0)});

        // Cerca de (52, 50): intersección (50,50) está a 2px (radio 10) y punto medio (54,50) está a 2px (radio 9).
        // Debe ganar Intersection!
        const SnapResult hit = snapPointWithGuides(QPointF(52.0, 50.0), std::nullopt, {l1, l2, l3}, {}, 1.0, true);
        QVERIFY(hit.contact);
        QCOMPARE(hit.point, QPointF(50.0, 50.0));
        QVERIFY(hasGuideKind(hit.guides, SmartGuideKind::Intersection));

        // En un vértice compartido de un triángulo, con punto de consulta a 5px del vértice:
        // NO debe emitir Intersection, debe emitir PointSnap (vértice)
        const ShapeItem tri = test::makeShape(ShapeKind::Triangle,
                                              {QPointF(200.0, 200.0), QPointF(300.0, 200.0), QPointF(250.0, 280.0)});
        const SnapResult corner = snapPointWithGuides(QPointF(204.0, 203.0), std::nullopt, {tri}, {}, 1.0, true);
        QVERIFY(corner.contact);
        QCOMPARE(corner.point, QPointF(200.0, 200.0));
        QVERIFY(hasGuideKind(corner.guides, SmartGuideKind::PointSnap));
        QVERIFY(!hasGuideKind(corner.guides, SmartGuideKind::Intersection));
    }

    void triangleMidpointsAndVertexPriority() {
        const ShapeItem tri = test::makeShape(ShapeKind::Triangle,
                                              {QPointF(0.0, 0.0), QPointF(160.0, 0.0), QPointF(80.0, 120.0)});
        // Punto medio de arista derecha: (120, 60)
        const SnapResult mid = snapPointWithGuides(QPointF(124.0, 62.0), std::nullopt, {tri}, {}, 1.0, true);
        QVERIFY(mid.contact);
        QCOMPARE(mid.point, QPointF(120.0, 60.0));
        QVERIFY(hasGuideKind(mid.guides, SmartGuideKind::PointSnap));

        // Centroide del triángulo: (80, 40)
        const SnapResult centroid = snapPointWithGuides(QPointF(83.0, 42.0), std::nullopt, {tri}, {}, 1.0, true);
        QVERIFY(centroid.contact);
        QCOMPARE(centroid.point, QPointF(80.0, 40.0));

        // Triángulo pequeño donde vértice (0,0) y punto medio (7,0) están ambos en radio de imantado:
        // Vértice (12/zoom) debe ganar sobre punto medio (9/zoom) aunque raw esté más cerca del punto medio.
        const ShapeItem smallTri = test::makeShape(ShapeKind::Triangle,
                                                   {QPointF(0.0, 0.0), QPointF(14.0, 0.0), QPointF(7.0, 30.0)});
        const SnapResult prio = snapPointWithGuides(QPointF(6.0, 0.5), std::nullopt, {smallTri}, {}, 1.0, true);
        QVERIFY(prio.contact);
        QCOMPARE(prio.point, QPointF(0.0, 0.0));
    }

    void ownSidesStraightenWithoutAlignOption() {
        SmartGuideOptions opts; // como lo tiene quien apaga «Alinear con lo demás»
        opts.alignXY = false;
        auto tri = test::makeShape(ShapeKind::Triangle, {QPointF(80, 0), QPointF(300, 212), QPointF(0, 200)});
        tri.id = QStringLiteral("tri");
        tri.shapeVariant = 0;
        const auto at = [&](const ShapeItem& s, int index, QPointF raw, const QVector<ShapeItem>& all) {
            return snapDraggedVertex(s, index, raw, std::nullopt, all, 1.0, opts).point;
        };
        QCOMPARE(at(tri, 1, {300, 208}, {tri}), QPointF(300, 200)); // base horizontal, por un extremo…
        QCOMPARE(at(tri, 2, {0, 205}, {tri}), QPointF(0, 212));     // …y por el otro
        QCOMPARE(at(tri, 0, {1, 20}, {tri}).x(), 0.0);              // lado vertical
        QCOMPARE(at(tri, 1, {84, 196}, {tri}), QPointF(80, 200));   // horizontal y vertical a la vez
        QCOMPARE(at(tri, 1, {300, 150}, {tri}), QPointF(300, 150)); // lejos no estorba

        // 90° con el lado vecino, aunque esté inclinado.
        auto slanted = tri;
        slanted.vertices = {{100, 100}, {260, 30}, {200, 200}};
        const QPointF p = at(slanted, 1, {223, -18}, {slanted});
        QVERIFY(std::abs(QPointF::dotProduct(p - QPointF(100, 100), QPointF(100, 100))) < 1e-6);

        // Su propia marca de ángulo no retiene el vértice donde estaba.
        auto angle = test::makeShape(ShapeKind::AngleMarker, {QPointF(300, 212), QPointF(280, 211), QPointF(290, 200)});
        angle.id = QStringLiteral("ang");
        angle.label = autoVertexAngleLabel();
        for (int i = 0; i < 3; ++i)
            angle.attachments.append({i, tri.id, 0, 0.0});
        QVERIFY(isAutoVertexAngle(angle));
        QCOMPARE(at(tri, 1, {300, 207}, {tri, angle}), QPointF(300, 200));

        // El primer vértice de un cuadrilátero libre, y por su lado siguiente.
        auto quad = test::makeShape(ShapeKind::Polyline, {QPointF(0, 8), QPointF(200, 0), QPointF(260, 150), QPointF(-40, 120)});
        quad.id = QStringLiteral("quad");
        quad.closed = true;
        quad.shapeVariant = kFreeQuad;
        QCOMPARE(at(quad, 0, {0, 5}, {quad}), QPointF(0, 0));

        opts.enabled = false;
        QCOMPARE(at(tri, 1, {300, 208}, {tri}), QPointF(300, 208));
    }

    void turningLevelsTheBaseOfATallIsosceles() {
        constexpr double deg = std::numbers::pi / 180.0;
        auto tri = test::makeShape(ShapeKind::Triangle, {QPointF(50, 0), QPointF(100, 300), QPointF(0, 300)});
        QVERIFY(std::abs(steadyTurn(tri, 2.0 * deg, 15.0 * deg, 2.5 * deg)) < 1e-9);
    }

    void movingBoxPageCenterAndMargins() {
        const QRectF slide(-640.0, -360.0, 1280.0, 720.0); // Slide 16x9: centro (0,0), margen = 36
        BoxSnapContext ctx;
        ctx.sheetRect = slide;
        ctx.zoom = 1.0;

        // Centrado H y V simultáneo
        const QRectF nearCenter(-45.0, -24.0, 100.0, 60.0); // centro actual (5, 6) -> cerca de (0, 0)
        const BoxSnapResult centerRes = snapMovingBoxWithGuides(nearCenter, ctx);
        QVERIFY(centerRes.snappedX);
        QVERIFY(centerRes.snappedY);
        const QRectF centered = nearCenter.translated(centerRes.delta);
        QVERIFY(std::abs(centered.center().x()) < 1e-6);
        QVERIFY(std::abs(centered.center().y()) < 1e-6);
        QVERIFY(hasGuideKind(centerRes.guides, SmartGuideKind::PageCenter, QStringLiteral("Centro")));

        // Margen interior izquierdo (x = -640 + 36 = -604) y borde superior (y = -360)
        const QRectF nearMargin(-601.0, -357.0, 120.0, 80.0);
        const BoxSnapResult marginRes = snapMovingBoxWithGuides(nearMargin, ctx);
        QVERIFY(marginRes.snappedX);
        QVERIFY(marginRes.snappedY);
        const QRectF snappedMargin = nearMargin.translated(marginRes.delta);
        QVERIFY(std::abs(snappedMargin.left() - (-604.0)) < 1e-6);
        QVERIFY(std::abs(snappedMargin.top() - (-360.0)) < 1e-6);
        QVERIFY(hasGuideKind(marginRes.guides, SmartGuideKind::PageCenter, QString()));
    }

    void movingBoxSixAxisObjectAlignment() {
        BoxSnapContext ctx;
        ctx.zoom = 1.0;
        ctx.otherBoxes = {
            QRectF(100.0, 50.0, 80.0, 40.0),  // left=100, cx=140, right=180, top=50, cy=70, bottom=90
            QRectF(300.0, 200.0, 60.0, 80.0)  // left=300, cx=330, right=360, top=200, cy=240, bottom=280
        };

        // Alinear borde derecho con right=180 y borde superior con top=200
        const QRectF box1(124.0, 203.0, 60.0, 50.0); // right=184 (~180), top=203 (~200)
        const BoxSnapResult r1 = snapMovingBoxWithGuides(box1, ctx);
        QVERIFY(r1.snappedX);
        QVERIFY(r1.snappedY);
        const QRectF s1 = box1.translated(r1.delta);
        QCOMPARE(s1.right(), 180.0);
        QCOMPARE(s1.top(), 200.0);
        QVERIFY(hasGuideKind(r1.guides, SmartGuideKind::Align));

        // Alinear centro X con cx=140 y centro Y con cy=240
        const QRectF box2(96.0, 217.0, 80.0, 40.0); // cx=136 (~140), cy=237 (~240)
        const BoxSnapResult r2 = snapMovingBoxWithGuides(box2, ctx);
        QVERIFY(r2.snappedX);
        QVERIFY(r2.snappedY);
        const QRectF s2 = box2.translated(r2.delta);
        QCOMPARE(s2.center().x(), 140.0);
        QCOMPARE(s2.center().y(), 240.0);

        // Alinear borde izq con left=300 y borde inferior con bottom=90
        const QRectF box3(303.0, 44.0, 40.0, 43.0); // left=303 (~300), cx=323, bottom=87 (~90)
        const BoxSnapResult r3 = snapMovingBoxWithGuides(box3, ctx);
        QVERIFY(r3.snappedX);
        QVERIFY(r3.snappedY);
        const QRectF s3 = box3.translated(r3.delta);
        QCOMPARE(s3.left(), 300.0);
        QCOMPARE(s3.bottom(), 90.0);
        // La guía vertical de left=300 debe cubrir desde s3.top() (47) hasta otherBoxes[1].bottom() (280)
        const bool coversSet = std::any_of(r3.guides.begin(), r3.guides.end(), [](const SmartGuide& g) {
            return g.kind == SmartGuideKind::Align
                && std::abs(g.a.x() - 300.0) < 1e-4 && std::abs(g.b.x() - 300.0) < 1e-4
                && std::min(g.a.y(), g.b.y()) <= 47.0 + 1e-4
                && std::max(g.a.y(), g.b.y()) >= 280.0 - 1e-4;
        });
        QVERIFY(coversSet);
    }

    void equidistantSpacingHorizontalAndVertical() {
        // 1. Horizontal centrado [L] — [M] — [R]
        {
            BoxSnapContext ctx;
            ctx.otherBoxes = {
                QRectF(0.0, 100.0, 80.0, 50.0),   // right = 80
                QRectF(260.0, 100.0, 80.0, 50.0)  // left = 260
            };
            // M de ancho 60: centro perfecto = (80 + 260) / 2 = 170 => [140..200], gap = 60
            const QRectF proposed(144.0, 102.0, 60.0, 50.0); // centro = 174 (4px del centro), top=102 -> alinea Y=100
            const BoxSnapResult res = snapMovingBoxWithGuides(proposed, ctx);
            QVERIFY(res.snappedX);
            QVERIFY(res.snappedY);
            const QRectF snapped = proposed.translated(res.delta);
            QCOMPARE(snapped.left(), 140.0);
            QCOMPARE(snapped.top(), 100.0);
            int spacingCount = 0;
            for (const auto& g : res.guides) {
                if (g.kind == SmartGuideKind::Spacing && g.label == QStringLiteral("60"))
                    ++spacingCount;
            }
            QCOMPARE(spacingCount, 2);
        }

        // 2. Serie horizontal hacia la derecha [A] — [B] — [M]
        {
            BoxSnapContext ctx;
            ctx.otherBoxes = {
                QRectF(0.0, 100.0, 80.0, 50.0),   // right = 80
                QRectF(110.0, 100.0, 80.0, 50.0)  // left = 110, right = 190 (g = 30)
            };
            // M debe imantarse a left = 190 + 30 = 220
            const QRectF proposed(225.0, 100.0, 80.0, 50.0);
            const BoxSnapResult res = snapMovingBoxWithGuides(proposed, ctx);
            QVERIFY(res.snappedX);
            const QRectF snapped = proposed.translated(res.delta);
            QCOMPARE(snapped.left(), 220.0);
            int spacingCount = 0;
            for (const auto& g : res.guides) {
                if (g.kind == SmartGuideKind::Spacing && g.label == QStringLiteral("30"))
                    ++spacingCount;
            }
            QCOMPARE(spacingCount, 2);
        }

        // 3. Vertical centrado [T] / [M] / [B] y serie vertical [A] / [B] / [M]
        {
            BoxSnapContext ctx;
            ctx.otherBoxes = {
                QRectF(50.0, 0.0, 120.0, 40.0),   // bottom = 40
                QRectF(50.0, 160.0, 120.0, 40.0)  // top = 160
            };
            // M de alto 40: centro perfecto Y = 100 => top=80, gap=40
            const QRectF proposed(50.0, 84.0, 120.0, 40.0);
            const BoxSnapResult res = snapMovingBoxWithGuides(proposed, ctx);
            QVERIFY(res.snappedY);
            QCOMPARE(proposed.translated(res.delta).top(), 80.0);
            QVERIFY(hasGuideKind(res.guides, SmartGuideKind::Spacing, QStringLiteral("40")));

            BoxSnapContext ctxSeries;
            ctxSeries.otherBoxes = {
                QRectF(50.0, 0.0, 120.0, 40.0),  // bottom = 40
                QRectF(50.0, 65.0, 120.0, 40.0)  // top = 65, bottom = 105 (g = 25)
            };
            const QRectF propSeries(50.0, 126.0, 120.0, 40.0); // cerca de 105 + 25 = 130
            const BoxSnapResult resSeries = snapMovingBoxWithGuides(propSeries, ctxSeries);
            QVERIFY(resSeries.snappedY);
            QCOMPARE(propSeries.translated(resSeries.delta).top(), 130.0);
            QVERIFY(hasGuideKind(resSeries.guides, SmartGuideKind::Spacing, QStringLiteral("25")));
        }
    }

    void resizeEqualSizeAndSquareRatio() {
        // 1. Igualar ancho "=" y alto "="
        {
            BoxSnapContext ctx;
            ctx.otherBoxes = {QRectF(0.0, 0.0, 120.0, 60.0)};
            const QRectF proposedW(200.0, 150.0, 117.0, 45.0);
            const ResizeSnapResult resW = snapResizedBoxWithGuides(proposedW, false, true, false, false, ctx);
            QVERIFY(resW.snappedX);
            QCOMPARE(resW.rect.width(), 120.0);
            QCOMPARE(resW.rect.left(), 200.0);
            QVERIFY(hasGuideKind(resW.guides, SmartGuideKind::EqualSize, QStringLiteral("=")));

            const QRectF proposedH(200.0, 150.0, 80.0, 63.0);
            const ResizeSnapResult resH = snapResizedBoxWithGuides(proposedH, false, false, false, true, ctx);
            QVERIFY(resH.snappedY);
            QCOMPARE(resH.rect.height(), 60.0);
            QCOMPARE(resH.rect.top(), 150.0);
            QVERIFY(hasGuideKind(resH.guides, SmartGuideKind::EqualSize, QStringLiteral("=")));
        }

        // 2. Proporción cuadrada 1:1 respetando esquina anclada (topLeft o bottomRight)
        {
            BoxSnapContext ctx;
            const QRectF proposed(100.0, 100.0, 100.0, 104.0);
            const ResizeSnapResult res = snapResizedBoxWithGuides(proposed, false, true, false, true, ctx, true);
            QVERIFY(res.snappedX);
            QVERIFY(res.snappedY);
            QCOMPARE(res.rect.topLeft(), QPointF(100.0, 100.0));
            QVERIFY(std::abs(res.rect.width() - res.rect.height()) < 1e-6);
            QVERIFY(hasGuideKind(res.guides, SmartGuideKind::EqualSize, QStringLiteral("1:1")));

            const QRectF propTopLeft(97.0, 100.0, 103.0, 100.0);
            const ResizeSnapResult resTL = snapResizedBoxWithGuides(propTopLeft, true, false, true, false, ctx, true);
            QVERIFY(resTL.snappedX);
            QVERIFY(resTL.snappedY);
            QCOMPARE(resTL.rect.bottomRight(), QPointF(200.0, 200.0));
            QVERIFY(std::abs(resTL.rect.width() - resTL.rect.height()) < 1e-6);
            QVERIFY(hasGuideKind(resTL.guides, SmartGuideKind::EqualSize, QStringLiteral("1:1")));
        }
    }

    void bypassSnapDisablesAllSnapping() {
        BoxSnapContext ctx;
        ctx.sheetRect = QRectF(-640.0, -360.0, 1280.0, 720.0);
        ctx.otherBoxes = {QRectF(100.0, 100.0, 80.0, 80.0)};
        ctx.bypassSnap = true;

        const QRectF moving(-49.0, -49.0, 100.0, 100.0);
        const BoxSnapResult mRes = snapMovingBoxWithGuides(moving, ctx);
        QVERIFY(!mRes.snappedX);
        QVERIFY(!mRes.snappedY);
        QCOMPARE(mRes.delta, QPointF(0.0, 0.0));
        QVERIFY(mRes.guides.isEmpty());

        const QRectF resizing(200.0, 200.0, 81.0, 83.0);
        const ResizeSnapResult rRes = snapResizedBoxWithGuides(resizing, false, true, false, true, ctx, true);
        QVERIFY(!rRes.snappedX);
        QVERIFY(!rRes.snappedY);
        QCOMPARE(rRes.rect, resizing);
        QVERIFY(rRes.guides.isEmpty());
    }

    void drawSmartGuidesRendersAllKindsInDarkAndLightThemes() {
        const QVector<SmartGuide> guides{
            {QPointF(40, 40), QPointF(40, 40), QString(), false, SmartGuideKind::PointSnap},
            {QPointF(80, 40), QPointF(80, 40), QString(), false, SmartGuideKind::Intersection},
            {QPointF(30, 90), QPointF(260, 90), QString(), false, SmartGuideKind::Align},
            {QPointF(180, 10), QPointF(180, 310), QStringLiteral("Centro"), false, SmartGuideKind::PageCenter},
            {QPointF(40, 150), QPointF(160, 210), QStringLiteral("∥ ="), true, SmartGuideKind::Parallel},
            {QPointF(40, 190), QPointF(160, 250), QString(), false, SmartGuideKind::ReferenceEdge},
            {QPointF(200, 150), QPointF(280, 230), QStringLiteral("⊥ 90°"), true, SmartGuideKind::Angle},
            {QPointF(200, 150), QPointF(230, 120), QString(), false, SmartGuideKind::Extension},
            {QPointF(110, 270), QPointF(170, 270), QStringLiteral("60"), false, SmartGuideKind::Spacing},
            {QPointF(210, 250), QPointF(310, 250), QStringLiteral("="), false, SmartGuideKind::EqualSize}
        };

        for (ThemeId tid : {ThemeId::DarkBoard, ThemeId::PaperLight}) {
            const ThemeConfig theme = getThemeConfig(tid);
            QImage img(360, 340, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter painter(&img);
            drawSmartGuides(painter, guides, 1.0);
            painter.end();

            int nonZeroPixels = 0;
            for (int y = 0; y < img.height(); ++y) {
                const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                for (int x = 0; x < img.width(); ++x) {
                    if (qAlpha(row[x]) > 0)
                        ++nonZeroPixels;
                }
            }
            QVERIFY2(nonZeroPixels > 500, "drawSmartGuides debe pintar píxeles visibles para todos los tipos");
        }
    }

    void spacingQueryWithManyBoxesIsFastAndExact() {
        BoxSnapContext ctx;
        for (int i = 0; i < 60; ++i)
            ctx.otherBoxes.append(QRectF(i * 120.0, 100.0, 40.0, 40.0));

        // Entre box[29] (right=3520) y box[30] (left=3600): centro=3560 -> left=3540 (gap=20).
        const QRectF proposed(3542.0, 100.0, 40.0, 40.0);
        const BoxSnapResult first = snapMovingBoxWithGuides(proposed, ctx);
        QVERIFY(first.snappedX);
        QCOMPARE(proposed.translated(first.delta).left(), 3540.0);
        QVERIFY(hasGuideKind(first.guides, SmartGuideKind::Spacing, QStringLiteral("20")));

        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 200; ++i) {
            const BoxSnapResult res = snapMovingBoxWithGuides(proposed, ctx);
            QVERIFY(res.snappedX);
        }
        const qint64 elapsedMs = timer.elapsed();
        QVERIFY2(elapsedMs < 150, qPrintable(QStringLiteral("findSpacing demasiado lento: %1 ms").arg(elapsedMs)));

        // Un bloqueador estrictamente entre L y R debe impedir que se use el par L—R.
        BoxSnapContext blocked;
        blocked.otherBoxes = {
            QRectF(0.0, 100.0, 50.0, 40.0),    // right = 50
            QRectF(120.0, 100.0, 40.0, 40.0),  // center = 140 (estrictamente entre 50 y 250)
            QRectF(250.0, 100.0, 50.0, 40.0),  // left = 250
        };
        const QRectF mid(131.0, 100.0, 40.0, 40.0); // cerca del centro 150 de [50..250] (gap=80)
        const BoxSnapResult bRes = snapMovingBoxWithGuides(mid, blocked);
        QVERIFY(!hasGuideKind(bRes.guides, SmartGuideKind::Spacing, QStringLiteral("80")));
    }
};

QTEST_MAIN(TestSmartGuides)
#include "test_smart_guides.moc"
