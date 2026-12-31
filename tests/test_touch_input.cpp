// Dedos sobre la app: qué desplaza, qué pulsa y qué se ignora por ser la palma.
#include "ui/CanvasWidget.h"
#include "ui/CanvasWidgetInternal.h"
#include "ui/TouchInput.h"
#include "engine/GeometryEngine.h"
#include "engine/TextEngine.h"

#include <QFocusEvent>
#include <QInputMethodEvent>
#include <QPointingDevice>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSlider>
#include <QStandardPaths>
#include <QTabletEvent>
#include <QTest>
#include <QVBoxLayout>
#include <QWheelEvent>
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
    void leavePen() {
        static const QPointingDevice device(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent leave(QEvent::TabletLeaveProximity, &device, {500, 300}, {500, 300},
                           0.0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        leave.setTimestamp(m_time += 5);
        QCoreApplication::sendEvent(m_root->windowHandle(), &leave);
        QTest::qWait(600);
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

    // En la tableta la hoja se queda donde la deja el dedo, y el zoom solo entra a propósito.
    void tabletSheetStaysCalm() {
        qputenv("FINILY_TABLET", "1");
        const auto pc = qScopeGuard([] { qunsetenv("FINILY_TABLET"); });
        QWindow* w = m_root->windowHandle();
        const auto send = [&](QEvent::Type type, const QList<QPointF>& at, int lifted = -1) {
            QList<QEventPoint> points;
            for (int i = 0; i < at.size(); ++i) {
                const auto state = type == QEvent::TouchBegin ? QEventPoint::Pressed
                    : type == QEvent::TouchEnd || i == lifted ? QEventPoint::Released : QEventPoint::Updated;
                points.append(QEventPoint(i, state, at[i], w->mapToGlobal(at[i])));
            }
            QTouchEvent e(type, m_touch, Qt::NoModifier, points);
            e.setTimestamp(m_time += 10);
            QCoreApplication::sendEvent(w, &e);
        };
        // Lo que la hoja sigue sola tras arrastrar a esa velocidad (px cada 10 ms).
        const auto glide = [&](double step) {
            m_canvas->setViewport({0, 0, 1});
            send(QEvent::TouchBegin, {{600, 200}});
            for (int i = 1; i <= 20; ++i)
                send(QEvent::TouchUpdate, {{600, 200 + i * step}});
            const double held = m_canvas->viewport().y;
            send(QEvent::TouchEnd, {{600, 200 + 20 * step}});
            QTest::qWait(900);
            return m_canvas->viewport().y - held;
        };
        QCOMPARE(glide(2), 0.0);
        const double gentle = glide(4), thrown = glide(20);
        QVERIFY2(gentle > 5 && gentle < 60, qPrintable(QString::number(gentle)));
        QVERIFY2(thrown > 250 && thrown < 480, qPrintable(QString::number(thrown)));

        // Dos dedos que arrastran abriéndose un poco: se mueve, no cambia de tamaño.
        m_canvas->setViewport({0, 0, 1});
        send(QEvent::TouchBegin, {{550, 200}, {750, 200}});
        for (int i = 1; i <= 10; ++i)
            send(QEvent::TouchUpdate, {{550 - i * 0.8, 200 + i * 10.0}, {750 + i * 0.8, 200 + i * 10.0}});
        QCOMPARE(m_canvas->viewport().zoom, 1.0);
        QCOMPARE(m_canvas->viewport().y, 100.0);
        // Abrirlos de verdad sí amplía, y al levantar uno el otro no corre la hoja ni la lanza.
        for (int i = 1; i <= 10; ++i)
            send(QEvent::TouchUpdate, {{542 - i * 10.0, 300}, {758 + i * 10.0, 300}});
        const double zoom = m_canvas->viewport().zoom; // los dedos se abren casi al doble
        QVERIFY2(zoom > 1.3 && zoom < 1.6, qPrintable(QString::number(zoom)));
        send(QEvent::TouchUpdate, {{442, 300}, {858, 300}}, 1);
        const Viewport left = m_canvas->viewport();
        send(QEvent::TouchUpdate, {{442, 304}});
        send(QEvent::TouchUpdate, {{442, 308}});
        QVERIFY(m_canvas->viewport() == left);
        for (int i = 1; i <= 10; ++i)
            send(QEvent::TouchUpdate, {{442, 308 + i * 20.0}});
        const Viewport dragged = m_canvas->viewport();
        QVERIFY(dragged.y > left.y + 100);
        send(QEvent::TouchEnd, {{442, 508}});
        QTest::qWait(200);
        QVERIFY(m_canvas->viewport() == dragged);
    }

    // Arrastrar la hoja de lado pasa de página en la tableta; en el PC no.
    void tabletSwipeTurnsThePage() {
        const auto board = qScopeGuard([this] {
            qunsetenv("FINILY_TABLET");
            m_canvas->setPageFormat(PageFormat::Infinite);
            m_canvas->newDocument();
        });
        const auto page = [this] { return m_canvas->currentPageIndex(); };
        m_canvas->setPageFormat(PageFormat::Slide16x9);
        m_canvas->addPage();
        m_canvas->goToPage(0);
        drag({900, 300}, {500, 300});
        QTest::qWait(400);
        QCOMPARE(page(), 0);

        qputenv("FINILY_TABLET", "1");
        m_canvas->goToPage(1);
        m_canvas->goToPage(0); // con los márgenes de la tableta
        const Viewport whole = m_canvas->viewport();
        drag({900, 300}, {500, 310});
        QTRY_COMPARE(page(), 1);
        drag({900, 300}, {500, 300}); // no hay más: vuelve sola
        QTest::qWait(400);
        QCOMPARE(page(), 1);
        drag({500, 300}, {560, 300}); // corto y parado: se queda
        QTest::qWait(400);
        QCOMPARE(page(), 1);
        drag({500, 300}, {900, 300});
        QTRY_COMPARE(page(), 0);
        QVERIFY(m_canvas->viewport() == whole);

        // Escribir antes de que acabe de llegar: la tinta va en la página nueva.
        drag({900, 300}, {500, 300});
        QCOMPARE(page(), 0);
        pen(QEvent::TabletPress, {600, 300}, Qt::LeftButton, 0.5);
        QCOMPARE(page(), 1);
        for (int i = 1; i <= 10; ++i)
            pen(QEvent::TabletMove, {600.0 + i * 10, 300}, Qt::LeftButton, 0.5);
        pen(QEvent::TabletRelease, {700, 300}, Qt::NoButton, 0.0);
        const auto pages = m_canvas->exportSession().pages;
        QCOMPARE(pages[0].strokes.size(), 0);
        QCOMPARE(pages[1].strokes.size(), 1);
        pen(QEvent::TabletLeaveProximity, {700, 300}, Qt::NoButton, 0.0);
        QTest::qWait(400);

        // Ampliada, el dedo recorre la hoja y solo pasa si ya está en el borde.
        m_canvas->goToPage(0);
        m_canvas->zoomByFactor(3.0, {350, 350});
        const double x = m_canvas->viewport().x;
        drag({900, 300}, {600, 300});
        QTest::qWait(400);
        QCOMPARE(page(), 0);
        QVERIFY(m_canvas->viewport().x < x - 100);
    }

    // Por mucho que se cierren los dedos, la hoja nunca queda más pequeña que entera en pantalla.
    void tabletPinchStopsAtTheWholeSheet() {
        QWindow* w = m_root->windowHandle();
        const auto squeeze = [&] {
            QTest::touchEvent(w, m_touch).press(0, QPoint(350, 350), w).press(1, QPoint(950, 350), w);
            for (int i = 1; i <= 28; ++i)
                QTest::touchEvent(w, m_touch).move(0, QPoint(350 + i * 10, 350), w).move(1, QPoint(950 - i * 10, 350), w);
            QTest::touchEvent(w, m_touch).release(0, QPoint(630, 350), w).release(1, QPoint(670, 350), w);
        };
        // El formato se recuerda para el próximo documento: las demás pruebas lo esperan sin hoja.
        const auto board = qScopeGuard([this] { m_canvas->setPageFormat(PageFormat::Infinite); m_canvas->newDocument(); });
        for (const PageFormat format : {PageFormat::Slide16x9, PageFormat::A4}) {
            qputenv("FINILY_TABLET", "1");
            const auto pc = qScopeGuard([] { qunsetenv("FINILY_TABLET"); });
            m_canvas->setPageFormat(format);
            const QRectF sheet = sheetRectForPageFormat(format);
            const auto [side, top, bottom] = sheetMargins();
            m_canvas->setViewport({0, 0, 1.5});
            squeeze();
            squeeze();
            const Viewport vp = m_canvas->viewport();
            const double gapX = m_canvas->width() - side * 2 - sheet.width() * vp.zoom;
            const double gapY = m_canvas->height() - top - bottom - sheet.height() * vp.zoom;
            QVERIFY2(gapX > -1 && gapY > -1 && std::min(gapX, gapY) < 1,
                     qPrintable(QStringLiteral("%1 %2").arg(gapX).arg(gapY)));
            m_canvas->zoomByFactor(0.5, {350, 350});
            QCOMPARE(m_canvas->viewport().zoom, vp.zoom);
        }
        // En PC, una hoja finita se detiene en el 90% de verse entera (pulido-tienda);
        // la pizarra infinita sigue alejando hasta el 20%.
        const QRectF a4 = sheetRectForPageFormat(PageFormat::A4);
        const auto [pcSide, pcTop, pcBottom] = sheetMargins();
        const double pcWhole = std::min((m_canvas->width() - pcSide * 2.0) / a4.width(),
                                        (m_canvas->height() - pcTop - pcBottom) / a4.height());
        m_canvas->zoomByFactor(0.01, {350, 350});
        QCOMPARE(m_canvas->viewport().zoom, std::clamp(pcWhole * 0.9, 0.2, 1.0));
        m_canvas->setPageFormat(PageFormat::Infinite);
        m_canvas->zoomByFactor(0.01, {350, 350});
        QCOMPARE(m_canvas->viewport().zoom, 0.2);
    }

    void pinchCombinesPanAndZoomAndSettlesOnce() {
        QWindow* w = m_root->windowHandle();
        m_canvas->setViewport({0, 0, 1});
        m_canvas->grab();
        const auto before = m_canvas->staticCacheRebuilds();
        QSignalSpy changed(m_canvas, &CanvasWidget::viewportChanged);
        // Coordenadas de escena explícitas: el marco de la ventana offscreen añade
        // dos píxeles a las coordenadas globales que genera QTest::touchEvent.
        auto send = [&](QEvent::Type type, QEventPoint::State state, QPointF a, QPointF b) {
            QTouchEvent event(type, m_touch, Qt::NoModifier,
                              {QEventPoint(0, state, a, w->mapToGlobal(a)),
                               QEventPoint(1, state, b, w->mapToGlobal(b))});
            event.setTimestamp(m_time += 20);
            QCoreApplication::sendEvent(w, &event);
        };
        send(QEvent::TouchBegin, QEventPoint::Pressed, {550, 350}, {750, 350});
        send(QEvent::TouchUpdate, QEventPoint::Updated, {455, 370}, {905, 370});
        const auto vp = m_canvas->viewport();
        QCOMPARE(vp.zoom, 2.25);
        QCOMPARE(vp.x + 350 * vp.zoom, 380.0);
        QCOMPARE(vp.y + 350 * vp.zoom, 370.0);
        QTest::qWait(160); // incluso si los dedos se paran más que el temporizador de la rueda
        m_canvas->grab();
        QCOMPARE(m_canvas->staticCacheRebuilds(), before);
        QCOMPARE(changed.count(), 0);
        send(QEvent::TouchEnd, QEventPoint::Released, {455, 370}, {905, 370});
        m_canvas->grab();
        QCOMPARE(m_canvas->staticCacheRebuilds(), before + 1);
        QCOMPARE(changed.count(), 1);
    }

    void pinchCancelRestoresWheelAndLockedPan() {
        QWindow* w = m_root->windowHandle();
        m_canvas->setViewport({0, 0, 1});
        m_canvas->setZoomLocked(true);
        QSignalSpy blocked(m_canvas, &CanvasWidget::zoomBlocked);
        QTest::touchEvent(w, m_touch).press(0, {550, 350}, w).press(1, {750, 350}, w);
        QTest::touchEvent(w, m_touch).move(0, {510, 365}, w).move(1, {810, 365}, w);
        QCOMPARE(m_canvas->viewport().zoom, 1.0);
        QCOMPARE(m_canvas->viewport().x, 10.0);
        QCOMPARE(m_canvas->viewport().y, 15.0);
        QTouchEvent cancel(QEvent::TouchCancel, m_touch);
        QCoreApplication::sendEvent(w, &cancel);
        QCOMPARE(blocked.count(), 1);
        m_canvas->setZoomLocked(false);
        m_canvas->zoomByFactor(2, {});
        QCOMPARE(m_canvas->viewport().zoom, 2.0);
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
        for (const ToolType tool : {ToolType::Pen, ToolType::Fill, ToolType::Text, ToolType::Select, ToolType::Lasso}) {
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

    void inlineTextEditorSurvivesMicroDragAndTabletTapAndDismissesCleanly() {
        QWindow* w = m_root->windowHandle();
        m_canvas->setTool(ToolType::Text);
        const Viewport before = m_canvas->viewport();

        // Toque con stylus abre el editor; el release pasa a CanvasWidget sin dejar el lápiz "pegado".
        pen(QEvent::TabletPress, {500, 250}, Qt::LeftButton, 0.5);
        pen(QEvent::TabletRelease, {500, 250}, Qt::NoButton, 0.0);
        QVERIFY(m_canvas->isInlineTextEditing());

        QPlainTextEdit* editor = nullptr;
        for (auto* e : m_canvas->findChildren<QPlainTextEdit*>()) {
            if (e->isVisible())
                editor = e;
        }
        QVERIFY(editor);
        editor->insertPlainText(QStringLiteral("hola tableta"));

        // Wheel dentro del editor no debe cerrarlo.
        QWheelEvent wheel(QPointF(10, 10), editor->mapToGlobal(QPointF(10, 10)),
                          QPoint(0, -40), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(editor, &wheel);
        QVERIFY(m_canvas->isInlineTextEditing());

        // Salir de proximidad del lápiz y arrastrar el dedo dentro del editor no debe mover la hoja ni cerrarlo.
        static const QPointingDevice dev(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus,
                                         QPointingDevice::PointerType::Pen,
                                         QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent leave(QEvent::TabletLeaveProximity, &dev, {500, 250}, {500, 250},
                           0.0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        leave.setTimestamp(m_time += 5);
        QCoreApplication::sendEvent(w, &leave);
        QTest::qWait(180);

        const QPoint inEditor = editor->mapTo(m_root.get(), QPoint(24, editor->height() / 2));
        QTest::touchEvent(w, m_touch).press(0, inEditor, w);
        QTest::touchEvent(w, m_touch).move(0, inEditor + QPoint(28, 0), w);
        QTest::touchEvent(w, m_touch).release(0, inEditor + QPoint(28, 0), w);
        QVERIFY(m_canvas->isInlineTextEditing());
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().y, before.y);

        // Tocar fuera cierra limpiamente y guarda el texto.
        QTest::mouseClick(m_canvas, Qt::LeftButton, {}, QPoint(500, 560));
        QVERIFY(!m_canvas->isInlineTextEditing());
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 1);
        QCOMPARE(m_canvas->pageDataAt(0)->texts.first().text, QStringLiteral("hola tableta"));
    }

    void fastStylusLeaveUnblocksTwoFingerPinch() {
        QWindow* w = m_root->windowHandle();
        m_canvas->setTool(ToolType::Pen);
        pen(QEvent::TabletPress, {520, 280}, Qt::LeftButton, 0.5);
        pen(QEvent::TabletMove, {560, 290}, Qt::LeftButton, 0.5);
        pen(QEvent::TabletRelease, {560, 290}, Qt::NoButton, 0.0);

        static const QPointingDevice dev(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus,
                                         QPointingDevice::PointerType::Pen,
                                         QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent leave(QEvent::TabletLeaveProximity, &dev, {560, 290}, {560, 290},
                           0.0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        leave.setTimestamp(m_time += 5);
        QCoreApplication::sendEvent(w, &leave);

        // 165 ms: menor al cooldown antiguo (280 ms) pero mayor al nuevo post-leave (140 ms).
        QTest::qWait(165);
        const Viewport before = m_canvas->viewport();
        QTest::touchEvent(w, m_touch).press(0, QPoint(580, 340), w).press(1, QPoint(680, 340), w);
        for (int i = 1; i <= 10; ++i) {
            QTest::touchEvent(w, m_touch)
                .move(0, QPoint(580 - i * 4, 340), w)
                .move(1, QPoint(680 + i * 4, 340), w);
        }
        QTest::touchEvent(w, m_touch)
            .release(0, QPoint(540, 340), w)
            .release(1, QPoint(720, 340), w);
        QVERIFY2(m_canvas->viewport().zoom > before.zoom * 1.1,
                 qPrintable(QStringLiteral("Expected zoom > %1, got %2")
                                .arg(before.zoom * 1.1).arg(m_canvas->viewport().zoom)));
    }

    void wordEraseOnCanvasSupportsUndoRedoAndAreaMode() {
        m_canvas->setViewport({0, 0, 1});
        m_canvas->setTool(ToolType::Text);
        QTest::mouseClick(m_canvas, Qt::LeftButton, {}, QPoint(120, 200));
        QPlainTextEdit* editor = nullptr;
        for (auto* e : m_canvas->findChildren<QPlainTextEdit*>()) {
            if (e->isVisible())
                editor = e;
        }
        QVERIFY(editor);
        editor->insertPlainText(QStringLiteral("hola mundo adios"));
        m_canvas->setTool(ToolType::Eraser);
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 1);
        const QRectF bounds = m_canvas->pageDataAt(0)->texts.first().bounds;
        const QPoint mid = bounds.center().toPoint();
        m_canvas->setEraserSize(10.0);

        auto joinedTexts = [this]() {
            QStringList out;
            for (const auto& t : m_canvas->pageDataAt(0)->texts)
                out.append(t.text);
            return out.join(QLatin1Char('|'));
        };

        // Modo Stroke: borra solo "mundo" y soporta Undo/Redo.
        m_canvas->setEraserMode(EraserMode::Stroke);
        QTest::mouseClick(m_canvas, Qt::LeftButton, {}, mid);
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 2);
        QVERIFY(joinedTexts().contains(QStringLiteral("hola")));
        QVERIFY(joinedTexts().contains(QStringLiteral("adios")));
        QVERIFY(!joinedTexts().contains(QStringLiteral("mundo")));
        m_canvas->undo();
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 1);
        QCOMPARE(m_canvas->pageDataAt(0)->texts.first().text, QStringLiteral("hola mundo adios"));
        m_canvas->redo();
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 2);
        m_canvas->undo();

        // Modo Partial: mismo comportamiento por palabra con Undo/Redo.
        m_canvas->setEraserMode(EraserMode::Partial);
        QTest::mouseClick(m_canvas, Qt::LeftButton, {}, mid);
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 2);
        QVERIFY(!joinedTexts().contains(QStringLiteral("mundo")));
        m_canvas->undo();
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 1);

        // Modo Area: borra el bloque completo dentro del lazo.
        m_canvas->setEraserMode(EraserMode::Area);
        const QRectF b = bounds.adjusted(-20, -20, 20, 20);
        QTest::mousePress(m_canvas, Qt::LeftButton, {}, b.topLeft().toPoint());
        QTest::mouseMove(m_canvas, b.topRight().toPoint());
        QTest::mouseMove(m_canvas, b.bottomRight().toPoint());
        QTest::mouseMove(m_canvas, b.bottomLeft().toPoint());
        QTest::mouseRelease(m_canvas, Qt::LeftButton, {}, b.topLeft().toPoint());
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 0);
        m_canvas->undo();
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 1);
    }

    void fingerSelectionInLassoWithPalmRejection() {
        QWindow* w = m_root->windowHandle();
        auto toWin = [this](const QPointF& canvasPos) {
            return m_canvas->mapTo(m_root.get(), canvasPos.toPoint());
        };
        auto tapAt = [&](const QPointF& canvasPos) {
            const QPoint p = toWin(canvasPos);
            QTest::touchEvent(w, m_touch).press(0, p, w);
            QTest::touchEvent(w, m_touch).release(0, p, w);
        };
        auto fingerDrag = [&](const QPointF& from, const QPointF& to, int steps = 10) {
            const QPoint a = toWin(from);
            const QPoint b = toWin(to);
            QTest::touchEvent(w, m_touch).press(0, a, w);
            for (int i = 1; i <= steps; ++i)
                QTest::touchEvent(w, m_touch).move(0, a + (b - a) * i / steps, w);
            QTest::qWait(80);
            QTest::touchEvent(w, m_touch).release(0, b, w);
        };

        NotebookSession session = m_canvas->exportSession();
        PageData& page = session.pages[0];
        Stroke s;
        s.id = QStringLiteral("stroke-1");
        s.points = {{100, 120, 0.5, 1}, {220, 120, 0.5, 2}};
        s.bounds = QRectF(100, 120, 120, 1).adjusted(-4, -4, 4, 4);
        page.strokes.append(s);

        ShapeItem rect;
        rect.id = QStringLiteral("shape-1");
        rect.kind = ShapeKind::Rectangle;
        rect.vertices = {{100, 220}, {220, 300}};
        rect.bounds = computeShapeBounds(rect);
        page.shapes.append(rect);

        TextItem txt;
        txt.id = QStringLiteral("text-1");
        txt.pos = QPointF(100, 380);
        txt.text = QStringLiteral("Nota tactil");
        txt.fontSize = 24.0;
        txt.bounds = computeTextWorldBounds(txt);
        page.texts.append(txt);

        m_canvas->importSession(session);
        m_canvas->setViewport({0, 0, 1.0});
        m_canvas->setPalmRejectionEnabled(true);
        m_canvas->setTool(ToolType::Lasso);
        const Viewport before = m_canvas->viewport();

        // 1) Toque con un dedo selecciona trazo sin mover la hoja.
        tapAt({160, 120});
        QVERIFY(m_canvas->hasLassoSelection());
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().y, before.y);

        // 2) Toque dentro de figura la selecciona; arrastrar la mueve y el tirador la redimensiona.
        tapAt({160, 260});
        QVERIFY(m_canvas->hasSelectedShape());
        const QRectF shapeBefore = m_canvas->pageDataAt(0)->shapes.first().bounds;
        fingerDrag({160, 260}, {220, 260});
        const QRectF shapeMoved = m_canvas->pageDataAt(0)->shapes.first().bounds;
        QVERIFY2(shapeMoved.left() > shapeBefore.left() + 40.0,
                 qPrintable(QStringLiteral("left before=%1 after=%2").arg(shapeBefore.left()).arg(shapeMoved.left())));
        const QPointF corner = m_canvas->pageDataAt(0)->shapes.first().vertices[1];
        fingerDrag(corner, corner + QPointF(50, 35));
        const QRectF shapeResized = m_canvas->pageDataAt(0)->shapes.first().bounds;
        QVERIFY2(shapeResized.width() > shapeMoved.width() + 30.0,
                 qPrintable(QStringLiteral("width before=%1 after=%2").arg(shapeMoved.width()).arg(shapeResized.width())));

        // 3) Toque sobre texto lo selecciona; arrastrar esquina lo escala sin abrir nuevo lazo.
        const QRectF textRect = m_canvas->pageDataAt(0)->texts.first().bounds;
        tapAt(textRect.center());
        QVERIFY(m_canvas->hasSelectedText());
        const QPolygonF textQuad = textOrientedQuad(m_canvas->pageDataAt(0)->texts.first());
        const double fontBefore = m_canvas->pageDataAt(0)->texts.first().fontSize;
        fingerDrag(textQuad[2], textQuad[2] + QPointF(45, 25));
        QVERIFY2(m_canvas->pageDataAt(0)->texts.first().fontSize > fontBefore + 1.0,
                 qPrintable(QStringLiteral("fontSize before=%1 after=%2")
                                .arg(fontBefore).arg(m_canvas->pageDataAt(0)->texts.first().fontSize)));

        // 4) Con rechazo de palma activo, arrastrar 1 dedo en vacío mueve la hoja y NO crea lazo de área.
        tapAt({560, 560}); // limpiar selección
        const QPointF tCenter = m_canvas->pageDataAt(0)->texts.first().bounds.center();
        const QVector<QPointF> loop = {
            {60, 80}, {460, 80}, {460, tCenter.y() + 60}, {60, tCenter.y() + 60}, {60, 80}
        };
        QTest::touchEvent(w, m_touch).press(0, toWin(loop.first()), w);
        for (int i = 1; i < loop.size(); ++i) {
            const QPoint a = toWin(loop[i - 1]);
            const QPoint b = toWin(loop[i]);
            for (int k = 1; k <= 4; ++k)
                QTest::touchEvent(w, m_touch).move(0, a + (b - a) * k / 4, w);
        }
        QTest::qWait(80);
        QTest::touchEvent(w, m_touch).release(0, toWin(loop.last()), w);
        QVERIFY(!m_canvas->hasLassoSelection());

        // Con lápiz (QTabletEvent), el lazo sí encierra trazo + texto sin hacer pan.
        m_canvas->setViewport(before);
        pen(QEvent::TabletPress, toWin(loop.first()), Qt::LeftButton, 0.6);
        for (int i = 1; i < loop.size(); ++i) {
            const QPointF a = toWin(loop[i - 1]);
            const QPointF b = toWin(loop[i]);
            for (int k = 1; k <= 4; ++k)
                pen(QEvent::TabletMove, a + (b - a) * k / 4.0, Qt::LeftButton, 0.6);
        }
        pen(QEvent::TabletRelease, toWin(loop.last()), Qt::NoButton, 0.0);
        leavePen();
        QVERIFY(m_canvas->hasLassoSelection());
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().y, before.y);

        // Arrastrar dentro del marco mueve la selección.
        const double strokeBeforeX = m_canvas->pageDataAt(0)->strokes.first().points.first().x;
        fingerDrag({160, 120}, {210, 140});
        const double strokeAfterX = m_canvas->pageDataAt(0)->strokes.first().points.first().x;
        QVERIFY(strokeAfterX > strokeBeforeX + 30.0);

        // 5) Pellizco con 2 dedos sigue haciendo zoom y pan en Lazo.
        const Viewport pinchBefore = m_canvas->viewport();
        QTest::touchEvent(w, m_touch).press(0, QPoint(580, 340), w).press(1, QPoint(680, 340), w);
        for (int i = 1; i <= 12; ++i) {
            QTest::touchEvent(w, m_touch)
                .move(0, QPoint(580 - i * 4 + i * 3, 340 + i * 2), w)
                .move(1, QPoint(680 + i * 4 + i * 3, 340 + i * 2), w);
        }
        QTest::touchEvent(w, m_touch).release(0, QPoint(568, 364), w).release(1, QPoint(764, 364), w);
        QVERIFY(m_canvas->viewport().zoom > pinchBefore.zoom * 1.1);
    }

    void fingerSelectionInSelectWithPalmRejection() {
        QWindow* w = m_root->windowHandle();
        auto toWin = [this](const QPointF& canvasPos) {
            return m_canvas->mapTo(m_root.get(), canvasPos.toPoint());
        };
        auto tapAt = [&](const QPointF& canvasPos) {
            const QPoint p = toWin(canvasPos);
            QTest::touchEvent(w, m_touch).press(0, p, w);
            QTest::touchEvent(w, m_touch).release(0, p, w);
        };
        auto fingerDrag = [&](const QPointF& from, const QPointF& to, int steps = 10) {
            const QPoint a = toWin(from);
            const QPoint b = toWin(to);
            QTest::touchEvent(w, m_touch).press(0, a, w);
            for (int i = 1; i <= steps; ++i)
                QTest::touchEvent(w, m_touch).move(0, a + (b - a) * i / steps, w);
            QTest::qWait(80);
            QTest::touchEvent(w, m_touch).release(0, b, w);
        };

        NotebookSession session = m_canvas->exportSession();
        PageData& page = session.pages[0];

        Stroke s;
        s.id = QStringLiteral("sel-stroke");
        s.points = {{100, 100, 0.5, 1}, {220, 100, 0.5, 2}};
        s.bounds = QRectF(100, 100, 120, 1).adjusted(-4, -4, 4, 4);
        page.strokes.append(s);

        ShapeItem rect;
        rect.id = QStringLiteral("sel-shape");
        rect.kind = ShapeKind::Rectangle;
        rect.vertices = {{100, 180}, {220, 260}};
        rect.bounds = computeShapeBounds(rect);
        page.shapes.append(rect);

        TextItem txt;
        txt.id = QStringLiteral("sel-text");
        txt.pos = QPointF(100, 320);
        txt.text = QStringLiteral("Texto");
        txt.fontSize = 24.0;
        txt.bounds = computeTextWorldBounds(txt);
        page.texts.append(txt);

        ImageItem img;
        img.id = QStringLiteral("sel-img");
        img.rect = QRectF(320, 180, 100, 80);
        img.image = QImage(40, 32, QImage::Format_ARGB32_Premultiplied);
        img.image.fill(Qt::red);
        page.images.append(img);

        m_canvas->importSession(session);
        m_canvas->setViewport({0, 0, 1.0});
        m_canvas->setPalmRejectionEnabled(true);
        m_canvas->setTool(ToolType::Select);
        const Viewport before = m_canvas->viewport();

        tapAt({160, 100});
        QVERIFY(m_canvas->hasLassoSelection());
        tapAt({160, 220});
        QVERIFY(m_canvas->hasSelectedShape());
        const QPointF corner = m_canvas->pageDataAt(0)->shapes.first().vertices[1];
        const double widthBefore = m_canvas->pageDataAt(0)->shapes.first().bounds.width();
        fingerDrag(corner, corner + QPointF(40, 25));
        QVERIFY(m_canvas->pageDataAt(0)->shapes.first().bounds.width() > widthBefore + 25.0);

        tapAt(m_canvas->pageDataAt(0)->texts.first().bounds.center());
        QVERIFY(m_canvas->hasSelectedText());
        tapAt({370, 220});
        QVERIFY(m_canvas->hasSelectedImage());
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().y, before.y);

        // Arrastrar 1 dedo sobre zona vacía con rechazo de palma mueve la hoja y NO crea marco de área.
        tapAt({560, 520});
        m_canvas->setViewport(before);
        fingerDrag({50, 50}, {280, 380});
        QVERIFY(!m_canvas->hasLassoSelection());
        QVERIFY(m_canvas->viewport().x > before.x + 150.0);

        // Con lápiz (QTabletEvent), el marco de selección sí encierra los elementos sin hacer pan.
        m_canvas->setViewport(before);
        pen(QEvent::TabletPress, toWin({50, 50}), Qt::LeftButton, 0.6);
        pen(QEvent::TabletMove, toWin({280, 380}), Qt::LeftButton, 0.6);
        pen(QEvent::TabletRelease, toWin({280, 380}), Qt::NoButton, 0.0);
        leavePen();
        QVERIFY(m_canvas->hasLassoSelection());
        QCOMPARE(m_canvas->viewport().x, before.x);
        QCOMPARE(m_canvas->viewport().y, before.y);
        const double strokeBeforeX = m_canvas->pageDataAt(0)->strokes.first().points.first().x;
        fingerDrag({160, 100}, {210, 100});
        QVERIFY(m_canvas->pageDataAt(0)->strokes.first().points.first().x > strokeBeforeX + 30.0);

        // Pellizco de 2 dedos sigue activo.
        const Viewport pinchBefore = m_canvas->viewport();
        QTest::touchEvent(w, m_touch).press(0, QPoint(580, 340), w).press(1, QPoint(680, 340), w);
        for (int i = 1; i <= 12; ++i) {
            QTest::touchEvent(w, m_touch)
                .move(0, QPoint(580 - i * 4, 340 + i * 2), w)
                .move(1, QPoint(680 + i * 4, 340 + i * 2), w);
        }
        QTest::touchEvent(w, m_touch).release(0, QPoint(532, 364), w).release(1, QPoint(728, 364), w);
        QVERIFY(m_canvas->viewport().zoom > pinchBefore.zoom * 1.1);
    }

    void inlineTextEditorPreeditFocusAndSwitchStability() {
        QWindow* w = m_root->windowHandle();
        auto toWin = [this](const QPointF& canvasPos) {
            return m_canvas->mapTo(m_root.get(), canvasPos.toPoint());
        };
        auto tapAt = [&](const QPointF& canvasPos) {
            const QPoint p = toWin(canvasPos);
            QTest::touchEvent(w, m_touch).press(0, p, w);
            QTest::touchEvent(w, m_touch).release(0, p, w);
        };
        auto findVisibleEditor = [this]() -> QPlainTextEdit* {
            for (auto* e : m_canvas->findChildren<QPlainTextEdit*>()) {
                if (e->isVisible())
                    return e;
            }
            return nullptr;
        };

        m_canvas->setViewport({0, 0, 1.0});
        m_canvas->setPalmRejectionEnabled(true);
        m_canvas->setTool(ToolType::Text);

        tapAt({100, 160});
        QVERIFY(m_canvas->isInlineTextEditing());
        QPlainTextEdit* editor = findVisibleEditor();
        QVERIFY(editor);
        const int initialW = editor->width();

        QInputMethodEvent preedit(QStringLiteral("escribiendo muy largo"), {});
        QCoreApplication::sendEvent(editor, &preedit);
        QVERIFY2(editor->width() > initialW,
                 qPrintable(QStringLiteral("Expected width > %1, got %2").arg(initialW).arg(editor->width())));

        // FocusOut nulo espurio (dentro y fuera de la ventana inicial de 450 ms) no cierra el editor.
        editor->clearFocus();
        QTest::qWait(20);
        QVERIFY(m_canvas->isInlineTextEditing());
        editor->setFocus();
        QTest::qWait(480);
        editor->clearFocus();
        QTest::qWait(20);
        QVERIFY(m_canvas->isInlineTextEditing());

        // Tocar fuera cierra y rescata el preedit sin confirmar.
        tapAt({420, 520});
        QVERIFY(!m_canvas->isInlineTextEditing());
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 1);
        QCOMPARE(m_canvas->pageDataAt(0)->texts.first().text, QStringLiteral("escribiendo muy largo"));

        // Añadir un segundo texto y cambiar directamente de uno a otro con un toque.
        NotebookSession session = m_canvas->exportSession();
        TextItem second;
        second.id = QStringLiteral("text-2");
        second.pos = QPointF(100, 320);
        second.text = QStringLiteral("segundo");
        second.fontSize = 22.0;
        second.bounds = computeTextWorldBounds(second);
        session.pages[0].texts.append(second);
        m_canvas->importSession(session);
        m_canvas->setViewport({0, 0, 1.0});
        m_canvas->setPalmRejectionEnabled(true);
        m_canvas->setTool(ToolType::Text);

        const QRectF firstBounds = m_canvas->pageDataAt(0)->texts.at(0).bounds;
        const QRectF secondBounds = m_canvas->pageDataAt(0)->texts.at(1).bounds;
        tapAt(firstBounds.center());
        QVERIFY(m_canvas->isInlineTextEditing());
        editor = findVisibleEditor();
        QVERIFY(editor);
        editor->moveCursor(QTextCursor::End);
        editor->insertPlainText(QStringLiteral(" ok"));

        tapAt(secondBounds.center());
        QVERIFY(m_canvas->isInlineTextEditing());
        QCOMPARE(m_canvas->pageDataAt(0)->texts.at(0).text, QStringLiteral("escribiendo muy largo ok"));

        tapAt({460, 560});
        QVERIFY(!m_canvas->isInlineTextEditing());
        QCOMPARE(m_canvas->pageDataAt(0)->texts.size(), 2);
    }

    void inlineTextEditorImPreeditCommitAndCancel() {
        QWidget host;
        host.resize(600, 300);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        QString committed;
        int commitCalls = 0;
        auto* ed = new InlineTextEditor(&host);
        ed->minEditorWidth = 120;
        ed->adjustSizeToText(120);
        ed->commit = [&](const QString& text) {
            committed = text;
            ++commitCalls;
        };
        ed->show();

        QInputMethodEvent preeditLong(QStringLiteral("texto compuesto muy largo de prueba"), {});
        QCoreApplication::sendEvent(ed, &preeditLong);
        QVERIFY2(ed->width() > 120, qPrintable(QStringLiteral("Expected width > 120, got %1").arg(ed->width())));

        QInputMethodEvent commitList;
        commitList.setCommitString(QStringLiteral("- "));
        QCoreApplication::sendEvent(ed, &commitList);
        QCOMPARE(ed->draft.listKind, TextListKind::Bullet);

        QInputMethodEvent pending(QStringLiteral("pendiente"), {});
        QCoreApplication::sendEvent(ed, &pending);
        ed->finish(true);
        QCOMPARE(commitCalls, 1);
        QCOMPARE(committed, QStringLiteral("pendiente"));

        int cancelCalls = 0;
        auto* ed2 = new InlineTextEditor(&host);
        ed2->commit = [&](const QString&) { ++cancelCalls; };
        ed2->show();
        QInputMethodEvent discard(QStringLiteral("descartar"), {});
        QCoreApplication::sendEvent(ed2, &discard);
        // RequestSoftwareInputPanel dentro de los primeros 250 ms no se bloquea cuando el IME no es visible.
        QEvent reqSip(QEvent::RequestSoftwareInputPanel);
        reqSip.setAccepted(false);
        const bool handled = QCoreApplication::sendEvent(ed2, &reqSip);
        // Si Qt no tiene teclado visible, no debe devolver el early-accept artificial de InlineTextEditor.
        QVERIFY(!QGuiApplication::inputMethod()->isVisible() || (handled && reqSip.isAccepted()));
        Q_UNUSED(handled);
        ed2->finish(false);
        QCOMPARE(cancelCalls, 0);
    }

    void magnifierViewBlocksPalmWhenPenInProximity() {
        struct PressSpy final : QObject {
            int presses = 0;
            bool eventFilter(QObject*, QEvent* e) override {
                if (e->type() == QEvent::MouseButtonPress)
                    ++presses;
                return false;
            }
        } spy;

        auto* magView = new QWidget(m_root.get());
        magView->setProperty("magnifierWritingView", true);
        magView->setGeometry(100, 420, 400, 140);
        magView->installEventFilter(&spy);
        magView->show();
        magView->raise();
        QTest::qWait(20);

        m_canvas->setPalmRejectionEnabled(true);
        QWindow* w = m_root->windowHandle();
        const QPoint target = magView->mapTo(m_root.get(), QPoint(120, 60));

        // Lápiz en proximidad: el toque de dedo/palma sobre la lupa se ignora.
        pen(QEvent::TabletMove, {300, 200}, Qt::NoButton, 0.0);
        QTest::touchEvent(w, m_touch).press(0, target, w);
        QTest::touchEvent(w, m_touch).release(0, target, w);
        QCOMPARE(spy.presses, 0);

        // Tras salir de proximidad y pasar el cooldown breve, el dedo ya llega a la vista de la lupa.
        static const QPointingDevice leaveDev(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus,
                                              QPointingDevice::PointerType::Pen,
                                              QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent leave(QEvent::TabletLeaveProximity, &leaveDev, {300, 200},
                           m_root->mapToGlobal(QPoint(300, 200)), 0.0, 0, 0, 0, 0, 0,
                           Qt::NoModifier, Qt::NoButton, Qt::NoButton);
        QCoreApplication::sendEvent(w, &leave);
        QTest::qWait(220);
        QTest::touchEvent(w, m_touch).press(0, target, w);
        QTest::touchEvent(w, m_touch).move(0, target + QPoint(24, 0), w);
        QTest::touchEvent(w, m_touch).release(0, target + QPoint(24, 0), w);
        QCOMPARE(spy.presses, 1);
    }

    void smartOneFingerSelectAndEditWhileInPenMode() {
        QWindow* w = m_root->windowHandle();
        auto toWin = [this](const QPointF& canvasPos) {
            return m_canvas->mapTo(m_root.get(), canvasPos.toPoint());
        };
        auto tapAt = [&](const QPointF& canvasPos) {
            const QPoint p = toWin(canvasPos);
            QTest::touchEvent(w, m_touch).press(0, p, w);
            QTest::touchEvent(w, m_touch).release(0, p, w);
        };
        auto fingerDrag = [&](const QPointF& from, const QPointF& to, int steps = 10) {
            const QPoint a = toWin(from);
            const QPoint b = toWin(to);
            QTest::touchEvent(w, m_touch).press(0, a, w);
            for (int i = 1; i <= steps; ++i)
                QTest::touchEvent(w, m_touch).move(0, a + (b - a) * i / steps, w);
            QTest::qWait(80);
            QTest::touchEvent(w, m_touch).release(0, b, w);
        };

        NotebookSession session = m_canvas->exportSession();
        PageData& page = session.pages[0];

        ShapeItem tri;
        tri.id = QStringLiteral("smart-tri");
        tri.kind = ShapeKind::Triangle;
        tri.shapeVariant = 0; // escaleno libre
        tri.vertices = {{160, 120}, {260, 240}, {80, 240}};
        tri.bounds = computeShapeBounds(tri);
        page.shapes.append(tri);

        ImageItem img;
        img.id = QStringLiteral("smart-img");
        img.rect = QRectF(360, 120, 120, 90);
        img.image = QImage(40, 30, QImage::Format_ARGB32_Premultiplied);
        img.image.fill(Qt::blue);
        page.images.append(img);

        TextItem txt;
        txt.id = QStringLiteral("smart-txt");
        txt.pos = QPointF(100, 340);
        txt.text = QStringLiteral("Apunte");
        txt.fontSize = 24.0;
        txt.bounds = computeTextWorldBounds(txt);
        page.texts.append(txt);

        Stroke st;
        st.id = QStringLiteral("smart-stroke");
        st.points = {{360, 340, 0.5, 1}, {520, 340, 0.5, 2}};
        st.bounds = QRectF(360, 340, 160, 1).adjusted(-4, -4, 4, 4);
        page.strokes.append(st);

        m_canvas->importSession(session);
        m_canvas->setViewport({0, 0, 1.0});
        m_canvas->setPalmRejectionEnabled(true);
        m_canvas->setTool(ToolType::Pen);

        // 1) Arrastrar en hoja vacía sigue desplazando la hoja, 0 trazos nuevos.
        fingerDrag({560, 520}, {610, 540});
        QVERIFY(qAbs(m_canvas->viewport().x - 50.0) < 15.0);
        QVERIFY(qAbs(m_canvas->viewport().y - 20.0) < 15.0);
        QCOMPARE(strokes(), 1);
        QVERIFY(!m_canvas->hasSelection());
        m_canvas->setViewport({0, 0, 1.0});

        // 2) Toque en triángulo lo selecciona sin salir de Pluma.
        tapAt({160, 200});
        QVERIFY(m_canvas->hasSelectedShape());
        QCOMPARE(m_canvas->tool(), ToolType::Pen);
        QCOMPARE(strokes(), 1);

        // 3) Arrastrar vértice 0 del triángulo mueve solo ese vértice (sin mover los otros 2 ni panear).
        const QPointF origV0 = m_canvas->pageDataAt(0)->shapes.first().vertices[0];
        const QPointF origV1 = m_canvas->pageDataAt(0)->shapes.first().vertices[1];
        const QPointF origV2 = m_canvas->pageDataAt(0)->shapes.first().vertices[2];
        fingerDrag(origV0, origV0 + QPointF(40, -25));
        QVERIFY(QLineF(m_canvas->pageDataAt(0)->shapes.first().vertices[0], origV0 + QPointF(40, -25)).length() < 8.0);
        QCOMPARE(m_canvas->pageDataAt(0)->shapes.first().vertices[1], origV1);
        QCOMPARE(m_canvas->pageDataAt(0)->shapes.first().vertices[2], origV2);
        QCOMPARE(m_canvas->viewport().x, 0.0);
        QCOMPARE(m_canvas->viewport().y, 0.0);
        QCOMPARE(m_canvas->tool(), ToolType::Pen);

        // 4) Arrastrar en hoja vacía con triángulo seleccionado sigue desplazando la hoja.
        fingerDrag({560, 520}, {590, 520});
        QVERIFY(qAbs(m_canvas->viewport().x - 30.0) < 15.0);
        m_canvas->setViewport({0, 0, 1.0});

        // 5) Toque en foto la selecciona; arrastrar cuerpo la mueve; esquina la redimensiona.
        tapAt({420, 165});
        QVERIFY(m_canvas->hasSelectedImage());
        const QRectF imgBefore = m_canvas->pageDataAt(0)->images.first().rect;
        fingerDrag({420, 165}, {460, 185});
        const QRectF imgMoved = m_canvas->pageDataAt(0)->images.first().rect;
        QVERIFY(imgMoved.left() > imgBefore.left() + 25.0);
        fingerDrag(imgMoved.bottomRight(), imgMoved.bottomRight() + QPointF(35, 30));
        QVERIFY(m_canvas->pageDataAt(0)->images.first().rect.width() > imgMoved.width() + 20.0);

        // 6) 1.er toque en texto lo selecciona (sin abrir editor); 2.º toque abre editor sin salir de Pluma.
        const QRectF txtBounds = m_canvas->pageDataAt(0)->texts.first().bounds;
        tapAt(txtBounds.center());
        QVERIFY(m_canvas->hasSelectedText());
        QVERIFY(!m_canvas->isInlineTextEditing());
        tapAt(txtBounds.center());
        QVERIFY(m_canvas->isInlineTextEditing());
        QCOMPARE(m_canvas->tool(), ToolType::Pen);
        tapAt({560, 520}); // cierra el editor
        QVERIFY(!m_canvas->isInlineTextEditing());

        // 7) Toque en hoja vacía deselecciona.
        tapAt({560, 520});
        QVERIFY(!m_canvas->hasSelection());

        // 8) S Pen en proximidad sigue bloqueando toques y arrastres con dedo (rechazo de palma).
        pen(QEvent::TabletMove, {500, 300}, Qt::NoButton, 0.0);
        tapAt({160, 200});
        QVERIFY(!m_canvas->hasSelection());
        fingerDrag({560, 520}, {610, 540});
        QCOMPARE(m_canvas->viewport().x, 0.0);
        QCOMPARE(m_canvas->viewport().y, 0.0);
        leavePen();
    }

    void fingerDoesNotAreaSelectWithPalmRejection() {
        QWindow* w = m_root->windowHandle();
        auto toWin = [this](const QPointF& canvasPos) {
            return m_canvas->mapTo(m_root.get(), canvasPos.toPoint());
        };
        NotebookSession session;
        session.pageFormat = PageFormat::Infinite;
        PageData page;
        page.id = QStringLiteral("page-lasso");
        page.background = BackgroundTemplate::Blank;
        Stroke s;
        s.id = QStringLiteral("stroke-in-area");
        s.tool = ToolType::Pen;
        s.color = QColor(20, 20, 20);
        s.size = 3.0;
        s.points = {{200, 200, 0.8, 0}, {260, 200, 0.8, 20}, {260, 260, 0.8, 40}};
        s.bounds = computeBounds(s.points, 5.0);
        page.strokes.append(s);
        session.pages.append(page);

        m_canvas->importSession(session);
        m_canvas->setViewport({0, 0, 1.0});
        m_canvas->setPalmRejectionEnabled(true);

        // Con rechazo de palma activo, arrastrar 1 dedo en Lazo o Seleccionar mueve la hoja y NO selecciona área.
        for (const ToolType tool : {ToolType::Lasso, ToolType::Select}) {
            m_canvas->setTool(tool);
            m_canvas->clearSelection();
            m_canvas->setViewport({0, 0, 1.0});
            drag({500, 220}, {580, 260});
            QVERIFY2(m_canvas->viewport().x > 40.0,
                     qPrintable(QStringLiteral("Tool %1 no movió la hoja con el dedo (x=%2)")
                                    .arg(int(tool)).arg(m_canvas->viewport().x)));
            QVERIFY(!m_canvas->hasSelection());
        }

        // Con lápiz (QTabletEvent) sí se traza selección de área en Lazo.
        m_canvas->setTool(ToolType::Lasso);
        m_canvas->setViewport({0, 0, 1.0});
        pen(QEvent::TabletPress, toWin({160, 160}), Qt::LeftButton, 0.6);
        pen(QEvent::TabletMove, toWin({310, 160}), Qt::LeftButton, 0.6);
        pen(QEvent::TabletMove, toWin({310, 310}), Qt::LeftButton, 0.6);
        pen(QEvent::TabletMove, toWin({160, 310}), Qt::LeftButton, 0.6);
        pen(QEvent::TabletRelease, toWin({160, 160}), Qt::NoButton, 0.0);
        leavePen();
        QVERIFY(m_canvas->hasSelection());

        // Sin rechazo de palma (usuario sin lápiz), el dedo vuelve a poder seleccionar área en Lazo.
        m_canvas->clearSelection();
        m_canvas->setPalmRejectionEnabled(false);
        m_canvas->setViewport({0, 0, 1.0});
        QTest::touchEvent(w, m_touch).press(0, toWin({160, 160}), w);
        QTest::touchEvent(w, m_touch).move(0, toWin({310, 160}), w);
        QTest::touchEvent(w, m_touch).move(0, toWin({310, 310}), w);
        QTest::touchEvent(w, m_touch).move(0, toWin({160, 310}), w);
        QTest::touchEvent(w, m_touch).release(0, toWin({160, 160}), w);
        QVERIFY(m_canvas->hasSelection());
        QCOMPARE(m_canvas->viewport().x, 0.0);
    }

    void cleanup() { m_root.reset(); }
};

QTEST_MAIN(TestTouchInput)
#include "test_touch_input.moc"
