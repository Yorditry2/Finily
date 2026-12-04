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
};

QTEST_MAIN(TestVectorizerAndExtract)
#include "test_vectorizer_and_extract.moc"
