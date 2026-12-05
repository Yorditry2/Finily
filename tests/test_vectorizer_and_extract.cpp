#include "engine/ImageTextExtractor.h"
#include "engine/ImageVectorizer.h"
#include "engine/GeometryEngine.h"

#include <QFont>
#include <QImage>
#include <QPainter>
#include <QPen>
#include <QPolygonF>
#include <QtTest/QtTest>

#include <cmath>

using namespace finily;

class TestVectorizerAndExtract : public QObject {
    Q_OBJECT

private slots:
    void promotesTrapezoidToClosedQuad() {
        QImage img(420, 320, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPolygonF trap = {QPointF(120, 80), QPointF(300, 80), QPointF(360, 240), QPointF(60, 240)};
        p.drawPolygon(trap);
        p.end();

        VectorizeOptions opts;
        opts.promotePolygons = true;
        opts.detectRightAngles = false;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 420, 320), opts);

        bool foundQuad = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Polyline && s.closed && s.vertices.size() == 4) {
                foundQuad = true;
                break;
            }
        }
        QVERIFY2(foundQuad, "Expected trapezoid to be promoted to closed 4-vertex Polyline (Quad)");
    }

    void promotesPentagonToClosedPolygon() {
        QImage img(400, 400, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        QPolygonF pent;
        for (int i = 0; i < 5; ++i) {
            const double ang = -M_PI * 0.5 + i * (2.0 * M_PI / 5.0);
            pent << QPointF(200.0 + 120.0 * std::cos(ang), 200.0 + 120.0 * std::sin(ang));
        }
        p.drawPolygon(pent);
        p.end();

        VectorizeOptions opts;
        opts.promotePolygons = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 400, 400), opts);

        bool foundPent = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Polyline && s.closed && s.vertices.size() == 5) {
                foundPent = true;
                break;
            }
        }
        QVERIFY2(foundPent, "Expected regular pentagon to be promoted to closed 5-vertex Polyline");
    }

    void detectsEllipse() {
        QImage img(440, 300, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0));
        p.drawEllipse(QRectF(70, 80, 300, 140));
        p.end();

        VectorizeOptions opts;
        opts.detectEllipses = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 440, 300), opts);

        bool foundEllipse = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Ellipse) {
                foundEllipse = true;
                break;
            }
        }
        QVERIFY2(foundEllipse, "Expected oval loop to be recognized as ShapeKind::Ellipse");
    }

    void snapsRadiusToCircleCenterAndRim() {
        QImage img(400, 400, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0));
        p.drawEllipse(QPointF(200, 200), 120, 120);
        // Radio desde el centro hasta el borde derecho
        p.drawLine(QPointF(200, 200), QPointF(320, 200));
        p.end();

        VectorizeOptions opts;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 400, 400), opts);

        const ShapeItem* circle = nullptr;
        const ShapeItem* line = nullptr;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Circle)
                circle = &s;
            else if (s.kind == ShapeKind::Line)
                line = &s;
        }
        QVERIFY(circle != nullptr);
        QVERIFY(line != nullptr);
        const QPointF c = circle->vertices[0];
        const double r = std::hypot(circle->vertices[1].x() - c.x(), circle->vertices[1].y() - c.y());
        const double dA = std::hypot(line->vertices[0].x() - c.x(), line->vertices[0].y() - c.y());
        const double dB = std::hypot(line->vertices[1].x() - c.x(), line->vertices[1].y() - c.y());
        const double minCenterErr = std::min(dA, dB);
        const double maxRimErr = std::abs(std::max(dA, dB) - r);
        QVERIFY2(minCenterErr < 6.0, qPrintable(QStringLiteral("Center err: %1").arg(minCenterErr)));
        QVERIFY2(maxRimErr < 6.0, qPrintable(QStringLiteral("Rim err: %1").arg(maxRimErr)));
    }

    void detectsArrowheadOnSegment() {
        QImage img(420, 220, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(70, 110), QPointF(330, 110));
        // Punta triangular rellena en el extremo derecho
        p.setBrush(Qt::black);
        QPolygonF head = {QPointF(345, 110), QPointF(320, 99), QPointF(320, 121)};
        p.drawPolygon(head);
        p.end();

        VectorizeOptions opts;
        opts.detectArrows = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 420, 220), opts);

        bool foundArrow = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Line &&
                (s.lineEnding == LineEnding::Arrow || s.lineEnding == LineEnding::DoubleArrow)) {
                foundArrow = true;
                break;
            }
        }
        QVERIFY2(foundArrow, "Expected vector segment with arrowhead to get LineEnding::Arrow");
    }

    void preservesSemanticRedColor() {
        QImage img(400, 320, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        // Triángulo negro + altura roja
        p.setPen(QPen(Qt::black, 3.0));
        p.drawPolygon(QPolygonF({QPointF(80, 260), QPointF(320, 260), QPointF(200, 60)}));
        p.setPen(QPen(QColor(220, 20, 20), 3.0));
        p.drawLine(QPointF(200, 60), QPointF(200, 260));
        p.end();

        VectorizeOptions opts;
        opts.inkColor = QColor("#f8fafc");
        opts.preserveColors = true;
        opts.darkCanvas = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 400, 320), opts);

        bool foundRed = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Line && s.color.red() > s.color.green() + 60 && s.color.red() > s.color.blue() + 60) {
                foundRed = true;
                break;
            }
        }
        QVERIFY2(foundRed, "Expected red auxiliary altitude to preserve semantic red color");
    }

    void segmentsTextLinesAndNormalizesDarkCrop() {
        QImage img(480, 240, QImage::Format_RGB32);
        img.fill(QColor(20, 22, 28)); // fondo oscuro
        QPainter p(&img);
        p.setPen(QColor(245, 245, 248));
        QFont f(QStringLiteral("Sans"), 22);
        p.setFont(f);
        p.drawText(QRect(24, 24, 430, 44), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Calcule x + y = 10"));
        p.drawText(QRect(24, 110, 430, 44), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Si a = 4 y b = 6"));
        p.end();

        const QVector<QRect> lines = segmentImageTextLines(img);
        QCOMPARE(lines.size(), 2);
        QVERIFY(lines[0].top() < lines[1].top());

        // Verificar que prepareCropForOcr normaliza fondo oscuro -> blanco puro
        const QImage crop = prepareCropForOcr(img, lines[0], 48);
        QVERIFY(!crop.isNull());
        QVERIFY(crop.height() >= 48);
        const QRgb corner = crop.pixel(2, 2);
        QVERIFY2(qRed(corner) >= 245 && qGreen(corner) >= 245 && qBlue(corner) >= 245,
                 "Normalized OCR crop corner must be pure white");
    }

    void extractsTextLabelRegionsAroundTriangle() {
        QImage img(440, 360, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0));
        p.drawPolygon(QPolygonF({QPointF(100, 280), QPointF(340, 280), QPointF(220, 90)}));
        QFont f(QStringLiteral("Sans"), 18, QFont::Bold);
        p.setFont(f);
        p.drawText(QPointF(212, 75), QStringLiteral("A"));
        p.drawText(QPointF(72, 295), QStringLiteral("B"));
        p.drawText(QPointF(350, 295), QStringLiteral("C"));
        p.end();

        VectorizeOptions opts;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 440, 360), opts);
        QVERIFY(!res.shapes.isEmpty());
        QVERIFY2(res.textLabelRegions.size() >= 3,
                 qPrintable(QStringLiteral("Expected >=3 vertex labels, got %1").arg(res.textLabelRegions.size())));
    }

    void detectsCircleWithThreeTangentsLowRes() {
        // Caso real reportado: recorte pequeño (~220x170) con circunferencia + 3 tangentes (BC, BA, CD)
        QImage img(220, 170, QImage::Format_RGB32);
        img.fill(QColor(246, 246, 246));
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF O(145, 92);
        const double R = 42.0;
        p.drawEllipse(O, R, R);
        // Punto central
        p.setBrush(Qt::black);
        p.drawEllipse(O, 1.6, 1.6);
        p.setBrush(Qt::NoBrush);
        // Tangentes exteriores desde B(34, 92) hacia C y A + tangente transversal CD
        const QPointF B(34, 92);
        const double dOB = O.x() - B.x();
        const double alpha = std::asin(R / dOB);
        const double tLen = std::sqrt(dOB * dOB - R * R);
        const QPointF C(B.x() + tLen * std::cos(alpha), B.y() - tLen * std::sin(alpha));
        const QPointF A(B.x() + tLen * std::cos(alpha), B.y() + tLen * std::sin(alpha));
        p.drawLine(B, C);
        p.drawLine(B, A);
        // Tercera tangente CD rozando la izquierda del círculo
        const QPointF M(O.x() - R * std::cos(0.45), O.y() - R * std::sin(0.45));
        const QPointF tDir(-std::sin(0.45), std::cos(0.45));
        p.drawLine(M - tDir * 30.0, M + tDir * 42.0);
        p.end();

        VectorizeOptions opts;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 220, 170), opts);

        int circleCount = 0;
        int arrowCount = 0;
        int poly5Count = 0;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Circle)
                ++circleCount;
            if (s.kind == ShapeKind::Line && s.lineEnding != LineEnding::None)
                ++arrowCount;
            if (s.kind == ShapeKind::Polyline && s.closed && s.vertices.size() >= 5)
                ++poly5Count;
        }
        QVERIFY2(circleCount >= 1, "Expected Circle-First to recover the circle despite 3 tangents");
        QCOMPARE(arrowCount, 0);
        QCOMPARE(poly5Count, 0);
    }

    void detectsMultipleIntersectingCircles() {
        QImage img(500, 420, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 2.6));
        p.drawEllipse(QPointF(185, 175), 95, 95);
        p.drawEllipse(QPointF(305, 175), 95, 95);
        p.drawEllipse(QPointF(245, 275), 95, 95);
        // Recta secante atravesando los círculos
        p.drawLine(QPointF(60, 175), QPointF(440, 175));
        p.end();

        VectorizeOptions opts;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 500, 420), opts);

        int circleCount = 0;
        int lineCount = 0;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Circle)
                ++circleCount;
            else if (s.kind == ShapeKind::Line)
                ++lineCount;
        }
        QVERIFY2(circleCount == 3,
                 qPrintable(QStringLiteral("Expected 3 intersecting circles, got %1").arg(circleCount)));
        QVERIFY2(lineCount >= 1, "Expected secant line to remain after circle subtraction");
    }

    void handlesSemiInscribedAngleWithColoredArcAndTangent() {
        // Reproduce el diagrama reportado: círculo negro + arco azul AB + tangente verde + sector naranja x
        QImage img(480, 360, QImage::Format_RGB32);
        img.fill(QColor(238, 238, 236));
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QPointF O(225, 160);
        const double R = 112.0;
        const QPointF A(O.x(), O.y() + R); // (225, 272)
        const double angB = -0.72;         // arriba a la derecha
        const QPointF B(O.x() + R * std::cos(angB), O.y() + R * std::sin(angB));

        // Sector naranja translúcido del ángulo x en A
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(245, 165, 110, 90));
        QPainterPath sector;
        sector.moveTo(A);
        sector.arcTo(QRectF(A.x() - 62, A.y() - 62, 124, 124), 0.0, 56.0);
        sector.closeSubpath();
        p.drawPath(sector);

        // Circunferencia negra
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(30, 30, 30), 3.0));
        p.drawEllipse(O, R, R);

        // Arco azul grueso AB
        p.setPen(QPen(QColor(48, 92, 215), 6.0, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(QRectF(O.x() - R, O.y() - R, 2 * R, 2 * R), -90 * 16, 132 * 16);

        // Tangente verde horizontal completa (izquierda y derecha de A)
        p.setPen(QPen(QColor(55, 165, 85), 3.2));
        p.drawLine(QPointF(40, A.y()), QPointF(420, A.y()));

        // Cuerda negra AB
        p.setPen(QPen(QColor(30, 30, 30), 2.8));
        p.drawLine(A, B);

        // Etiquetas A y B
        QFont f(QStringLiteral("Serif"), 20, QFont::Normal, true);
        p.setFont(f);
        p.setPen(QColor(25, 25, 25));
        p.drawText(QPointF(A.x() - 10, A.y() + 34), QStringLiteral("A"));
        p.drawText(QPointF(B.x() + 14, B.y() - 4), QStringLiteral("B"));
        p.end();

        VectorizeOptions opts;
        opts.preserveColors = true;
        opts.darkCanvas = true;
        opts.detectShadedRegions = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 480, 360), opts);

        int shadedCount = 0;
        int circleCount = 0;
        int blueArcCount = 0;
        bool foundFullGreenTangent = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::ShadedRegion)
                ++shadedCount;
            if (s.kind == ShapeKind::Circle)
                ++circleCount;
            if (s.kind == ShapeKind::Arc && s.color.blue() > s.color.red() + 45)
                ++blueArcCount;
            if (s.kind == ShapeKind::Line && s.vertices.size() >= 2) {
                const double dx = std::abs(s.vertices[1].x() - s.vertices[0].x());
                const double dy = std::abs(s.vertices[1].y() - s.vertices[0].y());
                if (dx >= 260.0 && dy <= 10.0 && s.color.green() > s.color.red() + 30)
                    foundFullGreenTangent = true;
            }
        }
        QCOMPARE(shadedCount, 0);
        QVERIFY2(circleCount >= 1, "Expected circle to be detected");
        QVERIFY2(blueArcCount >= 1, "Expected blue highlighted arc AB to be detected");
        QVERIFY2(foundFullGreenTangent, "Expected full green tangent line (left+right of A) with green color");
        QVERIFY(!res.labelRegions.isEmpty());
        for (const VectorizeLabelRegion& lr : res.labelRegions)
            QVERIFY(!lr.cleanCrop.isNull());
    }

    void recoversSharpAcuteTriangleVertices() {
        // Triángulo con vértice agudo (~22.1°) y trazos gruesos (4 px): sin intersección analítica,
        // el adelgazamiento Zhang-Suen desplaza el vértice agudo en un cuello en Y.
        QImage img(480, 320, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF A(60.0, 240.0);
        const QPointF B(420.0, 240.0);
        const QPointF C(380.0, 110.0);
        p.drawPolygon(QPolygonF({A, B, C}));
        p.end();

        VectorizeOptions opts;
        opts.promotePolygons = true;
        opts.detectRightAngles = false;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 480, 320), opts);

        const ShapeItem* tri = nullptr;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Triangle && s.vertices.size() == 3) {
                tri = &s;
                break;
            }
        }
        QVERIFY2(tri != nullptr, "Expected acute triangle to be promoted to ShapeKind::Triangle");

        const QPointF expected[3] = {A, B, C};
        for (const QPointF& gt : expected) {
            double bestErr = 1e9;
            for (const QPointF& v : tri->vertices)
                bestErr = std::min(bestErr, std::hypot(v.x() - gt.x(), v.y() - gt.y()));
            QVERIFY2(bestErr < 3.5,
                     qPrintable(QStringLiteral("Vertex (%1,%2) error too large: %3 px")
                                    .arg(gt.x())
                                    .arg(gt.y())
                                    .arg(bestErr)));
        }
    }

    void snapsCircleTangentAndInscribedChord() {
        QImage img(480, 360, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));

        const QPointF O(240.0, 170.0);
        const double R = 100.0;
        p.drawEllipse(O, R, R);

        // Recta tangente inferior horizontal en y = O.y + R
        p.drawLine(QPointF(60.0, O.y() + R), QPointF(420.0, O.y() + R));

        // Cuerda inscrita superior con ambos extremos sobre la circunferencia
        const QPointF P1(O.x() + R * std::cos(-2.35), O.y() + R * std::sin(-2.35));
        const QPointF P2(O.x() + R * std::cos(-0.55), O.y() + R * std::sin(-0.55));
        p.drawLine(P1, P2);
        p.end();

        VectorizeOptions opts;
        opts.detectRightAngles = false;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 480, 360), opts);

        const ShapeItem* circle = nullptr;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Circle && s.vertices.size() >= 2) {
                circle = &s;
                break;
            }
        }
        QVERIFY2(circle != nullptr, "Expected circle to be detected");
        const QPointF c = circle->vertices[0];
        const double r = std::hypot(circle->vertices[1].x() - c.x(), circle->vertices[1].y() - c.y());

        bool foundExactTangent = false;
        bool foundExactChord = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind != ShapeKind::Line || s.vertices.size() < 2)
                continue;
            const QPointF a = s.vertices[0];
            const QPointF b = s.vertices[1];
            const double len = std::hypot(b.x() - a.x(), b.y() - a.y());
            if (len < 30.0)
                continue;
            const double midY = 0.5 * (a.y() + b.y());
            if (midY > c.y() + r * 0.7 && len > 200.0) {
                const double distToLine = std::abs((b.x() - a.x()) * (c.y() - a.y()) -
                                                   (b.y() - a.y()) * (c.x() - a.x())) / len;
                if (std::abs(distToLine - r) < 1.0)
                    foundExactTangent = true;
            } else if (midY < c.y()) {
                const double dA = std::hypot(a.x() - c.x(), a.y() - c.y());
                const double dB = std::hypot(b.x() - c.x(), b.y() - c.y());
                if (std::abs(dA - r) < 1.0 && std::abs(dB - r) < 1.0)
                    foundExactChord = true;
            }
        }
        QVERIFY2(foundExactTangent, "Expected tangent line to snap to exact d(O, L) = R");
        QVERIFY2(foundExactChord, "Expected inscribed chord endpoints to snap onto exact circle rim");
    }

    void detectsSolidFilledRightAngleSquare() {
        QImage img(420, 320, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        // Base horizontal y segmento perpendicular formando un ángulo recto en (200, 240)
        p.drawLine(QPointF(80.0, 240.0), QPointF(340.0, 240.0));
        p.drawLine(QPointF(200.0, 240.0), QPointF(200.0, 80.0));
        // Cuadradito 90° sólido relleno (■) encajado en la esquina superior derecha
        p.fillRect(QRectF(200.0, 226.0, 14.0, 14.0), Qt::black);
        p.end();

        VectorizeOptions opts;
        opts.detectRightAngles = true;
        opts.detectAngleArcs = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 420, 320), opts);

        int rightAngleCount = 0;
        int angleMarkerCount = 0;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::RightAngle)
                ++rightAngleCount;
            else if (s.kind == ShapeKind::AngleMarker)
                ++angleMarkerCount;
        }
        QVERIFY2(rightAngleCount >= 1,
                 qPrintable(QStringLiteral("Expected solid filled 90° square to be detected as RightAngle, got %1")
                                .arg(rightAngleCount)));
        QCOMPARE(angleMarkerCount, 0);
    }

    void doesNotDeskewCleanTriangleWithTiltedSecant() {
        QImage img(480, 360, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        // Triángulo limpio con base secante intencionalmente inclinada ~6.1° (no foto chueca)
        const QPointF A(80.0, 250.0);
        const QPointF B(380.0, 282.0);
        const QPointF C(220.0, 90.0);
        p.drawPolygon(QPolygonF({A, B, C}));
        p.end();

        VectorizeOptions opts;
        opts.promotePolygons = true;
        opts.detectRightAngles = false;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 480, 360), opts);

        bool foundTiltedBase = false;
        double measuredDeg = 0.0;
        auto checkEdge = [&](const QPointF& u, const QPointF& v) {
            const double minX = std::min(u.x(), v.x());
            const double maxX = std::max(u.x(), v.x());
            if (minX < 110.0 && maxX > 350.0) {
                const QPointF leftPt = (u.x() <= v.x()) ? u : v;
                const QPointF rightPt = (u.x() <= v.x()) ? v : u;
                measuredDeg = std::atan2(rightPt.y() - leftPt.y(), rightPt.x() - leftPt.x()) * 180.0 / M_PI;
                if (measuredDeg >= 4.0 && measuredDeg <= 8.5)
                    foundTiltedBase = true;
            }
        };
        for (const ShapeItem& s : res.shapes) {
            if ((s.kind == ShapeKind::Triangle || s.kind == ShapeKind::Polyline) && s.vertices.size() >= 3) {
                for (int i = 0; i < s.vertices.size(); ++i)
                    checkEdge(s.vertices[i], s.vertices[(i + 1) % s.vertices.size()]);
            } else if (s.kind == ShapeKind::Line && s.vertices.size() >= 2) {
                checkEdge(s.vertices[0], s.vertices[1]);
            }
        }
        QVERIFY2(foundTiltedBase,
                 qPrintable(QStringLiteral("Expected ~6° tilted base NOT to be deskewed to horizontal (got %1°)")
                                .arg(measuredDeg)));
    }

    void ignoresUnderlinedTitleAndVerticalOptionParentheses() {
        QImage img(800, 620, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);

        // Encabezado subrayado arriba (el subrayado NO debe detectarse como figura)
        p.setPen(QColor(20, 20, 20));
        p.setFont(QFont(QStringLiteral("Sans"), 18, QFont::Bold));
        p.drawText(QPointF(140, 48), QStringLiteral("EJERCICIOS DE GEOMETRIA"));
        p.setPen(QPen(Qt::black, 2.6, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(QPointF(140, 56), QPointF(540, 56));

        // Columna vertical de alternativas a) b) c) d) e) (NO debe generar línea punteada ni figura)
        p.setPen(QColor(25, 25, 25));
        p.setFont(QFont(QStringLiteral("Sans"), 15));
        p.drawText(QPointF(36, 160), QStringLiteral("a) 30°"));
        p.drawText(QPointF(36, 200), QStringLiteral("b) 45°"));
        p.drawText(QPointF(36, 240), QStringLiteral("c) 60°"));
        p.drawText(QPointF(36, 280), QStringLiteral("d) 75°"));
        p.drawText(QPointF(36, 320), QStringLiteral("e) 90°"));

        // 2 triángulos geométricos distintos
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPolygon(QPolygonF({QPointF(260, 290), QPointF(500, 290), QPointF(380, 130)}));
        p.drawPolygon(QPolygonF({QPointF(520, 550), QPointF(740, 550), QPointF(630, 380)}));
        p.end();

        VectorizeOptions opts;
        opts.promotePolygons = true;
        opts.detectRightAngles = false;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 800, 620), opts);

        QCOMPARE(res.detectedDiagramRects.size(), 2);

        bool foundTopTriangle = false;
        bool foundBottomTriangle = false;
        for (const ShapeItem& s : res.shapes) {
            QVERIFY(!s.vertices.isEmpty());
            double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
            for (const QPointF& v : s.vertices) {
                minX = std::min(minX, v.x());
                minY = std::min(minY, v.y());
                maxX = std::max(maxX, v.x());
                maxY = std::max(maxY, v.y());
            }
            QVERIFY2(minY >= 95.0,
                     qPrintable(QStringLiteral("Unexpected shape in underlined header band: minY=%1").arg(minY)));
            QVERIFY2(minX >= 200.0,
                     qPrintable(QStringLiteral("Unexpected shape in vertical options column: minX=%1").arg(minX)));
            const bool isTri = (s.kind == ShapeKind::Triangle) ||
                               (s.kind == ShapeKind::Polyline && s.closed && s.vertices.size() == 3);
            if (isTri) {
                const double cy = 0.5 * (minY + maxY);
                if (cy < 320.0)
                    foundTopTriangle = true;
                else
                    foundBottomTriangle = true;
            }
        }
        QVERIFY2(foundTopTriangle, "Expected top triangle to be cleanly vectorized");
        QVERIFY2(foundBottomTriangle, "Expected bottom triangle to be cleanly vectorized");
    }

    void preservesCollinearRayTailsAndSplitsMultiIslands() {
        QImage img(720, 480, QImage::Format_RGB32);
        img.fill(Qt::white);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(QPen(Qt::black, 3.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));

        // Isla 1 (arriba): triángulo con recta base que sobresale en colitas colineales (~22 px)
        // a ambos lados de los vértices de la base (160, 180) y (360, 180)
        p.drawLine(QPointF(138, 180), QPointF(382, 180));
        p.drawLine(QPointF(160, 180), QPointF(260, 65));
        p.drawLine(QPointF(360, 180), QPointF(260, 65));

        // Isla 2 (abajo): circunferencia separada con diámetro horizontal
        p.drawEllipse(QPointF(480, 360), 75, 75);
        p.drawLine(QPointF(405, 360), QPointF(555, 360));
        p.end();

        VectorizeOptions opts;
        opts.promotePolygons = true;
        const VectorizeResult res = vectorizeGeometryFromImage(img, QRectF(0, 0, 720, 480), opts);

        QCOMPARE(res.detectedDiagramRects.size(), 2);

        double minBaseX = 1e9;
        double maxBaseX = -1e9;
        bool foundCircle = false;
        for (const ShapeItem& s : res.shapes) {
            if (s.kind == ShapeKind::Circle)
                foundCircle = true;
            for (const QPointF& v : s.vertices) {
                if (std::abs(v.y() - 180.0) <= 12.0 && v.x() >= 120.0 && v.x() <= 400.0) {
                    minBaseX = std::min(minBaseX, v.x());
                    maxBaseX = std::max(maxBaseX, v.x());
                }
            }
        }
        QVERIFY2(foundCircle, "Expected second island's circle to be detected independently");
        QVERIFY2(minBaseX <= 148.0,
                 qPrintable(QStringLiteral("Left collinear ray tail was pruned (minBaseX=%1, expected <=148)")
                                .arg(minBaseX)));
        QVERIFY2(maxBaseX >= 372.0,
                 qPrintable(QStringLiteral("Right collinear ray tail was pruned (maxBaseX=%1, expected >=372)")
                                .arg(maxBaseX)));
    }
};

QTEST_MAIN(TestVectorizerAndExtract)
#include "test_vectorizer_and_extract.moc"
