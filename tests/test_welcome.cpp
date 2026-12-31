#include "TestHelpers.h"
#include "engine/NotebookDocument.h"
#include "ui/CanvasWidget.h"
#include "ui/HomeScreen.h"
#include "ui/MainWindow.h"
#include "ui/welcome/WelcomeStartup.h"
#include "ui/welcome/WelcomeWidget.h"

#include <QAbstractButton>
#include <QFile>
#include <QPlainTextEdit>
#include <QStackedWidget>
#include <QTest>
#include <QWheelEvent>

using namespace finily;

class TestWelcome final : public QObject {
    Q_OBJECT

private slots:
    void firstLaunch();
    void priorUse_data();
    void priorUse();
    void saveOpenTextEditorOnExit();
    void navigate();
};

void TestWelcome::firstLaunch() {
    test::ScopedTestPaths paths;
    QVERIFY(paths.isValid());
    // Sin esto encontraría los cuadernos reales de quien ejecuta las pruebas.
    const test::ScopedLibraryDir library(paths.path(QStringLiteral("library")));
    QVERIFY(welcome::consumeFirstLaunch());
    QVERIFY(!welcome::consumeFirstLaunch());
}

void TestWelcome::priorUse_data() {
    QTest::addColumn<bool>("documentsOnly");
    QTest::newRow("settings") << false;
    QTest::newRow("nested-notebook") << true;
}

void TestWelcome::priorUse() {
    test::ScopedTestPaths paths;
    QVERIFY(paths.isValid());
    QFETCH(bool, documentsOnly);
    if (documentsOnly) {
        const QString root = paths.path(QStringLiteral("library"));
        QVERIFY(QDir().mkpath(root + QStringLiteral("/Curso")));
        QFile file(root + QStringLiteral("/Curso/Apuntes.finily"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        const test::ScopedLibraryDir library(root);
        QVERIFY(!welcome::consumeFirstLaunch());
    } else {
        writeAppSetting(QStringLiteral("home/lastTemplate"), 1);
        QVERIFY(!welcome::consumeFirstLaunch());
    }
    QVERIFY(readAppSetting(QStringLiteral("welcome/seen")).toBool());
}

// Cerrar y suspender Android comparten saveAllDirtyTabsBeforeExit().
void TestWelcome::saveOpenTextEditorOnExit() {
    test::ScopedTestPaths paths;
    QVERIFY(paths.isValid());
    const test::ScopedLibraryDir library(paths.path(QStringLiteral("library")));
    writeAppSetting(QStringLiteral("updates/autoCheck"), false);
    const QString path = paths.path(QStringLiteral("clase.finily"));
    NotebookDocument doc;
    QVERIFY(doc.saveToFile(path, {}));
    MainWindow window;
    window.show();
    window.openInitialFile(path);
    auto* canvas = window.findChild<CanvasWidget*>();
    QVERIFY(canvas);
    QCOMPARE(canvas->currentFilePath(), path);
    canvas->setTool(ToolType::Text);
    QTest::mouseClick(canvas, Qt::LeftButton, {}, canvas->rect().center());
    auto* box = canvas->findChild<QPlainTextEdit*>();
    QVERIFY(box);
    const QString text = QStringLiteral("Áreas y perímetros");
    box->insertPlainText(text);
    QVERIFY(canvas->isInlineTextEditing());
    QVERIFY(!canvas->hasUnsavedChanges());
    QVERIFY(window.close());
    NotebookDocument reopened;
    QVERIFY(reopened.loadFromFile(path));
    QCOMPARE(reopened.texts().size(), 1);
    QCOMPARE(reopened.texts().first().text, text);
}

void TestWelcome::navigate() {
    test::ScopedTestPaths paths;
    QVERIFY(paths.isValid());
    writeAppSetting(QStringLiteral("updates/autoCheck"), false);

    MainWindow window;
    window.show();
    window.showWelcome();
    auto* stack = qobject_cast<QStackedWidget*>(window.centralWidget());
    QVERIFY(stack);
    auto* tour = qobject_cast<welcome::WelcomeWidget*>(stack->currentWidget());
    QVERIFY(tour);
    QVERIFY(window.isFullScreen());
    QCOMPARE(tour->currentStop(), 1);

    const auto* next = tour->findChild<QAbstractButton*>(QStringLiteral("welcomeNext"));
    QVERIFY(next);
    QTRY_VERIFY_WITH_TIMEOUT(next->isVisible(), 4000);
    QTest::qWait(600);
    QTest::keyClick(tour, Qt::Key_Right);
    QCOMPARE(tour->currentStop(), 2);

    QTest::qWait(2800);
    QWheelEvent wheel({480, 300}, {480, 300}, {}, {0, -120}, Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(tour, &wheel);
    QCOMPARE(tour->currentStop(), 3);

    QTest::keyClick(tour, Qt::Key_Escape);
    QCOMPARE(tour->currentStop(), 7);
    auto* begin = tour->findChild<QAbstractButton*>(QStringLiteral("welcomeStart"));
    QVERIFY(begin);
    QTRY_VERIFY_WITH_TIMEOUT(begin->isVisible(), 8000);
    QTest::mouseClick(begin, Qt::LeftButton);
    QVERIFY(qobject_cast<HomeScreen*>(stack->currentWidget()));
    QVERIFY(!window.isFullScreen());

    window.showWelcome();
    tour = qobject_cast<welcome::WelcomeWidget*>(stack->currentWidget());
    QVERIFY(tour);
    auto* skip = tour->findChild<QAbstractButton*>(QStringLiteral("welcomeSkip"));
    QVERIFY(skip);
    QTRY_VERIFY(skip->isVisible());
    QTest::mouseClick(skip, Qt::LeftButton);
    QCOMPARE(tour->currentStop(), 7);
}

QTEST_MAIN(TestWelcome)
#include "test_welcome.moc"
