#include "TestHelpers.h"

#include "core/ShapeProtocols.h"
#include "engine/GeometryEngine.h"
#include "ui/CanvasWidget.h"

#include <QMouseEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <numbers>

using namespace finily;
using namespace finily::test;

class TestAngles : public QObject {
    Q_OBJECT

    static void mouse(CanvasWidget& c, QEvent::Type type, QPointF world) {
        const Viewport vp = c.currentViewport();
        const QPointF p = world * vp.zoom + QPointF(vp.x, vp.y);
        QMouseEvent e(type, p, c.mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&c, &e);
    }
    static void drag(CanvasWidget& c, QPointF from, QPointF to) {
        mouse(c, QEvent::MouseButtonPress, from);
        for (int i = 1; i <= 8; ++i)
            mouse(c, QEvent::MouseMove, from + (to - from) * (i / 8.0));
        mouse(c, QEvent::MouseButtonRelease, to);
    }
    static QVector<ShapeItem> angles(const CanvasWidget& c) {
        QVector<ShapeItem> out;
        for (const auto& s : c.pageDataAt(0)->shapes)
            if (isAutoVertexAngle(s) && !s.locked)
                out.append(s);
        return out;
    }
    // Un punto del arco, a la fracción `out` del radio.
    static QPointF onArc(const ShapeItem& s, double out = 1.0) {
        const QPointF a = s.vertices[1] - s.vertices[0], b = s.vertices[2] - s.vertices[0];
        const double la = std::hypot(a.x(), a.y());
        const QPointF mid = a / la + b / std::hypot(b.x(), b.y());
        return s.vertices[0] + mid / std::hypot(mid.x(), mid.y()) * la * out;
    }

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // Triángulo con relleno, un lado prolongado por cada esquina y sus tres ángulos exteriores.
    static void figure(CanvasWidget& c) {
        c.resize(1200, 800);
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        const QVector<QPointF> v{{300, 600}, {800, 600}, {620, 250}};
        const auto shape = [](const char* id, ShapeKind kind, QVector<QPointF> points) {
            ShapeItem s;
            s.id = QString::fromLatin1(id);
            s.kind = kind;
            s.size = 3.0;
            s.vertices = std::move(points);
            s.attachmentsKnown = true;
            return s;
        };
        PageData items;
        items.shapes.append(shape("tri", ShapeKind::Triangle, v));
        items.shapes[0].closed = true;
        for (int i = 0; i < 3; ++i) {
            const QPointF from = v[i], back = from - v[(i + 1) % 3];
            const QPointF away = from + back / std::hypot(back.x(), back.y()) * 140.0;
            items.shapes.append(shape(QByteArray("line" + QByteArray::number(i)), ShapeKind::Line, {from, away}));
        }
        for (int i = 0; i < 3; ++i) {
            const int before = (i + 2) % 3;
            const QPointF side = v[before] - v[i];
            const double length = std::hypot(side.x(), side.y());
            const QPointF line = items.shapes[i + 1].vertices[1] - v[i];
            auto angle = shape(QByteArray("angle" + QByteArray::number(i)), ShapeKind::AngleMarker,
                               {v[i], v[i] + line / 140.0 * 60.0, v[i] + side / length * 60.0});
            angle.label = autoVertexAngleLabel();
            angle.attachments = {{0, QStringLiteral("tri"), i, 0.0},
                                 {1, items.shapes[i + 1].id, 0, 60.0 / 140.0},
                                 {2, QStringLiteral("tri"), before, 1.0 - 60.0 / length}};
            items.shapes.append(angle);
        }
        for (auto& s : items.shapes)
            s.bounds = computeShapeBounds(s);
        QVERIFY(c.placeItems(items, computeShapeBounds(items.shapes[0]).center()));
        c.setTool(ToolType::Fill);
        drag(c, inside(c), inside(c));
        c.clearSelection();
        QCOMPARE(angles(c).size(), 3);
        QCOMPARE(count(c, ShapeKind::ShadedRegion), 1);
    }
    // Arrastrar un vértice en la hoja deja la base exacta, con «Alinear con lo demás» apagado.
    void vertexDragLevelsTriangleBase() {
        CanvasWidget c;
        c.resize(1200, 800);
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        SmartGuideOptions opts;
        opts.alignXY = false;
        c.setSmartGuideOptions(opts);
        PageData items;
        ShapeItem tri;
        tri.id = QStringLiteral("tri");
        tri.kind = ShapeKind::Triangle;
        tri.shapeVariant = 0;
        tri.closed = true;
        tri.attachmentsKnown = true;
        tri.vertices = {{420, 200}, {700, 540}, {300, 500}};
        tri.bounds = computeShapeBounds(tri);
        items.shapes = {tri};
        QVERIFY(c.placeItems(items, tri.bounds.center()));
        c.setTool(ToolType::Select);
        const auto v = [&] { return c.pageDataAt(0)->shapes.first().vertices; };
        const QPointF side = (v()[0] + v()[2]) * 0.5;
        drag(c, side, side); // elegirla
        const QPointF left = v()[2];
        drag(c, v()[1], {v()[1].x(), left.y() + 8.0});
        QCOMPARE(v()[1].y(), left.y());
        QCOMPARE(v()[2], left);
        drag(c, v()[0], {left.x() + 7.0, v()[0].y()});
        QCOMPARE(v()[0].x(), left.x());
    }
    static qsizetype count(const CanvasWidget& c, ShapeKind kind) {
        const auto& shapes = c.pageDataAt(0)->shapes;
        return std::count_if(shapes.cbegin(), shapes.cend(), [&](const ShapeItem& s) { return s.kind == kind; });
    }
    static double arm(const ShapeItem& s) { return QLineF(s.vertices[0], s.vertices[1]).length(); }
    static void eraser(CanvasWidget& c, double size) {
        c.setTool(ToolType::Eraser);
        c.setEraserTargets({true, true, true});
        c.setEraserMode(EraserMode::Stroke);
        c.setEraserSize(size);
    }
    static QPointF inside(const CanvasWidget& c) {
        for (const auto& s : c.pageDataAt(0)->shapes)
            if (s.kind == ShapeKind::Triangle)
                return (s.vertices[0] + s.vertices[1] + s.vertices[2]) / 3.0;
        return {};
    }

