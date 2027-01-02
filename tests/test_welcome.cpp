#include "TestHelpers.h"
#include "engine/LibraryStore.h"
#include "engine/NotebookDocument.h"
#include "ui/CanvasWidget.h"
#include "ui/HomeScreen.h"
#include "ui/MainWindow.h"
#include "ui/Notices.h"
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
    void importNotebook();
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

// Traer a la tableta un cuaderno del PC, y otra vez tras cambiarlo allá.
void TestWelcome::importNotebook() {
    test::ScopedTestPaths paths;
    QVERIFY(paths.isValid());
    const QString shelf = paths.path(QStringLiteral("library"));
    const test::ScopedLibraryDir library(shelf);
    writeAppSetting(QStringLiteral("updates/autoCheck"), false);
    const auto write = [](const QString& path, const QString& text) {
        NotebookDocument doc;
        TextItem item;
        item.id = QStringLiteral("t");
        item.text = text;
        doc.texts().append(item);
        return doc.saveToFile(path, {});
    };
    const auto read = [](const QString& path) {
        NotebookDocument doc;
        return doc.loadFromFile(path) && !doc.texts().isEmpty() ? doc.texts().first().text : QString();
    };
    const auto count = [&] { return QDir(shelf).entryList({QStringLiteral("*.finily")}, QDir::Files).size(); };
    const QString pc = paths.path(QStringLiteral("Clase.finily.bin"));
    const QString mine = shelf + QStringLiteral("/Clase.finily");
    MainWindow window;
    window.show();
    auto* canvas = window.findChild<CanvasWidget*>();

    QVERIFY(write(pc, QStringLiteral("uno")));
    window.importNotebook(pc);
    QCOMPARE(canvas->currentFilePath(), mine);
    QCOMPARE(read(mine), QStringLiteral("uno"));
    window.importNotebook(pc); // sin cambios no se repite ni pregunta
    QCOMPARE(count(), 1);

    const auto answer = [&](int result) {
        QTimer::singleShot(100, &window, [&window, result] {
            for (auto* dialog : window.findChildren<ConfirmDialog*>())
                if (dialog->isVisible()) {
                    emit dialog->finished(result);
                    dialog->hide();
                }
        });
    };
    QVERIFY(write(pc, QStringLiteral("dos")));
    answer(ConfirmDialog::Cancelled);
    window.importNotebook(pc);
    QCOMPARE(count(), 1);
    QCOMPARE(read(mine), QStringLiteral("uno"));
    answer(ConfirmDialog::Confirmed); // guardar los dos
    window.importNotebook(pc);
    QCOMPARE(count(), 2);
    QCOMPARE(read(canvas->currentFilePath()), QStringLiteral("dos"));
    QCOMPARE(read(mine), QStringLiteral("uno"));

    // Reemplazar: queda el nuevo con el mismo nombre y el de antes en la papelera.
    QVERIFY(write(pc, QStringLiteral("tres")));
    answer(ConfirmDialog::Alternative);
    window.importNotebook(pc);
    QCOMPARE(count(), 2);
    QCOMPARE(canvas->currentFilePath(), mine);
    QCOMPARE(read(mine), QStringLiteral("tres"));
    const auto trash = LibraryStore::listTrash();
    QCOMPARE(trash.size(), 1);
    QString restored;
    QVERIFY(LibraryStore::restoreFromTrash(trash.first().id, &restored));
    QCOMPARE(read(restored), QStringLiteral("uno"));

    QFile bad(paths.path(QStringLiteral("Mala.finily")));
    QVERIFY(bad.open(QIODevice::WriteOnly) && bad.write("no es un cuaderno") > 0);
    bad.close();
    window.importNotebook(bad.fileName());
    window.importNotebook(paths.path(QStringLiteral("foto.jpg")));
    QCOMPARE(count(), 3);
    QFile other(paths.path(QStringLiteral("datos.json")));
    QVERIFY(other.open(QIODevice::WriteOnly) && other.write("{\"a\": 1}") > 0);
    other.close();
    window.importNotebook(other.fileName());
    QCOMPARE(count(), 3);

    // Compartido por WhatsApp llega sin extensión.
    const QString shared = paths.path(QStringLiteral("Documento de Ana"));
    QVERIFY(write(paths.path(QStringLiteral("x.finily")), QStringLiteral("cuatro")));
    QVERIFY(QFile::rename(paths.path(QStringLiteral("x.finily")), shared));
    window.importNotebook(shared);
    QCOMPARE(count(), 4);
    QCOMPARE(canvas->currentFilePath(), shelf + QStringLiteral("/Documento de Ana.finily"));
    QCOMPARE(read(canvas->currentFilePath()), QStringLiteral("cuatro"));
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

    // Solo con el teclado: Esc salta al final y Enter empieza.
    window.showWelcome();
    tour = qobject_cast<welcome::WelcomeWidget*>(stack->currentWidget());
    QVERIFY(tour);
    QWidget* focused = window.focusWidget();
    QVERIFY(focused);
    QTest::keyClick(focused, Qt::Key_Escape);
    begin = tour->findChild<QAbstractButton*>(QStringLiteral("welcomeStart"));
    QTRY_VERIFY_WITH_TIMEOUT(begin->isVisible(), 8000);
    focused = window.focusWidget();
    QVERIFY(focused);
    QTest::keyClick(focused, Qt::Key_Return);
    QVERIFY(qobject_cast<HomeScreen*>(stack->currentWidget()));

    window.showWelcome();
    tour = qobject_cast<welcome::WelcomeWidget*>(stack->currentWidget());
    QVERIFY(tour);
    auto* skip = tour->findChild<QAbstractButton*>(QStringLiteral("welcomeSkip"));
    QVERIFY(skip);
    QTRY_VERIFY(skip->isVisible());
    QTest::mouseClick(skip, Qt::LeftButton);
    QVERIFY(qobject_cast<HomeScreen*>(stack->currentWidget()));
    QVERIFY(!window.isFullScreen());
}

QTEST_MAIN(TestWelcome)
#include "test_welcome.moc"
