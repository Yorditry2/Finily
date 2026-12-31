#include "TestHelpers.h"
#include "core/Utils.h"
#include "ui/GpuCanvasSurface.h"

#include <QPainter>
#include <QWidget>
#include <QtTest/QtTest>

using namespace finily;

// Lienzo GPU opcional: con QT_QPA_PLATFORM=offscreen puede no haber OpenGL; entonces lo que
// se comprueba es que la detección falla limpia (con motivo) y que el lienzo cae a raster.
class TestGpuCanvas : public QObject {
    Q_OBJECT

private slots:
    void flagDefaultsOffAndEnvOverrides() {
        test::ScopedTestPaths paths;
        const QByteArray prev = qgetenv("FINILY_GPU_CANVAS");
        qunsetenv("FINILY_GPU_CANVAS");
        QVERIFY(!gpuCanvasRequested()); // por defecto apagado
        writeAppSetting(QStringLiteral("render/gpuCanvas"), true);
        QVERIFY(gpuCanvasRequested());
        qputenv("FINILY_GPU_CANVAS", "0"); // la variable de entorno manda
        QVERIFY(!gpuCanvasRequested());
        writeAppSetting(QStringLiteral("render/gpuCanvas"), false);
        qputenv("FINILY_GPU_CANVAS", "1");
        QVERIFY(gpuCanvasRequested());
        if (prev.isNull())
            qunsetenv("FINILY_GPU_CANVAS");
        else
            qputenv("FINILY_GPU_CANVAS", prev);
    }

    void surfaceComposesOrFallsBack() {
        QString reason;
        const bool available = gpuCanvasAvailable(&reason);
        if (!available) {
            // Fallback: sin GL el lienzo nunca instancia la superficie y queda en raster.
            QVERIFY2(!reason.isEmpty(), "el fallo de OpenGL debe explicar el motivo");
            return;
        }

        QWidget host;
        host.resize(64, 48);
        int composes = 0;
        QRect lastDirty;
        auto* surface = new GpuCanvasSurface(
            [&](QPainter& p, const QRect& dirty) {
                ++composes;
                lastDirty = dirty;
                p.fillRect(dirty, QColor(200, 30, 60));
            },
            &host);
        surface->setGeometry(host.rect());
        bool failed = false;
        bool swapped = false;
        QObject::connect(surface, &GpuCanvasSurface::failed, [&] { failed = true; });
        QObject::connect(surface, &QOpenGLWidget::frameSwapped, [&] { swapped = true; });
        host.show();
        // Plataformas sin composición RHI (offscreen): hay contexto GL pero nunca se pinta;
        // el watchdog debe emitir failed() para que el lienzo vuelva a raster.
        (void)QTest::qWaitFor([&] { return swapped || failed; }, 8000);
        QVERIFY2(swapped || failed, "la superficie debe presentar un cuadro o avisar del fallo");
        if (!swapped) {
            QVERIFY(surface->glFailed());
            return;
        }
        QVERIFY(!failed);
        QVERIFY(composes >= 1);
        QCOMPARE(surface->frameImage().pixelColor(5, 5), QColor(200, 30, 60));
        // La GPU muestra exactamente el espejo CPU (subida 1:1, filtrado NEAREST).
        const QImage gpu = surface->grabFramebuffer();
        QVERIFY(!gpu.isNull());
        QCOMPARE(gpu.pixelColor(gpu.width() / 2, gpu.height() / 2).rgb(),
                 QColor(200, 30, 60).rgb());

        // Repintado parcial: solo se compone el área pedida.
        surface->requestRepaint(QRegion(QRect(4, 4, 8, 8)));
        const int before = composes;
        (void)QTest::qWaitFor([&] { return composes > before; }, 2000);
        QCOMPARE(lastDirty, QRect(4, 4, 8, 8));
    }

    void releaseWithoutContextDoesNotCrash() {
        QWidget host;
        auto* surface = new GpuCanvasSurface([](QPainter&, const QRect&) {}, &host);
        QVERIFY(surface != nullptr);
        delete surface;
    }
};

QTEST_MAIN(TestGpuCanvas)
#include "test_gpu_canvas.moc"
