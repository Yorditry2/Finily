#include "TestHelpers.h"

#include "engine/GeometryEngine.h"
#include "ui/CanvasWidget.h"
#include "ui/PenLiftFilter.h"
#include "ui/editor/EditorTheme.h"

#include <QFile>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QTabletEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace finily;
using namespace finily::test;

// Al levantar el lápiz, lo que se tiene entre manos se queda donde se veía: ni avanza ni retrocede.
class TestPenRelease : public QObject {
    Q_OBJECT

    struct Sample {
        ulong ms = 0;
        QPointF pos;
        double pressure = 0.0;
    };

    static void pen(QObject* target, QEvent::Type type, const Sample& s) {
        static const QPointingDevice device(QStringLiteral("lápiz"), 0x51, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent e(type, &device, s.pos, s.pos, s.pressure, 0, 0, 0, 0, 0, Qt::NoModifier,
                       type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton,
                       type == QEvent::TabletRelease ? Qt::NoButton : Qt::LeftButton);
        e.setTimestamp(s.ms);
        QCoreApplication::sendEvent(target, &e);
    }

    static QImage frame(CanvasWidget& c) { return c.grab().toImage().convertToFormat(QImage::Format_Grayscale8); }

    // Hasta dónde llega la tinta desde `lift` en la dirección en que iba el lápiz (px; negativo: se queda corta).
    static double reach(const QImage& blank, const QImage& img, QPointF lift, QPointF dir) {
        double far = -1e9;
        for (int y = std::max(0, int(lift.y()) - 40); y < std::min(img.height(), int(lift.y()) + 40); ++y)
            for (int x = std::max(0, int(lift.x()) - 40); x < std::min(img.width(), int(lift.x()) + 40); ++x) {
                if (std::abs(qGray(img.pixel(x, y)) - qGray(blank.pixel(x, y))) < 60)
                    continue;
                const QPointF d = QPointF(x + 0.5, y + 0.5) - lift;
                if (std::abs(d.x() * dir.y() - d.y() * dir.x()) < 5.0)
                    far = std::max(far, d.x() * dir.x() + d.y() * dir.y());
            }
        return far;
    }

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // Se arrastra, se para y se levanta: la presión cae, la punta se corre y aún avisa desde el aire.
    static QVector<Sample> dragAndLift(QPointF from, QPointF to) {
        QVector<Sample> out;
        ulong ms = 1000;
        for (int i = 0; i <= 20; ++i)
            out.append({ms += 6, from + (to - from) * (i / 20.0), 0.45});
        for (int i = 0; i < 20; ++i)
            out.append({ms += 6, to, 0.45});
        for (const double p : {0.25, 0.15, 0.08, 0.04})
            out.append({ms += 6, out.last().pos + QPointF(1.0, 0.7), p});
        for (int i = 0; i < 5; ++i)
            out.append({ms += 6, out.last().pos + QPointF(4.0, 3.0), 0.02});
        out.append({ms += 6, out.last().pos + QPointF(6.0, 4.0), 0.0});
        return out;
    }

    void draggedShapeStays() {
        ShapeItem line;
        line.id = QStringLiteral("a");
        line.kind = ShapeKind::Line;
        line.size = 3.0;
        line.vertices = {{200, 200}, {300, 260}};
        line.bounds = computeShapeBounds(line);
        for (const bool lasso : {false, true}) {
            CanvasWidget c;
            c.resize(900, 700);
            c.newDocument();
            c.setPageFormat(PageFormat::Infinite);
            c.setViewport({0.0, 0.0, 1.0});
            c.setSmartGuidesEnabled(false);
            PageData items;
            items.shapes = {line};
            if (lasso) {
                items.shapes.append(line);
                items.shapes[1].id = QStringLiteral("b");
                for (auto& v : items.shapes[1].vertices)
                    v += QPointF(0, 40);
                items.shapes[1].bounds = computeShapeBounds(items.shapes[1]);
            }
            QVERIFY(c.placeItems(items, {250, 250}));
            c.setTool(ToolType::Select);
            const auto start = [&] { return c.pageDataAt(0)->shapes[0].vertices; };
            const auto before = start();
            const QPointF grab = (before[0] + before[1]) / 2.0;
            const auto path = dragAndLift(grab, grab + QPointF(180, 120));
            for (qsizetype i = 0; i < path.size(); ++i)
                pen(&c, i == 0 ? QEvent::TabletPress : i + 1 == path.size() ? QEvent::TabletRelease : QEvent::TabletMove, path[i]);
            const QPointF moved = start()[0] - before[0];
            QVERIFY2(QLineF(moved, {180, 120}).length() < 0.5,
                     qPrintable(QStringLiteral("%1 %2").arg(moved.x()).arg(moved.y())));
        }
    }

    void newShapeStays() {
        CanvasWidget c;
        c.resize(900, 700);
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setSmartGuidesEnabled(false);
        c.setTool(ToolType::Shape);
        c.setShapeKind(ShapeKind::Line);
        const auto path = dragAndLift({200, 200}, {420, 330});
        for (qsizetype i = 0; i < path.size(); ++i)
            pen(&c, i == 0 ? QEvent::TabletPress : i + 1 == path.size() ? QEvent::TabletRelease : QEvent::TabletMove, path[i]);
        QCOMPARE(c.pageDataAt(0)->shapes.size(), 1);
        const QPointF end = c.pageDataAt(0)->shapes[0].vertices.last();
        QVERIFY2(QLineF(end, {420, 330}).length() < 0.5, qPrintable(QStringLiteral("%1 %2").arg(end.x()).arg(end.y())));
    }

    // Un deslizador recibe el lápiz como ratón, que es lo que hace Qt con lo que nadie acepta.
    void sliderStays() {
        PenLiftFilter filter;
        qApp->installEventFilter(&filter);
        EditorSlider slider;
        slider.setRange(0.0, 1000.0);
        slider.resize(320, 30);
        slider.show();
        const auto path = dragAndLift({30, 15}, {200, 15});
        double rest = 0.0;
        for (qsizetype i = 0; i < path.size(); ++i) {
            const auto type = i == 0 ? 0 : i + 1 == path.size() ? 2 : 1;
            const QPointF at = path[i].pos, global = slider.mapToGlobal(at);
            static const QPointingDevice device(QStringLiteral("lápiz"), 0x52, QInputDevice::DeviceType::Stylus,
                                                QPointingDevice::PointerType::Pen,
                                                QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
            const Qt::MouseButton button = type == 1 ? Qt::NoButton : Qt::LeftButton;
            const Qt::MouseButtons down = type == 2 ? Qt::NoButton : Qt::LeftButton;
            QTabletEvent tablet(std::array{QEvent::TabletPress, QEvent::TabletMove, QEvent::TabletRelease}[size_t(type)], &device, at,
                                global, path[i].pressure, 0, 0, 0, 0, 0, Qt::NoModifier, button, down);
            tablet.setTimestamp(path[i].ms);
            QCoreApplication::sendEvent(&slider, &tablet);
            if (!tablet.isAccepted()) {
                QMouseEvent mouse(std::array{QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease}[size_t(type)], at,
                                  global, button, down, Qt::NoModifier);
                QCoreApplication::sendEvent(&slider, &mouse);
            }
            if (i == 30)
                rest = slider.value();
        }
        QVERIFY(rest > 400.0);
        QCOMPARE(slider.value(), rest);
    }

    // Trazo rápido que se levanta en marcha: la tinta ya está donde se queda antes de soltar.
    void inkTipStays() {
        CanvasWidget c;
        c.resize(900, 500);
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setTool(ToolType::Pen);
        const QImage blank = frame(c);
        ulong ms = 1000;
        QPointF at(100, 250);
        pen(&c, QEvent::TabletPress, {ms, at, 0.4});
        for (int i = 0; i < 60; ++i)
            pen(&c, QEvent::TabletMove, {ms += 5, at += QPointF(5, 0), 0.45});
        for (const double p : {0.38, 0.30, 0.22, 0.15, 0.10})
            pen(&c, QEvent::TabletMove, {ms += 5, at += QPointF(5, 0), p});
        const double before = reach(blank, frame(c), at, {1, 0});
        for (int i = 1; i < 3; ++i)
            pen(&c, QEvent::TabletMove, {ms += 5, at + QPointF(5 * i, 0), 0.02});
        pen(&c, QEvent::TabletRelease, {ms += 5, at + QPointF(20, 0), 0.0});
        const double after = reach(blank, frame(c), at, {1, 0});
        QVERIFY2(std::abs(after - before) <= 2.0, qPrintable(QStringLiteral("%1 -> %2").arg(before).arg(after)));
    }

    // FINILY_PEN_LOG=grabación.log ./test_pen_release replay -> cuánto cambia la punta de cada trazo real al soltar.
    void replay() {
        const QString path = qEnvironmentVariable("FINILY_PEN_LOG");
        if (path.isEmpty())
            QSKIP("sin grabación");
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVector<QVector<Sample>> contacts;
        bool down = false;
        while (!file.atEnd()) {
            const auto f = QString::fromLatin1(file.readLine()).split(u' ');
            if (f.size() < 5)
                continue;
            const Sample s{f[0].toULong(), {f[2].mid(2).toDouble(), f[3].mid(2).toDouble()}, f[4].mid(2).toDouble()};
            if (f[1] == u"PRESS") {
                contacts.append(QVector<Sample>{});
                down = true;
            }
            if (down)
                contacts.last().append(s);
            if (f[1] == u"RELEASE")
                down = false;
        }
        CanvasWidget c;
        c.resize(1920, 1200);
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setTool(ToolType::Pen);
        QVector<double> jumps;
        const QImage blank = frame(c);
        for (const auto& k : contacts) {
            double peak = 0.0;
            for (const auto& s : k)
                peak = std::max(peak, s.pressure);
            if (k.size() < 14 || peak < 0.1)
                continue;
            qsizetype last = k.size() - 2;
            while (last > 0 && k[last].pressure < 0.03)
                --last;
            qsizetype from = last;
            while (from > 0 && QLineF(k[from].pos, k[last].pos).length() < 8.0)
                --from;
            const QLineF way(k[from].pos, k[last].pos);
            if (way.length() < 4.0)
                continue;
            const QPointF dir = (way.p2() - way.p1()) / way.length();
            QImage live;
            for (qsizetype i = 0; i < k.size(); ++i) {
                pen(&c, i == 0 ? QEvent::TabletPress : i + 1 == k.size() ? QEvent::TabletRelease : QEvent::TabletMove, k[i]);
                if (i == last)
                    live = frame(c);
            }
            const double before = reach(blank, live, k[last].pos, dir), after = reach(blank, frame(c), k[last].pos, dir);
            if (before > -100 && after > -100)
                jumps.append(after - before);
            c.undo();
        }
        std::sort(jumps.begin(), jumps.end());
        const auto at = [&](double q) { return jumps[qsizetype(q * (jumps.size() - 1))]; };
        const auto over = [&](double px) { return std::count_if(jumps.begin(), jumps.end(), [&](double j) { return std::abs(j) > px; }); };
        qInfo("%lld trazos  min %.1f  p10 %.1f  p50 %.1f  p90 %.1f  max %.1f  |salto|>2: %lld  >4: %lld", (long long)jumps.size(),
              at(0), at(.1), at(.5), at(.9), at(1), (long long)over(2), (long long)over(4));
    }
};

QTEST_MAIN(TestPenRelease)
#include "test_pen_release.moc"