    void erasingFillKeepsAngles() {
        CanvasWidget c;
        figure(c);
        eraser(c, 18.0);
        drag(c, inside(c), inside(c) + QPointF(3, 0));
        QCOMPARE(count(c, ShapeKind::ShadedRegion), 0);
        QCOMPARE(count(c, ShapeKind::Triangle), 1);
        QCOMPARE(angles(c).size(), 3);
    }

    // Aunque el borrador también pise las rectas, el gesto que empieza en un ángulo se lleva solo ese.
    void erasingOneAngleKeepsTheRest() {
        for (const double size : {4.0, 20.0, 45.0}) {
            for (int i = 0; i < 3; ++i) {
                CanvasWidget c;
                figure(c);
                eraser(c, size);
                const ShapeItem angle = angles(c)[i];
                drag(c, onArc(angle, 0.25), onArc(angle, 0.32));
                QCOMPARE(angles(c).size(), 2);
                QCOMPARE(count(c, ShapeKind::Triangle), 1);
                QCOMPARE(count(c, ShapeKind::Line), 3);
                QCOMPARE(count(c, ShapeKind::ShadedRegion), 1);
                for (const auto& s : angles(c))
                    QVERIFY(s.id != angle.id);
                c.undo();
                QCOMPARE(angles(c).size(), 3);
            }
        }
    }

    void erasingTheFigureTakesItsAngles() {
        CanvasWidget c;
        figure(c);
        eraser(c, 10.0);
        QPointF middle;
        for (const auto& s : c.pageDataAt(0)->shapes)
            if (s.kind == ShapeKind::Triangle)
                middle = (s.vertices[0] + s.vertices[1]) / 2.0;
        drag(c, middle, middle + QPointF(2, 0));
        QCOMPARE(count(c, ShapeKind::Triangle), 0);
        QCOMPARE(angles(c).size(), 0);
    }

    // Tirar del arco lo agranda, y al mover la figura conserva el tamaño.
    void exteriorAnglesResize() {
        CanvasWidget c;
        figure(c);
        c.setTool(ToolType::Select);
        const ShapeItem angle = angles(c)[0];
        drag(c, onArc(angle, 0.32), onArc(angle, 0.32 * 1.7));
        QCOMPARE(angles(c).size(), 3);
        const double grown = arm(angles(c)[0]);
        QVERIFY2(std::abs(grown - 60.0 * 1.7) < 1.0, qPrintable(QString::number(grown)));
        drag(c, onArc(angles(c)[0], 0.32), onArc(angle, 4.0)); // más allá de la prolongación: se queda en su punta
        QVERIFY(arm(angles(c)[0]) > 130.0 && arm(angles(c)[0]) <= 140.0);
        const double most = arm(angles(c)[0]);

        c.clearSelection();
        const QPointF grab = inside(c);
        const QPointF apex = angles(c)[0].vertices[0];
        drag(c, grab, grab + QPointF(60, 20));
        QVERIFY(QLineF(angles(c)[0].vertices[0], apex + QPointF(60, 20)).length() < 8.0);
        QVERIFY2(std::abs(arm(angles(c)[0]) - most) < 2.0, qPrintable(QString::number(arm(angles(c)[0]))));

        drag(c, onArc(angles(c)[0], 0.32), onArc(angles(c)[0], 0.1));
        QVERIFY(arm(angles(c)[0]) < most / 2.0);
    }

    // FINILY_ANGLES=pizarra.finily FINILY_SHOTS=carpeta: agranda y borra sobre una pizarra real y saca fotos.
    void shots() {
        const QString path = qEnvironmentVariable("FINILY_ANGLES");
        if (path.isEmpty())
            QSKIP("sin pizarra");
        CanvasWidget c;
        c.resize(1330, 760);
        QVERIFY(c.loadFromFile(path));
        const QString out = qEnvironmentVariable("FINILY_SHOTS");
        c.setTool(ToolType::Select);
        const auto a = angles(c).last();
        drag(c, onArc(a, 0.32), onArc(a, 0.6));
        c.grab().save(out + QStringLiteral("/grande.png"));
        eraser(c, 18.0);
        c.clearSelection();
        const auto b = angles(c).last();
        drag(c, onArc(b, 0.3), onArc(b, 0.32));
        drag(c, {40, -100}, {42, -100});
        c.grab().save(out + QStringLiteral("/borrado.png"));
    }
};

QTEST_MAIN(TestAngles)
#include "test_angles.moc"
