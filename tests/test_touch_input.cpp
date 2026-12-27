// Dedos sobre la app: qué desplaza, qué pulsa y qué se ignora por ser la palma.
#include "ui/CanvasWidget.h"
#include "ui/TouchInput.h"

#include <QPointingDevice>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSlider>
#include <QStandardPaths>
#include <QTabletEvent>
#include <QTest>
#include <QVBoxLayout>
#include <QWindow>

using namespace finily;

class TestTouchInput : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QWidget> m_root;
    CanvasWidget* m_canvas = nullptr;
    QScrollArea* m_area = nullptr;
    QPushButton* m_button = nullptr;
    QSlider* m_slider = nullptr;
    QPointingDevice* m_touch = QTest::createTouchDevice();
    int m_clicks = 0;
    QVector<int> m_taps;
    ulong m_time = 1000;

    void pen(QEvent::Type type, QPointF pos, Qt::MouseButtons buttons, double pressure) {
        static const QPointingDevice device(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent e(type, &device, pos, pos, pressure, 0, 0, 0, 0, 0, Qt::NoModifier,
                       type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton, buttons);
        e.setTimestamp(m_time += 5);
        QCoreApplication::sendEvent(m_root->windowHandle(), &e);
    }
    void drag(QPoint from, QPoint to, int steps = 10) {
        QWindow* w = m_root->windowHandle();
        QTest::touchEvent(w, m_touch).press(0, from, w);
        for (int i = 1; i <= steps; ++i)
            QTest::touchEvent(w, m_touch).move(0, from + (to - from) * i / steps, w);
        QTest::qWait(80); // sin inercia
        QTest::touchEvent(w, m_touch).release(0, to, w);
    }
    qsizetype strokes() const { return m_canvas->exportSession().pages.first().strokes.size(); }

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void init() {
        m_clicks = 0;
        m_root = std::make_unique<QWidget>();
        m_root->resize(1000, 700);
        m_canvas = new CanvasWidget(m_root.get());
        m_canvas->setGeometry(300, 0, 700, 700);
        m_canvas->newDocument();
        m_canvas->setPalmRejectionEnabled(true);
        m_canvas->setTool(ToolType::Pen);
        m_area = new QScrollArea(m_root.get());
        m_area->setGeometry(0, 0, 300, 700);
        auto* list = new QWidget;
        list->resize(280, 3000);
        m_button = new QPushButton(QStringLiteral("ok"), list);
        m_button->setGeometry(20, 100, 200, 60);
        connect(m_button, &QPushButton::clicked, this, [this] { ++m_clicks; });
        m_slider = new QSlider(Qt::Horizontal, list);
        m_slider->setGeometry(20, 300, 200, 40);
        m_area->setWidget(list);
        m_root->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_root.get()));
        auto* input = new TouchInput(m_root.get());
        m_taps.clear();
        input->onFingersTap = [this](int fingers) { m_taps.append(fingers); };
    }

    void tapClicksOnce() {
        QWindow* w = m_root->windowHandle();
        QTest::touchEvent(w, m_touch).press(0, QPoint(100, 130), w);
        QTest::touchEvent(w, m_touch).release(0, QPoint(100, 130), w);
        QCOMPARE(m_clicks, 1);
        QTest::touchEvent(w, m_touch).press(0, QPoint(100, 130), w);
        QTest::qWait(200); // un toque lento también es uno solo
        QTest::touchEvent(w, m_touch).release(0, QPoint(100, 130), w);
        QCOMPARE(m_clicks, 2);
    }

    void dragScrollsWithoutClicking() {
        drag({100, 500}, {100, 130});
        QVERIFY(m_area->verticalScrollBar()->value() > 300);
        m_area->verticalScrollBar()->setValue(0);
        // Empezando sobre el botón, ya pulsado: se suelta sin activarlo.
        QWindow* w = m_root->windowHandle();
        QTest::touchEvent(w, m_touch).press(0, QPoint(100, 130), w);
        QTest::qWait(200);
        QVERIFY(m_button->isDown());
        for (int y = 130; y > 20; y -= 10)
            QTest::touchEvent(w, m_touch).move(0, QPoint(100, y), w);
        QTest::touchEvent(w, m_touch).release(0, QPoint(100, 25), w);
        QVERIFY(!m_button->isDown());
        QCOMPARE(m_clicks, 0);
        QVERIFY(m_area->verticalScrollBar()->value() > 50);
    }

    void sidewaysMovesSlider() {
        // Igual que el mismo gesto hecho con el ratón.
        QWindow* w = m_root->windowHandle();
        const QPoint from = m_slider->mapTo(m_root.get(), QPoint(8, 20)), to = from + QPoint(150, 3);
        QTest::mousePress(w, Qt::LeftButton, {}, from);
        QTest::mouseMove(w, from + QPoint(75, 1));
        QTest::mouseMove(w, to);
        QTest::mouseRelease(w, Qt::LeftButton, {}, to);
        const int byMouse = m_slider->value();
        m_slider->setValue(0);
        drag(from, to);
        QVERIFY2(byMouse > 40 && qAbs(m_slider->value() - byMouse) < 4,
                 qPrintable(QStringLiteral("ratón %1, dedo %2").arg(byMouse).arg(m_slider->value())));
        QCOMPARE(m_area->verticalScrollBar()->value(), 0);
    }

    void fingerPansSheetWithoutInk() {
        const Viewport before = m_canvas->viewport();
        drag({600, 300}, {700, 420});
        const Viewport after = m_canvas->viewport();
        QVERIFY(qAbs(after.x - before.x - 100) < 15);
        QVERIFY(qAbs(after.y - before.y - 120) < 15);
        QCOMPARE(strokes(), 0);
    }

    void burstOfEventsDoesNotThrowTheSheet() {
        // 100 px en 200 ms según la pantalla, entregados todos de golpe.
        const Viewport before = m_canvas->viewport();
        const auto send = [&](QEvent::Type type, QEventPoint::State state, int i) {
            const QPointF pos(600.0 + i * 5.0, 300.0);
            const QEventPoint point(0, state, pos, pos);
            QTouchEvent e(type, m_touch, Qt::NoModifier, {point});
            e.setTimestamp(5000 + i * 10);
            QCoreApplication::sendEvent(m_root->windowHandle(), &e);
        };
        send(QEvent::TouchBegin, QEventPoint::Pressed, 0);
        for (int i = 1; i <= 20; ++i)
            send(QEvent::TouchUpdate, QEventPoint::Updated, i);
        send(QEvent::TouchEnd, QEventPoint::Released, 20);
        QTest::qWait(1200);
        const double moved = m_canvas->viewport().x - before.x;
        QVERIFY2(moved > 120 && moved < 240, qPrintable(QString::number(moved)));
    }

    void pinchKeepsTheSpotUnderTheFingers() {
        QWindow* w = m_root->windowHandle();
        const Viewport a = m_canvas->viewport();
        const QPointF center(350, 350); // del lienzo; en la ventana, 650
        const QPointF world((center.x() - a.x) / a.zoom, (center.y() - a.y) / a.zoom);
        QTest::touchEvent(w, m_touch).press(0, QPoint(600, 350), w).press(1, QPoint(700, 350), w);
        for (int i = 1; i <= 20; ++i)
            QTest::touchEvent(w, m_touch).move(0, QPoint(600 - i * 5, 350), w).move(1, QPoint(700 + i * 5, 350), w);
        const Viewport b = m_canvas->viewport();
        QVERIFY2(qAbs(b.zoom / a.zoom - 3.0) < 0.15, qPrintable(QString::number(b.zoom / a.zoom)));
        const QPointF now((center.x() - b.x) / b.zoom, (center.y() - b.y) / b.zoom);
        QVERIFY(qAbs(now.x() - world.x()) < 2.0 && qAbs(now.y() - world.y()) < 2.0);
        // Levantar un dedo antes que el otro no da saltos.
        QTest::touchEvent(w, m_touch).move(0, QPoint(500, 350), w).release(1, QPoint(800, 350), w);
        QTest::touchEvent(w, m_touch).move(0, QPoint(501, 350), w);
        QVERIFY(qAbs(m_canvas->viewport().x - b.x) < 5.0);
        QTest::touchEvent(w, m_touch).release(0, QPoint(501, 350), w);
        QCOMPARE(strokes(), 0);
    }

    void palmNeverMovesTheSheetWhileWriting() {
        QWindow* w = m_root->windowHandle();
        const Viewport before = m_canvas->viewport();
        QTest::touchEvent(w, m_touch).press(0, QPoint(800, 600), w); // la palma llega primero
        pen(QEvent::TabletPress, {500, 300}, Qt::LeftButton, 0.4);
        for (int i = 1; i <= 20; ++i) {
            pen(QEvent::TabletMove, {500.0 + i * 6, 300.0 + i * 2}, Qt::LeftButton, 0.4);
            QTest::touchEvent(w, m_touch).move(0, QPoint(800 + i * 3, 600 + i * 3), w);
        }
        pen(QEvent::TabletRelease, {620, 340}, Qt::NoButton, 0.0);
        QTest::touchEvent(w, m_touch).release(0, QPoint(860, 660), w);
        QTest::touchEvent(w, m_touch).press(0, QPoint(800, 600), w); // y vuelve a apoyarse enseguida
        QTest::touchEvent(w, m_touch).move(0, QPoint(850, 640), w);
        QTest::touchEvent(w, m_touch).release(0, QPoint(850, 640), w);
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().y, before.y);
        QCOMPARE(strokes(), 1);
    }

    void secondFingerUndoesFingerInk() {
        m_canvas->setPalmRejectionEnabled(false); // ahora el dedo dibuja
        drag({500, 300}, {700, 320});
        QCOMPARE(strokes(), 1);
        QWindow* w = m_root->windowHandle();
        QTest::touchEvent(w, m_touch).press(0, QPoint(500, 400), w);
        QTest::touchEvent(w, m_touch).move(0, QPoint(520, 400), w);
        QTest::touchEvent(w, m_touch).move(0, QPoint(520, 400), w).press(1, QPoint(700, 400), w);
        QTest::touchEvent(w, m_touch).move(0, QPoint(480, 400), w).move(1, QPoint(740, 400), w);
        QTest::touchEvent(w, m_touch).release(0, QPoint(480, 400), w).release(1, QPoint(740, 400), w);
        QCOMPARE(strokes(), 1);
    }

    // Dos o tres dedos que tocan y se van, con el temblor de siempre.
    void multiTouch(int fingers, QPoint slide, int gapMs = 0) {
        QWindow* w = m_root->windowHandle();
        const auto spot = [](int i) { return QPoint(500 + i * 90, 300 + i * 10); };
        QTest::touchEvent(w, m_touch).press(0, spot(0), w);
        for (int n = 1; n < fingers; ++n) {
            auto e = QTest::touchEvent(w, m_touch);
            for (int i = 0; i < n; ++i)
                e.move(i, spot(i), w);
            e.press(n, spot(n), w);
        }
        QTest::qWait(gapMs);
        {
            auto e = QTest::touchEvent(w, m_touch);
            for (int i = 0; i < fingers; ++i)
                e.move(i, spot(i) + slide * (i % 2 ? 1 : -1), w);
        }
        auto e = QTest::touchEvent(w, m_touch);
        for (int i = 0; i < fingers; ++i)
            e.release(i, spot(i) + slide * (i % 2 ? 1 : -1), w);
    }

    void tapsWithTwoAndThreeFingers() {
        const Viewport before = m_canvas->viewport();
        for (const ToolType tool : {ToolType::Pen, ToolType::Fill, ToolType::Text, ToolType::Select}) {
            m_canvas->setTool(tool);
            m_taps.clear();
            multiTouch(2, {3, 0});
            multiTouch(3, {2, 1});
            QCOMPARE(m_taps, (QVector<int>{2, 3}));
            QVERIFY(!m_canvas->isInlineTextEditing()); // el primer dedo no hizo nada por su cuenta
        }
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().zoom, before.zoom);
        QCOMPARE(strokes(), 0);
    }

    void holdingAFingerOpensTheMenu() {
        QSignalSpy menu(m_canvas, &CanvasWidget::contextMenuRequested);
        QWindow* w = m_root->windowHandle();
        QTest::touchEvent(w, m_touch).press(0, QPoint(600, 300), w);
        QTest::qWait(700);
        QTest::touchEvent(w, m_touch).release(0, QPoint(600, 300), w);
        QCOMPARE(menu.count(), 1);
        drag({600, 300}, {700, 300}); // arrastrar no lo abre
        QCOMPARE(menu.count(), 1);

        // Una carpeta o una etiqueta: su menú una vez, y no se abre al soltar.
        m_button->setProperty("longPressMenu", true);
        m_button->setContextMenuPolicy(Qt::CustomContextMenu);
        QSignalSpy cardMenu(m_button, &QWidget::customContextMenuRequested);
        QTest::touchEvent(w, m_touch).press(0, QPoint(100, 130), w);
        QTest::qWait(700);
        QTest::touchEvent(w, m_touch).release(0, QPoint(100, 130), w);
        QCOMPARE(cardMenu.count(), 1);
        QCOMPARE(m_clicks, 0);
    }

    void otherGesturesAreNotTaps() {
        multiTouch(1, {2, 0});
        multiTouch(4, {2, 0});
        multiTouch(2, {40, 0}); // pellizco
        pen(QEvent::TabletMove, {500, 300}, Qt::NoButton, 0.0); // el lápiz ronda: es la mano
        multiTouch(2, {2, 0});
        QVERIFY(m_taps.isEmpty());
    }

    void twoFingerPanAndPinchWorkInSelectTool() {
        m_canvas->setTool(ToolType::Select);
        const Viewport before = m_canvas->viewport();
        QWindow* w = m_root->windowHandle();
        // Two fingers placed immediately with no qWait (Mode::Waiting).
        QTest::touchEvent(w, m_touch).press(0, QPoint(580, 340), w).press(1, QPoint(680, 340), w);
        for (int i = 1; i <= 12; ++i) {
            QTest::touchEvent(w, m_touch)
                .move(0, QPoint(580 - i * 4 + i * 3, 340 + i * 2), w)
                .move(1, QPoint(680 + i * 4 + i * 3, 340 + i * 2), w);
        }
        QTest::touchEvent(w, m_touch)
            .release(0, QPoint(568, 364), w)
            .release(1, QPoint(764, 364), w);
        const Viewport after = m_canvas->viewport();
        QVERIFY2(after.zoom > before.zoom * 1.1,
                 qPrintable(QString("Expected zoom > %1, got %2").arg(before.zoom * 1.1).arg(after.zoom)));
        QVERIFY2(std::abs(after.x - before.x) > 5.0 || std::abs(after.y - before.y) > 5.0,
                 qPrintable(QString("Expected pan delta, got dx=%1 dy=%2").arg(after.x - before.x).arg(after.y - before.y)));
    }

    void hoveringPenBlocksPalmScrollAndPinch() {
        QWindow* w = m_root->windowHandle();
        pen(QEvent::TabletMove, {500, 300}, Qt::NoButton, 0.0);
        for (const ToolType tool : {ToolType::Pen, ToolType::Select}) {
            m_canvas->setTool(tool);
            const Viewport before = m_canvas->viewport();
            drag({600, 300}, {700, 420});
            QCOMPARE(m_canvas->viewport().x, before.x);
            QCOMPARE(m_canvas->viewport().y, before.y);
            QTest::touchEvent(w, m_touch).press(0, QPoint(580, 340), w).press(1, QPoint(680, 340), w);
            for (int i = 1; i <= 10; ++i) {
                QTest::touchEvent(w, m_touch)
                    .move(0, QPoint(580 - i * 4, 340 + i * 2), w)
                    .move(1, QPoint(680 + i * 4, 340 + i * 2), w);
            }
            QTest::touchEvent(w, m_touch).release(0, QPoint(540, 360), w).release(1, QPoint(720, 360), w);
            QCOMPARE(m_canvas->viewport().x, before.x);
            QCOMPARE(m_canvas->viewport().y, before.y);
            QCOMPARE(m_canvas->viewport().zoom, before.zoom);
        }
        static const QPointingDevice dev(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus,
                                         QPointingDevice::PointerType::Pen,
                                         QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent leave(QEvent::TabletLeaveProximity, &dev, {500, 300}, {500, 300},
                           0.0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        leave.setTimestamp(m_time += 5);
        QCoreApplication::sendEvent(w, &leave);
        QTest::qWait(600);

        m_canvas->setTool(ToolType::Pen);
        const Viewport beforePan = m_canvas->viewport();
        drag({600, 300}, {700, 420});
        QVERIFY(std::abs(m_canvas->viewport().x - beforePan.x - 100.0) < 15.0);

        m_canvas->setTool(ToolType::Select);
        const Viewport beforePinch = m_canvas->viewport();
        QTest::touchEvent(w, m_touch).press(0, QPoint(580, 340), w).press(1, QPoint(680, 340), w);
        for (int i = 1; i <= 10; ++i) {
            QTest::touchEvent(w, m_touch)
                .move(0, QPoint(580 - i * 4, 340 + i * 2), w)
                .move(1, QPoint(680 + i * 4, 340 + i * 2), w);
        }
        QTest::touchEvent(w, m_touch).release(0, QPoint(540, 360), w).release(1, QPoint(720, 360), w);
        QVERIFY(m_canvas->viewport().zoom > beforePinch.zoom * 1.1);
    }

    void palmBeforeHoverIsRolledBack() {
        QWindow* w = m_root->windowHandle();
        const Viewport before = m_canvas->viewport();
        QTest::touchEvent(w, m_touch).press(0, QPoint(700, 400), w);
        QTest::touchEvent(w, m_touch).move(0, QPoint(725, 400), w);
        pen(QEvent::TabletMove, {500, 300}, Qt::NoButton, 0.0);
        pen(QEvent::TabletPress, {500, 300}, Qt::LeftButton, 0.4);
        for (int i = 1; i <= 8; ++i)
            pen(QEvent::TabletMove, {500.0 + i * 6, 300.0 + i * 2}, Qt::LeftButton, 0.4);
        pen(QEvent::TabletRelease, {548, 316}, Qt::NoButton, 0.0);
        QTest::touchEvent(w, m_touch).release(0, QPoint(735, 405), w);
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().y, before.y);
        QCOMPARE(m_canvas->viewport().zoom, before.zoom);
        QCOMPARE(strokes(), 1);
    }

    void hoveringPenStillAllowsButtonTap() {
        QWindow* w = m_root->windowHandle();
        pen(QEvent::TabletMove, {500, 300}, Qt::NoButton, 0.0);
        QTest::touchEvent(w, m_touch).press(0, QPoint(100, 130), w);
        QTest::touchEvent(w, m_touch).release(0, QPoint(100, 130), w);
        QCOMPARE(m_clicks, 1);
    }

    void leaveProximityOnAppUnblocksPinchQuickly() {
        QWindow* w = m_root->windowHandle();
        pen(QEvent::TabletMove, {500, 300}, Qt::NoButton, 0.0);
        const Viewport blockedBefore = m_canvas->viewport();
        drag({600, 300}, {700, 420});
        QCOMPARE(m_canvas->viewport().x, blockedBefore.x);
        QCOMPARE(m_canvas->viewport().y, blockedBefore.y);

        static const QPointingDevice dev(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus,
                                         QPointingDevice::PointerType::Pen,
                                         QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent leave(QEvent::TabletLeaveProximity, &dev, {500, 300}, {500, 300},
                           0.0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        leave.setTimestamp(m_time += 5);
        QCoreApplication::sendEvent(QCoreApplication::instance(), &leave);
        QTest::qWait(300);

        const Viewport beforePan = m_canvas->viewport();
        drag({600, 300}, {700, 420});
        QVERIFY(std::abs(m_canvas->viewport().x - beforePan.x - 100.0) < 15.0);

        const Viewport beforePinch = m_canvas->viewport();
        QTest::touchEvent(w, m_touch).press(0, QPoint(580, 340), w).press(1, QPoint(680, 340), w);
        for (int i = 1; i <= 10; ++i) {
            QTest::touchEvent(w, m_touch)
                .move(0, QPoint(580 - i * 4, 340 + i * 2), w)
                .move(1, QPoint(680 + i * 4, 340 + i * 2), w);
        }
        QTest::touchEvent(w, m_touch).release(0, QPoint(540, 360), w).release(1, QPoint(720, 360), w);
        QVERIFY(m_canvas->viewport().zoom > beforePinch.zoom * 1.1);
    }

    void cleanup() { m_root.reset(); }
};

QTEST_MAIN(TestTouchInput)
#include "test_touch_input.moc"
