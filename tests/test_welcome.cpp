// La bienvenida: se recorre con botones, con el dedo o con Atrás, y sale una sola vez.
#include "core/Utils.h"
#include "ui/WelcomeScreen.h"

#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

using namespace finily;

class TestWelcome : public QObject {
    Q_OBJECT

    static void next(WelcomeScreen& w) {
        QTest::mouseClick(&w, Qt::LeftButton, {}, QPoint(w.width() / 2, w.height() - 82));
    }

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init() { writeAppSetting(QStringLiteral("welcome/seen"), false); }

    void walksThroughOnce() {
        QVERIFY(WelcomeScreen::pending());
        QWidget window;
        window.resize(1056, 660);
        WelcomeScreen w(false, &window);
        window.show();
        QSignalSpy done(&w, &WelcomeScreen::finished), theme(&w, &WelcomeScreen::themeChosen);
        QVERIFY(!w.goBack());
        next(w);
        QVERIFY(w.goBack());
        QVERIFY(!w.goBack());
        // Pasar con el dedo, hacia un lado y hacia el otro.
        QTest::mousePress(&w, Qt::LeftButton, {}, QPoint(700, 300));
        QTest::mouseRelease(&w, Qt::LeftButton, {}, QPoint(400, 310));
        QVERIFY(w.goBack());
        for (int i = 0; i < 4; ++i)
            next(w);
        QCOMPARE(done.count(), 0);
        QTest::mouseClick(&w, Qt::LeftButton, {}, QPoint(w.width() / 2 + 150, 200));
        QCOMPARE(theme.count(), 1);
        QCOMPARE(theme.first().first().toBool(), true);
        next(w);
        QCOMPARE(done.count(), 1);
        QVERIFY(!WelcomeScreen::pending());
        window.resize(1280, 800);
        QCOMPARE(w.size(), window.size());
    }

    // FINILY_SHOTS=carpeta guarda cada pantalla en los momentos que importan.
    void shots() {
        const QString dir = qEnvironmentVariable("FINILY_SHOTS");
        if (dir.isEmpty())
            QSKIP("solo para mirar");
        const QVector<QVector<int>> moments = {{1500, 3300}, {1500, 3500, 5500}, {700, 2900, 4700}, {1700, 2600}, {400}};
        for (const bool dark : {false, true}) {
            QWidget window;
            window.resize(dark ? QSize(1280, 800) : QSize(1056, 660));
            WelcomeScreen w(dark, &window);
            window.show();
            for (int page = 0; page < moments.size(); ++page) {
                w.showPage(page);
                int at = 0;
                for (const int ms : moments[page]) {
                    QTest::qWait(ms - at);
                    at = ms;
                    window.grab().save(QStringLiteral("%1/%2-%3-%4.png").arg(dir).arg(dark ? "oscuro" : "claro").arg(page).arg(ms));
                }
            }
        }
    }
};

QTEST_MAIN(TestWelcome)
#include "test_welcome.moc"
