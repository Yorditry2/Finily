#include "TestHelpers.h"
#include "engine/TextOcrEngine.h"
#include "core/ShapeProtocols.h"
#include "core/UsageRank.h"

#include "engine/GeometryEngine.h"
#include "engine/NotebookDocument.h"
#include "ui/home/HomePhoto.h"
#include "ui/home/HomeTheme.h"
#include "ui/AudienceView.h"
#include "ui/CanvasWidget.h"
#include "ui/WacomPadListener.h"
#include "ui/CanvasWidgetInternal.h"
#include <QThreadPool>
#include "ui/FloatingToolbar.h"
#include "ui/HomeScreen.h"
#include "ui/PointerLibrary.h"
#include "ui/home/HomeHeader.h"
#include "ui/home/HomeMenu.h"
#include "ui/home/LibraryViews.h"
#include "ui/home/NewBoardSheet.h"
#include "ui/home/NewNotebookSheet.h"
#include "ui/home/NewFolderSheet.h"
#include "ui/home/NotebookCards.h"
#include "ui/editor/EditorChrome.h"
#include "ui/editor/EditorColorPopover.h"
#include "engine/PdfPageCache.h"
#include "ui/editor/EditorExportSheet.h"
#include "ui/editor/EditorLayersPopover.h"
#include <QPdfDocument>
#include "engine/LibraryStore.h"
#include "engine/Watermark.h"
#include "engine/UserTemplates.h"
#include "engine/DocumentSerializer.h"
#include "engine/ElementsLibrary.h"
#include "engine/PdfEngine.h"
#include "engine/StoreCatalog.h"
#include "ui/home/StoreCards.h"
#include "ui/home/StorePackView.h"
#include "ui/editor/EditorPagesPopover.h"
#include "ui/editor/EditorMagnifier.h"
#include "ui/editor/EditorPaperSheet.h"
#include "ui/Notices.h"
#include "ui/editor/EditorModals.h"
#include "ui/editor/EditorOptionsBar.h"
#include "ui/WidthScale.h"
#include "ui/editor/EditorSidePanels.h"
#include "ui/editor/EditorToolPanels.h"
#include "ui/editor/EditorToolsBar.h"

#include <QTemporaryDir>
#include <QImageReader>
#include <QBackingStore>
#include <QContextMenuEvent>
#include <QSignalSpy>
#include <QDir>
#include <QJsonDocument>
#include <QImage>
#include <QIntValidator>
#include <QLineEdit>
#include <QMovie>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QScopeGuard>
#include <QScreen>
#include <QScrollArea>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QTabletEvent>
#include <QWheelEvent>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace finily;
using namespace finily::test;

// El lienzo repinta solo lo que cambia. Estas pruebas vigilan las dos mitades del trato: que no se
// redibuje todo (era el tirón al empezar a escribir) y que se vea igual que redibujándolo todo.
static void shoot(QWidget& w, const char* name) {
    if (const QByteArray dir = qgetenv("FINILY_SHOTS"); !dir.isEmpty())
        w.grab().save(QString::fromLocal8Bit(dir) + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
}

// Qt guarda lo de pruebas en un sitio común a todas: cada una que usa Elementos empieza de cero.
static void forgetElements() {
    const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    for (const char* name : {"/elementos", "/elementos.nuevo", "/elementos-quitados", "/sticker-packs", "/image-sections", "/sellos"})
        QDir(data + QLatin1String(name)).removeRecursively();
}

// La red de la Tienda, pero cada trozo llega cuando la prueba quiere.
class SlowReply : public QNetworkReply {
public:
    SlowReply(const QNetworkRequest& request, QByteArray body, QObject* parent) : QNetworkReply(parent), m_body(std::move(body)) {
        setRequest(request);
        setUrl(request.url());
        open(QIODevice::ReadOnly);
    }
    void arrive(qsizetype bytes) {
        m_ready = std::min(m_body.size(), m_ready + bytes);
        emit readyRead();
    }
    void end(NetworkError code = NoError) {
        if (code != NoError)
            setError(code, QStringLiteral("sin red"));
        setFinished(true);
        emit finished();
    }
    void abort() override {}
    qint64 bytesAvailable() const override { return m_ready - m_read + QNetworkReply::bytesAvailable(); }
    qsizetype size() const { return m_body.size(); }

protected:
    qint64 readData(char* to, qint64 max) override {
        const qint64 n = std::min<qint64>(max, m_ready - m_read);
        std::copy_n(m_body.constData() + m_read, n, to);
        m_read += n;
        return n;
    }

private:
    QByteArray m_body;
    qsizetype m_ready = 0, m_read = 0;
};

class SlowNetwork : public QNetworkAccessManager {
public:
    QPointer<SlowReply> last;

protected:
    QNetworkReply* createRequest(Operation, const QNetworkRequest& request, QIODevice*) override {
        const QString name = request.url().fileName(), root = QString::fromUtf8(FINILY_SOURCE_DIR) + QStringLiteral("/tienda/");
        QFile file(QFile::exists(root + name) ? root + name : root + QStringLiteral("dibujos/") + name);
        file.open(QIODevice::ReadOnly);
        last = new SlowReply(request, file.readAll(), this);
        return last;
    }
};

class TestCanvasPaint : public QObject {
    Q_OBJECT

    static void mouse(CanvasWidget& c, QEvent::Type type, QPointF p, Qt::KeyboardModifiers mods = {}) {
        QMouseEvent e(type, p, c.mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                      type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, mods);
        QApplication::sendEvent(&c, &e);
    }

    // Los ajustes de las pruebas se conservan de una corrida a otra: aquí se empieza con los lápices de fábrica.
    static void factoryPens() {
        for (const char* key : {"pen/pens", "pen/markers", "pen/case"})
            removeAppSetting(QString::fromLatin1(key));
    }

    static QImage frame(CanvasWidget& c) {
        return c.grab().toImage().convertToFormat(QImage::Format_RGB32);
    }

    static QImage fullFrame(CanvasWidget& c) {
        c.setViewport(c.currentViewport()); // obliga a redibujar todo
        return frame(c);
    }

    // Mayor diferencia de un canal entre dos imágenes (0..255).
    static int maxDifference(const QImage& a, const QImage& b) {
        if (a.size() != b.size())
            return 255;
        int worst = 0;
        for (int y = 0; y < a.height(); ++y) {
            const auto* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
            const auto* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
            for (int x = 0; x < a.width(); ++x)
                worst = std::max({worst, std::abs(qRed(pa[x]) - qRed(pb[x])),
                                  std::abs(qGreen(pa[x]) - qGreen(pb[x])),
                                  std::abs(qBlue(pa[x]) - qBlue(pb[x]))});
        }
        return worst;
    }

    // Renglones de tinta, un resaltado y un texto encima de la tinta.
    static void load(CanvasWidget& c, const ScopedTestPaths& paths) {
        NotebookDocument doc;
        doc.resetNew();
        const auto add = [&](QPointF from, QPointF to, ToolType tool, double size, QColor color) {
            Stroke s = makeLineStroke(from, to, 24, size, tool, color);
            for (qsizetype i = 0; i < s.points.size(); ++i)
                s.points[i].y += 9.0 * std::sin(i * 0.9);
            s.bounds = computeBounds(s.points, strokeBoundsPadding(s));
            doc.strokes().append(s);
        };
        for (int row = 0; row < 8; ++row)
            add(QPointF(60, 70 + row * 55), QPointF(520, 80 + row * 55), ToolType::Pen, 3.0, QColor("#2563EB"));
        add(QPointF(80, 200), QPointF(400, 205), ToolType::Highlighter, 18.0, QColor("#FACC15"));
        TextItem text;
        text.id = freshId();
        text.text = QStringLiteral("Texto encima");
        text.pos = QPointF(600, 300);
        text.fontSize = 40.0;
        text.color = QColor("#DC2626");
        text.bounds = textBounds(text);
        doc.texts().append(text);
        const QString path = paths.path(QStringLiteral("lienzo.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        c.resize(900, 600);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({3.25, 5.5, 1.0});
        QCoreApplication::processEvents();
        frame(c);
    }

    const ScopedTestPaths m_isolated; // ninguna prueba toca los ajustes ni la hoja de quien la corre

private slots:
    // Con el dedo la hoja cede al pasar del final y vuelve sola; con la rueda se queda en el tope.
    void theSheetGivesAndComesBack() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(1280, 800);
        c.show();
        c.setPageFormat(PageFormat::A4);
        for (int i = 0; i < 60; ++i)
            c.touchScroll({0.0, 100.0});
        c.releasePull();
        QTRY_VERIFY_WITH_TIMEOUT(!c.isPulled(), 1500);
        const Viewport top = c.currentViewport();
        double last = 0.0, step = 1e9;
        for (int i = 0; i < 5; ++i) {
            c.touchScroll({0.0, 100.0});
            const double given = c.currentViewport().y - top.y;
            QVERIFY(given > last && given - last < step); // cada vez cede menos
            step = given - last;
            last = given;
        }
        QVERIFY(c.isPulled() && last < 250.0);
        QCOMPARE(c.currentViewport().x, top.x);
        c.releasePull();
        QTRY_VERIFY_WITH_TIMEOUT(!c.isPulled(), 1500);
        QCOMPARE(c.currentViewport().y, top.y);
        // Escribir mientras vuelve: la hoja llega de golpe a su sitio y no se mueve bajo el lápiz.
        c.touchScroll({0.0, 300.0});
        c.releasePull();
        c.setTool(ToolType::Pen);
        mouse(c, QEvent::MouseButtonPress, {600, 400});
        QCOMPARE(c.currentViewport().y, top.y);
        QTest::qWait(60);
        QCOMPARE(c.currentViewport().y, top.y);
        mouse(c, QEvent::MouseButtonRelease, {600, 400});
        // Volver con el dedo sin soltar deshace el tirón, no salta.
        c.touchScroll({0.0, 100.0});
        c.touchScroll({0.0, -100.0});
        QCOMPARE(c.currentViewport().y, top.y);
        // Una pizarra sin fin no tiene tope.
        c.setPageFormat(PageFormat::Infinite);
        const Viewport free = c.currentViewport();
        c.touchScroll({30.0, 40.0});
        QCOMPARE(c.currentViewport().x, free.x + 30.0);
        QVERIFY(!c.isPulled());
    }

    void fittedPdfSurvivesTabletRotationAndBarChanges() {
        const ScopedTestPaths paths;
        const auto oldMargins = tabletSheetMargins();
        qputenv("FINILY_TABLET", "1");
        const auto restore = qScopeGuard([&] {
            tabletSheetMargins() = oldMargins;
            qunsetenv("FINILY_TABLET");
        });
        NotebookDocument doc;
        doc.resetNew();
        ImageItem pdf;
        pdf.id = freshId();
        pdf.isPdfPage = true;
        pdf.rect = {0, 0, 1000, 625};
        pdf.image = QImage(160, 100, QImage::Format_RGB32);
        pdf.image.fill(Qt::white);
        doc.images().append(pdf);
        const QString path = paths.path(QStringLiteral("giro.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        const QSize landscape(1408, 880), portrait(880, 1408);
        c.resize(landscape);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.resize(portrait);
        c.setBarMargins(100, 0);
        QCOMPARE(c.viewport().zoom, fittedPdfViewport(pdf.rect, portrait).zoom);
        c.resize(landscape);
        c.setBarMargins(50, 0);
        QCOMPARE(c.viewport().zoom, fittedPdfViewport(pdf.rect, landscape).zoom);
        c.setViewport({-200, -100, 2.0});
        c.setBarMargins(100, 0);
        c.resize(portrait);
        QCOMPARE(c.viewport().zoom, 2.0);
    }

    // Cada apunte estrena hoja salvo que quepa holgado, y desde la hoja siempre se vuelve a su página.
    void notesGetTheirOwnSheetAndTheWayBack() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        ImageItem slide;
        slide.id = freshId();
        slide.isPdfPage = true;
        slide.image = QImage(1000, 562, QImage::Format_ARGB32_Premultiplied);
        slide.image.fill(Qt::white);
        slide.rect = QRectF(0, 0, 1000, 562);
        doc.images().append(slide);
        int round = 0;
        const auto pagesAfter = [&](NotePlacement placement, const QVector<QRectF>& regions) {
            const QString path = paths.path(QStringLiteral("apuntes%1.finily").arg(++round));
            if (!doc.saveToFile(path, {}))
                return -1;
            CanvasWidget::setNotePlacement(placement);
            CanvasWidget c;
            c.resize(1100, 700);
            c.show();
            if (!c.loadFromFile(path))
                return -1;
            for (const QRectF& r : regions) {
                c.goToPage(0);
                c.setViewport({0, 0, 1.0});
                c.setTool(ToolType::Select);
                mouse(c, QEvent::MouseButtonPress, r.topLeft());
                mouse(c, QEvent::MouseMove, r.center());
                mouse(c, QEvent::MouseMove, r.bottomRight());
                mouse(c, QEvent::MouseButtonRelease, r.bottomRight());
                c.createNoteFromPdfRegion();
                if (c.noteSourcePage(c.currentPageIndex()) != 0)
                    return -1; // hacer un apunte lleva a su hoja
                c.returnFromNote();
                if (c.currentPageIndex() != 0 || c.noteSourcePage(0) >= 0)
                    return -1;
            }
            return c.pageCount();
        };
        const QVector<QRectF> big{{100, 80, 400, 260}, {500, 80, 400, 260}};
        const QVector<QRectF> small{{100, 80, 300, 50}, {100, 200, 300, 50}};
        QCOMPARE(pagesAfter(NotePlacement::Auto, big), 3);
        QCOMPARE(pagesAfter(NotePlacement::Auto, small), 2);
        QCOMPARE(pagesAfter(NotePlacement::OwnPage, small), 3);
        QCOMPARE(pagesAfter(NotePlacement::Together, small), 2);
        CanvasWidget::setNotePlacement(NotePlacement::Auto);
    }

    // Los arcos van pegados a su figura: tirar de uno cambia todos, y bloqueada no se deforma.
    void autoAnglesFollowTheirShape() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        ShapeItem quad;
        quad.id = QStringLiteral("q");
        quad.kind = ShapeKind::Polyline;
        quad.closed = true;
        quad.vertices = {{100, 100}, {400, 100}, {400, 400}, {100, 400}};
        quad.size = 3.0;
        quad.bounds = QRectF(100, 100, 300, 300);
        doc.shapes().append(quad);
        const QString path = paths.path(QStringLiteral("angulos.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(900, 600);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({0, 0, 1.0});
        c.setTool(ToolType::Select);
        const auto tap = [&](QPointF p) {
            mouse(c, QEvent::MouseButtonPress, p);
            mouse(c, QEvent::MouseButtonRelease, p);
        };
        const auto arms = [&] {
            NotebookDocument saved;
            QList<double> lengths;
            if (c.saveToFile(path) && saved.loadFromFile(path)) {
                for (const ShapeItem& s : saved.shapes()) {
                    if (isAutoVertexAngle(s))
                        lengths.append(std::hypot(s.vertices[1].x() - s.vertices[0].x(),
                                                  s.vertices[1].y() - s.vertices[0].y()));
                }
            }
            return lengths;
        };
        tap({250, 100});
        QVERIFY(c.toggleSelectedShapeAngles());
        QCOMPARE(arms().size(), 4);
        const auto drag = [&] {
            mouse(c, QEvent::MouseButtonPress, {115.8, 115.8});
            mouse(c, QEvent::MouseMove, {128.3, 128.3});
            mouse(c, QEvent::MouseButtonRelease, {128.3, 128.3});
        };
        tap({700, 500});
        drag();
        for (const double arm : arms())
            QVERIFY2(std::abs(arm - 125.0) < 3.0, qPrintable(QString::number(arm)));
        tap({700, 500});
        tap({250, 100});
        c.toggleLockSelection();
        tap({700, 500});
        mouse(c, QEvent::MouseButtonPress, {128.3, 128.3});
        mouse(c, QEvent::MouseMove, {107, 107});
        mouse(c, QEvent::MouseButtonRelease, {107, 107});
        for (const double arm : arms())
            QVERIFY2(std::abs(arm - 125.0) < 3.0, qPrintable(QString::number(arm)));
    }

    void homeSheetPartialRepaints() {
        const ScopedTestPaths paths;
        QWidget background;
        background.resize(960, 680);
        background.setAutoFillBackground(true);
        auto pal = background.palette();
        const QColor leakColor(QStringLiteral("#fe00aa"));
        pal.setColor(QPalette::Window, leakColor);
        background.setPalette(pal);
        background.show();
        QCoreApplication::processEvents();

        const auto backingImage = [&]() -> QImage {
            QCoreApplication::processEvents();
            if (auto* bs = background.backingStore())
                if (auto* img = dynamic_cast<QImage*>(bs->paintDevice()))
                    return img->copy();
            return background.grab().toImage();
        };
        const auto assertNoLeak = [&](const QImage& img, const QRect& card) {
            // Ni el fondo magenta sin atenuar ni huecos negros deben asomar dentro de la hoja.
            const QRect inner = card.adjusted(24, 72, -24, -24);
            for (int y = inner.top(); y <= inner.bottom(); y += 22) {
                for (int x = inner.left(); x <= inner.right(); x += 28) {
                    const QColor px = img.pixelColor(x, y);
                    QVERIFY2(px != leakColor,
                             qPrintable(QStringLiteral("Fondo visible en (%1,%2)").arg(x).arg(y)));
                    QVERIFY2(px != QColor(0, 0, 0),
                             qPrintable(QStringLiteral("Rectángulo negro en (%1,%2)").arg(x).arg(y)));
                }
            }
        };

        NewNotebookSheet sheet(&background);
        for (bool dark : {false, true}) {
            sheet.openCreate({}, homePaletteFor(dark), dark);
            QTest::qWait(80); // a mitad de la animación de apertura
            auto* name = sheet.findChild<QLineEdit*>(QStringLiteral("finilySheetName"));
            QVERIFY(name);
            const QRect midCard = name->parentWidget()->geometry();
            assertNoLeak(backingImage(), midCard);

            QTRY_VERIFY(sheet.progress() >= 1.0);
            QVERIFY(name->text().isEmpty() && name->placeholderText().startsWith(QStringLiteral("Cuaderno sin título (")));
            name->setFocus();
            const QRect card = name->parentWidget()->geometry();
            const QRect rect(card.x() + 2, card.y() + 76, card.width() - 4, 45);
            const QImage bsBefore = backingImage();
            assertNoLeak(bsBefore, card);
            const QImage before = background.grab(rect).toImage();

            // Repintados parciales: escribir, mover el ratón por el panel y parpadeo del cursor.
            QTest::keyClicks(name, QStringLiteral("Un cuaderno"));
            if (QWidget* hoverTarget = sheet.childAt(card.center().x() + 80, card.top() + 190))
                QTest::mouseMove(hoverTarget, hoverTarget->rect().center());
            QTest::qWait(620);
            QCOMPARE(name->text(), QStringLiteral("Un cuaderno"));
            assertNoLeak(backingImage(), card);
            QCOMPARE(background.grab(rect).toImage(), before);
            const QPoint inside(card.x() + 10, card.y() + 83);
            QCOMPARE(backingImage().pixelColor(inside), sheetColors(dark).menu);

            sheet.closeSheet();
            QTRY_VERIFY(!sheet.isVisible());
        }

        NewBoardSheet board(&background);
        board.openCreate({}, homePaletteFor(true), true);
        QTRY_VERIFY(board.progress() >= 1.0);
        auto* boardName = board.findChild<QLineEdit*>(QStringLiteral("finilySheetName"));
        QVERIFY(boardName);
        QTest::keyClicks(boardName, QStringLiteral("Pizarra"));
        QTest::qWait(550);
        assertNoLeak(backingImage(), boardName->parentWidget()->geometry());
        board.closeSheet();
        QTRY_VERIFY(!board.isVisible());
    }

    void homeMoveSelection_data() {
        QTest::addColumn<bool>("newFolder");
        QTest::newRow("carpeta existente") << false;
        QTest::newRow("biblioteca sin carpetas") << true;
    }

    void homeMoveSelection() {
        QFETCH(bool, newFolder);
        const ScopedTestPaths paths;
        const QString libDir = paths.path(QStringLiteral("library"));
        QVERIFY(QDir().mkpath(libDir));
        const auto old = qgetenv("FINILY_LIBRARY_DIR");
        auto restore = qScopeGuard([&] {
            if (old.isNull()) qunsetenv("FINILY_LIBRARY_DIR");
            else qputenv("FINILY_LIBRARY_DIR", old);
        });
        qputenv("FINILY_LIBRARY_DIR", libDir.toUtf8());
        for (const QString& name : {QStringLiteral("Uno"), QStringLiteral("Dos")}) {
            NotebookDocument doc;
            doc.resetNew();
            QVERIFY(doc.saveToFile(QDir(libDir).filePath(name + QStringLiteral(".finily")), {}));
        }
        QString folder;
        if (!newFolder)
            QVERIFY(LibraryStore::createFolder({}, "Destino", 2, 0, &folder));
        HomeScreen home;
        home.resize(1440,900);
        home.show();
        home.refreshLibrary();
        const auto cards = home.findChildren<NotebookCard*>();
        QList<NotebookCard*> visible;
        for (auto* card : cards)
            if (card->isVisible())
                visible.append(card);
        QCOMPARE(visible.size(), 2);
        for (auto* card : visible)
            QTest::mouseClick(card, Qt::LeftButton, Qt::ControlModifier, card->rect().center());
        QVERIFY(visible[0]->isSelected() && visible[1]->isSelected());
        auto* bar = home.findChild<SelectionBar*>();
        auto* menu = home.findChild<HomeMenu*>();
        QVERIFY(bar && bar->isVisible() && menu);
        const QPoint at(310, 180);
        auto* card = visible.first();
        QContextMenuEvent right(QContextMenuEvent::Mouse, card->mapFrom(&home, at), home.mapToGlobal(at));
        QApplication::sendEvent(card, &right);
        QVERIFY(menu->isVisible());
        QVERIFY(!bar->isVisible());
        QTRY_VERIFY(menu->progress() >= 1.);
        // Primera acción del menú y primer destino del submenú.
        QTest::keyClick(menu, Qt::Key_Down);
        QTest::keyClick(menu, Qt::Key_Return);
        QTest::keyClick(menu, Qt::Key_Down);
        QTest::keyClick(menu, Qt::Key_Return);
        if (newFolder) {
            auto* sheet = home.findChild<NewFolderSheet*>();
            QVERIFY(sheet && sheet->isVisible());
            auto* name = sheet->findChild<QLineEdit*>("finilySheetName");
            QVERIFY(name);
            name->setText("Destino");
            QTest::keyClick(name, Qt::Key_Return);
            folder = QStringLiteral("Destino");
        }
        QTRY_COMPARE(LibraryStore::listNotebooks(folder).size(), 2);
        QCOMPARE(LibraryStore::listNotebooks({}).size(), 0);
    }

    void floatingTools() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(640,480);
        CanvasWidget c(&window);
        c.resize(window.size());
        window.show();
        c.setTool(ToolType::Pen);
        QRect toolsSaved, optionsSaved;
        {
            FloatingToolbar bar(&c, &window);
            bar.resize(window.size());
            bar.show();
            auto* tools = bar.findChild<EditorToolsBar*>();
            auto* options = bar.findChild<EditorOptionsBar*>();
            QVERIFY(tools && options);
            for (int i = 0; i < 4; ++i) {
                for (int j = 0; j < 4; ++j) {
                    bar.setDockMode(ToolbarDockMode(i));
                    bar.setOptionsMode(ToolbarDockMode(j));
                    const auto fixed = tools->itemRect(EditorToolsBar::toolKeyName(ToolType::Pen));
                    for (auto t : {ToolType::Select, ToolType::Hand, ToolType::Highlighter, ToolType::Eraser,
                                   ToolType::Fill, ToolType::Lasso, ToolType::Shape, ToolType::Polyline,
                                   ToolType::Text, ToolType::Laser, ToolType::Ballpoint, ToolType::Pen}) {
                        c.setTool(t);
                        QCOMPARE(tools->itemRect(EditorToolsBar::toolKeyName(ToolType::Pen)), fixed);
                        QVERIFY(bar.rect().contains(tools->geometry()));
                        QVERIFY(!bar.mask().contains(tools->pos()));
                        QVERIFY(options->isVisible());
                        QVERIFY(!tools->geometry().intersects(options->geometry()));
                        QVERIFY(bar.rect().contains(options->geometry()));
                        QVERIFY(!bar.mask().contains(options->pos()));
                        if (t == ToolType::Eraser) {
                            auto* panel = bar.findChild<EditorEraserPanel*>();
                            const auto pos = options->itemRect(QStringLiteral("erases")).center() - options->pos();
                            QTest::mouseClick(options, Qt::LeftButton, {}, pos);
                            QVERIFY(panel->isVisible());
                            QVERIFY(bar.rect().contains(panel->geometry()));
                            QVERIFY(!panel->geometry().intersects(options->geometry()));
                            QVERIFY(!panel->geometry().intersects(tools->geometry()));
                            const auto before = c.eraserTargets();
                            QTest::mouseClick(panel, Qt::LeftButton, {}, {30, 148});
                            QCOMPARE(c.eraserTargets().images, !before.images);
                            QVERIFY(panel->isVisible());
                            QTest::mouseClick(panel, Qt::LeftButton, {}, {30, 148});
                            QVERIFY(c.eraserTargets() == before);
                            QTest::mouseClick(options, Qt::LeftButton, {}, pos);
                            QVERIFY(!panel->isVisible());
                        }
                    }
                }
            }
            bar.setOptionsMode(ToolbarDockMode::Float);
            toolsSaved = tools->geometry();
            optionsSaved = options->geometry();
            // Tocar un grosor solo lo elige; tocarlo otra vez lo ajusta ahí mismo y otro toque cierra el ajuste.
            auto* fine = bar.findChild<EditorSliderPopover*>();
            const auto width = [&](int i) { return options->itemRect(QStringLiteral("width%1").arg(i)).center() - options->pos(); };
            c.setToolWidthSlot(ToolType::Pen, 2);
            QTest::mouseClick(options, Qt::LeftButton, {}, width(0));
            QCOMPARE(c.activeWidthSlot(ToolType::Pen), 0);
            QVERIFY(!fine->isVisible());
            QTest::mouseClick(options, Qt::LeftButton, {}, width(0));
            QVERIFY(fine->isVisible());
            QVERIFY(bar.rect().contains(fine->geometry()));
            QTest::mouseClick(fine, Qt::LeftButton, {}, {fine->width() - 1, 30});
            QCOMPARE(c.toolWidths(ToolType::Pen)[0], 24.); // el 10
            QTest::mouseClick(fine, Qt::LeftButton, {}, {1, 30});
            QCOMPARE(c.toolWidths(ToolType::Pen)[0], 0.3); // el 1
            QTest::mouseClick(options, Qt::LeftButton, {}, width(0));
            QVERIFY(!fine->isVisible());
            QTest::mouseClick(options, Qt::LeftButton, {}, width(2));
            QCOMPARE(c.activeWidthSlot(ToolType::Pen), 2);
            QVERIFY(!fine->isVisible());
            QTest::mouseClick(options, Qt::LeftButton, {}, width(2));
            QVERIFY(fine->isVisible());
            QTest::mouseClick(options, Qt::LeftButton, {}, width(2));
            QVERIFY(!fine->isVisible());
        }
        FloatingToolbar restored(&c, &window);
        restored.resize(window.size());
        restored.show();
        QCOMPARE(restored.findChild<EditorToolsBar*>()->geometry(),toolsSaved);
        QCOMPARE(restored.findChild<EditorOptionsBar*>()->geometry(),optionsSaved);
    }

    // Las barras guardan su dibujo: pase lo que pase, tiene que ser el mismo que recién hecho.
    void keptBarsNeverGoStale() {
        const ScopedTestPaths paths;
        qputenv("FINILY_TABLET", "1");
        const auto pc = qScopeGuard([] { qunsetenv("FINILY_TABLET"); });
        factoryPens();
        QWidget window;
        window.resize(1280, 800);
        CanvasWidget c(&window);
        c.resize(window.size());
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        auto* tools = bar.findChild<EditorToolsBar*>();
        auto* options = bar.findChild<EditorOptionsBar*>();
        auto* top = bar.findChild<EditorTopBar*>();
        const auto fresh = [&](const char* after) {
            QTest::qWait(260); // que terminen de moverse
            const auto shot = [](QWidget* w) { return w->grab().toImage(); };
            const QImage kept[] = {shot(tools), shot(options), shot(top)};
            tools->update();
            options->update();
            top->update();
            QVERIFY2(kept[0] == shot(tools) && kept[1] == shot(options) && kept[2] == shot(top), after);
        };
        bar.setNotebookTabs({{"Uno", false, true, false, false, {}}});
        fresh("abrir");
        for (const ToolType tool : {ToolType::Pen, ToolType::Highlighter, ToolType::Eraser, ToolType::Fill, ToolType::Text,
                                    ToolType::Select, ToolType::Laser, ToolType::Pen}) {
            bar.selectTool(tool);
            fresh("herramienta");
        }
        c.setToolColorIndex(ToolType::Pen, 2);
        c.setToolWidthSlot(ToolType::Pen, 0);
        fresh("color y grosor");
        c.setTool(ToolType::Pen);
        mouse(c, QEvent::MouseButtonPress, {300, 300});
        mouse(c, QEvent::MouseMove, {420, 330});
        mouse(c, QEvent::MouseButtonRelease, {420, 330});
        fresh("escribir"); // se enciende Deshacer
        c.undo();
        fresh("deshacer");
        bar.setNotebookTabs({{"Uno", true, true, false, false, {}}, {"Dos", false, false, false, false, {}}});
        fresh("documentos");
        EditorBar::setSizeIndex(2);
        const auto restore = qScopeGuard([] { EditorBar::setSizeIndex(1); });
        emit bar.findChild<EditorSettingsModal*>()->barsChanged();
        fresh("tamaño");
    }

    // En la tableta, pellizcar una página cargada no la redibuja en cada cuadro, y al parar queda exacta.
    void zoomingAHeavyPageStretchesWhatWasDrawn() {
        const ScopedTestPaths paths;
        qputenv("FINILY_TABLET", "1");
        const auto pc = qScopeGuard([] { qunsetenv("FINILY_TABLET"); });
        NotebookDocument doc;
        doc.resetNew();
        for (int i = 0; i < 6000; ++i)
            doc.strokes().append(makeLineStroke(QPointF((i % 60) * 18, (i / 60) * 7), QPointF((i % 60) * 18 + 90, (i / 60) * 7 + 5), 40));
        const QString path = paths.path(QStringLiteral("cargada.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(1100, 700);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({0, 0, 1});
        frame(c);
        const quint64 before = c.staticCacheRebuilds();
        for (int i = 0; i < 20; ++i) {
            QWheelEvent wheel({400, 300}, c.mapToGlobal(QPointF(400, 300)), {}, {0, 14}, Qt::NoButton, Qt::ControlModifier,
                              Qt::NoScrollPhase, false);
            QApplication::sendEvent(&c, &wheel);
            frame(c);
        }
        QCOMPARE_LE(c.staticCacheRebuilds() - before, quint64(5));
        QTest::qWait(150);
        frame(c);
        QCOMPARE_LE(maxDifference(frame(c), fullFrame(c)), 2);
        // Hacia fuera, lo que asoma por los bordes también se dibuja: nada en blanco.
        for (int i = 0; i < 4; ++i)
            c.zoomByFactor(0.98, {550, 350});
        const QImage moving = frame(c);
        const QImage still = fullFrame(c);
        const QRect edge(moving.width() - 6, moving.height() / 4, 6, 40);
        QCOMPARE_LE(maxDifference(moving.copy(edge), still.copy(edge)), 40);
    }

    // Tras acercar mucho, alejar de un pellizco enseña siempre la página: ni mesa negra ni redibujos a medias.
    void pinchingOutNeverFlashesTheDesk() {
        const ScopedTestPaths paths;
        qputenv("FINILY_TABLET", "1");
        const auto pc = qScopeGuard([] { qunsetenv("FINILY_TABLET"); });
        for (const PageFormat format : {PageFormat::Tablet, PageFormat::Infinite}) {
            NotebookDocument doc;
            doc.resetNew();
            doc.setPageFormat(format);
            for (int i = 0; i < 40; ++i)
                doc.strokes().append(makeLineStroke(QPointF(-600, -380 + i * 19), QPointF(600, -380 + i * 19), 20));
            const QString path = paths.path(QStringLiteral("hoja%1.finily").arg(int(format)));
            QVERIFY(doc.saveToFile(path, {}));
            CanvasWidget c;
            c.setUiDarkMode(true);
            c.resize(1100, 700);
            c.show();
            QVERIFY(c.loadFromFile(path));
            c.setViewport({550, 350, 12});
            frame(c);
            const quint64 rebuilds = c.staticCacheRebuilds();
            c.beginPinch();
            for (int i = 0; i < 24; ++i) {
                c.pinchViewport(0.88, {}, {550, 350});
                const QImage moving = frame(c);
                const Viewport vp = c.currentViewport();
                // El papel visible, muestreado: nada tan oscuro como la mesa salvo la propia tinta.
                QRect paper = moving.rect();
                if (format != PageFormat::Infinite)
                    paper &= QRectF(vp.x - 640 * vp.zoom, vp.y - 400 * vp.zoom, 1280 * vp.zoom, 800 * vp.zoom)
                                 .toAlignedRect().adjusted(3, 3, -3, -3);
                int dark = 0, all = 0;
                for (int y = paper.top(); y <= paper.bottom(); y += 5)
                    for (int x = paper.left(); x <= paper.right(); x += 5, ++all)
                        dark += qGray(moving.pixel(x, y)) < 20;
                QVERIFY2(dark * 100 < all * 30, qPrintable(QStringLiteral("paso %1: %2 de %3").arg(i).arg(dark).arg(all)));
                // Y la tinta de alrededor también está: junto al borde izquierdo del papel hay renglones.
                if (vp.zoom < 3.0 && vp.zoom > 0.9) {
                    int ink = 0;
                    const int x = std::max(paper.left(), int(vp.x - 590 * vp.zoom)) + 2;
                    for (int y = paper.top(); y <= paper.bottom(); ++y)
                        ink += qGray(moving.pixel(x, y)) < 160;
                    QVERIFY2(ink > 5, qPrintable(QStringLiteral("paso %1: %2").arg(i).arg(ink)));
                }
            }
            QCOMPARE(c.staticCacheRebuilds(), rebuilds);
            QCOMPARE_LE(c.overviewBuilds(), quint64(format == PageFormat::Infinite ? 5 : 1));
            c.endPinch();
            QCOMPARE_LE(maxDifference(frame(c), fullFrame(c)), 2);
        }
    }

    // Al abrir y al girar la tableta, el dibujo queda centrado y la flecha junto a «Nuevo».
    void emptyLibraryFollowsTheScreen() {
        const ScopedTestPaths paths;
        qputenv("FINILY_TABLET", "1");
        const auto pc = qScopeGuard([] { qunsetenv("FINILY_TABLET"); });
        const QString libDir = paths.path(QStringLiteral("library"));
        QVERIFY(QDir().mkpath(libDir));
        const auto old = qgetenv("FINILY_LIBRARY_DIR");
        auto restore = qScopeGuard([&] {
            if (old.isNull()) qunsetenv("FINILY_LIBRARY_DIR");
            else qputenv("FINILY_LIBRARY_DIR", old);
        });
        qputenv("FINILY_LIBRARY_DIR", libDir.toUtf8());
        HomeScreen home;
        home.refreshLibrary();
        home.resize(1280, 800);
        home.show();
        auto* empty = home.findChild<EmptyStateView*>();
        auto* list = home.findChild<QScrollArea*>(QStringLiteral("finilyHomeScroll"));
        QWidget* hint = nullptr;
        for (auto* child : home.findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
            if (dynamic_cast<FirstRunHint*>(child))
                hint = child;
        }
        QVERIFY(empty && list && hint);
        for (const QSize size : {QSize(1280, 800), QSize(800, 1280), QSize(1280, 800)}) {
            home.resize(size);
            QCoreApplication::processEvents();
            QVERIFY(empty->isVisible() && hint->isVisible());
            QVERIFY(std::abs(empty->geometry().center().y() - list->height() / 2) <= 2);
            const QWidget* add = home.findChild<HomeHeader*>()->newButton();
            const QRect button(add->mapTo(&home, QPoint(0, 0)), add->size());
            QCOMPARE(hint->geometry().right(), button.center().x() + 3);
            QVERIFY(hint->y() > button.bottom());
        }
    }

    // Tamaño, fijar y zurdo se notan al momento y las barras siguen enteras dentro de la ventana.
    void barsChangeSizeSideAndLock() {
        const ScopedTestPaths paths;
        factoryPens();
        QWidget window;
        window.resize(1280, 800);
        CanvasWidget c(&window);
        c.resize(window.size());
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        auto* tools = bar.findChild<EditorToolsBar*>();
        auto* options = bar.findChild<EditorOptionsBar*>();
        auto* settings = bar.findChild<EditorSettingsModal*>();
        QVERIFY(tools && options && settings);
        const auto restore = qScopeGuard([] {
            EditorBar::setSizeIndex(1);
            EditorBar::setLocked(false);
        });
        int last = 0;
        for (int i = 0; i < 3; ++i) {
            EditorBar::setSizeIndex(i);
            emit settings->barsChanged();
            QTRY_COMPARE(tools->width(), EditorBar::thick());
            QCOMPARE(options->height(), EditorBar::thick());
            QVERIFY(tools->width() > last);
            last = tools->width();
            QTRY_VERIFY(window.rect().contains(tools->geometry()) && window.rect().contains(options->geometry()));
        }
        const int free = tools->height();
        EditorBar::setLocked(true);
        emit settings->barsChanged();
        QVERIFY(tools->height() < free); // sin asa
    }

    void floatingMarginsAndOpacity() {
        const ScopedTestPaths paths;
        factoryPens();
        QWidget window;
        CanvasWidget c(&window);
        c.setPageFormat(PageFormat::A4);
        FloatingToolbar bar(&c, &window);
        auto* tools = bar.findChild<EditorToolsBar*>();
        auto* options = bar.findChild<EditorOptionsBar*>();
        auto* top = bar.findChild<EditorTopBar*>();
        auto* pages = bar.findChild<EditorPageCapsule*>();
        auto* settings = bar.findChild<EditorSettingsModal*>();
        window.show();
        for (const QSize size : {QSize(960,640), QSize(1440,900)}) {
            window.resize(size);
            c.resize(size);
            bar.resize(size);
            bar.setNotebookTabs({{"Uno",false,true,false,false,{}}});
            QVERIFY(top->x() >= 10 && top->y() >= 10);
            for (int i = 0; i < 4; ++i) {
                bar.setDockMode(ToolbarDockMode(i));
                for (int j = 0; j < 4; ++j) {
                    bar.setOptionsMode(ToolbarDockMode(j));
                    const QRect fixed = tools->geometry();
                    for (auto t : {ToolType::Highlighter, ToolType::Fill, ToolType::Shape, ToolType::Eraser}) {
                        bar.selectTool(t);
                        QCOMPARE(tools->geometry(), fixed);
                        QVERIFY(!tools->geometry().intersects(options->geometry()));
                        for (auto* dock : std::initializer_list<EditorBar*>{tools, options}) {
                            QVERIFY(!pages->geometry().intersects(dock->geometry()));
                            if (dock->width() > dock->height())
                                QVERIFY(std::abs(dock->geometry().center().x() - bar.rect().center().x()) <= 1
                                        // abajo se corre lo justo para dejar sitio a la cápsula de páginas
                                        || (dock->y() > bar.height() / 2 && dock->geometry().center().x() < bar.rect().center().x()
                                            && pages->x() - 1 - dock->geometry().right() == 10));
                            if (size.width() == 1440) // y la cápsula no salta hacia la hoja
                                QCOMPARE(bar.height() - 1 - pages->geometry().bottom(), 14);
                            for (auto island : top->islands())
                                QVERIFY(!dock->geometry().intersects(island.translated(top->pos())));
                        }
                        if (i == 2 || j == 2)
                            QCOMPARE(bar.height() - 1 - std::max(tools->geometry().bottom(),options->geometry().bottom()), 14);
                    }
                }
            }
        }
        bar.setDockMode(ToolbarDockMode::Top);
        bar.setOptionsMode(ToolbarDockMode::Left);
        bar.setNotebookTabs({{"Uno",false,true,false,false,{}}, {"Dos",false,false,false,false,{}}});
        QVERIFY(tools->y() < top->geometry().bottom());
        auto fixed = tools->geometry();
        bar.selectTool(ToolType::Hand);
        QCOMPARE(tools->geometry(), fixed);
        QCOMPARE(window.childAt(fixed.center().x(), fixed.bottom()+5), &c);

        // Fila superior: título con el menú de documentos abiertos, deshacer y acciones.
        QCOMPARE(top->height(), 50);
        const auto topIslands = top->islands();
        QCOMPARE(topIslands.size(), 3);
        QCOMPARE_LE(topIslands.at(2).width(), drawsWindowControls() ? 390 : 280);
        auto* docsPop = bar.findChild<EditorDocsPopover*>();
        QVERIFY(docsPop);
        QVERIFY(!docsPop->isVisible());
        const QPoint titleCenter = top->mapFromParent(top->titleButtonRect().center());
        QTest::mouseClick(top, Qt::LeftButton, {}, titleCenter);
        QVERIFY(docsPop->isVisible());
        QSignalSpy switchSpy(&bar, &FloatingToolbar::switchTabRequested);
        QTest::mouseClick(docsPop, Qt::LeftButton, {}, QPoint(120, 8 + 54 + 27));
        QCOMPARE(switchSpy.count(), 1);
        QCOMPARE(switchSpy.first().first().toInt(), 1);
        QVERIFY(!docsPop->isVisible());

        // Doble clic de verdad (el segundo clic también se suelta): sale el campo y la lista no queda debajo.
        QTest::mouseClick(top, Qt::LeftButton, {}, titleCenter);
        QTest::mouseDClick(top, Qt::LeftButton, {}, titleCenter);
        auto* renameEdit = top->findChild<QLineEdit*>();
        QVERIFY(renameEdit->isVisible());
        QVERIFY(!docsPop->isVisible());
        QTest::keyClick(renameEdit, Qt::Key_Escape);
        QVERIFY(!renameEdit->isVisible());
        QTest::mouseClick(top, Qt::LeftButton, {}, titleCenter); // y el clic siguiente vuelve a abrirla
        QVERIFY(docsPop->isVisible());
        QTest::mouseClick(top, Qt::LeftButton, {}, titleCenter);
        QVERIFY(!docsPop->isVisible());

        // Cápsula inferior derecha: zoom en pizarras infinitas, páginas + zoom en multipágina, cero choques en 16 combinaciones.
        QVERIFY(pages->isVisible());
        QCOMPARE(pages->height(), 50);
        const double z0 = c.viewport().zoom;
        QTest::mouseClick(pages, Qt::LeftButton, {}, QPoint(pages->width() - 25, 25)); // botón +
        QTRY_VERIFY(c.viewport().zoom > z0);
        const double z1 = c.viewport().zoom;
        QTest::mouseClick(pages, Qt::LeftButton, {}, QPoint(pages->width() - 125, 25)); // botón −
        QTRY_VERIFY(c.viewport().zoom < z1);
        // Pizarra infinita de 1 página: la cápsula también deja agregarle hojas.
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        bar.refreshFromCanvas();
        QVERIFY(pages->isVisible());
        const int boardCapW = pages->width();
        QCOMPARE_LE(boardCapW, 250);
        // Cuaderno multipágina: cápsula con páginas + zoom y sin choques en las 16 combinaciones.
        c.setPageFormat(PageFormat::A4);
        c.addPage();
        bar.refreshFromCanvas();
        QCOMPARE_GE(pages->width(), boardCapW);
        for (int i = 0; i < 4; ++i) {
            bar.setDockMode(ToolbarDockMode(i));
            for (int j = 0; j < 4; ++j) {
                bar.setOptionsMode(ToolbarDockMode(j));
                bar.selectTool(ToolType::Pen);
                QVERIFY(!pages->geometry().intersects(tools->geometry()));
                QVERIFY(!pages->geometry().intersects(options->geometry()));
                QVERIFY(bar.rect().contains(pages->geometry()));
            }
        }
        // Las dos barras miden lo mismo de grueso; el borrador empieza sin borrar imágenes; Ajustes > Apariencia lleva sus segmentados.
        bar.setDockMode(ToolbarDockMode::Top);
        bar.setOptionsMode(ToolbarDockMode::Top);
        bar.selectTool(ToolType::Pen);
        QCOMPARE(tools->height(), EditorBar::kThick);
        QCOMPARE(options->height(), EditorBar::kThick);
        removeAppSetting(QStringLiteral("eraser/targetImages"));
        CanvasWidget freshCanvas;
        QVERIFY(!freshCanvas.eraserTargets().images);
        // Un toque en un lápiz lo elige, y en el que ya está no abre nada.
        const auto tapOption = [&](const char* key) {
            QTest::mouseClick(options, Qt::LeftButton, {}, options->itemRect(QString::fromLatin1(key)).center() - options->pos());
        };
        tapOption("pen0");
        const int firstTip = c.penTip();
        tapOption("pen0");
        QCOMPARE(c.penTip(), firstTip);
        QVERIFY(!bar.findChild<EditorSliderPopover*>()->isVisible());
        tapOption("pen1");
        QCOMPARE(c.penTip(), int(PenTip::Ballpoint));
        // Cada uno recuerda lo suyo, también al volver de otra herramienta.
        bar.usePen(1);
        c.setToolColorIndex(ToolType::Pen, 3);
        c.setToolWidthSlot(ToolType::Pen, 0);
        bar.usePen(0);
        c.setToolColorIndex(ToolType::Pen, 1);
        c.setToolWidthSlot(ToolType::Pen, 2);
        bar.selectTool(ToolType::Eraser);
        bar.usePen(1);
        QCOMPARE(c.activeColorIndex(ToolType::Pen), 3);
        QCOMPARE(c.activeWidthSlot(ToolType::Pen), 0);
        bar.usePen(0);
        QCOMPARE(c.activeColorIndex(ToolType::Pen), 1);
        QCOMPARE(c.activeWidthSlot(ToolType::Pen), 2);
        bar.openSettingsModal(QStringLiteral("apariencia")); // tema y documentos
        QList<EditorSegControl*> visibleSegs;
        for (EditorSegControl* s : settings->findChildren<EditorSegControl*>())
            if (s->isVisible())
                visibleSegs.append(s);
        QCOMPARE(visibleSegs.size(), 4); // modo, barras, tamaño y pestañas sin submenú
        auto* settingsForm = settings->findChild<EditorForm*>();
        QVERIFY(settingsForm->rowRect(QStringLiteral("barras")).isEmpty());
        QVERIFY(!settingsForm->rowRect(QStringLiteral("barSize")).isEmpty() && !settingsForm->rowRect(QStringLiteral("openDocs")).isEmpty());
        bar.closeOpenModal();

        // Elementos se abre y se cierra con su botón, y elegir una herramienta también lo cierra.
        const auto tapElements = [&] {
            QTest::mouseClick(tools, Qt::LeftButton, {}, tools->itemRect(QStringLiteral("elements")).center() - tools->pos());
        };
        auto* elements = bar.findChild<EditorElementsPanel*>();
        QVERIFY(elements && !elements->isVisible());
        tapElements();
        QVERIFY(elements->isVisible());
        QVERIFY(bar.rect().contains(elements->geometry()));
        QVERIFY(!elements->geometry().intersects(options->geometry()));
        tapElements();
        QVERIFY(!elements->isVisible());
        tapElements();
        bar.selectTool(ToolType::Eraser);
        QVERIFY(!elements->isVisible());
    }

    void savedWidthsAndTrack() {
        const ScopedTestPaths paths;
        factoryPens();
        writeAppSetting("bank/pen/widths", QVariantList{.65, 2.4, 4.55});
        writeAppSetting("bank/pen/activeSlot", 1);
        writeAppSetting("ink/penTip", int(PenTip::Fountain));
        removeAppSetting(QStringLiteral("bank/ink1")); // como quien viene de una versión sin memoria por lápiz
        writeAppSetting("bank/eraser/widths", QVariantList{12., 7., 115.});
        removeAppSetting(QStringLiteral("bank/widthScale")); // de antes de la escala del 1 al 10
        QWidget window;
        window.resize(960, 640);
        CanvasWidget c(&window);
        load(c, paths);
        c.setTool(ToolType::Pen);
        const double original = c.pageDataAt(0)->strokes.first().size;
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        auto* options = bar.findChild<EditorOptionsBar*>();
        auto* slider = bar.findChild<EditorSliderPopover*>();
        auto open = [&] {
            QTest::mouseClick(options, Qt::LeftButton, {},
                              options->widthRect().center() - options->pos());
            QVERIFY(slider->isVisible());
        };
        open();
        const auto shown = slider->value();
        QCOMPARE_GT(shown, 0.);
        const double five = widthscale::widthAt(widthscale::Family::Pen, 5), six = widthscale::widthAt(widthscale::Family::Pen, 6);
        QCOMPARE(c.strokeSize(), five); // 2.4 pasó al 5, y abrirlo no lo cambia
        QTest::mouseClick(slider, Qt::LeftButton, {}, {slider->width()/2, 30});
        QCOMPARE(slider->value(), 5.0 / 9.0); // solo se detiene en los pasos
        QCOMPARE_GT(slider->value(), shown);
        QCOMPARE(c.strokeSize(), six);
        QTest::mouseClick(options, Qt::LeftButton, {},
                          options->widthRect().center() - options->pos());
        QVERIFY(!slider->isVisible());
        mouse(c, QEvent::MouseButtonPress, {420, 520});
        mouse(c, QEvent::MouseMove, {460, 520});
        mouse(c, QEvent::MouseButtonRelease, {490, 520});
        QCOMPARE(c.pageDataAt(0)->strokes.last().size, six);
        QCOMPARE(c.pageDataAt(0)->strokes.first().size, original);
        c.setToolWidthSlot(ToolType::Pen, 0);
        open();
        QCOMPARE_GT(slider->value(), 0.); // 0.65 pasó al 3
        const auto factory = widthscale::factoryWidths(widthscale::Family::Pen);
        QCOMPARE(c.strokeSize(), factory[0]);
        c.setTool(ToolType::Eraser);
        c.setToolWidthSlot(ToolType::Eraser, 2);
        open();
        QCOMPARE_GT(slider->value(), 0.5);
        const auto eraser = widthscale::factoryWidths(widthscale::Family::Eraser); // iban desordenados
        QCOMPARE(c.toolWidths(ToolType::Eraser), eraser);
        CanvasWidget restored;
        const auto pen = restored.toolWidths(ToolType::Pen);
        QCOMPARE(pen[0], factory[0]);
        QCOMPARE(pen[1], six);
        QCOMPARE(pen[2], factory[2]);
        QCOMPARE(restored.toolWidths(ToolType::Eraser), eraser);
    }

    // Una sola escala del 1 al 10 para los tres puntos: gradual, sin topes entre ellos y con paso único desde lo de antes.
    void widthScaleIsShared() {
        using widthscale::Family;
        for (const Family f : {Family::Pen, Family::Highlighter, Family::Eraser, Family::Laser}) {
            const double grow = widthscale::widthAt(f, 2) / widthscale::widthAt(f, 1);
            for (int n = 1; n <= widthscale::kSteps; ++n) {
                QCOMPARE(widthscale::stepOf(f, widthscale::widthAt(f, n)), n);
                if (n > 1)
                    QVERIFY(std::abs(widthscale::widthAt(f, n) / widthscale::widthAt(f, n - 1) - grow) < 0.04);
            }
        }
        const ScopedTestPaths paths;
        writeAppSetting("bank/ink1", QVariantList{30., 2.4, 8., 0, "#dc2626"});
        writeAppSetting("bank/highlighter/widths", QVariantList{4., 12., 50.});
        writeAppSetting("pen/case", QStringList{"1|#dc2626|30|2.4|8|0|1|0", "4|#16a34a|1.2|2.4|4.5|1|1|0", "0|#0d9488|0.3|2.1|24|0|1|0"});
        removeAppSetting(QStringLiteral("bank/widthScale"));
        {
            CanvasWidget c;
            QCOMPARE(c.toolWidths(ToolType::Pen), widthscale::factoryWidths(Family::Pen));
            QCOMPARE(c.toolWidths(ToolType::Highlighter), widthscale::widthsAt(Family::Highlighter, {2, 5, 9}));
            const QStringList pens = readAppSetting("pen/case").toStringList();
            const auto nib = widthscale::factoryWidths(Family::Pen, int(PenTip::Calligraphy));
            QCOMPARE(pens.at(0), QStringLiteral("1|#dc2626|0.79|2.1|5.57|0|1|0"));
            QCOMPARE(pens.at(1), QStringLiteral("4|#16a34a|%1|%2|%3|1|1|0").arg(nib[0]).arg(nib[1]).arg(nib[2]));
            QCOMPARE(pens.at(2), QStringLiteral("0|#0d9488|0.3|2.1|24|0|1|0"));
            // El punto chico puede llegar al 10, igual que el grande.
            c.setTool(ToolType::Pen);
            c.setToolWidthSlot(ToolType::Pen, 0);
            c.setToolFineWidth(ToolType::Pen, widthscale::widthAt(Family::Pen, 10));
        }
        CanvasWidget again;
        QCOMPARE(again.toolWidths(ToolType::Pen)[0], 24.);
    }

    // Uso real del resaltador: apoyar, quedarse quieto, arrastrar, soltar; con cada punta, ratón y lápiz.
    void highlighterStartsStillAndMoves() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.newDocument();
        c.resize(900, 640);
        c.show();
        c.setTool(ToolType::Highlighter);
        const QPointingDevice device(QStringLiteral("lápiz"), 7, QInputDevice::DeviceType::Stylus,
                                     QPointingDevice::PointerType::Pen,
                                     QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 1);
        const auto pen = [&](QEvent::Type type, QPointF at) {
            QTabletEvent e(type, &device, at, c.mapToGlobal(at), 0.5, 0, 0, 0, 0, 0, Qt::NoModifier,
                           Qt::LeftButton, type == QEvent::TabletRelease ? Qt::NoButton : Qt::LeftButton);
            QApplication::sendEvent(&c, &e);
        };
        for (const int tip : {0, 1, 2}) {
            c.setHighlighterTip(tip);
            for (const double travel : {0.0, 0.01, 1.0, 300.0}) {
                for (const bool stylus : {false, true}) {
                    const auto send = [&](int phase, QPointF at) {
                        if (stylus)
                            pen(phase == 0 ? QEvent::TabletPress : phase == 1 ? QEvent::TabletMove : QEvent::TabletRelease, at);
                        else
                            mouse(c, phase == 0 ? QEvent::MouseButtonPress : phase == 1 ? QEvent::MouseMove
                                                                                       : QEvent::MouseButtonRelease, at);
                        c.grab();
                    };
                    const QPointF from(200, 150 + tip * 100);
                    send(0, from);
                    for (int i = 0; i < 4; ++i)
                        send(1, from);
                    for (int i = 1; i <= 12; ++i)
                        send(1, from + QPointF(travel * i / 12, 0));
                    send(2, from + QPointF(travel, 0));
                }
            }
        }
        QVERIFY(c.pageDataAt(0)->strokes.size() >= 6);
    }

    // Con el lienzo real y ampliado: el borrador recorta el borde del resaltado, lo que queda en
    // pantalla es lo mismo que un repintado entero, y deshacer lo devuelve igual.
    void highlightTrimAndUndo() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.newDocument(); // sin lo que dejó guardado otra prueba
        c.resize(900, 640);
        c.show();
        const auto drag = [&](QPointF a, QPointF b) {
            mouse(c, QEvent::MouseButtonPress, a);
            for (int i = 1; i <= 40; ++i)
                mouse(c, QEvent::MouseMove, a + (b - a) * (i / 40.0));
            mouse(c, QEvent::MouseButtonRelease, b);
        };
        const auto shot = [&] {
            const QImage quick = c.grab().toImage();
            const Viewport at = c.currentViewport();
            c.setViewport({at.x, at.y, at.zoom * 2.0}); // ir y volver obliga a repintarlo todo
            c.grab();
            c.setViewport(at);
            return std::pair(quick, c.grab().toImage());
        };
        c.setTool(ToolType::Highlighter);
        c.setStrokeSize(30);
        drag({200, 300}, {700, 300});
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 1);
        const Viewport vp = c.currentViewport();
        Viewport closer = vp;
        closer.zoom = vp.zoom * 3.0;
        closer.x = 450 - (450 - vp.x) * 3.0;
        closer.y = 300 - (300 - vp.y) * 3.0;
        c.setViewport(closer);
        const QImage before = shot().second;

        c.setTool(ToolType::Eraser);
        c.setEraserMode(EraserMode::Partial);
        c.setEraserSize(6);
        const double top = 300 - 15 * vp.zoom * 3.0;
        drag({10, top}, {890, top + 3});
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 1); // no parte la franja
        QVERIFY(!c.pageDataAt(0)->strokes.first().contours.isEmpty());
        mouse(c, QEvent::MouseMove, {5, 630}); // aparta el cursor del borrador
        const auto [quick, full] = shot();
        QCOMPARE(quick, full);
        QCOMPARE(quick.pixel(450, 300), before.pixel(450, 300));
        QVERIFY(quick.pixel(450, int(top) + 5) != before.pixel(450, int(top) + 5));

        c.undo();
        QVERIFY(c.pageDataAt(0)->strokes.first().contours.isEmpty());
        const auto [undone, undoneFull] = shot();
        QCOMPARE(undone, undoneFull);
        QCOMPARE(undone, before);
    }

    void filteredErase() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        for (auto tool : {ToolType::Pen, ToolType::Highlighter})
            doc.strokes().append(makeLineStroke({90,100}, {110,100}, 12, 2, tool));
        doc.shapes().append(makeShape(ShapeKind::Line, {{90,100}, {110,100}}));
        ImageItem image;
        image.id = freshId();
        image.rect = QRectF(90,90,20,20);
        image.image = QImage(20,20,QImage::Format_RGB32);
        image.image.fill(Qt::red);
        doc.images().append(image);
        const auto path = paths.path(QStringLiteral("filtros.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(640,480);
        c.show();
        for (auto mode : {EraserMode::Partial, EraserMode::Stroke, EraserMode::Area}) {
            for (int mask : {1,2,4,8,5,10,15}) {
                QVERIFY(c.loadFromFile(path));
                c.setViewport({0,0,1});
                c.setTool(ToolType::Eraser);
                c.setEraserMode(mode);
                c.setEraserSize(60);
                c.setEraserTargets({bool(mask&1),bool(mask&2),bool(mask&4),bool(mask&8)});
                auto remaining = [&] {
                    const auto& page = *c.pageDataAt(0);
                    int bits = (page.shapes.isEmpty() ? 0 : 4) | (page.images.isEmpty() ? 0 : 8);
                    for (const auto& s : page.strokes)
                        bits |= s.tool == ToolType::Highlighter ? 2 : 1;
                    return bits;
                };
                QCOMPARE(remaining(), 15);
                if (mode == EraserMode::Area) {
                    mouse(c, QEvent::MouseButtonPress, {50,50});
                    mouse(c, QEvent::MouseMove, {150,50});
                    mouse(c, QEvent::MouseMove, {150,150});
                    mouse(c, QEvent::MouseMove, {50,150});
                    QCOMPARE(remaining(), 15);
                    mouse(c, QEvent::MouseButtonRelease, {50,50});
                } else {
                    mouse(c, QEvent::MouseButtonPress, {100,100});
                    mouse(c, QEvent::MouseButtonRelease, {100,100});
                }
                QCOMPARE(remaining(), 15 ^ mask);
                c.undo();
                QCOMPARE(remaining(), 15);
                c.redo();
                QCOMPARE(remaining(), 15 ^ mask);
            }
        }
    }

    void laserSeconds() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.setLaserDurationMs(3000);
        QCOMPARE(c.laserDurationMs(), 3000);
        c.resize(640, 480);
        c.show();
        c.setTool(ToolType::Laser);
        c.setLaserMode(LaserMode::Trail);
        const auto paper = frame(c).copy(150, 80, 100, 40);
        mouse(c, QEvent::MouseButtonPress, {100, 100});
        mouse(c, QEvent::MouseMove, {200, 100});
        mouse(c, QEvent::MouseMove, {300, 100});
        mouse(c, QEvent::MouseButtonRelease, {300, 100});
        QTest::qWait(1200);
        QVERIFY(frame(c).copy(150, 80, 100, 40) != paper);
        QTRY_VERIFY_WITH_TIMEOUT(frame(c).copy(150, 80, 100, 40) == paper, 2500);
        QVERIFY(c.pageDataAt(0)->strokes.isEmpty());
        QVERIFY(!c.canUndo());
        c.setLaserMode(LaserMode::Dot);
        CanvasWidget restored;
        QCOMPARE(restored.laserMode(), LaserMode::Dot);
        QCOMPARE(restored.laserDurationMs(), 3000);
    }

    // El proyector muestra la tinta en vivo, la ya escrita y el láser, y al deshacer se limpia.
    void audienceSeesTheSheet() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(640, 480);
        c.show();
        auto* view = new AudienceView(&c);
        view->resize(1280, 720);
        view->show();
        const auto shot = [&] {
            frame(c);
            QTest::qWait(260); // lo que tarda el puntero en apagarse
            return view->grab().toImage();
        };
        const auto leave = [&] {
            QEvent away(QEvent::Leave);
            QApplication::sendEvent(&c, &away);
        };
        const QImage blank = shot();
        QCOMPARE(shot(), blank);
        for (const ToolType tool : {ToolType::Pen, ToolType::Eraser, ToolType::Select}) { // el puntero sale y se va
            c.setTool(tool);
            QMouseEvent hover(QEvent::MouseMove, QPointF(320, 240), c.mapToGlobal(QPointF(320, 240)),
                              Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&c, &hover);
            const QImage pointed = shot();
            QVERIFY(pointed != blank);
            QCOMPARE(pointed.copy(0, 0, 300, 720), blank.copy(0, 0, 300, 720)); // y solo donde señala
            leave();
            QCOMPARE(shot(), blank);
        }
        c.setTool(ToolType::Pen);
        mouse(c, QEvent::MouseButtonPress, {200, 200});
        mouse(c, QEvent::MouseMove, {300, 220});
        mouse(c, QEvent::MouseMove, {400, 240});
        QVERIFY(shot() != blank);
        mouse(c, QEvent::MouseButtonRelease, {400, 240});
        leave();
        const QImage written = shot();
        QVERIFY(written != blank);
        c.setTool(ToolType::Laser);
        mouse(c, QEvent::MouseButtonPress, {200, 350});
        mouse(c, QEvent::MouseMove, {400, 350});
        QVERIFY(shot() != written);
        mouse(c, QEvent::MouseButtonRelease, {400, 350});
        leave();
        QTRY_COMPARE_WITH_TIMEOUT(shot(), written, 4000);
        c.undo();
        QCOMPARE(shot(), blank);
        QPointer<AudienceView> gone(view);
        view->close();
        QTRY_VERIFY(gone.isNull());
        frame(c);
    }

    // Lo marcado no lo ven los alumnos hasta que sale: con Siguiente o tocándolo, y se escribe poco a poco.
    void stepsAppearToTheAudience() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.newDocument(); // sin lo que dejó guardado otra prueba
        c.resize(640, 480);
        c.show();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        const auto line = [&](double y) {
            mouse(c, QEvent::MouseButtonPress, {200, y});
            for (int x = 210; x <= 400; x += 10)
                mouse(c, QEvent::MouseMove, {double(x), y});
            mouse(c, QEvent::MouseButtonRelease, {400, y});
        };
        const auto mark = [&](double y) {
            c.setTool(ToolType::Select);
            mouse(c, QEvent::MouseButtonPress, {300, y});
            mouse(c, QEvent::MouseButtonRelease, {300, y});
            QVERIFY(c.hasSelection());
            c.toggleSelectionStep();
            QVERIFY(c.selectionHasStep());
            c.clearSelection();
        };
        const auto stepOf = [&](int stroke) { return c.pageDataAt(0)->strokes.at(stroke).step; };
        c.setTool(ToolType::Pen);
        line(100);
        line(200);
        line(300);
        mark(200);
        mark(300);
        QVERIFY(stepOf(0) == 0 && stepOf(1) == 1 && stepOf(2) == 2);
        c.undo();
        QCOMPARE(stepOf(2), 0);
        c.redo();
        QCOMPARE(stepOf(2), 2);

        QTemporaryDir dir; // se guarda en el cuaderno
        const QString file = dir.filePath("pasos.finily");
        QVERIFY(c.saveToFile(file, true, true));
        CanvasWidget reopened;
        QVERIFY(reopened.loadFromFile(file));
        QCOMPARE(reopened.pageDataAt(0)->strokes.at(1).step, 1);

        c.setTool(ToolType::Pen);
        auto* view = new AudienceView(&c);
        view->resize(1280, 960); // el doble: y = 200 cae en 400
        view->show();
        const auto shot = [&] {
            frame(c);
            QTest::qWait(60);
            return view->grab().toImage();
        };
        const auto inkIn = [&](const QImage& img, int y, int x0, int x1) {
            const int paper = qGray(img.pixel(20, 20));
            int n = 0;
            for (int py = y * 2 - 8; py <= y * 2 + 8; ++py)
                for (int px = x0 * 2; px < x1 * 2; ++px)
                    n += qAbs(qGray(img.pixel(px, py)) - paper) > 90;
            return n;
        };
        const auto brightest = [&](double y) { // el profesor ve tenue lo que falta
            const QImage at = frame(c).copy(250, int(y) - 6, 100, 12);
            int top = 0;
            for (int py = 0; py < at.height(); ++py)
                for (int px = 0; px < at.width(); ++px)
                    top = std::max(top, qAbs(qGray(at.pixel(px, py)) - qGray(at.pixel(0, 0))));
            return top;
        };
        QImage img = shot();
        QVERIFY(brightest(200) > 20);
        QVERIFY(brightest(200) < brightest(100) / 2);
        QVERIFY(inkIn(img, 100, 200, 400) > 100);
        QCOMPARE(inkIn(img, 200, 200, 400), 0);
        QCOMPARE(inkIn(img, 300, 200, 400), 0);

        // Tocar el segundo lo adelanta, sin dejar ningún punto escrito.
        const auto count = [&] { return c.pageDataAt(0)->strokes.size(); };
        const auto written = count();
        const ToolType writing = c.tool();
        for (const ToolType tool : {ToolType::Select, ToolType::Lasso, ToolType::Show}) { // solo Mostrar muestra
            QVERIFY(c.isStepPending(2));
            c.setTool(tool);
            mouse(c, QEvent::MouseButtonPress, {300, 300});
            mouse(c, QEvent::MouseButtonRelease, {300, 300});
        }
        c.clearSelection();
        c.setTool(writing);
        QCOMPARE(count(), written);
        QVERIFY(c.isStepPending(1) && !c.isStepPending(2));
        QTest::qWait(90);
        img = view->grab().toImage(); // a medio escribir: empezó por la izquierda
        QVERIFY(inkIn(img, 300, 200, 220) > 0);
        QCOMPARE(inkIn(img, 300, 380, 400), 0);
        QTest::qWait(500);
        img = shot();
        QVERIFY(inkIn(img, 300, 380, 400) > 0);
        QCOMPARE(inkIn(img, 200, 200, 280), 0);

        // Escribir empezando encima de algo por mostrar escribe, no lo muestra.
        mouse(c, QEvent::MouseButtonPress, {300, 200});
        mouse(c, QEvent::MouseMove, {300, 220});
        mouse(c, QEvent::MouseMove, {300, 240});
        mouse(c, QEvent::MouseButtonRelease, {300, 240});
        QCOMPARE(count(), written + 1);
        QVERIFY(c.isStepPending(1));
        c.undo();

        // En pausa no cambia nada; al quitarla sale el resultado.
        const auto leave = [&] {
            QEvent away(QEvent::Leave);
            QApplication::sendEvent(&c, &away);
            QTest::qWait(260);
        };
        leave();
        const QImage before = shot();
        view->setFrozen(true);
        QVERIFY(c.showNextStep());
        QVERIFY(!c.showNextStep());
        line(400);
        QCOMPARE(shot(), before);
        view->setFrozen(false);
        leave();
        img = shot();
        QVERIFY(inkIn(img, 200, 380, 400) > 0);
        QVERIFY(inkIn(img, 400, 200, 400) > 100);

        const auto lit = [&] { // el brillo azul del paso señalado, junto a la raya de y = 300
            const QImage now = shot();
            int n = 0;
            for (int px = 420; px < 780; ++px) {
                const QColor at = now.pixelColor(px, 605);
                n += at.blue() - at.red() > 25;
            }
            return n;
        };
        const int off = lit();
        c.focusStep(2);
        QVERIFY(lit() > off + 200);
        c.focusStep(2); // otra vez lo apaga
        QCOMPARE(lit(), off);
        const int complete = inkIn(shot(), 300, 200, 400);
        c.repeatStep(2); // se borra y se vuelve a escribir, y al final queda igual
        QTest::qWait(30);
        const int again = inkIn(view->grab().toImage(), 300, 200, 400);
        QVERIFY2(again < complete / 2, qPrintable(QString::number(again)));
        QVERIFY(!c.isStepPending(2)); // para el profesor sigue mostrado
        QTRY_COMPARE(inkIn(shot(), 300, 200, 400), complete);
        QVERIFY(c.hideLastStep());
        QVERIFY(c.isStepPending(1) && !c.isStepPending(2));
        QVERIFY(!c.canRepeatStep(1));
        QCOMPARE(inkIn(shot(), 200, 200, 400), 0);
        c.hideAllSteps();
        QCOMPARE(inkIn(shot(), 300, 200, 400), 0);
        view->close();
        QVERIFY(!c.isStepPending(1)); // sin alumnos, todo normal
    }

    // Con el panel abierto basta tocar o encerrar para ir poniendo pasos; allí se ordenan y se juntan.
    void stepsArePickedInOrder() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(1200, 760);
        CanvasWidget c(&window);
        c.resize(window.size());
        c.newDocument();
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setTool(ToolType::Pen);
        const auto drag = [&](QPointF a, QPointF b) {
            mouse(c, QEvent::MouseButtonPress, a);
            for (int i = 1; i <= 10; ++i)
                mouse(c, QEvent::MouseMove, a + (b - a) * (i / 10.0));
            mouse(c, QEvent::MouseButtonRelease, b);
        };
        const auto tap = [&](QPointF at) {
            mouse(c, QEvent::MouseButtonPress, at);
            mouse(c, QEvent::MouseButtonRelease, at);
        };
        for (int i = 0; i < 4; ++i)
            drag({300.0, 200.0 + i * 80}, {400.0, 200.0 + i * 80});
        const auto order = [&] {
            QVector<int> steps;
            for (const Stroke& s : c.pageDataAt(0)->strokes)
                steps.append(s.step);
            return steps;
        };
        bar.setStepsPanelOpen(true);
        auto* panel = bar.findChild<QWidget*>("stepsPanel");
        QVERIFY(panel && panel->isVisible() && bar.mask().contains(panel->geometry().center()));
        QCOMPARE(c.tool(), ToolType::Select);
        tap({350, 360});
        tap({350, 200});
        QCOMPARE(order(), (QVector<int>{2, 0, 1, 0}));
        tap({350, 200}); // tocar otra vez solo lo señala
        QCOMPARE(order(), (QVector<int>{2, 0, 1, 0}));
        const QPointF before(c.pageDataAt(0)->strokes[1].points[0].x, c.pageDataAt(0)->strokes[1].points[0].y);
        drag({250, 260}, {460, 460}); // encierra los que quedan sueltos: un solo paso, y nada se mueve
        QCOMPARE(order(), (QVector<int>{2, 3, 1, 3}));
        QCOMPARE(QPointF(c.pageDataAt(0)->strokes[1].points[0].x, c.pageDataAt(0)->strokes[1].points[0].y), before);
        QVERIFY(!c.hasSelection());

        c.moveStep(2, 0);
        QCOMPARE(order(), (QVector<int>{3, 1, 2, 1}));
        c.undo();
        QCOMPARE(order(), (QVector<int>{2, 3, 1, 3}));
        c.joinStep(1);
        QCOMPARE(order(), (QVector<int>{1, 3, 1, 3}));
        QCOMPARE(c.steps().size(), 2);
        c.removeStep(3);
        QCOMPARE(order(), (QVector<int>{1, 0, 1, 0}));

        bar.setStepsPanelOpen(false); // y la flecha vuelve a elegir
        tap({350, 280});
        QVERIFY(c.hasSelection());
        QCOMPARE(order(), (QVector<int>{1, 0, 1, 0}));
    }

    // En una figura llena de cosas se elige cada una: el triángulo ya puesto no le gana a lo que falta.
    void eachPartOfAFigureIsItsOwnStep() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 700);
        NotebookDocument made;
        made.resetNew();
        made.shapes() = {makeShape(ShapeKind::Triangle, {{200, 600}, {700, 600}, {400, 200}}),
                         makeShape(ShapeKind::AngleMarker, {{200, 600}, {320, 600}, {272, 504}})};
        const QString path = paths.path(QStringLiteral("figura.finily"));
        QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
        c.setViewport({0.0, 0.0, 1.0});
        const auto tap = [&](QPointF at) {
            mouse(c, QEvent::MouseButtonPress, at);
            mouse(c, QEvent::MouseButtonRelease, at);
        };
        const auto order = [&] {
            const auto& s = c.pageDataAt(0)->shapes;
            return QPair(s[0].step, s[1].step);
        };
        c.setTool(ToolType::Select);
        c.setPreparingSteps(true);
        tap({550, 400});
        QCOMPARE(order(), QPair(1, 0));
        tap({225, 598}); // junto al vértice, sobre el lado del triángulo
        QCOMPARE(order(), QPair(1, 2));
        c.joinStep(1);
        QCOMPARE(order(), QPair(1, 1));
        QCOMPARE(c.focusedStep(), 1);
        mouse(c, QEvent::MouseButtonPress, {180, 460}); // rodear una parte de lo señalado la separa
        mouse(c, QEvent::MouseMove, {300, 560});
        mouse(c, QEvent::MouseButtonRelease, {360, 640});
        QCOMPARE(order(), QPair(1, 2));
    }

    // Con el lápiz óptico: tras elegir en la barra, la ventana muestra el puntero de escribir y no la flecha.
    void penPointerComesBackFromTheBars() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(1200, 760);
        CanvasWidget c(&window);
        c.resize(window.size());
        c.newDocument();
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QWindow* const native = window.windowHandle();
        static const QPointingDevice stylus(QStringLiteral("pen"), 0xF3, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QPointingDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        const auto hover = [&](const QPoint& at) { // como Qt: el lápiz que nadie acepta llega como ratón
            QTabletEvent ev(QEvent::TabletMove, &stylus, at, native->mapToGlobal(at), 0, 0, 0, 0, 0, 0,
                            Qt::NoModifier, Qt::NoButton, Qt::NoButton);
            ev.ignore();
            QApplication::sendEvent(native, &ev);
            if (!ev.isAccepted())
                QTest::mouseMove(native, at);
            QCoreApplication::processEvents();
            return ev.isAccepted();
        };
        const auto* tools = bar.findChild<EditorToolsBar*>();
        QVERIFY(tools && tools->isVisible());
        const QPoint onBar = tools->mapTo(&window, tools->rect().center()), onSheet(600, 400);
        hover(onSheet);
        for (int i = 0; i < 2; ++i) {
            hover(onBar);
            bar.selectTool(ToolType::Select);
            hover(onSheet);
            QCOMPARE(native->cursor().shape(), Qt::ArrowCursor);
            hover(onBar);
            bar.selectTool(ToolType::Pen);
            hover(onSheet);
            QCOMPARE(native->cursor().shape(), Qt::BitmapCursor);
            QVERIFY(hover(onSheet + QPoint(20, 20))); // ya dentro, solo cuenta el lápiz
        }
    }

    // Acercar solo a los alumnos: un marco que se mueve y se agranda, ellos lo ven al momento y el profesor no se mueve.
    void audienceZoomsIn() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.newDocument();
        c.resize(640, 480);
        c.show();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        const auto drag = [&](QPointF a, QPointF b) {
            mouse(c, QEvent::MouseButtonPress, a);
            for (int i = 1; i <= 10; ++i)
                mouse(c, QEvent::MouseMove, a + (b - a) * (i / 10.0));
            mouse(c, QEvent::MouseButtonRelease, b);
        };
        c.setTool(ToolType::Pen);
        drag({340, 260}, {460, 260});
        c.toggleAudienceZoom();
        QVERIFY(!c.isAudienceZoomOn()); // sin alumnos no hay a quién acercar
        auto* view = new AudienceView(&c);
        view->resize(1280, 960);
        view->show();
        const auto inkWidth = [&] { // ancho de la raya que ven
            frame(c);
            QTest::qWait(60);
            const QImage img = view->grab().toImage();
            const int paper = qGray(img.pixel(5, 5));
            int n = 0;
            for (int x = 0; x < img.width(); ++x)
                for (int y = 0; y < img.height(); ++y)
                    if (qAbs(qGray(img.pixel(x, y)) - paper) > 90) {
                        ++n;
                        break;
                    }
            return n;
        };
        const int whole = inkWidth();
        QVERIFY(whole > 200 && whole < 280);
        const auto strokes = [&] { return c.pageDataAt(0)->strokes.size(); };
        for (const ToolType tool : {ToolType::Pen, ToolType::Eraser, ToolType::Select}) {
            c.setTool(tool);
            c.toggleAudienceZoom(); // no cambia nada hasta que se marca la zona
            QVERIFY(c.isAudienceZoomOn() && c.audienceZoom().isEmpty());
            drag({160, 120}, {480, 360});
            QCOMPARE(c.audienceZoom(), QRectF(160, 120, 320, 240));
            QTRY_VERIFY(inkWidth() > 400);
            drag({320, 120}, {400, 160}); // el asa lo mueve
            QCOMPARE(c.audienceZoom(), QRectF(240, 160, 320, 240));
            drag({560, 400}, {400, 280}); // la esquina lo achica: se acerca más
            QCOMPARE(c.audienceZoom(), QRectF(240, 160, 160, 120));
            drag({240, 160}, {80, 40}); // y la contraria lo devuelve
            QCOMPARE(c.audienceZoom(), QRectF(80, 40, 320, 240));
            QCOMPARE(strokes(), 1); // no dibuja ni borra
            QCOMPARE(c.currentViewport().zoom, 1.0);
            c.toggleAudienceZoom();
            QVERIFY(c.audienceZoom().isEmpty());
            QTRY_VERIFY(inkWidth() < 280);
        }
        c.setPageFormat(PageFormat::A4); // en una hoja, el marco no enseña lo de fuera
        c.addPage();
        c.goToPage(0);
        const QRectF sheet = c.currentSheetWorldRect().adjusted(-0.01, -0.01, 0.01, 0.01);
        c.toggleAudienceZoom();
        const QPointF edge = c.worldToScreen(sheet.topLeft() + QPointF(5, 5)); // un toque también lo pone
        mouse(c, QEvent::MouseButtonPress, edge);
        mouse(c, QEvent::MouseButtonRelease, edge);
        QVERIFY(!c.audienceZoom().isEmpty() && sheet.contains(c.audienceZoom()));
        const QPointF corner = c.worldToScreen(c.audienceZoom().bottomRight());
        drag(corner, corner + QPointF(3000, 3000));
        QVERIFY(sheet.contains(c.audienceZoom()));
        QVERIFY(c.audienceZoom().width() > sheet.width() - 1.0);
        c.goToPage(1);
        QVERIFY(!c.isAudienceZoomOn()); // la otra página se ve entera
        view->close();
    }

    // Una clase preparada de un toque: renglón a renglón, cada figura aparte, y se deshace de una vez.
    void stepsFollowTheOrderTheyWereMade() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(1000, 800);
        NotebookDocument made;
        made.resetNew();
        const auto letter = [](double x, double y, double size = 20.0) {
            Stroke s;
            s.id = freshId();
            for (int i = 0; i <= 10; ++i)
                s.points.append(StrokePoint{x + size * 0.6 * i / 10.0, y + size * i / 10.0, 0.5});
            s.bounds = computeBounds(s.points, strokeBoundsPadding(s));
            return s;
        };
        // Un título encima, dos renglones junto al triángulo, una tilde tardía en el primero y un roce suelto.
        made.strokes() = {letter(100, 40), letter(130, 40), letter(500, 210), letter(530, 210), letter(560, 210),
                          letter(500, 270), letter(530, 270), letter(536, 214, 6.0), letter(900, 700, 1.0)};
        made.shapes() = {makeShape(ShapeKind::Triangle, {{100, 400}, {400, 400}, {200, 200}}),
                         makeShape(ShapeKind::AngleMarker, {{100, 400}, {160, 400}, {140, 340}})};
        const QString path = paths.path(QStringLiteral("clase.finily"));
        QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
        const auto ink = [&] {
            QVector<int> steps;
            for (const Stroke& s : c.pageDataAt(0)->strokes)
                steps.append(s.step);
            return steps;
        };
        QVERIFY(!c.canOrderSteps()); // solo con el panel abierto
        c.setPreparingSteps(true);
        QVERIFY(c.canOrderSteps());
        c.orderStepsAsMade();
        QCOMPARE(ink(), (QVector<int>{1, 1, 4, 4, 4, 5, 5, 4, 0}));
        QCOMPARE(c.pageDataAt(0)->shapes[0].step, 2);
        QCOMPARE(c.pageDataAt(0)->shapes[1].step, 3);
        QVERIFY(!c.canOrderSteps()); // lo ya ordenado no se pisa
        c.undo();
        QCOMPARE(ink(), QVector<int>(9, 0));
        QVERIFY(c.canOrderSteps());
    }

    // Una clase por escenas: «Siguiente» saca lo de cada una y viaja a la próxima; su vista y la del profesor van juntas.
    void classGoesSceneByScene() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(1200, 760);
        CanvasWidget c(&window);
        c.resize(window.size());
        NotebookDocument made;
        made.resetNew();
        const auto line = [](double x, double y, int step) {
            ShapeItem s = makeShape(ShapeKind::Line, {{x, y}, {x + 100, y}});
            s.step = step;
            return s;
        };
        // Un título suelto, dos escenas lejos una de otra, y una conclusión fuera de las dos.
        made.shapes() = {line(800, 20, 1), line(200, 200, 2), line(1500, 900, 3), line(1500, 950, 4), line(800, 1300, 5)};
        const QString path = paths.path(QStringLiteral("escenas.finily"));
        QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        c.setPageFormat(PageFormat::Infinite);
        const auto drag = [&](QPointF a, QPointF b) { // en la hoja
            a = c.worldToScreen(a), b = c.worldToScreen(b);
            mouse(c, QEvent::MouseButtonPress, a);
            for (int i = 1; i <= 10; ++i)
                mouse(c, QEvent::MouseMove, a + (b - a) * (i / 10.0));
            mouse(c, QEvent::MouseButtonRelease, b);
        };

        // Preparar: una guardando lo que se ve, la otra encerrándola.
        bar.setStepsPanelOpen(true);
        auto* panel = bar.findChild<QWidget*>("stepsPanel");
        auto* tabs = panel->findChild<EditorSegControl*>();
        QTest::mouseClick(tabs, Qt::LeftButton, {}, QPoint(tabs->width() * 3 / 4, tabs->height() / 2));
        QVERIFY(c.isPickingScenes() && !c.isPickingSteps());
        c.setViewport({100.0, 0.0, 1.5});
        c.addSceneFromView();
        QCOMPARE(c.scenes().size(), 1);
        QVERIFY(c.scenes()[0].contains(QPointF(250, 200)));
        QVERIFY(qAbs(c.scenes()[0].width() / c.scenes()[0].height() - 16.0 / 9.0) < 1e-6);
        c.setViewport({-300.0, -200.0, 0.6});
        drag({1350, 800}, {1700, 1000});
        QCOMPARE(c.scenes().size(), 2);
        const QRectF second = c.scenes()[1];
        QVERIFY(second.contains(QRectF(1350, 800, 350, 200)));
        drag(second.bottomRight(), second.bottomRight() + QPointF(80, 45)); // la esquina la agranda
        QVERIFY(c.scenes()[1].width() > second.width() + 70.0);
        c.undo();
        QVERIFY(qAbs(c.scenes()[1].width() - second.width()) < 1e-6);
        c.moveScene(1, 0);
        QCOMPARE(c.scenes()[0], second);
        c.undo();
        QCOMPARE(c.scenes()[1], second);
        c.removeScene(0);
        QCOMPARE(c.scenes().size(), 1);
        c.undo();
        QCOMPARE(c.scenes().size(), 2);
        QCOMPARE(c.pageDataAt(0)->shapes.size(), 5);
        const QString copy = paths.path(QStringLiteral("copia.finily")); // se guarda en el cuaderno
        QVERIFY(c.saveToFile(copy, true, true));
        CanvasWidget reopened;
        QVERIFY(reopened.loadFromFile(copy));
        QCOMPARE(reopened.scenes(), c.scenes());
        bar.setStepsPanelOpen(false);
        QVERIFY(!c.isPickingScenes());

        // La clase.
        auto* view = new AudienceView(&c);
        view->resize(1280, 720);
        view->show();
        const auto arrives = [&] { // el profesor ve entera la escena
            QTest::qWait(1100);
            const QRectF seen(c.screenToWorld({0, 0}), c.screenToWorld({double(c.width()), double(c.height())}));
            return c.currentScene() < 0 || seen.contains(c.scenes()[c.currentScene()]);
        };
        const auto shown = [&] {
            int n = 0;
            for (int step = 1; step <= 5; ++step)
                n += c.isStepPending(step) ? 0 : 1;
            return n;
        };
        const auto at = [&] { return QPair(c.currentScene(), shown()); };
        QCOMPARE(at(), QPair(-1, 0));
        const QVector<QPair<int, int>> plan{{-1, 1}, {0, 1}, {0, 2}, {1, 2}, {1, 3}, {1, 4}, {-1, 5}};
        for (const auto& stop : plan) {
            QVERIFY(c.showNextStep());
            QCOMPARE(at(), stop);
            QVERIFY(arrives());
            QCOMPARE(c.audienceZoom(), stop.first < 0 ? QRectF() : c.scenes()[stop.first]);
        }
        QVERIFY(!c.showNextStep()); // ya se puede pasar de página
        for (qsizetype i = plan.size() - 2; i >= 0; --i) { // y hacia atrás, lo mismo al revés
            QVERIFY(c.hideLastStep());
            if (at() == QPair(-1, 4)) // la conclusión se esconde antes de volver
                QVERIFY(c.hideLastStep());
            QCOMPARE(at(), plan[i]);
        }
        QVERIFY(c.hideLastStep());
        QCOMPARE(at(), QPair(-1, 0));
        QVERIFY(!c.hideLastStep());

        // Ver toda la hoja a media escena y seguir donde iba; deshacer un trazo no saca de la escena.
        QVERIFY(c.showNextStep() && c.showNextStep());
        QCOMPARE(at(), QPair(0, 1));
        QVERIFY(arrives());
        c.setTool(ToolType::Pen);
        drag({230, 230}, {300, 240});
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 1);
        c.undo();
        QCOMPARE(at(), QPair(0, 1));
        QVERIFY(!c.audienceZoom().isEmpty());
        c.toggleAudienceZoom();
        QCOMPARE(at(), QPair(-1, 1));
        QVERIFY(c.showNextStep());
        QCOMPARE(at(), QPair(0, 1));

        // Escribir antes de llegar deja la vista donde iba a parar.
        QVERIFY(c.goToScene(1));
        QTest::qWait(60);
        mouse(c, QEvent::MouseButtonPress, {600, 400});
        mouse(c, QEvent::MouseButtonRelease, {600, 400});
        const QRectF seen(c.screenToWorld({0, 0}), c.screenToWorld({double(c.width()), double(c.height())}));
        QVERIFY(seen.contains(c.scenes()[1]));
        c.hideAllSteps();
        QCOMPARE(at(), QPair(-1, 0));

        // Lo que sale tras un viaje no se escribe hasta llegar.
        QTest::qWait(1100);
        const auto figure = [&] {
            const QImage img = view->grab().toImage();
            const QRgb paper = img.pixel(3, 3);
            int n = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x)
                    n += std::abs(qGray(img.pixel(x, y)) - qGray(paper)) > 60;
            return n;
        };
        QVERIFY(c.goToScene(1));
        c.showStep(3);
        QTest::qWait(300);
        const int moving = figure();
        QTest::qWait(3500);
        QVERIFY2(moving < figure() / 10, qPrintable(QStringLiteral("%1 y %2").arg(moving).arg(figure()))); // solo el puntero
        c.hideAllSteps();

        // Con prisa: lo anterior queda entero al pedir lo siguiente, y al final está todo donde toca.
        QTest::qWait(1100);
        c.goToScene(1);
        QTest::qWait(1100);
        const int empty = figure();
        c.showStep(3);
        QTest::qWait(1500);
        const int one = figure() - empty;
        c.hideAllSteps();
        c.goToScene(1);
        QTest::qWait(1100);
        c.showStep(3);
        QTest::qWait(30);
        c.showStep(4);
        QTest::qWait(30);
        QVERIFY2(figure() - empty > one * 0.9, qPrintable(QStringLiteral("%1 de %2").arg(figure() - empty).arg(one)));
        c.hideAllSteps();
        for (int i = 0; i < 7; ++i) { // sin esperar a que llegue a ninguna
            QVERIFY(c.showNextStep());
            QTest::qWait(40);
            const QImage img = view->grab().toImage();
            for (const QPoint at : {QPoint(3, 3), QPoint(1276, 3), QPoint(3, 716), QPoint(1276, 716)})
                QVERIFY(qAbs(qGray(img.pixel(at)) - qGray(c.paperColor().rgb())) < 60);
        }
        QCOMPARE(at(), QPair(-1, 5));
        QVERIFY(arrives());
        c.hideAllSteps();

        // Por el camino nunca se ve nada negro.
        QTest::qWait(1100);
        QVERIFY(c.goToScene(0));
        QTest::qWait(1100);
        QVERIFY(c.goToScene(1));
        for (int i = 0; i < 12; ++i) {
            QTest::qWait(70);
            const QImage img = view->grab().toImage();
            if (const QByteArray dir = qgetenv("FINILY_SHOTS"); !dir.isEmpty())
                img.save(QString::fromLocal8Bit(dir) + QStringLiteral("/viaje-%1.png").arg(i, 2, 10, QLatin1Char('0')));
            for (const QPoint at : {QPoint(3, 3), QPoint(1276, 3), QPoint(3, 716), QPoint(1276, 716), QPoint(640, 30)})
                QVERIFY(qAbs(qGray(img.pixel(at)) - qGray(c.paperColor().rgb())) < 60);
        }
        view->close();
    }

    // En la tableta la clase va en la misma hoja: lo que falta no se ve ni se puede borrar, y al salir todo vuelve.
    void tabletPlaysOnItsOwnSheet() {
        qputenv("FINILY_TABLET", "1");
        const auto pc = qScopeGuard([] { qunsetenv("FINILY_TABLET"); });
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(1408, 880);
        CanvasWidget c(&window);
        c.resize(window.size());
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        NotebookDocument made;
        made.resetNew();
        made.shapes() = {makeShape(ShapeKind::Line, {{100, 300}, {500, 300}}), makeShape(ShapeKind::Line, {{100, 500}, {500, 500}})};
        made.shapes()[0].step = 1;
        made.shapes()[1].step = 2;
        const QString path = paths.path(QStringLiteral("animar.finily"));
        QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        const auto shot = [&](const char* name) {
            if (const QByteArray dir = qgetenv("FINILY_SHOTS"); !dir.isEmpty()) {
                QTest::qWait(400);
                window.grab().save(QString::fromLocal8Bit(dir) + QLatin1Char('/') + QLatin1String(name) + QStringLiteral(".png"));
            }
        };
        const auto inked = [&](double y) { // si hay trazo donde está esa línea
            const QImage img = c.grab().toImage();
            const QPointF at = c.worldToScreen({300, y}) * img.devicePixelRatio();
            int dark = 0;
            for (int dy = -4; dy <= 4; ++dy)
                dark = std::max(dark, qAbs(qGray(img.pixel(at.toPoint() + QPoint(0, dy))) - qGray(c.paperColor().rgb())));
            return dark > 60;
        };
        QVERIFY(inked(300) && inked(500));
        bar.setStepsPanelOpen(true);
        const auto* panel = bar.findChild<QWidget*>(QStringLiteral("stepsPanel"));
        QCOMPARE(panel->geometry().bottomRight(), bar.rect().bottomRight()); // pegado al borde, sin otra barra al lado
        QVERIFY(!bar.findChild<EditorOptionsBar*>()->isVisible());
        shot("animar-panel");
        bar.setPlaying(true);
        QVERIFY(c.isPlayingHere() && bar.presentationMode());
        QVERIFY(c.tool() != ToolType::Select);
        QVERIFY(!inked(300) && !inked(500));
        c.setTool(ToolType::Eraser);
        mouse(c, QEvent::MouseButtonPress, c.worldToScreen({300, 280}));
        mouse(c, QEvent::MouseMove, c.worldToScreen({300, 320}));
        mouse(c, QEvent::MouseButtonRelease, c.worldToScreen({300, 320}));
        QCOMPARE(c.pageDataAt(0)->shapes.size(), qsizetype(2));
        c.setTool(ToolType::Pen);
        bar.stepAudience(true);
        QTest::qWait(3200);
        QVERIFY(inked(300) && !inked(500));
        shot("animar-paso");
        bar.stepAudience(false);
        QVERIFY(!inked(300));
        bar.setPresentationMode(false); // el botón Atrás de Android
        QVERIFY(!c.isPlayingHere() && !c.isAudienceWatching());
        QVERIFY(inked(300) && inked(500));

        // Por escenas la vista viaja, y al terminar vuelve a la hoja entera.
        bar.setStepsPanelOpen(true);
        c.setPreparingScenes(true);
        c.addSceneFromView();
        QCOMPARE(c.scenes().size(), qsizetype(1));
        shot("animar-escenas");
        bar.setPlaying(true);
        QTest::qWait(900);
        bar.stepAudience(true);
        QCOMPARE(c.currentScene(), 0);
        bar.setPlaying(false);
        QCOMPARE(c.currentScene(), -1);
    }

    // Con Mostrar, tocar enseña lo que falta aunque la mano se mueva; nada se elige, se mueve ni se dibuja.
    // Los botones del lápiz solo cambian de herramienta.
    void showToolOnlyShows() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(1200, 760);
        CanvasWidget c(&window);
        c.resize(window.size());
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        NotebookDocument made;
        made.resetNew();
        made.shapes() = {makeShape(ShapeKind::Line, {{100, 100}, {300, 100}}), makeShape(ShapeKind::Line, {{100, 300}, {300, 400}})};
        made.shapes()[0].step = 1;
        made.shapes()[1].step = 2;
        const QString path = paths.path(QStringLiteral("mostrar.finily"));
        QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        auto* tools = bar.findChild<EditorToolsBar*>(QStringLiteral("tools"));
        const auto offered = [&] { return tools->itemRect(EditorToolsBar::toolKeyName(ToolType::Show)) != tools->geometry(); };
        QVERIFY(tools && !offered());
        c.setTool(ToolType::Pen);
        c.setAudienceWatching(true);
        QVERIFY(offered());

        c.setStylusLowerAction(TabletAction::LastWriteTool);
        static const QPointingDevice pen(QStringLiteral("pen"), 0xF7, QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Pen,
                                         QPointingDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        const auto send = [&](QEvent::Type type, QPointF at, double pressure, Qt::MouseButton changed, Qt::MouseButtons down) {
            QTabletEvent e(type, &pen, at, at, pressure, 0, 0, 0, 0, 0, Qt::NoModifier, changed, down);
            QApplication::sendEvent(&c, &e);
        };
        const auto lower = [&] {
            send(QEvent::TabletPress, {600, 500}, 0.0, Qt::MiddleButton, Qt::MiddleButton);
            send(QEvent::TabletRelease, {600, 500}, 0.0, Qt::MiddleButton, Qt::NoButton);
        };
        const auto stroke = [&](QPointF from, QPointF to, double pressure) {
            send(QEvent::TabletPress, from, pressure, Qt::LeftButton, Qt::LeftButton);
            for (int i = 1; i <= 5; ++i)
                send(QEvent::TabletMove, from + (to - from) * (i / 5.0), pressure, Qt::NoButton, Qt::LeftButton);
            send(QEvent::TabletRelease, to, 0.0, Qt::LeftButton, Qt::NoButton);
        };
        const auto pending = [&] { return QPair(c.isStepPending(1), c.isStepPending(2)); };
        lower();
        QCOMPARE(pending(), QPair(true, true));

        c.setTool(ToolType::Show);
        const QPointF before = c.pageDataAt(0)->shapes[0].vertices[0];
        stroke({200, 100}, {260, 160}, 0.02); // en el aire
        QCOMPARE(pending(), QPair(true, true));
        stroke({200, 100}, {260, 160}, 0.6);
        QCOMPARE(pending(), QPair(false, true));
        stroke({200, 100}, {260, 160}, 0.6); // ya mostrado: tampoco se mueve
        stroke({120, 385}, {180, 340}, 0.6); // lejos de la línea, pero dentro de lo que ocupa
        QCOMPARE(pending(), QPair(false, false));
        QCOMPARE(c.pageDataAt(0)->shapes[0].vertices[0], before);
        QVERIFY(c.pageDataAt(0)->strokes.isEmpty() && !c.hasSelection());
        if (const QByteArray dir = qgetenv("FINILY_SHOTS"); !dir.isEmpty()) {
            QTest::qWait(300);
            window.grab().save(QString::fromLocal8Bit(dir) + QStringLiteral("/mostrar.png"));
        }
        lower();
        QCOMPARE(c.tool(), ToolType::Pen);
        c.setTool(ToolType::Show);
        c.setAudienceWatching(false); // al acabar la clase se vuelve a escribir
        QCOMPARE(c.tool(), ToolType::Pen);
        QVERIFY(!offered());
    }

    // Se escribe en una capa y las demás ni se borran, ni se eligen, ni salen en el PDF si están ocultas.
    void onlyTheChosenLayerIsTouched() {
        const ScopedTestPaths paths;
        QWidget host;
        host.resize(1280, 800);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        c.setViewport({0, 0, 1.0});
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        const auto line = [&](qreal y) {
            c.setTool(ToolType::Pen);
            c.setPenColor(QColor("#2563EB")); // que se vea en cualquier papel
            mouse(c, QEvent::MouseButtonPress, {300, y});
            mouse(c, QEvent::MouseMove, {420, y + 30});
            mouse(c, QEvent::MouseMove, {560, y});
            mouse(c, QEvent::MouseButtonRelease, {560, y});
        };
        line(300);
        const QString second = c.addLayer(QStringLiteral("Dibujo"));
        const QString first = c.currentLayers().first().id;
        line(450);
        QCOMPARE(c.layerItemCount(first), 1);

        QSignalSpy told(&c, &CanvasWidget::toastRequested);
        c.setTool(ToolType::Eraser);
        c.setEraserMode(EraserMode::Stroke);
        c.setEraserSize(18.0);
        mouse(c, QEvent::MouseButtonPress, {300, 300});
        mouse(c, QEvent::MouseButtonRelease, {300, 300});
        QCOMPARE(c.layerItemCount(first), 1);
        QCOMPARE(told.size(), 1);
        told.clear();

        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {300, 300});
        mouse(c, QEvent::MouseButtonRelease, {300, 300});
        QVERIFY(!c.hasSelection());
        QCOMPARE(told.size(), 1);
        QVERIFY(told.first().first().toString().contains(c.currentLayers().first().name));
        c.selectAll();
        c.deleteSelection();
        QCOMPARE(c.layerItemCount(first), 1);
        QCOMPARE(c.layerItemCount(second), 0);
        c.undo();
        c.selectAll();
        QVERIFY(c.hasSelection());
        c.setActiveLayer(first); // y al cambiar de capa se suelta
        QVERIFY(!c.hasSelection());

        const auto exported = [&] {
            const QString path = paths.path(QStringLiteral("capas.pdf"));
            PageData page = *c.pageDataAt(0);
            const QRectF ink = page.strokes[0].bounds | page.strokes[1].bounds; // la hoja puede no empezar en el 0
            page.notesSheetRect = ink.adjusted(-60, -60, 60, 60);
            if (!exportPagesToPdf(path, {page}, getThemeConfig(ThemeId::PaperLight), BackgroundTemplate::Blank))
                return QImage();
            QPdfDocument pdf;
            pdf.load(path);
            QImage out(600, 400, QImage::Format_RGB32);
            out.fill(Qt::white);
            QPainter(&out).drawImage(0, 0, pdf.render(0, out.size()));
            return out;
        };
        const QImage both = exported();
        QVERIFY(!both.isNull());
        QVERIFY(c.setLayerVisible(second, false));
        const QImage one = exported();
        QVERIFY(one != both);
        QCOMPARE(one.copy(0, 0, 600, 180), both.copy(0, 0, 600, 180));
        QVERIFY(c.setLayerVisible(second, true));

        bar.toggleLayers();
        auto* panel = bar.findChild<EditorLayersPopover*>();
        auto* list = panel->findChild<EditorScrollView*>();
        QTest::qWait(300);
        shoot(host, "capas");
        const QPointF more(list->width() - 21.0, 30.0); // ⋯ de la de arriba
        QTest::mouseClick(list, Qt::LeftButton, {}, more.toPoint());
        QTest::qWait(250);
        QVERIFY(panel->isVisible());
        shoot(host, "capas-menu");
    }

    // Lo guardado en Elementos vuelve igual: letra, color, y junto.
    void savedDrawingComesBackTheSame() {
        const ScopedTestPaths paths;
        forgetElements();
        QWidget host;
        host.resize(1280, 800);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        NotebookDocument made;
        made.resetNew();
        TextItem text;
        text.id = QStringLiteral("t");
        text.text = QStringLiteral("x^2+1");
        text.isLatex = true;
        text.pos = {300, 300};
        text.fontSize = 40.0;
        text.color = QColor("#DC2626");
        text.bounds = computeTextWorldBounds(text);
        text.step = 2;
        made.texts() = {text};
        Stroke ink = makeLineStroke({300, 380}, {460, 390}, 24, 3.0, ToolType::Pen, QColor("#2563EB"));
        made.strokes() = {ink};
        const QString path = paths.path(QStringLiteral("sello.finily"));
        QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
        c.setViewport({0, 0, 1.0});
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        QVERIFY(c.saveSelection().isEmpty()); // nada elegido
        c.selectAll();
        const QString saved = c.saveSelection();
        QCOMPARE(elements::list(elements::root()).items, QStringList{saved});
        c.clearSelection();
        QVERIFY(c.insertElement(saved));
        const PageData& page = *c.pageDataAt(0);
        QCOMPARE(page.texts.size(), 2);
        QCOMPARE(page.strokes.size(), 2);
        const TextItem& back = page.texts.last();
        QVERIFY(back.isLatex && back.text == text.text && back.color == text.color && back.step == 0);
        QCOMPARE(back.fontSize, text.fontSize);
        QVERIFY(!back.groupId.isEmpty() && back.groupId == page.strokes.last().groupId);
        QVERIFY(back.id != text.id);
        c.undo();
        QCOMPARE(c.pageDataAt(0)->texts.size(), 1);

        // Tinta negra guardada, pizarra oscura: se ve.
        PageData dark = *elements::loadDrawing(saved);
        dark.strokes.first().color = QColor("#18181b");
        elements::adaptInks(dark, QColor("#17181c"));
        QVERIFY(dark.strokes.first().color.lightnessF() > 0.9);
        QCOMPARE(dark.texts.first().color, text.color);

        bar.openElements();
        QTest::qWait(400);
        shoot(host, "elementos");
        QVERIFY(elements::remove({paths.path(QStringLiteral("sello.finily"))}).isEmpty()); // fuera de Elementos, nada
        QCOMPARE(elements::remove({saved}).size(), 1);
        QVERIFY(!c.insertElement(saved));
    }

    // La marca sale donde miran los alumnos y en lo exportado; en la hoja del profesor, no.
    void watermarkWhereChosen() {
        const ScopedTestPaths paths;
        const auto off = qScopeGuard([] { setWatermark({}); });
        setWatermark({});
        QWidget host;
        host.resize(1280, 800);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        AudienceView view(&c, nullptr);
        view.setAttribute(Qt::WA_DeleteOnClose, false);
        view.resize(1280, 720);
        const auto exported = [&] {
            const QString path = paths.path(QStringLiteral("marca.pdf"));
            if (!exportPagesToPdf(path, {PageData{}}, getThemeConfig(ThemeId::PaperLight), BackgroundTemplate::Blank))
                return QImage();
            QPdfDocument pdf;
            pdf.load(path);
            return pdf.render(0, {1000, 700});
        };
        const QImage teacher = c.grab().toImage(), pupils = view.grab().toImage(), file = exported();
        QVERIFY(!file.isNull());
        for (const int place : {0, 1}) {
            setWatermark({.on = true, .text = QStringLiteral("Academia Ejemplo"), .repeated = place == 1});
            QVERIFY(c.grab().toImage() != teacher); // en la hoja del profesor también, si quiere
            QCOMPARE(c.grab().toImage(), c.grab().toImage());
            for (const auto where : {WatermarkPlace::Sheet, WatermarkPlace::Audience, WatermarkPlace::Export}) {
                setWatermarkShown(where, false);
                QCOMPARE(c.grab().toImage() == teacher, where == WatermarkPlace::Sheet);
                QCOMPARE(view.grab().toImage() == pupils, where == WatermarkPlace::Audience);
                QCOMPARE(exported() == file, where == WatermarkPlace::Export);
                setWatermarkShown(where, true);
            }
            const QImage marked = view.grab().toImage(), print = exported();
            QVERIFY(marked != pupils);
            QVERIFY(print != file);
            if (const QByteArray dir = qgetenv("FINILY_SHOTS"); !dir.isEmpty()) {
                marked.save(QString::fromLocal8Bit(dir) + QStringLiteral("/marca-%1.png").arg(place));
                QImage paper(print.size(), QImage::Format_RGB32);
                paper.fill(Qt::white);
                QPainter(&paper).drawImage(0, 0, print);
                paper.save(QString::fromLocal8Bit(dir) + QStringLiteral("/marca-pdf-%1.png").arg(place));
            }
        }
        setWatermark({.on = true, .text = QStringLiteral("  ")}); // sin texto no hay marca
        QCOMPARE(view.grab().toImage(), pupils);
        // Una imagen sobre blanco: se guarda, su fondo desaparece y sale en clase y en el PDF.
        QImage logo(1400, 700, QImage::Format_RGB32);
        logo.fill(Qt::white);
        QPainter(&logo).fillRect(500, 200, 400, 300, QColor(200, 30, 30));
        const QString logoPath = paths.path(QStringLiteral("logo.png"));
        QVERIFY(logo.save(logoPath));
        QCOMPARE(storeWatermarkImage(paths.path(QStringLiteral("no-existe.png"))), 0);
        Watermark mark = watermark();
        mark.image = storeWatermarkImage(logoPath);
        QVERIFY(mark.image);
        mark.useImage = true;
        mark.opacity = 100;
        QVERIFY(watermarkImageHasWhite(mark));
        for (const bool drop : {true, false}) {
            mark.dropWhite = drop;
            QImage sheet(1000, 500, QImage::Format_RGB32);
            sheet.fill(QColor("#f8f4e8"));
            QPainter p(&sheet);
            drawWatermark(p, sheet.rect(), false, mark);
            p.end();
            int red = 0, white = 0;
            for (int y = 0; y < sheet.height(); ++y)
                for (int x = 0; x < sheet.width(); ++x) {
                    red += qRed(sheet.pixel(x, y)) > 190 && qGreen(sheet.pixel(x, y)) < 50;
                    white += sheet.pixel(x, y) == qRgb(255, 255, 255);
                }
            QVERIFY(red > 300);
            QCOMPARE(white > 300, !drop);
        }
        setWatermark(mark);
        QVERIFY(view.grab().toImage() != pupils);
        QVERIFY(exported() != file);
        setWatermark({.on = true, .text = QStringLiteral("Academia Ejemplo"), .repeated = true});
        for (int line = 0; line < 3; ++line) { // algo escrito, para la muestra de Ajustes
            const QPointF a(220, 220 + line * 110);
            mouse(c, QEvent::MouseButtonPress, a);
            for (int i = 1; i <= 60; ++i)
                mouse(c, QEvent::MouseMove, a + QPointF(i * 12, 22 * std::sin(i * 0.8)));
            mouse(c, QEvent::MouseButtonRelease, a + QPointF(720, 0));
        }
        bar.openSettingsModal(QStringLiteral("marca"));
        auto* settings = bar.findChild<EditorSettingsModal*>();
        QTest::qWait(300);
        shoot(*settings, "marca-ajustes");
    }

    // Un texto que aparece se va escribiendo, y cada letra sale ya en su sitio.
    void shownTextWritesItself() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 700);
        for (const bool latex : {false, true}) {
            NotebookDocument made;
            made.resetNew();
            TextItem text;
            text.id = QStringLiteral("t");
            text.text = latex ? QStringLiteral("a+b+c+d+e+f") : QStringLiteral("Triángulo rectángulo");
            text.isLatex = latex;
            text.pos = {60, 60};
            text.fontSize = 40.0;
            text.color = Qt::black;
            text.bounds = computeTextWorldBounds(text);
            text.step = 1;
            made.texts() = {text};
            const QString path = paths.path(QStringLiteral("texto.finily"));
            QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
            const auto at = [&](qint64 ms, bool* done = nullptr) {
                QImage img(600, 200, QImage::Format_RGB32);
                img.fill(Qt::white);
                QPainter p(&img);
                const bool finished = c.renderStep(p, QRectF(0, 0, 600, 200), QRectF(0, 0, 600, 200), 1, ms);
                if (done)
                    *done = finished;
                return img;
            };
            const auto right = [](const QImage& img) {
                for (int x = img.width() - 1; x >= 0; --x)
                    for (int y = 0; y < img.height(); ++y)
                        if (qGray(img.pixel(x, y)) < 128)
                            return x;
                return -1;
            };
            bool early = true, late = false;
            const QImage half = at(latex ? 160 : 250, &early), whole = at(20000, &late);
            QVERIFY(!early && late);
            QVERIFY2(right(half) > 60 && right(half) < right(whole) * 0.8,
                     qPrintable(QStringLiteral("%1 de %2").arg(right(half)).arg(right(whole))));
        }
    }

    // Una figura se traza con el lápiz y acaba igual que siempre; lo escrito espera a que esté.
    void shownFiguresDrawThemselves() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 700);
        struct Case { ShapeKind kind; QVector<QPointF> points; const char* name; QString label = {}; LineEnding ending = LineEnding::None; };
        const QVector<Case> cases{
            {ShapeKind::Triangle, {{80, 320}, {80, 80}, {420, 320}}, "triangulo"},
            {ShapeKind::Circle, {{250, 200}, {380, 200}}, "circulo"},
            {ShapeKind::Solid3D, {{120, 80}, {380, 320}}, "cubo"},
            {ShapeKind::Line, {{80, 200}, {420, 200}}, "flecha", {}, LineEnding::Arrow},
            {ShapeKind::Axes, {{80, 60}, {440, 340}}, "ejes", QStringLiteral("x^2")}};
        for (const Case& it : cases) {
            NotebookDocument made;
            made.resetNew();
            ShapeItem shape;
            shape.id = QStringLiteral("s");
            shape.kind = it.kind;
            shape.vertices = it.points;
            shape.closed = it.kind == ShapeKind::Triangle;
            shape.label = it.label;
            shape.lineEnding = it.ending;
            shape.color = Qt::black;
            shape.size = 4.0;
            shape.bounds = computeShapeBounds(shape);
            shape.step = 1;
            made.shapes() = {shape};
            QElapsedTimer clock;
            TextItem text;
            text.id = QStringLiteral("t");
            text.text = QStringLiteral("Hola");
            text.pos = {500, 60};
            text.fontSize = 40.0;
            text.color = Qt::black;
            text.bounds = computeTextWorldBounds(text);
            text.step = 1;
            made.texts() = {text};
            const QString path = paths.path(QStringLiteral("figura.finily"));
            QVERIFY(made.saveToFile(path, {}) && c.loadFromFile(path));
            const auto at = [&](qint64 ms, bool* done = nullptr) {
                QImage img(700, 400, QImage::Format_RGB32);
                img.fill(Qt::white);
                QPainter p(&img);
                const bool finished = c.renderStep(p, QRectF(0, 0, 700, 400), QRectF(0, 0, 700, 400), 1, ms);
                if (done)
                    *done = finished;
                return img;
            };
            const auto ink = [](const QImage& img, const QRect& in) {
                int count = 0;
                for (int y = in.top(); y <= in.bottom(); ++y)
                    for (int x = in.left(); x <= in.right(); ++x)
                        count += qGray(img.pixel(x, y)) < 128;
                return count;
            };
            const QRect figure(0, 0, 480, 400), words(490, 0, 200, 400);
            bool early = true, late = false;
            const QImage half = at(150, &early), whole = at(20000, &late);
            QVERIFY(!early && late);
            QVERIFY2(ink(half, figure) > 50 && ink(half, figure) < ink(whole, figure) * 0.8, it.name);
            QCOMPARE(ink(half, words), 0);
            QVERIFY(ink(whole, words) > 50);
            clock.start();
            int before = 0; // nunca se va lo ya trazado
            for (int ms = 0; ms <= 5000; ms += 100) {
                clock.restart();
                const QImage now = at(ms);
                if (clock.elapsed() > 8)
                    qInfo() << it.name << ms << "tarda" << clock.elapsed();
                const int drawn = ink(now, figure);
                QVERIFY2(drawn >= before * 0.99, qPrintable(QStringLiteral("%1 %2: %3 de %4").arg(QLatin1String(it.name)).arg(ms).arg(drawn).arg(before)));
                before = drawn;
                if (const QByteArray dir = qgetenv("FINILY_SHOTS"); !dir.isEmpty() && ms % 300 == 0 && ms <= 2400)
                    now.save(QString::fromLocal8Bit(dir) + QStringLiteral("/fig-%1-%2.png").arg(QLatin1String(it.name)).arg(ms, 4, 10, QLatin1Char('0')));
            }
            QImage plain(700, 400, QImage::Format_RGB32);
            plain.fill(Qt::white);
            {
                QPainter p(&plain);
                p.setClipRect(plain.rect());
                drawShape(p, c.pageDataAt(0)->shapes[0]);
            }
            QCOMPARE(whole.copy(figure), plain.copy(figure));
        }
    }

    // Lo que se muestra se dibuja a la vez delante del profesor y de los alumnos.
    void bothSeeItBeingDrawn() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(1280, 720);
        c.show();
        NotebookDocument made;
        made.resetNew();
        ShapeItem shape = makeShape(ShapeKind::Rectangle, {{200, 150}, {900, 550}});
        shape.color = QColor("#DC2626");
        shape.size = 5.0;
        shape.step = 1;
        made.shapes() = {shape};
        const QString path = paths.path(QStringLiteral("ambos.finily"));
        const QString real = qEnvironmentVariable("FINILY_CLASS"); // una clase de verdad, para mirarla
        if (real.isEmpty())
            QVERIFY(made.saveToFile(path, {}));
        else
            QVERIFY(QFile::copy(real, path));
        QVERIFY(c.loadFromFile(path));
        if (real.isEmpty()) {
            c.setPageFormat(PageFormat::Infinite);
            c.setViewport({0, 0, 1.0});
        }
        AudienceView view(&c);
        view.setAttribute(Qt::WA_DeleteOnClose, false);
        view.resize(1280, 720);
        view.show();
        QTest::qWait(real.isEmpty() ? 200 : 1500);
        const auto red = [](const QImage& img) {
            int n = 0;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const QColor at = img.pixelColor(x, y);
                    n += at.red() - at.green() > 130;
                }
            return n;
        };
        if (!real.isEmpty()) {
            const QString dir = qEnvironmentVariable("FINILY_SHOTS");
            QElapsedTimer frame;
            for (int k = 0; k < 6; ++k) {
                c.showNextStep();
                for (const int ms : {250, 500, 1200, 1500}) {
                    QTest::qWait(ms == 250 ? 250 : ms == 500 ? 250 : ms == 1200 ? 700 : 300);
                    frame.start();
                    const QPixmap mine = c.grab();
                    const qint64 cost = frame.restart();
                    const QPixmap theirs = view.grab();
                    qInfo() << k << ms << "profesor" << cost << "alumnos" << frame.elapsed();
                    mine.save(QStringLiteral("%1/clase-%2-%3-a.png").arg(dir).arg(k).arg(ms, 4, 10, QLatin1Char('0')));
                    theirs.save(QStringLiteral("%1/clase-%2-%3-b.png").arg(dir).arg(k).arg(ms, 4, 10, QLatin1Char('0')));
                }
            }
            return;
        }
        QCOMPARE(red(c.grab().toImage()), 0);
        for (const bool again : {false, true}) {
            if (again)
                c.repeatStep(1);
            else
                c.showStep(1);
            QTest::qWait(700);
            const int mine = red(c.grab().toImage()), theirs = red(view.grab().toImage());
            QTest::qWait(3000);
            const int mineAll = red(c.grab().toImage()), theirsAll = red(view.grab().toImage());
            QVERIFY2(mine > 100 && mine < mineAll * 0.8, qPrintable(QStringLiteral("%1 de %2").arg(mine).arg(mineAll)));
            QVERIFY2(theirs > 100 && theirs < theirsAll * 0.8, qPrintable(QStringLiteral("%1 de %2").arg(theirs).arg(theirsAll)));
        }
    }

    // Con una sola pantalla es una ventana normal, para compartirla; con dos, llena la otra.
    void audienceOpensWhereItFits() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(900, 640);
        CanvasWidget c(&window);
        c.newDocument();
        c.resize(window.size());
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        const auto view = [] {
            for (QWidget* w : QApplication::topLevelWidgets())
                if (auto* v = qobject_cast<AudienceView*>(w); v && v->isVisible())
                    return v;
            return static_cast<AudienceView*>(nullptr);
        };
        bar.setAudienceVisible(true);
        QVERIFY(view());
        if (QGuiApplication::screens().size() < 2) {
            QVERIFY(!view()->isFullScreen());
            QVERIFY(!(view()->windowFlags() & (Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus)));
        } else {
            QVERIFY(view()->screen() != window.screen());
            QCOMPARE(view()->geometry(), view()->screen()->geometry());
        }
        auto* pill = bar.findChild<QWidget*>("audiencePill");
        QVERIFY(pill && pill->isVisible() && bar.mask().contains(pill->geometry().center()));
        c.setPageFormat(PageFormat::A4);
        c.addPage();
        c.goToPage(0);
        bar.stepAudience(true);
        QCOMPARE(c.currentPageIndex(), 1);
        bar.stepAudience(false);
        QCOMPARE(c.currentPageIndex(), 0);
        // El puntero se atenúa cerca de las barras y se apaga encima, también con el lápiz (que no avisa al salir).
        static const QPointingDevice stylus(QStringLiteral("pen"), 0xF2, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QPointingDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        const auto hover = [&](QWidget* w, const QPointF& at) {
            QTabletEvent ev(QEvent::TabletMove, &stylus, at, w->mapToGlobal(at), 0, 0, 0, 0, 0, 0,
                            Qt::NoModifier, Qt::NoButton, Qt::NoButton);
            QApplication::sendEvent(w, &ev);
        };
        auto* tools = bar.findChild<EditorToolsBar*>();
        QVERIFY(tools->isVisible());
        const QRegion taken = bar.mask();
        QPointF away, close; // lejos de todo, y a unos 35 px de alguna barra
        for (int x = 0; x < c.width(); x += 5)
            for (int y = 0; y < c.height(); y += 5) {
                const auto near = [&](int d) { return taken.intersects(QRect(x - d, y - d, 2 * d, 2 * d)); };
                if (!near(80))
                    away = {double(x), double(y)};
                else if (near(36) && !near(30))
                    close = {double(x), double(y)};
            }
        QVERIFY(!away.isNull() && !close.isNull());
        hover(&c, away);
        QTRY_COMPARE(view()->pointerOpacity(), 1.0);
        hover(&c, close);
        QTRY_VERIFY(view()->pointerOpacity() < 0.9);
        QTest::qWait(250);
        QVERIFY(view()->pointerOpacity() > 0.1);
        hover(tools, {5, 5});
        QTRY_COMPARE(view()->pointerOpacity(), 0.0);
        hover(&c, away);
        QTRY_COMPARE(view()->pointerOpacity(), 1.0);
        bar.setAudienceVisible(false);
        QVERIFY(!view());
        bar.setAudienceVisible(true);
        QVERIFY(view());
        bar.setAudienceVisible(false);
    }

    // Empezar otro trazo no borra el anterior, y el grosor elegido se nota.
    void laserLinesFadeOnTheirOwn() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.setLaserDurationMs(3000);
        c.resize(640, 480);
        c.show();
        c.setTool(ToolType::Laser);
        c.setLaserMode(LaserMode::Trail);
        c.setToolWidthSlot(ToolType::Laser, 0);
        const QRect first(150, 60, 100, 80);
        const auto paper = frame(c).copy(first);
        const auto stroke = [&](double y) {
            mouse(c, QEvent::MouseButtonPress, {100, y});
            mouse(c, QEvent::MouseMove, {200, y});
            mouse(c, QEvent::MouseMove, {300, y});
            mouse(c, QEvent::MouseButtonRelease, {300, y});
        };
        const auto inked = [&] {
            const QImage now = frame(c).copy(first);
            int rows = 0;
            for (int y = 0; y < now.height(); ++y)
                rows += now.pixel(50, y) != paper.pixel(50, y);
            return rows;
        };
        stroke(100);
        const int thin = inked();
        QVERIFY(thin > 0);
        QTest::qWait(500);
        stroke(300);
        QCOMPARE(inked(), thin);
        QTRY_COMPARE_WITH_TIMEOUT(inked(), 0, 4000);
        c.setToolWidthSlot(ToolType::Laser, 2);
        stroke(100);
        QVERIFY(inked() > thin * 1.5);
    }

    void croppingAnImage() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        ImageItem image;
        image.id = freshId();
        image.rect = QRectF(100, 100, 200, 100);
        image.image = QImage(400, 200, QImage::Format_RGB32);
        image.image.fill(Qt::red);
        for (int y = 0; y < 200; ++y)
            for (int x = 200; x < 400; ++x)
                image.image.setPixel(x, y, qRgb(0, 0, 255));
        doc.images().append(image);
        const auto path = paths.path(QStringLiteral("recorte.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(640, 480);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Select);
        const auto drag = [&](QPointF from, QPointF to) {
            mouse(c, QEvent::MouseButtonPress, from);
            mouse(c, QEvent::MouseMove, (from + to) / 2);
            mouse(c, QEvent::MouseMove, to);
            mouse(c, QEvent::MouseButtonRelease, to);
        };
        drag({200, 150}, {200, 150});
        c.startImageCrop();
        QVERIFY(c.isCroppingImage());
        drag({100, 150}, {200, 150}); // el lado izquierdo, hasta la mitad: queda solo lo azul
        QCOMPARE(c.pageDataAt(0)->images.first().rect, image.rect); // aún no se aplica
        mouse(c, QEvent::MouseButtonPress, {500, 400}); // tocar fuera lo da por bueno
        mouse(c, QEvent::MouseButtonRelease, {500, 400});
        QVERIFY(!c.isCroppingImage());
        const ImageItem cut = c.pageDataAt(0)->images.first();
        QCOMPARE(cut.rect, QRectF(200, 100, 100, 100));
        QCOMPARE(cut.image.size(), QSize(200, 200));
        QCOMPARE(cut.image.pixel(5, 100), qRgb(0, 0, 255));
        c.undo();
        QCOMPARE(c.pageDataAt(0)->images.first().rect, image.rect);
    }

    // Tras pintar, el deslizador cambia también esa mancha, y deshacer la devuelve de una vez.
    void paintOpacityReachesLastFill() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        doc.shapes().append(makeShape(ShapeKind::Polyline, {{100, 100}, {400, 100}, {400, 400}, {100, 400}, {100, 100}}));
        const auto path = paths.path(QStringLiteral("pintura.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(640, 480);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Fill);
        c.setShadeOpacity(0.9, false);
        mouse(c, QEvent::MouseButtonPress, {250, 250});
        mouse(c, QEvent::MouseButtonRelease, {250, 250});
        QTRY_COMPARE(c.pageDataAt(0)->shapes.size(), 2);
        const auto opacity = [&] {
            double least = 1.0;
            for (const ShapeItem& s : c.pageDataAt(0)->shapes)
                least = std::min(least, s.opacity);
            return least;
        };
        const double before = opacity();
        c.setShadeOpacity(0.6, true);
        c.setShadeOpacity(0.4, true);
        c.setShadeOpacity(0.3, false);
        QCOMPARE(opacity(), 0.3);
        c.undo();
        QCOMPARE(opacity(), before);
    }

    // Un aviso más largo sobre otro corto se ve entero: la capa del editor se recorta de nuevo.
    void longerNoticeIsNotClipped() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        FloatingToolbar bar(&c);
        bar.resize(1400, 800);
        bar.show();
        auto* toast = bar.findChild<Toast*>();
        QVERIFY(toast);
        bar.showToast(QStringLiteral("Corto"));
        QTest::qWait(400);
        const int before = toast->width();
        bar.showToast(QStringLiteral("Fórmula LaTeX lista (664 ms) y un poco más larga"));
        QVERIFY(toast->width() > before);
        QVERIFY(QRegion(toast->geometry()).subtracted(bar.mask()).isEmpty());
        QTRY_VERIFY_WITH_TIMEOUT(!toast->isVisible(), 5000);
    }

    // Cambiar de grosor solo lo elige; el deslizador sale al tocar otra vez el mismo.
    void widthDotOpensSliderOnSecondTap() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        FloatingToolbar bar(&c);
        bar.resize(1400, 800);
        bar.show();
        bar.selectTool(ToolType::Eraser);
        auto* options = bar.findChild<EditorOptionsBar*>();
        QVERIFY(options);
        QSignalSpy slider(options, &EditorOptionsBar::sliderRequested);
        const int other = (c.activeWidthSlot(ToolType::Eraser) + 1) % 3;
        const auto tap = [&] {
            QTest::mouseClick(options, Qt::LeftButton, {}, options->itemRect(QStringLiteral("width%1").arg(other)).center() - options->pos());
        };
        tap();
        QCOMPARE(c.activeWidthSlot(ToolType::Eraser), other);
        QCOMPARE(slider.count(), 0);
        QTest::qWait(300);
        tap();
        QCOMPARE(slider.count(), 1);
    }

    void removedTabletActionsFallBack() {
        QCOMPARE(tabletActionFrom(15, TabletAction::Lasso), TabletAction::Lasso); // era la rueda de colores
        QCOMPARE(tabletActionFrom(16, TabletAction::Lasso), TabletAction::Lasso); // era «Dar clase»
        QCOMPARE(tabletActionFrom(17, TabletAction::Lasso), TabletAction::NextPage);
    }

    void writingNeverRedrawsEverything() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        c.setTool(ToolType::Pen);
        frame(c);
        const quint64 before = c.staticCacheRebuilds();
        for (int k = 0; k < 3; ++k) {
            const QPointF p(100, 120 + k * 90);
            mouse(c, QEvent::MouseButtonPress, p);
            frame(c);
            for (int i = 1; i < 30; ++i)
                mouse(c, QEvent::MouseMove, p + QPointF(i * 8, 12 * std::sin(i * 0.4)));
            mouse(c, QEvent::MouseButtonRelease, p + QPointF(240, 0));
            frame(c);
        }
        QCOMPARE(c.staticCacheRebuilds(), before);
        QCOMPARE_LE(maxDifference(frame(c), fullFrame(c)), 2);
    }

    // El imán entre figuras solo actúa si se pide; al alejar el bloque recupera su forma, y se deshace de una vez.
    void draggedBlockRestsOnARampOnlyWhenAsked() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        ShapeItem ramp = makeShape(ShapeKind::Triangle, {{200, 200}, {600, 500}, {200, 500}});
        ramp.id = "rampa";
        ShapeItem block = makeShape(ShapeKind::Rectangle, {{700, 100}, {800, 180}});
        block.id = "bloque";
        doc.shapes() = {ramp, block};
        const QString path = paths.path(QStringLiteral("rampa.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(1000, 700);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {700, 140});
        mouse(c, QEvent::MouseButtonRelease, {700, 140});
        QVERIFY(c.hasSelectedShape());
        const auto shape = [&] { return c.pageDataAt(0)->shapes.last(); };
        const SmartGuideOptions before = c.smartGuideOptions();
        const auto restore = qScopeGuard([&] { c.setSmartGuideOptions(before); });
        const QPointF from(700, 140), near(385, 310); // junto a la hipotenusa
        for (const bool on : {false, true}) {
            SmartGuideOptions options = before;
            options.enabled = !on; // no depende de las líneas guía
            options.restOnShapes = on;
            c.setSmartGuideOptions(options);
            mouse(c, QEvent::MouseButtonPress, from);
            mouse(c, QEvent::MouseMove, from + QPointF(-60, 30));
            mouse(c, QEvent::MouseMove, near);
            QCOMPARE(shape().kind == ShapeKind::Rectangle, !on); // girado ya no es un rectángulo recto
            mouse(c, QEvent::MouseMove, QPointF(850, 250));
            QCOMPARE(shape().kind, ShapeKind::Rectangle);
            mouse(c, QEvent::MouseMove, near);
            mouse(c, QEvent::MouseButtonRelease, near);
            QCOMPARE(shape().kind == ShapeKind::Rectangle, !on);
            c.undo();
            QCOMPARE(shape().vertices, block.vertices);
        }
    }

    // Arrastrar el grosor de una figura no redibuja la hoja en cada paso, y se deshace de una vez.
    void slidingTheWidthOnlyRedrawsTheShape() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        for (int i = 0; i < 40; ++i)
            doc.strokes().append(makeLineStroke(QPointF(40, 20 + i * 14), QPointF(860, 26 + i * 14), 60));
        doc.shapes().append(makeShape(ShapeKind::Circle, {{450, 300}, {600, 300}}));
        const QString path = paths.path(QStringLiteral("grosor.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(900, 600);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {600, 300});
        mouse(c, QEvent::MouseButtonRelease, {600, 300});
        QVERIFY(c.hasSelectedShape());
        frame(c);
        const auto width = [&] { return c.pageDataAt(0)->shapes.first().size; };
        const double old = width();
        const quint64 before = c.staticCacheRebuilds();
        QSignalSpy everything(&c, &CanvasWidget::stateChanged);
        SelectionStyle style;
        for (int i = 1; i <= 30; ++i) {
            style.width = 2.0 + i * 0.5;
            c.setSelectionStyle(style, true);
            frame(c);
        }
        QCOMPARE(c.staticCacheRebuilds(), before);
        QCOMPARE(everything.count(), 0);
        c.setSelectionStyle(style, false); // soltar, con el mismo valor que ya se veía
        QCOMPARE(everything.count(), 1);
        QCOMPARE(width(), 17.0);
        QCOMPARE_LE(maxDifference(frame(c), fullFrame(c)), 2);
        c.undo();
        QCOMPARE(width(), old);
    }

    // El botón del lápiz: apretado borra y, al soltarlo, sigue escribiendo sin levantar la punta.
    void penButtonErasesWhileHeld() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.newDocument();
        c.resize(900, 600);
        c.show();
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Pen);
        c.setStylusLowerAction(TabletAction::HoldEraser);
        c.setEraserMode(EraserMode::Partial); // otra prueba pudo dejar guardado otro modo
        c.setEraserSize(24.0);
        static const QPointingDevice device(QStringLiteral("lápiz"), 78, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        ulong time = 1000;
        const auto pen = [&](QEvent::Type type, QPointF p, Qt::MouseButtons buttons) {
            QTabletEvent e(type, &device, p, c.mapToGlobal(p), type == QEvent::TabletRelease ? 0.0 : 0.5, 0, 0, 0, 0, 0,
                           Qt::NoModifier, type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton, buttons);
            e.setTimestamp(time += 5);
            QApplication::sendEvent(&c, &e);
        };
        const auto line = [&](QPointF from, QPointF to, Qt::MouseButtons buttons) {
            for (int i = 1; i <= 20; ++i)
                pen(QEvent::TabletMove, from + (to - from) * i / 20.0, buttons);
        };
        const auto strokes = [&] { return c.exportSession().pages.first().strokes; };
        const Qt::MouseButtons tip = Qt::LeftButton, held = Qt::LeftButton | Qt::MiddleButton;
        pen(QEvent::TabletPress, {200, 100}, tip);
        line({200, 100}, {200, 500}, tip);
        pen(QEvent::TabletRelease, {200, 500}, Qt::NoButton);
        QCOMPARE(strokes().size(), 1);

        pen(QEvent::TabletPress, {400, 300}, tip);
        line({400, 300}, {330, 300}, tip); // escribe
        line({330, 300}, {120, 300}, held); // borra la raya vertical
        line({120, 300}, {120, 300}, tip);  // suelta el botón, quieto: no deja ningún punto
        const auto erased = strokes();
        QVERIFY(std::none_of(erased.cbegin(), erased.cend(), [](const Stroke& s) {
            return std::any_of(s.points.cbegin(), s.points.cend(), [](const StrokePoint& p) {
                return std::abs(p.x - 200) < 3 && std::abs(p.y - 300) < 4;
            });
        }));
        line({120, 300}, {120, 420}, tip); // y sigue escribiendo
        pen(QEvent::TabletRelease, {120, 420}, Qt::NoButton);
        QCOMPARE(strokes().size(), erased.size() + 1);
        QCOMPARE(c.tool(), ToolType::Pen);

        const auto count = strokes().size(); // borrar y levantar sin más tampoco deja marcas
        pen(QEvent::TabletPress, {700, 300}, held);
        line({700, 300}, {760, 300}, held);
        pen(QEvent::TabletRelease, {760, 300}, Qt::NoButton);
        QCOMPARE(strokes().size(), count);
    }

    void straightHighlighterIsStraight() {
        ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        c.setTool(ToolType::Highlighter);
        const auto draw = [&] {
            mouse(c, QEvent::MouseButtonPress, QPointF(100, 540));
            for (int i = 1; i <= 30; ++i)
                mouse(c, QEvent::MouseMove, QPointF(100 + i * 10, 540 + 12 * std::sin(i * 0.7)));
            mouse(c, QEvent::MouseButtonRelease, QPointF(400, 548));
        };
        const auto last = [&] {
            const auto session = c.exportSession();
            return session.pages.at(session.currentPageIndex).strokes.last();
        };
        c.setHighlighterStraightenOnRelease(false);
        draw();
        QVERIFY(last().points.size() > 2);
        c.setHighlighterStraightenOnRelease(true);
        draw();
        QCOMPARE(last().points.size(), 2);
        QCOMPARE(last().points.first().y, last().points.last().y);
        QVERIFY(maxDifference(frame(c), fullFrame(c)) <= 2);
        c.setHighlighterStraightenOnRelease(false);
    }

    void inkUnderTextKeepsItsOrder() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        c.setTool(ToolType::Pen);
        c.setToolFineWidth(ToolType::Pen, 3.0);
        mouse(c, QEvent::MouseButtonPress, {590, 325});
        frame(c);
        for (int i = 1; i < 40; ++i)
            mouse(c, QEvent::MouseMove, {590.0 + i * 7, 325.0 + 10 * std::sin(i * 0.7)});
        mouse(c, QEvent::MouseButtonRelease, {870, 325});
        QCOMPARE_LE(maxDifference(frame(c), fullFrame(c)), 2);
    }

    void erasingRepaintsOnlyThatPart_data() {
        QTest::addColumn<int>("mode");
        QTest::newRow("trazo entero") << int(EraserMode::Stroke);
        QTest::newRow("por partes") << int(EraserMode::Partial);
    }
    void erasingRepaintsOnlyThatPart() {
        QFETCH(int, mode);
        const ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        c.setTool(ToolType::Eraser);
        c.setEraserMode(EraserMode(mode));
        const QImage untouched = frame(c);
        const quint64 before = c.staticCacheRebuilds();
        mouse(c, QEvent::MouseButtonPress, {250, 60});
        frame(c);
        for (int i = 1; i < 30; ++i) {
            mouse(c, QEvent::MouseMove, {250.0 + i, 60.0 + i * 8});
            frame(c);
        }
        mouse(c, QEvent::MouseButtonRelease, {280, 300});
        const QImage erased = frame(c);
        QCOMPARE(c.staticCacheRebuilds(), before);
        QCOMPARE_GT(maxDifference(erased, untouched), 60); // de verdad borró
        QCOMPARE_LE(maxDifference(erased, fullFrame(c)), 2);
    }

    // Arrastrar dibuja la selección una vez y la desplaza; a píxeles enteros se ve como al soltar.
    void movingASelectionOnlySlidesIt() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {10, 20});
        mouse(c, QEvent::MouseMove, {300, 300});
        mouse(c, QEvent::MouseButtonRelease, {880, 590});
        QCOMPARE_GT(c.selectedElementCount(), 8);
        frame(c);
        const quint64 before = c.moveLayerBuilds();
        const QPointF grip(70, 75);
        mouse(c, QEvent::MouseButtonPress, grip, Qt::AltModifier);
        for (int i = 1; i <= 20; ++i) {
            mouse(c, QEvent::MouseMove, grip + QPointF(i * 2, i), Qt::AltModifier);
            frame(c);
        }
        const QImage dragged = frame(c);
        QCOMPARE(c.moveLayerBuilds(), before + 1);
        mouse(c, QEvent::MouseButtonRelease, grip + QPointF(40, 20), Qt::AltModifier);
        QCOMPARE_LE(maxDifference(dragged, frame(c)), 3);
    }

    // Lo que estaba fuera de la pantalla tiene que aparecer al traerlo arrastrando.
    // Lo que se elige en «más figuras» es lo que se dibuja (el rombo salía trapecio).
    void drawnFiguresMatchTheirName() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        const auto draw = [&] {
            mouse(c, QEvent::MouseButtonPress, {600, 80});
            mouse(c, QEvent::MouseMove, {700, 130});
            mouse(c, QEvent::MouseMove, {780, 200});
            mouse(c, QEvent::MouseButtonRelease, {780, 200});
        };
        c.setTool(ToolType::Shape);
        c.setShapeKind(ShapeKind::Polyline);
        for (const int variant : {2, 3, 4, 5, 6}) {
            c.setQuadVariant(variant);
            const auto before = c.pageDataAt(0)->shapes.size();
            draw();
            QCOMPARE(c.pageDataAt(0)->shapes.size(), before + 1);
            int drawn = -1;
            QCOMPARE(classifyShapeFamily(c.pageDataAt(0)->shapes.last(), &drawn), ShapeFamily::Quad);
            QCOMPARE(drawn, variant);
            c.undo(); // la siguiente se dibuja en el mismo sitio
        }
        c.setQuadVariant(0);
        c.setPolygonSides(CanvasWidget::kStarSides);
        draw();
        QCOMPARE(c.pageDataAt(0)->shapes.last().vertices.size(), 10);
        c.undo();
        c.setShapeKind(ShapeKind::Solid3D);
        c.setSolidKind(kLastSolidKind);
        draw();
        QCOMPARE(c.pageDataAt(0)->shapes.last().solidKind, kLastSolidKind);
    }

    void rightClickPicksWhatIsUnderIt() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        c.setTool(ToolType::Shape);
        c.setShapeKind(ShapeKind::Polyline);
        c.setQuadVariant(0);
        mouse(c, QEvent::MouseButtonPress, {600, 80});
        mouse(c, QEvent::MouseMove, {700, 130});
        mouse(c, QEvent::MouseButtonRelease, {780, 200});
        const auto drawn = c.pageDataAt(0)->shapes.size();
        c.clearSelection();

        QSignalSpy menu(&c, &CanvasWidget::contextMenuRequested);
        c.openContextMenu({600, 140}); // sobre el borde de la figura
        QCOMPARE(menu.size(), 1);
        QVERIFY(c.hasSelectedShape());
        QVERIFY(c.copySelection());
        QVERIFY(CanvasWidget::canPaste());
        c.openContextMenu({860, 560}); // hoja vacía: suelta lo elegido
        QVERIFY(!c.hasSelection());

        const QPointF place(400, 420);
        QVERIFY(c.pasteFromClipboard(place));
        QCOMPARE(c.pageDataAt(0)->shapes.size(), drawn + 1);
        QVERIFY(QLineF(c.pageDataAt(0)->shapes.last().bounds.center(), place).length() < 1.0);

        c.selectAll();
        const PageData& page = *c.pageDataAt(0);
        QCOMPARE(c.selectedElementCount(), page.strokes.size() + page.shapes.size() + page.texts.size()
                 + std::count_if(page.images.cbegin(), page.images.cend(), [](const ImageItem& i) { return !i.isPdfPage; }));
    }

    void movingBringsInWhatWasOffScreen() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        load(c, paths);
        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {10, 20});
        mouse(c, QEvent::MouseMove, {300, 300});
        mouse(c, QEvent::MouseButtonRelease, {880, 590});
        c.setViewport({-396.75, 5.5, 1.0}); // casi toda la tinta queda a la izquierda, fuera
        frame(c);
        const QPointF grip(100, 75);
        mouse(c, QEvent::MouseButtonPress, grip, Qt::AltModifier);
        for (int i = 1; i <= 20; ++i) {
            mouse(c, QEvent::MouseMove, grip + QPointF(i * 20, i), Qt::AltModifier);
            frame(c);
        }
        const QImage dragged = frame(c);
        mouse(c, QEvent::MouseButtonRelease, grip + QPointF(400, 20), Qt::AltModifier);
        QCOMPARE_LE(maxDifference(dragged, frame(c)), 3);
    }

    // Tras arrastrar algo y abrir otro cuaderno, el anterior no puede quedarse en memoria.
    void openingAnotherNotebookReleasesTheOldOne() {
        static bool released = false;
        static QVector<uchar> pixels(64 * 64 * 4, 200);
        released = false;
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 600);
        c.show();
        {
            ImageItem image;
            image.id = freshId();
            image.image = QImage(pixels.data(), 64, 64, QImage::Format_ARGB32_Premultiplied,
                                 [](void*) { released = true; });
            image.rect = QRectF(100, 100, 64, 64);
            NotebookSession session;
            session.pages.append(PageData{});
            session.pages[0].images.append(image);
            session.pages[0].strokes.append(makeLineStroke({100, 200}, {300, 210}));
            session.pages[0].strokes[0].id = freshId();
            session.pages[0].viewport = {0.0, 0.0, 1.0};
            c.importSession(session);
        }
        c.setViewport({0.5, 0.5, 1.0});
        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {20, 60});
        mouse(c, QEvent::MouseMove, {200, 200});
        mouse(c, QEvent::MouseButtonRelease, {500, 400});
        QCOMPARE(c.selectedElementCount(), 2);
        mouse(c, QEvent::MouseButtonPress, {130, 130});
        for (int i = 1; i < 6; ++i)
            mouse(c, QEvent::MouseMove, {130.0 + i * 5, 130});
        mouse(c, QEvent::MouseButtonRelease, {155, 130});
        frame(c);
        QVERIFY(!released);
        NotebookSession other;
        other.pages.append(PageData{});
        c.importSession(other);
        frame(c);
        QVERIFY(released);
    }

    // Carpetas de verdad: crear, agregar, cambiar el nombre, mover, eliminar y deshacer.
    void elementsFolders() {
        const ScopedTestPaths paths;
        forgetElements();
        QTemporaryDir photos;
        const QString big = photos.filePath(QStringLiteral("foto.png")), small = photos.filePath(QStringLiteral("dibujo.png"));
        QImage image(3000, 1500, QImage::Format_RGB32);
        image.fill(Qt::darkGreen);
        QVERIFY(image.save(big) && image.scaled(200, 100).save(small));

        const QString root = elements::root();
        QCOMPARE(elements::list(root).folders.size(), 2); // Jardín y Papelería
        QCOMPARE(elements::title(elements::list(root + QStringLiteral("/Jardín")).items.first()), QStringLiteral("Rosas"));
        QVERIFY(elements::createFolder(root, QStringLiteral(" .. ")).isEmpty());
        QVERIFY(elements::createFolder(root, QStringLiteral("jardín")).isEmpty()); // repetido
        const QString geo = elements::createFolder(root, QStringLiteral("Geo/metría"));
        QCOMPARE(geo, root + QStringLiteral("/Geometría"));
        const QString triangles = elements::createFolder(geo, QStringLiteral("Triángulos"));
        QVERIFY(!triangles.isEmpty());

        QCOMPARE(elements::addImages(triangles, {big, small, photos.filePath(QStringLiteral("no.png"))}), 2);
        QStringList items = elements::list(triangles).items;
        QCOMPARE(items.size(), 2);
        QCOMPARE(QImageReader(items.at(1)).size(), QSize(2048, 1024)); // la enorme, achicada
        QVERIFY(QFile::exists(big));
        QCOMPARE(elements::cover(geo), items.first());
        QCOMPARE(elements::find(QStringLiteral("triangulos")).items.size(), 2);

        const QString renamed = elements::rename(items.first(), QStringLiteral("Recta"));
        QVERIFY(QFile::exists(renamed) && elements::title(renamed) == QStringLiteral("Recta"));
        QVERIFY(elements::rename(renamed, QStringLiteral("foto")).isEmpty()); // repetido

        QVERIFY(!elements::canMoveInto({geo}, triangles)); // no cabe en sí misma
        QVERIFY(elements::move({geo}, triangles).isEmpty());
        QCOMPARE(elements::move({renamed}, root), QStringList{root + QStringLiteral("/Recta.png")});

        // Una carpeta entera se elimina y vuelve con todo.
        const elements::Removed gone = elements::remove({geo});
        QVERIFY(gone.size() == 1 && !QFileInfo::exists(geo));
        elements::restore(gone);
        QCOMPARE(elements::list(triangles).items.size(), 1);
        QVERIFY(elements::remove({photos.path(), root}).isEmpty()); // ni lo de fuera ni todo de golpe
        QVERIFY(QFile::exists(big));
    }

    // Lo de antes (paquetes, sellos y palabras) aparece en Elementos la primera vez.
    void elementsGathersWhatWasThere() {
        const ScopedTestPaths paths;
        forgetElements();
        const QString data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QVERIFY(QDir().mkpath(data + QStringLiteral("/sticker-packs/Clase")) && QDir().mkpath(data + QStringLiteral("/sellos")));
        QImage image(60, 40, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(data + QStringLiteral("/sticker-packs/Clase/uno.png")));
        PageData page;
        page.strokes = {makeLineStroke({0, 0}, {60, 20}, 12, 3.0, ToolType::Pen, Qt::blue)};
        bool valid = true;
        QFile seal(data + QStringLiteral("/sellos/001-ab.json"));
        QVERIFY(seal.open(QIODevice::WriteOnly) && seal.write(QJsonDocument(serializePage(page, valid)).toJson()) > 0);
        seal.close();
        QVERIFY(image.save(data + QStringLiteral("/sellos/001-ab.png")));
        writeAppSetting(QStringLiteral("elements/mySeals"), QStringList{QStringLiteral("#c0392b|Ejercicio")});

        const auto now = elements::list(elements::root());
        QCOMPARE(now.folders.size(), 3);
        QCOMPARE(elements::list(elements::root() + QStringLiteral("/Clase")).items.size(), 1);
        QCOMPARE(now.items.size(), 2);
        const auto word = elements::loadDrawing(elements::root() + QStringLiteral("/Ejercicio.json"));
        QVERIFY(word && word->texts.size() == 1 && word->shapes.size() == 1);
        QCOMPARE(word->texts.first().text, QStringLiteral("Ejercicio"));
        QVERIFY(!QFileInfo::exists(data + QStringLiteral("/sticker-packs")) && !QFileInfo::exists(data + QStringLiteral("/sellos")));
        QVERIFY(readAppSetting(QStringLiteral("elements/mySeals")).isNull());
    }

    // El panel: entrar en una carpeta, poner una pieza, marcar, mover, eliminar y volver.
    void elementsPanelByHand() {
        const ScopedTestPaths paths;
        forgetElements();
        QWidget window;
        window.resize(1200, 800);
        CanvasWidget c(&window);
        c.resize(window.size());
        c.newDocument();
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        window.show();
        auto* panel = bar.findChild<EditorElementsPanel*>();
        QVERIFY(panel);
        bar.openElements();
        const QString root = elements::root(), garden = root + QStringLiteral("/Jardín");
        QCOMPARE(panel->folder(), root);
        auto* list = panel->findChild<EditorScrollView*>();
        QVERIFY(list);
        const auto tap = [](QWidget* on, const QPoint& at) { QTest::mouseClick(on, Qt::LeftButton, {}, at); };
        const auto foot = [&](double x) { tap(panel, QPoint(int(panel->width() * x), panel->height() - 24)); };
        const auto head = [&](int fromRight) { tap(panel, QPoint(panel->width() - fromRight, 80)); };

        tap(list, {150, 30}); // Jardín
        QCOMPARE(panel->folder(), garden);
        QTest::qWait(300);
        const auto pieces = elements::list(garden).items;
        tap(list, {50, 40});
        const PageData* page = c.pageDataAt(c.currentPageIndex());
        QCOMPARE(page->images.size(), 1);
        QCOMPARE(page->images.first().stickerSourcePath, pieces.first());
        QVERIFY(panel->isVisible());

        // Editar: marcar dos y eliminarlas.
        head(110);
        tap(list, {50, 40});
        tap(list, {140, 40});
        QCOMPARE(page->images.size(), 1); // marcar no pone nada en la hoja
        QSignalSpy removed(panel, &EditorElementsPanel::removed);
        foot(0.85);
        QCOMPARE(removed.size(), 1);
        QCOMPARE(elements::list(garden).items, pieces.mid(2));
        elements::restore(removed.first().first().value<elements::Removed>());
        panel->refresh();
        QCOMPARE(elements::list(garden).items, pieces);

        // Mover una a Papelería.
        panel->startPicking({pieces.first()});
        foot(0.15);
        QVERIFY(bar.handleEscape()); // sube a la primera carpeta sin dejar lo que se mueve
        QCOMPARE(panel->folder(), root);
        QTest::qWait(300);
        tap(list, {150, 30 + 64});
        QCOMPARE(elements::title(panel->folder()), QStringLiteral("Papelería"));
        foot(0.75);
        QVERIFY(QFile::exists(root + QStringLiteral("/Papelería/") + QFileInfo(pieces.first()).fileName()));
        QCOMPARE(elements::list(garden).items.size(), pieces.size() - 1);

        // Una carpeta nueva, dentro de la que está abierta.
        panel->startNaming({});
        auto* name = qobject_cast<QLineEdit*>(QApplication::focusWidget());
        for (auto* field : panel->findChildren<EditorSearchField*>())
            if (field->isVisible() && field->placeholderText().startsWith(QStringLiteral("Nombre")))
                name = field;
        QVERIFY(name);
        name->setText(QStringLiteral("Hojas"));
        QTest::keyClick(name, Qt::Key_Return);
        QVERIFY(elements::isFolder(root + QStringLiteral("/Papelería/Hojas")));

        // «Tienda» lleva a la del Inicio; se recuerda la carpeta; Escape retrocede y al final cierra.
        QSignalSpy store(&bar, &FloatingToolbar::storeRequested);
        foot(0.5);
        QCOMPARE(store.size(), 1);
        bar.closeElements();
        bar.openElements();
        QCOMPARE(elements::title(panel->folder()), QStringLiteral("Papelería"));
        QVERIFY(bar.handleEscape());
        QCOMPARE(panel->folder(), root);
        QVERIFY(bar.handleEscape());
        QVERIFY(!panel->isVisible());
    }

    // La Tienda: primero se ve todo lo que trae, se lleva lo que se marque, y una red lenta o cortada se nota bien.
    void storePackIsSeenBeforeDownloading() {
        const ScopedTestPaths paths;
        forgetElements();
        QDir(StoreCatalog::storeDir()).removeRecursively();
        SlowNetwork network;
        auto& store = StoreCatalog::instance();
        store.setNetwork(&network);
        const auto back = qScopeGuard([&] { store.setNetwork(nullptr); });
        HomeScreen home;
        home.resize(1300, 860);
        home.show();
        QCoreApplication::processEvents();
        home.resize(1301, 860);
        home.openStore(HomeScreen::StoreElements);
        QVERIFY(network.last);
        network.last->arrive(1 << 30);
        network.last->end();
        auto* view = home.findChild<StorePackView*>();
        auto* header = home.findChild<HomeHeader*>();
        auto* toast = home.findChild<Toast*>();
        QVERIFY(view && header && toast);
        const auto shot = [&](const char* name) {
            if (qEnvironmentVariableIsSet("FINILY_SHOTS")) {
                QTest::qWait(150); // las miniaturas
                shoot(home, name);
            }
        };
        const auto open = [&](const QString& name) {
            for (StoreCard* card : home.findChildren<StoreCard*>())
                if (card->isVisible() && card->pack().name == name)
                    return QTest::mouseClick(card, Qt::LeftButton, {}, card->rect().center());
            QFAIL("no está en la Tienda");
        };
        shot("1-tienda");
        const auto ofCourse = [&](const QString& course) {
            const auto& all = store.packs();
            const auto it = std::find_if(all.cbegin(), all.cend(), [&](const StorePackInfo& p) { return p.courseId == course; });
            return it == all.cend() ? StorePackInfo() : *it;
        };
        const QString geometry = ofCourse(QStringLiteral("geometria")).name, id = ofCourse(QStringLiteral("geometria")).id;
        QVERIFY(!id.isEmpty());
        const QString folder = elements::root() + QStringLiteral("/Geometría");

        // Se corta al abrir: lo dice la página y no salta ningún aviso.
        open(geometry);
        QCOMPARE(view->packId(), id);
        QVERIFY(!view->isVisible());
        shot("2-cargando");
        network.last->arrive(2000);
        network.last->end(QNetworkReply::TimeoutError);
        QVERIFY(!toast->isVisible());
        shot("3-fallo");

        // Se pide mientras llega despacio: nada entra hasta tenerlo completo.
        QTest::keyClick(&home, Qt::Key_Escape);
        open(geometry);
        emit header->storeDownloadRequested();
        QVERIFY(store.isDownloading(id));
        network.last->arrive(network.last->size() / 2);
        QVERIFY(store.downloadProgress(id) >= 45 && store.downloadProgress(id) <= 55);
        QVERIFY(!elements::isFolder(folder));
        shot("4-a-medias");
        emit header->storeDownloadRequested(); // tocar otra vez no la reinicia
        network.last->arrive(1 << 30);
        network.last->end();
        QTRY_VERIFY(view->hasAll());
        QVERIFY(view->isVisible() && store.isInstalled(id));
        QVERIFY(!toast->isVisible()); // ya se ve en la página
        shot("5-listo");

        // Solo dos piezas, sin volver a usar la red.
        elements::remove({folder});
        network.last = nullptr;
        QTest::keyClick(&home, Qt::Key_Escape);
        QVERIFY(view->packId().isEmpty() && !view->isVisible());
        open(geometry);
        QVERIFY(!network.last && view->isVisible() && !view->hasAll());
        QTest::mouseClick(view, Qt::LeftButton, {}, {60, 110});
        QTest::mouseClick(view, Qt::LeftButton, {}, {230, 110});
        QTest::mouseClick(view, Qt::LeftButton, {}, {400, 110});
        QTest::mouseClick(view, Qt::LeftButton, {}, {400, 110}); // desmarcada
        QCOMPARE(view->picked().size(), 2);
        shot("6-dos");
        emit header->storeDownloadRequested();
        QCOMPARE(elements::find(QStringLiteral("geometria")).items.size(), 2);
        QTRY_VERIFY(view->picked().isEmpty());
        QVERIFY(!view->hasAll() && !store.isInstalled(id));
        shot("7-dos-listas");
        QTest::mouseClick(view, Qt::LeftButton, {}, {60, 110}); // la que ya está no se marca
        QVERIFY(view->picked().isEmpty());
        QTest::keyClick(&home, Qt::Key_Escape);

        // Se va de la página antes de que termine: ahí sí avisa, y solo al terminar.
        open(ofCourse(QStringLiteral("biologia")).name);
        emit header->storeDownloadRequested();
        network.last->arrive(3000);
        QTest::keyClick(&home, Qt::Key_Escape);
        QVERIFY(!toast->isVisible());
        shot("8-sigue-bajando");
        network.last->arrive(1 << 30);
        network.last->end();
        QVERIFY(toast->isVisible());
        QTest::qWait(300);
        shot("9-aviso");

        open(QStringLiteral("Jardín"));
        QVERIFY(view->hasAll());
        shot("10-jardin");
    }

    // La barra de abajo: tenue mientras no se la busca, entera al acercarse, y dibujar cerca no la despierta.
    void bottomBarRestsUntilApproached() {
        const ScopedTestPaths paths;
        writeAppSetting(QStringLiteral("toolbar/optionsMode"), int(ToolbarDockMode::Float));
        writeAppSetting(QStringLiteral("toolbar/dockMode"), int(ToolbarDockMode::Top));
        QWidget window;
        window.resize(1200, 800);
        CanvasWidget c(&window);
        c.resize(window.size());
        FloatingToolbar toolbar(&c, &window);
        toolbar.resize(window.size());
        window.show();
        c.setTool(ToolType::Pen);
        auto* bar = toolbar.findChild<EditorBar*>(QStringLiteral("options"));
        auto* tools = toolbar.findChild<EditorBar*>(QStringLiteral("tools"));
        QVERIFY(bar && tools && bar->isVisible());
        const auto look = [bar] { return bar->grab().toImage().pixelColor(bar->width() / 2, 4).alpha(); };
        const int whole = look();
        QTRY_VERIFY(bar->isResting());
        QTRY_VERIFY(std::abs(look() - qRound(whole * 0.78)) <= 2); // tenue, pero sigue legible
        QVERIFY(!tools->isResting()); // la de arriba no tapa lo que se escribe
        const QPointF near(bar->geometry().center().x(), bar->y() - 20);
        mouse(c, QEvent::MouseButtonPress, near);
        mouse(c, QEvent::MouseButtonRelease, near);
        QVERIFY(bar->isResting());
        const auto hover = [&c](QPointF at) {
            QMouseEvent e(QEvent::MouseMove, at, c.mapToGlobal(at), Qt::NoButton, Qt::NoButton, {});
            QApplication::sendEvent(&c, &e);
        };
        hover(near);
        QVERIFY(!bar->isResting());
        QTRY_COMPARE(look(), whole);
        hover(QPointF(600, 300));
        QTRY_VERIFY(bar->isResting());
        removeAppSetting(QStringLiteral("toolbar/optionsMode"));
        removeAppSetting(QStringLiteral("toolbar/dockMode"));
    }

    // Una figura usada una sola vez no saca a una habitual de la barra.
    void quickFiguresAreTheMostUsed() {
        const ScopedTestPaths paths;
        removeAppSetting(QStringLiteral("shapes/quick"));
        removeAppSetting(QStringLiteral("shapes/quickCount"));
        CanvasWidget c;
        const auto fresh = [&] { return std::make_unique<EditorShapesPanel>(&c); };
        auto panel = fresh();
        const QVector<int> usual = panel->quickFiguresWith(-1);
        for (const int figure : usual)
            for (int i = 0; i < 3; ++i)
                panel->useFigure(figure);
        int other = 0;
        while (usual.contains(other))
            ++other;
        panel->useFigure(other);
        QCOMPARE(panel->quickFiguresWith(-1), usual);
        QVERIFY(panel->quickFiguresWith(other).contains(other)); // a la vista mientras se dibuja
        QCOMPARE(panel->quickFiguresWith(other).size(), usual.size());
        panel = fresh(); // la cuenta sigue al volver a abrir
        for (int i = 0; i < 3; ++i)
            panel->useFigure(other);
        QVERIFY(panel->quickFiguresWith(-1).contains(other));
        QCOMPARE(fresh()->quickFiguresWith(-1), panel->quickFiguresWith(-1));
    }

    void frequentMixesRecentAndMostUsed() {
        const ScopedTestPaths paths;
        const QString key = QStringLiteral("test/frequent");
        removeAppSetting(key);
        removeAppSetting(key + QStringLiteral("Count"));
        for (int i = 0; i < 5; ++i)
            recordUse(key, QStringLiteral("habitual"), 4);
        for (const char* id : {"a", "b", "c", "d"})
            recordUse(key, QString::fromLatin1(id), 4);
        QCOMPARE(frequentItems(key, 4), (QStringList{QStringLiteral("d"), QStringLiteral("c"), QStringLiteral("habitual"), QStringLiteral("b")}));
    }

    // Escribir junto al borde: la hoja sube lo justo y el texto queda guardado donde se tocó.
    void typingStaysOnScreen() {
        CanvasWidget c;
        c.resize(1000, 700);
        c.show();
        c.setTool(ToolType::Text);
        QTest::mouseClick(&c, Qt::LeftButton, {}, {500, 680});
        auto* box = c.findChild<QPlainTextEdit*>();
        QVERIFY(box);
        QVERIFY(c.rect().contains(box->geometry()));
        const int before = box->y();
        QTest::keyClicks(box, QStringLiteral("hola"));
        box->insertPlainText(QStringLiteral("\nuno\ndos\ntres"));
        QVERIFY(c.rect().contains(box->geometry()));
        QVERIFY(box->y() < before);
    }

    // Doble clic en un texto de varios renglones: se ven todos, sin desplazarse ni quedar seleccionado.
    void editingKeepsEveryLineVisible() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(1000, 700);
        c.show();
        c.setTool(ToolType::Text);
        QTest::mouseClick(&c, Qt::LeftButton, {}, {300, 200});
        auto* box = c.findChild<QPlainTextEdit*>();
        QVERIFY(box);
        box->insertPlainText(QStringLiteral("hola\ncomo\nestas"));
        c.setTool(ToolType::Select);
        QTest::qWait(20);
        QTest::mouseDClick(&c, Qt::LeftButton, {}, {330, 215});
        box = nullptr;
        for (auto* e : c.findChildren<QPlainTextEdit*>())
            if (e->isVisible())
                box = e;
        QVERIFY(box);
        QCOMPARE(box->toPlainText(), QStringLiteral("hola\ncomo\nestas"));
        QVERIFY(!box->textCursor().hasSelection());
        for (const double size : {60.0, 14.0, 36.0}) {
            c.setInlineTextStyle(6, size, true, true);
            box->moveCursor(QTextCursor::End);
            QCOMPARE(box->verticalScrollBar()->value(), 0);
            QCOMPARE(box->verticalScrollBar()->maximum(), 0);
            box->moveCursor(QTextCursor::Start);
            QVERIFY(box->viewport()->rect().contains(box->cursorRect()));
        }
    }

    // Lo de lo elegido sale en la barra de abajo, y al soltarlo vuelven las opciones de la herramienta.
    void optionsBarFollowsSelection() {
        const ScopedTestPaths paths;
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        auto* options = bar.findChild<EditorOptionsBar*>();
        QVERIFY(options);
        c.setTool(ToolType::Text);
        QTest::mouseClick(&c, Qt::LeftButton, {}, {700, 400});
        auto* box = c.findChild<QPlainTextEdit*>();
        QVERIFY(box);
        box->insertPlainText(QStringLiteral("hola"));
        c.setTool(ToolType::Pen);
        QTRY_VERIFY(options->hasItem(QStringLiteral("pen0")));
        QVERIFY(!options->hasItem(QStringLiteral("trash")));
        c.setTool(ToolType::Select);
        QTest::mouseClick(&c, Qt::LeftButton, {}, {730, 420});
        QTRY_VERIFY(options->hasItem(QStringLiteral("trash")));
        QVERIFY(bar.rect().contains(options->geometry()));
        QTest::mouseClick(options, Qt::LeftButton, {}, options->itemRect(QStringLiteral("trash")).center() - options->pos());
        QCOMPARE(c.pageDataAt(0)->texts.size(), 0);
        QTRY_VERIFY(!options->hasItem(QStringLiteral("trash")));

        // Una palabra con su marco, guardada en Elementos, cuenta como una sola cosa.
        forgetElements();
        PageData framed;
        framed.texts = {makeText(QPointF(0, 0), QStringLiteral("Ejemplo"))};
        framed.shapes = {makeShape(ShapeKind::Rectangle, {QPointF(-10, -10), QPointF(120, 40)})};
        framed.texts.first().groupId = framed.shapes.first().groupId = QStringLiteral("g");
        QVERIFY(c.insertElement(elements::saveDrawing(elements::root(), QStringLiteral("Ejemplo"), framed)));
        QCOMPARE(c.selectedElementCount(), 1);
        c.clearSelection();

        // Una línea pasa a cota y vuelve a línea desde la misma barra.
        c.setShapeKind(ShapeKind::Line);
        c.setTool(ToolType::Shape);
        for (const auto& [type, at] : {std::pair{QEvent::MouseButtonPress, QPointF(300, 600)}, std::pair{QEvent::MouseMove, QPointF(500, 620)},
                                       std::pair{QEvent::MouseButtonRelease, QPointF(600, 640)}})
            mouse(c, type, at);
        c.setTool(ToolType::Select);
        QTest::mouseClick(&c, Qt::LeftButton, {}, {450, 620});
        const auto tap = [&](const char* key) {
            QTRY_VERIFY(options->hasItem(QString::fromLatin1(key)));
            QTest::mouseClick(options, Qt::LeftButton, {}, options->itemRect(QString::fromLatin1(key)).center() - options->pos());
        };
        tap("end3");
        QVERIFY(c.selectedShapeIsDimension());
        tap("end0");
        QVERIFY(!c.selectedShapeIsDimension());
    }

    // Cada lápiz recuerda lo suyo, también al reabrir; y al cambiar de paleta toma el color de su mismo sitio.
    void eachPenRemembersItsOwn() {
        const ScopedTestPaths paths;
        factoryPens();
        const QStringList old{QStringLiteral("1|#dc2626|0.79|2.1|5.57|0|1|0")}; // un favorito de antes: ni sale ni se pierde
        writeAppSetting("pen/case", old);
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.setTool(ToolType::Pen);
        const auto ink = [&c] { return c.inkPreset(ToolType::Pen).color; };
        const QVector<QColor> palette{QColor("#f87171"), QColor("#fb923c"), QColor("#2dd4bf"), QColor("#60a5fa"), QColor("#a78bfa")};
        {
            FloatingToolbar bar(&c, &host);
            bar.setGeometry(host.rect());
            auto* options = bar.findChild<EditorOptionsBar*>();
            QCOMPARE(options->pens(false).size(), 3);
            QCOMPARE(options->pens(true).size(), 2);
            bar.usePen(1);
            c.setPenColor(QColor("#123456"));
            bar.usePen(0);
            c.setToolColorIndex(ToolType::Pen, 1);
            options->choosePalette(ToolType::Pen, palette);
            QCOMPARE(ink(), palette.at(1));
            bar.usePen(1);
            QCOMPARE(ink(), QColor("#123456"));
            bar.selectTool(ToolType::Shape); // y al volver de otra herramienta
            c.setToolColorIndex(ToolType::Shape, 2);
            bar.selectTool(ToolType::Pen);
            QCOMPARE(ink(), QColor("#123456"));
        }
        FloatingToolbar again(&c, &host);
        QCOMPARE(ink(), QColor("#123456"));
        again.usePen(0);
        QCOMPARE(ink(), palette.at(1));
        QCOMPARE(readAppSetting("pen/case").toStringList(), old);
        factoryPens();
    }

    // Las paletas que no gustan se quitan de la lista, sin cambiar los colores de la barra, y se puede deshacer.
    void unwantedPalettesCanBeRemoved() {
        const ScopedTestPaths paths;
        for (const char* key : {"palettes/removed", "palettes/custom"})
            removeAppSetting(QString::fromLatin1(key));
        EditorColorPopover picker;
        const QVector<QColor> mine{Qt::black, Qt::blue, Qt::red, Qt::green, Qt::white};
        picker.setPaletteMode(true, mine);
        auto* tabs = picker.findChild<EditorSegControl*>();
        emit tabs->currentIndexChanged(2);
        picker.show();
        auto* list = picker.findChild<EditorScrollView*>();
        const qreal height = list->contentHeight();
        const int shown = picker.height();
        QSignalSpy chosen(&picker, &EditorColorPopover::paletteChosen);
        std::function<void()> undo;
        connect(&picker, &EditorColorPopover::paletteRemoved, &picker, [&](const QString& name, const std::function<void()>& back) {
            QCOMPARE(name, QStringLiteral("Papel crema"));
            undo = back;
        });
        const QPoint second(60, 2 * 46 + 23), cross(170, second.y());
        QTest::mouseMove(list, cross);
        QTest::mouseClick(list, Qt::LeftButton, {}, cross);
        QCOMPARE(chosen.count(), 0);
        QVERIFY(undo);
        QCOMPARE(list->contentHeight(), height - 46);
        QCOMPARE(picker.height(), shown); // hay más de las que caben: se deslizan
        QCOMPARE(readAppSetting(QStringLiteral("palettes/removed")).toStringList(), QStringList{QStringLiteral("Papel crema")});
        undo();
        QCOMPARE(list->contentHeight(), height);
        QTest::mouseClick(list, Qt::RightButton, {}, second);
        QCOMPARE(list->contentHeight(), height - 46);
        QTest::mouseClick(list, Qt::LeftButton, {}, second); // ahí está ahora Vivos
        QCOMPARE(chosen.count(), 1);
        QCOMPARE(chosen.first().first().value<QVector<QColor>>().first(), QColor("#111827"));
        // En papel oscuro van primero las suyas; el resaltador solo tiene las de resaltar.
        const auto first = [&](StorePalette::Use use) {
            picker.setPaletteMode(true, mine, use);
            QTest::mouseClick(list, Qt::LeftButton, {}, QPoint(60, 46 + 23)); // la primera es «Guardar»
            return chosen.last().first().value<QVector<QColor>>().first();
        };
        QCOMPARE(first(StorePalette::DarkPaper), QColor("#FFFFFF"));
        QCOMPARE(first(StorePalette::Highlighter), QColor("#FACC15"));
        QVERIFY(list->contentHeight() < height / 2);
        // Se guardan varias propias; la que ya está no se ofrece guardar otra vez.
        for (int n = 1; n <= 2; ++n) {
            QVector<QColor> own = mine;
            own[0] = QColor(10 * n, 20, 30);
            picker.setPaletteMode(true, own, StorePalette::Highlighter);
            const qreal before = list->contentHeight();
            QTest::mouseClick(list, Qt::LeftButton, {}, QPoint(60, 23));
            QCOMPARE(readAppSetting(QStringLiteral("palettes/custom")).toStringList().size(), 5 * n);
            QCOMPARE(list->contentHeight(), before); // entra la paleta y se va «Guardar»
        }
        for (const char* key : {"palettes/removed", "palettes/custom"})
            removeAppSetting(QString::fromLatin1(key));
    }

    // Tocar el color en uso lo cambia en su sitio: la barra sigue con cinco.
    void changingAColorReplacesItInTheBar() {
        const ScopedTestPaths paths;
        factoryPens();
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        bar.selectTool(ToolType::Pen);
        auto* options = bar.findChild<EditorOptionsBar*>();
        c.setToolColorIndex(ToolType::Pen, 2);
        bar.refreshFromCanvas();
        auto five = c.toolPalette(ToolType::Pen);
        const int length = options->width();
        QTest::mouseClick(options, Qt::LeftButton, {}, options->colorRect().center() - options->pos());
        auto* picker = bar.findChild<EditorColorPopover*>();
        QVERIFY(picker->isVisible());
        QVERIFY(!options->hasItem(QStringLiteral("moreColors")));
        emit picker->colorPicked(QColor("#13579b"), false);
        bar.refreshFromCanvas();
        five[2] = QColor("#13579b");
        QCOMPARE(c.toolPalette(ToolType::Pen), five);
        QCOMPARE(options->width(), length);
        factoryPens();
    }

    // Con una ventana encima, al fijar las barras se repinta la franja entera y no solo cada barra.
    void fixingBarsRepaintsTheirStrips() {
        const ScopedTestPaths paths;
        QWidget host;
        host.resize(1280, 800);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        struct Seen : QObject {
            QRegion painted;
            bool eventFilter(QObject*, QEvent* e) override {
                if (e->type() == QEvent::Paint)
                    painted += static_cast<QPaintEvent*>(e)->region();
                return false;
            }
        } seen;
        const auto restore = qScopeGuard([] { EditorBar::setFixed(false); });
        EditorBar::setFixed(false);
        bar.setDockMode(ToolbarDockMode::Left); // otra prueba pudo dejarlas en otro borde
        bar.setOptionsMode(ToolbarDockMode::Float);
        bar.openSettingsModal();
        auto* settings = bar.findChild<EditorSettingsModal*>();
        QVERIFY(settings);
        QTest::qWait(600);
        bar.installEventFilter(&seen);
        for (const bool fixed : {true, false}) {
            seen.painted = {};
            EditorBar::setFixed(fixed);
            emit settings->barsChanged();
            QTRY_VERIFY(seen.painted.contains(QPoint(4, 780))); // la esquina, lejos de las dos barras
        }
    }

    // Todas las figuras del panel se eligen con un toque y ninguna trae relleno: solo el bote pinta.
    void everyFigureIsPickedAndDrawnHollow() {
        const ScopedTestPaths paths;
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        auto* options = bar.findChild<EditorOptionsBar*>();
        auto* panel = bar.findChild<EditorShapesPanel*>();
        for (int i = 0; i < EditorShapesPanel::figureCount(); ++i) {
            bar.selectTool(ToolType::Pen);
            bar.selectTool(ToolType::Shape);
            QTest::mouseClick(options, Qt::LeftButton, {}, options->itemRect(QStringLiteral("figures")).center() - options->pos());
            QVERIFY(panel->isVisible());
            const QPoint at = panel->showFigure(i).toPoint();
            QWidget* list = panel->childAt(at);
            QVERIFY(list);
            QTest::mouseClick(list, Qt::LeftButton, {}, list->mapFrom(panel, at));
            QCOMPARE(EditorShapesPanel::figureOf(&c), i);
            QVERIFY(!c.pageDataAt(0)->shapes.size());
        }
        bar.closeTransientPopovers();
        c.setShapeKind(ShapeKind::Rectangle);
        for (const auto& [type, at] : {std::pair{QEvent::MouseButtonPress, QPointF(600, 300)}, std::pair{QEvent::MouseMove, QPointF(700, 380)},
                                       std::pair{QEvent::MouseMove, QPointF(800, 450)}, std::pair{QEvent::MouseButtonRelease, QPointF(800, 450)}})
            mouse(c, type, at);
        QCOMPARE(c.pageDataAt(0)->shapes.size(), 1);
        QVERIFY(!c.pageDataAt(0)->shapes.first().fillColor.isValid());
    }

    // Los menús se tocan de verdad (pulsar y soltar): lo que ofrecen tiene que pasar.
    void menusDoWhatTheySay() {
        const ScopedTestPaths paths;
        forgetElements();
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        auto* menu = bar.findChild<EditorDropdownMenu*>();
        const auto tapLastRow = [&] {
            QVERIFY(menu->isVisible());
            QTest::mouseClick(menu, Qt::LeftButton, {}, QPoint(menu->width() / 2, menu->height() - 24));
            QVERIFY(!menu->isVisible());
        };

        bar.openElements();
        auto* panel = bar.findChild<EditorElementsPanel*>();
        auto* list = panel->findChild<EditorScrollView*>();
        QTest::qWait(300);
        QTest::mouseClick(list, Qt::RightButton, {}, QPoint(150, 30));
        tapLastRow(); // Eliminar
        QVERIFY(!elements::hasFolder(QStringLiteral("Jardín")) && elements::hasFolder(QStringLiteral("Papelería")));
    }

    // Elegir un tono ya es todo: el selector se cierra con ese mismo toque.
    void pickingAToneClosesThePicker() {
        const ScopedTestPaths paths;
        factoryPens();
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        bar.selectTool(ToolType::Pen);
        auto* options = bar.findChild<EditorOptionsBar*>();
        QTest::mouseClick(options, Qt::LeftButton, {}, options->colorRect().center() - options->pos());
        EditorColorPopover* picker = nullptr;
        for (auto* p : bar.findChildren<EditorColorPopover*>())
            if (p->isVisible())
                picker = p;
        QVERIFY(picker);
        const QColor before = c.inkColor();
        QTest::mousePress(picker, Qt::LeftButton, {}, QPoint(picker->width() - 60, 60));
        QVERIFY(picker->isVisible());
        QTest::mouseRelease(picker, Qt::LeftButton, {}, QPoint(picker->width() - 60, 60));
        QTRY_VERIFY(!picker->isVisible());
        QVERIFY(c.inkColor() != before);
        factoryPens();
    }

    // Toda figura elegida se gira desde su punto; un solo Deshacer la endereza.
    void figuresTurnFromTheirHandle() {
        const ScopedTestPaths paths;
        for (ShapeKind kind : {ShapeKind::Triangle, ShapeKind::Rectangle, ShapeKind::Ellipse}) {
            CanvasWidget c;
            c.resize(1000, 800);
            c.newDocument();
            c.show();
            c.setViewport({0, 0, 1});
            c.setTool(ToolType::Shape);
            c.setShapeKind(kind);
            for (const auto& [type, at] : {std::pair{QEvent::MouseButtonPress, QPointF(400, 300)}, std::pair{QEvent::MouseMove, QPointF(520, 380)},
                                           std::pair{QEvent::MouseMove, QPointF(600, 420)}, std::pair{QEvent::MouseButtonRelease, QPointF(600, 420)}})
                mouse(c, type, at);
            QCOMPARE(c.pageDataAt(0)->shapes.size(), 1);
            const ShapeItem before = c.pageDataAt(0)->shapes.first();
            c.setTool(ToolType::Select);
            c.openContextMenu(kind == ShapeKind::Ellipse ? QPointF(400, 360) : QPointF(before.vertices.first()));
            QVERIFY(c.hasSelectedShape());
            const QPointF handle = shapeTurnHandle(before, 1.0), center = shapeGeometryBounds(before).center();
            const double r = QLineF(handle, center).length();
            mouse(c, QEvent::MouseButtonPress, handle);
            for (double a : {0.2, 0.5, 0.9})
                mouse(c, QEvent::MouseMove, center + QPointF(std::sin(a), -std::cos(a)) * r);
            mouse(c, QEvent::MouseButtonRelease, center + QPointF(std::sin(0.9), -std::cos(0.9)) * r);
            const ShapeItem after = c.pageDataAt(0)->shapes.first();
            QVERIFY(after.vertices != before.vertices);
            QVERIFY(QLineF(shapeGeometryBounds(after).center(), center).length() < 60.0);
            c.undo();
            QCOMPARE(c.pageDataAt(0)->shapes.first().vertices, before.vertices);
        }
    }

    // Con Seleccionar, un toque elige el texto y otro lo abre; arrastrar solo lo mueve.
    void tappingATextOpensIt() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        doc.texts().append(makeText({200, 200}, QStringLiteral("hola clase"), 30.0));
        const auto path = paths.path(QStringLiteral("texto.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        const auto open = [&](CanvasWidget& c) {
            c.resize(900, 700);
            c.show();
            QVERIFY(c.loadFromFile(path));
            c.setViewport({0, 0, 1});
        };
        const auto editing = [](CanvasWidget& c) {
            for (auto* e : c.findChildren<QPlainTextEdit*>())
                if (e->isVisible())
                    return true;
            return false;
        };
        const QPoint at(230, 218);
        CanvasWidget writing;
        open(writing);
        writing.setTool(ToolType::Text);
        QTest::mouseClick(&writing, Qt::LeftButton, {}, at);
        QVERIFY(editing(writing));
        QCOMPARE(writing.findChild<QPlainTextEdit*>()->toPlainText(), QStringLiteral("hola clase"));

        CanvasWidget c;
        open(c);
        c.setTool(ToolType::Select);
        QTest::mouseClick(&c, Qt::LeftButton, {}, at);
        QVERIFY(!editing(c) && c.hasSelection());
        QTest::qWait(QApplication::doubleClickInterval() + 50);
        const QPointF pos = c.pageDataAt(0)->texts.first().pos;
        mouse(c, QEvent::MouseButtonPress, at);
        mouse(c, QEvent::MouseMove, QPointF(at) + QPointF(40, 30));
        mouse(c, QEvent::MouseButtonRelease, QPointF(at) + QPointF(40, 30));
        QVERIFY(!editing(c));
        QVERIFY(c.pageDataAt(0)->texts.first().pos != pos);
        QTest::mouseClick(&c, Qt::LeftButton, {}, at + QPoint(40, 30));
        QVERIFY(editing(c));
    }

    // Un aviso que se vence con su pantalla oculta no espera ahí a que se vuelva.
    void noticesNeverStay() {
        QWidget home;
        home.resize(900, 600);
        Toast toast(&home);
        home.show();
        toast.showMessage(QStringLiteral("«Física» en la papelera"), QStringLiteral("Deshacer"), [] {});
        QVERIFY(toast.isVisible());
        QTest::qWait(300);
        home.hide();
        QTest::qWait(4300);
        home.show();
        QVERIFY(!toast.isVisible());
        toast.showMessage(QStringLiteral("Otro"), QStringLiteral("Deshacer"), [] {});
        QVERIFY(toast.isVisible());
        QTRY_VERIFY_WITH_TIMEOUT(!toast.isVisible(), 5000);
    }

    // Ningún puntero se parece a otro, y el elegido llega al lienzo en el acto.
    void everyPointerLooksDifferent() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(400, 300);
        c.show();
        c.setTool(ToolType::Pen);
        QVector<QImage> seen;
        for (const PointerStyle style : kWritingPointers) {
            c.setCursorStyle(int(style));
            const QImage now = c.cursor().pixmap().toImage();
            QVERIFY(!now.isNull());
            QVERIFY2(!seen.contains(now), qPrintable(pointerName(style)));
            seen.append(now);
        }
        // Quien usaba uno de los retirados se queda con el punto.
        writeAppSetting(QStringLiteral("ink/cursorStyle"), 6);
        QCOMPARE(CanvasWidget().cursorStyle(), int(PointerStyle::Dot));
        c.setCursorSize(CanvasWidget::kCursorMinPercent);
        const QImage small = c.cursor().pixmap().toImage();
        c.setCursorSize(CanvasWidget::kCursorMaxPercent);
        QVERIFY(c.cursor().pixmap().toImage() != small);
        c.setCursorSize(100);
        // Cada herramienta tiene el suyo, y se puede volver al de escribir o a la cruz fina.
        for (const ToolType tool : {ToolType::Highlighter, ToolType::Shape, ToolType::Eraser}) {
            c.setTool(tool);
            const QImage own = c.cursor().pixmap().toImage();
            QVERIFY(!own.isNull() && !seen.contains(own));
            seen.append(own);
        }
        c.setToolPointer(CanvasWidget::PointerUse::Erase, CanvasWidget::kPointerPlain);
        QCOMPARE(c.cursor().shape(), Qt::BlankCursor);
        c.setTool(ToolType::Shape);
        c.setToolPointer(CanvasWidget::PointerUse::Shape, CanvasWidget::kPointerPlain);
        QCOMPARE(c.cursor().shape(), Qt::CrossCursor);
        c.setCursorStyle(0);
        c.setCursorSize(100);
    }

    // Un puntero propio: entra desde una imagen cualquiera, se le marca la punta, se nombra y se quita.
    void ownPointersCanBeAdded() {
        const ScopedTestPaths paths;
        QTemporaryDir dir;
        QImage art(200, 120, QImage::Format_RGB32);
        art.fill(Qt::white);
        QPainter p(&art);
        p.fillRect(QRect(50, 20, 100, 80), Qt::red);
        p.fillRect(QRect(90, 50, 20, 20), Qt::white); // un blanco de adentro no es fondo
        p.end();
        const QString file = dir.filePath(QStringLiteral("Mi cohete.png"));
        QVERIFY(art.save(file));
        QCOMPARE(addOwnPointer(dir.filePath(QStringLiteral("no-existe.png"))), -1);
        const int style = addOwnPointer(file);
        QVERIFY(style >= kOwnPointerFirst);
        const OwnPointer own = *ownPointer(style);
        QCOMPARE(own.name, QStringLiteral("Mi cohete"));
        QCOMPARE(own.image.size(), QSize(100, 80)); // sin el fondo blanco
        QCOMPARE(own.image.toImage().pixelColor(50, 40), QColor(Qt::white));
        QVERIFY(own.tip.x() < 0.05 && own.tip.y() < 0.05);

        CanvasWidget c;
        c.resize(400, 300);
        c.show();
        c.setTool(ToolType::Pen);
        c.setCursorSize(100);
        c.setCursorStyle(style);
        c.setToolPointer(CanvasWidget::PointerUse::Shape, style);
        QCOMPARE(c.cursor().hotSpot(), QPoint(0, 0));

        EditorSettingsModal settings(&c);
        settings.syncFromCanvas(&c);
        settings.setGeometry(0, 0, 1280, 800);
        settings.openSection(QStringLiteral("puntero"));
        auto* form = settings.findChild<EditorForm*>();
        emit form->tapped(QStringLiteral("pointerEdit"));
        const QRectF look = form->rowRect(QStringLiteral("pointerTip"));
        QVERIFY(!look.isEmpty());
        emit form->pictureDragged(QStringLiteral("pointerTip"), QPointF(look.width(), look.height()) * 0.5, EditorForm::DragPhase::End);
        QCOMPARE(ownPointer(style)->tip, QPointF(0.5, 0.5));
        QVERIFY(c.cursor().hotSpot().x() > 10); // y el lienzo lo usa en el acto
        emit form->edited(QStringLiteral("pointerName"), QStringLiteral("Cohete"));
        QCOMPARE(pointerName(PointerStyle(style)), QStringLiteral("Cohete"));
        CanvasWidget reopened;
        QCOMPARE(reopened.cursorStyle(), style);

        emit form->tapped(QStringLiteral("pointerRemove"));
        QVERIFY(!ownPointer(style));
        QCOMPARE(c.cursorStyle(), 0);
        QCOMPARE(c.toolPointer(CanvasWidget::PointerUse::Shape), 9);
        QVERIFY(!form->rowRect(QStringLiteral("pointer")).isEmpty());
        c.setCursorStyle(0);
    }

    // La marca se mueve, se agranda y se gira con la mano sobre su muestra, sin salirse de la hoja.
    void watermarkMovesByHand() {
        const ScopedTestPaths paths;
        const auto off = qScopeGuard([] { setWatermark({}); });
        setWatermark({.on = true, .text = QStringLiteral("Academia Ejemplo")});
        QWidget window;
        window.resize(1280, 800);
        EditorSettingsModal settings(&window);
        settings.setGeometry(window.rect());
        window.show();
        settings.openSection(QStringLiteral("marca"));
        auto* form = settings.findChild<EditorForm*>();
        QVERIFY(form->rowRect(QStringLiteral("markLook")).isEmpty()); // al entrar, solo elegir
        emit form->tapped(QStringLiteral("editar"));
        const QRectF row = form->rowRect(QStringLiteral("markLook"));
        QVERIFY(!row.isEmpty());
        // La hoja de la muestra: A4 de pie, con 14 de aire.
        QRectF sheet(QPointF(), sheetRectForPageFormat(PageFormat::A4).size().scaled(row.size() - QSizeF(28, 28), Qt::KeepAspectRatio));
        sheet.moveCenter(row.center());
        const auto drag = [&](const QPointF& from, const QPointF& to) {
            for (const auto& [type, at] : {std::pair{QEvent::MouseButtonPress, from}, std::pair{QEvent::MouseMove, (from + to) / 2},
                                           std::pair{QEvent::MouseMove, to}, std::pair{QEvent::MouseButtonRelease, to}}) {
                QMouseEvent e(type, at, form->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(form, &e);
            }
        };
        const auto spot = [&] { return watermarkSpot(sheet, watermark()); };
        QVERIFY(spot().center.x() > sheet.center().x() && spot().center.y() > sheet.center().y()); // nace abajo a la derecha
        drag(spot().center, sheet.center() + QPointF(3, -3)); // cerca del centro se pega a él
        QCOMPARE(watermark().x, 0.5);
        QCOMPARE(watermark().y, 0.5);
        const auto corner = [&] { return spot().center + QPointF(spot().box.width() / 2 + 5, spot().box.height() / 2 + 5); };
        drag(corner(), corner() + QPointF(30, 2));
        QVERIFY(watermark().size > 150);
        drag(corner(), corner() + QPointF(900, 20)); // más grande que la hoja, no
        QVERIFY(spot().box.width() < sheet.width());
        QCOMPARE(watermark().size, spot().size);
        const QPointF spin = spot().center - QPointF(0, spot().box.height() / 2 + 25);
        drag(spin, spot().center + QPointF(60, 1));
        QCOMPARE(watermark().angle, 90);
        drag(spot().center, sheet.topLeft() - QPointF(400, 400));
        QCOMPARE(watermark().x, 0.0);
        QCOMPARE(watermark().y, 0.0);
        QVERIFY(appSettings()->value(QStringLiteral("watermark/saved")).toString().contains(QStringLiteral("\"angle\":90"))); // y queda guardada
        emit form->toggled(QStringLiteral("markRepeat"), true);
        QVERIFY(watermark().repeated && watermark().opacity == Watermark::kRepeatedOpacity);
        QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QCoreApplication::sendEvent(&settings, &esc);
        QVERIFY(settings.isVisible() && form->rowRect(QStringLiteral("markText")).isEmpty());

        // Otra nueva no toca la primera; se elige con un toque, y una vacía no se queda.
        const Watermark first = watermark();
        insertWatermark(1, {.text = QStringLiteral("Prof. Ruiz")});
        QCOMPARE(watermark().text, QStringLiteral("Prof. Ruiz"));
        emit form->segmentPicked(QStringLiteral("marks"), 0);
        QCOMPARE(watermark(), first);
        emit form->segmentPicked(QStringLiteral("marks"), 1);
        emit form->tapped(QStringLiteral("editar"));
        emit form->tapped(QStringLiteral("markRemove"));
        QCOMPARE(savedWatermarks().size(), 1);
        QCOMPARE(watermark(), first);
        emit form->tapped(QStringLiteral("markUndo"));
        QCOMPARE(watermark().text, QStringLiteral("Prof. Ruiz"));
        emit form->tapped(QStringLiteral("editar"));
        emit form->edited(QStringLiteral("markText"), QString());
        QVERIFY(settings.goBack());
        QCOMPARE(savedWatermarks().size(), 1);
    }

    // «Escribe algo nuevo» no depende del orden: con Creación, Nombre o Tamaño desaparecía.
    void newNoteStaysFirst() {
        const ScopedTestPaths paths;
        const QString libDir = paths.path(QStringLiteral("biblioteca"));
        QVERIFY(QDir().mkpath(libDir));
        const auto restore = qScopeGuard([old = qgetenv("FINILY_LIBRARY_DIR"), had = qEnvironmentVariableIsSet("FINILY_LIBRARY_DIR")] {
            had ? qputenv("FINILY_LIBRARY_DIR", old) : qunsetenv("FINILY_LIBRARY_DIR");
        });
        qputenv("FINILY_LIBRARY_DIR", libDir.toUtf8());
        for (const QString& name : {QStringLiteral("Uno"), QStringLiteral("Dos")}) {
            NotebookDocument doc;
            doc.resetNew();
            QVERIFY(doc.saveToFile(QDir(libDir).filePath(name + QStringLiteral(".finily")), {}));
        }
        for (const bool folder : {false, true}) {
            if (folder)
                QVERIFY(LibraryStore::createFolder({}, "Carpeta", 2, 0, nullptr));
            for (int sort = LibraryFilter::Recent; sort <= LibraryFilter::Largest; ++sort) {
                LibraryFilter::saveSort(sort);
                HomeScreen home;
                home.resize(1440, 900);
                home.show();
                home.refreshLibrary();
                auto* note = home.findChild<NewNoteCard*>();
                QVERIFY(note && note->isVisible());
                for (auto* card : home.findChildren<NotebookCard*>()) {
                    if (!card->isVisible())
                        continue;
                    QVERIFY(!card->geometry().intersects(note->geometry()));
                    QVERIFY(card->y() > note->y() || (card->y() == note->y() && card->x() > note->x()));
                }
            }
        }
    }

    // Lo principal a la vista; el resto, una página adentro o en un menú corto. En la pizarra no hay medidas.
    void quickNotePages() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(1280, 800);
        EditorSettingsModal settings(&window);
        settings.setGeometry(window.rect());
        window.show();
        settings.openSection(QStringLiteral("rapida"));
        auto* form = settings.findChild<EditorForm*>();
        const auto shown = [&](const char* id) { return !form->rowRect(QString::fromLatin1(id)).isEmpty(); };
        QVERIFY(shown("papel") && !shown("hoja"));
        emit form->tapped(QStringLiteral("papel"));
        emit form->segmentPicked(QStringLiteral("quickTpl"), 0);
        QVERIFY(shown("quickPaper") && !shown("quickScale"));
        emit form->segmentPicked(QStringLiteral("quickPaper"), 2);
        QVERIFY(settings.goBack() && shown("quickKind"));
        emit form->segmentPicked(QStringLiteral("quickKind"), 1);
        emit form->tapped(QStringLiteral("papel"));
        QVERIFY(shown("quickScale"));
        emit form->tapped(QStringLiteral("quickScale"));
        auto* menu = settings.findChild<EditorDropdownMenu*>();
        QVERIFY(menu->isVisible());
        const QPointF pos(60.0, 7.0 + tokens::size::MenuRow * 2.5); // 7 mm
        QMouseEvent click(QEvent::MouseButtonRelease, pos, menu->mapToGlobal(pos), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QCoreApplication::sendEvent(menu, &click);
        settings.goBack();
        emit form->tapped(QStringLiteral("hoja"));
        emit form->segmentPicked(QStringLiteral("quickSide"), 1);
        emit form->segmentPicked(QStringLiteral("quickSheet"), 1);
        NewDocumentSpec made = LibraryStore::quickNoteSpec();
        QCOMPARE(made.format, PageFormat::LetterLandscape);
        QCOMPARE(made.templateScale, 1.4);
        QCOMPARE(made.tpl, BackgroundTemplate::Grid);
        QCOMPARE(made.customBackground, QColor("#fbcfe8"));
        settings.goBack();
        emit form->segmentPicked(QStringLiteral("quickKind"), 0);
        made = LibraryStore::quickNoteSpec();
        QVERIFY(made.format == PageFormat::Infinite && made.templateScale == 1.0);
        emit form->segmentPicked(QStringLiteral("quickKind"), 1);
        made = LibraryStore::quickNoteSpec();
        QCOMPARE(made.format, PageFormat::LetterLandscape);
        QCOMPARE(made.templateScale, 1.4);
    }

    // La imagen de fondo da sus colores a Inicio, siempre legibles, y el editor sigue como estaba.
    void homePhotoStaysReadable() {
        const ScopedTestPaths paths;
        homephoto::remove();
        QVERIFY(!homephoto::exists());
        const auto light = [](const QColor& c) {
            const auto part = [](double v) { return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
            return 0.2126 * part(c.redF()) + 0.7152 * part(c.greenF()) + 0.0722 * part(c.blueF());
        };
        const auto contrast = [&](const QColor& a, const QColor& b) {
            return (std::max(light(a), light(b)) + 0.05) / (std::min(light(a), light(b)) + 0.05);
        };
        QTemporaryDir dir;
        for (const auto& [top, bottom] : {std::pair(QColor("#2b1b4d"), QColor("#ffb26b")), std::pair(QColor("#1f4a36"), QColor("#fffbe0")),
                                          std::pair(QColor(Qt::black), QColor(Qt::white)), std::pair(QColor("#ffe600"), QColor("#ffe600"))}) {
            QImage image(900, 600, QImage::Format_RGB32);
            QPainter p(&image);
            QLinearGradient sky(0, 0, 0, 600);
            sky.setColorAt(0, top);
            sky.setColorAt(1, bottom);
            p.fillRect(image.rect(), sky);
            p.end();
            QVERIFY(image.save(dir.filePath("foto.png")) && homephoto::choose(dir.filePath("foto.png")));
            homephoto::setShown(true);
            for (const bool dark : {false, true}) {
                const tokens::Palette pal = homeTokens(dark);
                QVERIFY(pal.accent != tokens::paletteFor(dark).accent);
                QVERIFY(contrast(pal.accent, pal.surface) >= 4.5);
                QVERIFY(contrast(pal.accent, pal.accentFg) >= 4.5);
                QVERIFY(contrast(pal.muted, pal.surface) >= 4.5);
                const QImage under = homephoto::backdrop(dark, {640, 400}, 1.0).toImage();
                QCOMPARE(under.size(), QSize(640, 400));
                for (int y = 20; y < 400; y += 40)
                    QVERIFY2(contrast(pal.text, under.pixelColor(320, y)) >= 7.0 && contrast(pal.muted, under.pixelColor(320, y)) >= 4.2,
                             qPrintable(QStringLiteral("%1 oscuro=%2 y=%3").arg(top.name()).arg(dark).arg(y)));
                QCOMPARE(editorPaletteFor(dark).accent, tokens::paletteFor(dark).accent);
            }
            homephoto::setShown(false); // al escribir
            QCOMPARE(homeTokens(false).accent, tokens::paletteFor(false).accent);
            homephoto::setShown(true);
        }
        QVERIFY(!homephoto::choose(dir.filePath("no-existe.png")));
        QVERIFY(homephoto::exists()); // la de antes sigue
        homephoto::remove();
        QVERIFY(!homephoto::exists() && !homephoto::active());
    }

    // Con Ajustes abierto, apretar un botón del lápiz o de la tableta elige justo ese; los que no se tienen no salen.
    void settingsFindThePressedButton() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        QWidget window;
        window.resize(1280, 800);
        EditorSettingsModal settings(&window);
        settings.syncFromCanvas(&c);
        settings.setGeometry(window.rect());
        window.show();
        settings.openSection(QStringLiteral("lapiz"));
        auto* form = settings.findChild<EditorForm*>();
        const auto shown = [&](const char* id) { return !form->rowRect(QString::fromLatin1(id)).isEmpty(); };
        QVERIFY(form && !shown("action/upper") && !shown("action/lower") && !shown("action/pad0") && shown("smooth") && shown("sampleStroke"));
        const QPointingDevice pen(QStringLiteral("lápiz"), 77, QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Pen,
                                  QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent down(QEvent::TabletPress, &pen, {50, 50}, {50, 50}, 0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::RightButton, Qt::RightButton);
        QCoreApplication::sendEvent(form, &down);
        QTabletEvent up(QEvent::TabletRelease, &pen, {50, 50}, {50, 50}, 0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::RightButton, Qt::NoButton);
        QCoreApplication::sendEvent(form, &up);
        QVERIFY(shown("action/upper") && !shown("action/pad0"));

        const auto choose = [&](const QString& button, TabletAction action) {
            emit form->tapped(QStringLiteral("action/") + button);
            auto* menu = settings.findChild<EditorDropdownMenu*>();
            QVERIFY(menu->isVisible());
            const int at = action == TabletAction::Undo ? 0 : 1; // los dos primeros del menú
            const QPointF pos(60.0, 7.0 + tokens::size::MenuRow * (at + 0.5));
            QMouseEvent click(QEvent::MouseButtonRelease, pos, menu->mapToGlobal(pos), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(menu, &click);
            QVERIFY(!menu->isVisible());
        };
        choose(QStringLiteral("upper"), TabletAction::Undo);
        QCOMPARE(c.stylusUpperAction(), TabletAction::Undo);
        settings.pressedButton(QStringLiteral("pad5"));
        QVERIFY(shown("action/pad0") && shown("action/pad5") && shown("action/upper"));
        QCOMPARE(padButtonAction(5), TabletAction::None);
        choose(QStringLiteral("pad5"), TabletAction::Redo);
        QCOMPARE(padButtonAction(5), TabletAction::Redo);
        emit form->tapped(QStringLiteral("action/pad5"));
        QVERIFY(settings.goBack() && !settings.goBack()); // Escape cierra antes el menú
    }

    // La Wacom Intuos BT anuncia primero un botón del lápiz: el 1 de la tableta salía como el 2 y el 4 no hacía nada.
    void padButtonsSkipThePenOne() {
        QCOMPARE(padButtonNumbers({0x14b, 0x100, 0x101, 0x102, 0x103}), (QVector<int>{-1, 0, 1, 2, 3}));
        QCOMPARE(padButtonNumbers({0x130, 0x131, 0x100, 0x101}), (QVector<int>{2, 3, 0, 1}));
    }

    // Un toque cambia de herramienta; mantener el botón o usarla con él apretado la presta y al soltar vuelve la de antes.
    void heldButtonLendsTheTool() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(800, 600);
        c.show();
        c.newDocument();
        c.setStylusUpperAction(TabletAction::Eraser);
        static const QPointingDevice pen(QStringLiteral("pen"), 0xF8, QInputDevice::DeviceType::Stylus, QPointingDevice::PointerType::Pen,
                                         QPointingDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        const auto send = [&](QEvent::Type type, double pressure, Qt::MouseButton changed, Qt::MouseButtons down) {
            QTabletEvent e(type, &pen, {300, 300}, {300, 300}, pressure, 0, 0, 0, 0, 0, Qt::NoModifier, changed, down);
            QApplication::sendEvent(&c, &e);
        };
        const auto press = [&] { send(QEvent::TabletPress, 0.0, Qt::RightButton, Qt::RightButton); };
        const auto release = [&] { send(QEvent::TabletRelease, 0.0, Qt::RightButton, Qt::NoButton); };
        c.setTool(ToolType::Pen);
        press();
        release();
        QCOMPARE(c.tool(), ToolType::Eraser); // un toque
        c.setTool(ToolType::Pen);
        press();
        QTest::qWait(560);
        QCOMPARE(c.tool(), ToolType::Eraser);
        release();
        QCOMPARE(c.tool(), ToolType::Pen); // mantenido
        press();
        send(QEvent::TabletPress, 0.6, Qt::LeftButton, Qt::LeftButton | Qt::RightButton);
        send(QEvent::TabletMove, 0.6, Qt::NoButton, Qt::LeftButton | Qt::RightButton);
        send(QEvent::TabletRelease, 0.0, Qt::LeftButton, Qt::RightButton);
        QCOMPARE(c.tool(), ToolType::Eraser);
        release();
        QCOMPARE(c.tool(), ToolType::Pen); // usado

        c.setTool(ToolType::Hand); // la tableta
        c.beginHeldTool(ToolType::Pen);
        c.endHeldTool();
        QCOMPARE(c.tool(), ToolType::Hand);
        c.setTool(ToolType::Lasso);
        c.beginHeldTool(ToolType::Pen);
        QTest::qWait(520);
        c.endHeldTool();
        QCOMPARE(c.tool(), ToolType::Lasso); // lo elegido no se pierde
    }

    void exportPicksPagesAndName() {
        const ScopedTestPaths paths;
        QCOMPARE(EditorExportSheet::pagesFromText(QStringLiteral("1-3, 8 y 5"), 9), (QVector<int>{0, 1, 2, 4, 7}));
        QCOMPARE(EditorExportSheet::pagesFromText(QStringLiteral("4-2, 40, 0, x, 2"), 6), (QVector<int>{1, 2, 3}));
        QCOMPARE(EditorExportSheet::textFromPages({0, 1, 2, 4, 5, 8}), QStringLiteral("1-3, 5, 6, 9"));

        QWidget host;
        host.resize(1200, 800);
        CanvasWidget c(&host);
        c.newDocument();
        c.insertBlankPages(1, 4);
        QCOMPARE(c.pageCount(), 5);
        EditorExportSheet sheet(&c, &host);
        sheet.resize(host.size());
        host.show();
        sheet.openExport(EditorExportSheet::Pdf);
        QCOMPARE(sheet.pagesToExport(), 5);
        auto* form = sheet.findChild<EditorForm*>();
        emit form->segmentPicked(QStringLiteral("range"), 2);
        QCOMPARE(sheet.pagesToExport(), 1);
        emit form->edited(QStringLiteral("which"), QStringLiteral("2-4"));
        QCOMPARE(sheet.pagesToExport(), 3);
        emit form->edited(QStringLiteral("name"), QStringLiteral("Clase 5/B"));
        QVERIFY(sheet.exportTo(paths.path(QStringLiteral("uno.pdf"))));
        QTRY_VERIFY_WITH_TIMEOUT(!sheet.busy(), 20000);
        QVERIFY(QFileInfo(paths.path(QStringLiteral("uno.pdf"))).size() > 0);

        emit form->toggled(QStringLiteral("split"), true);
        const QString folder = paths.path(QStringLiteral("varios"));
        QVERIFY(QDir().mkpath(folder));
        QVERIFY(sheet.exportTo(folder));
        QTRY_VERIFY_WITH_TIMEOUT(!sheet.busy(), 20000);
        QCOMPARE(QDir(folder).entryList({QStringLiteral("*.pdf")}, QDir::Files, QDir::Name),
                 (QStringList{QStringLiteral("Clase 5 B-pag-2.pdf"), QStringLiteral("Clase 5 B-pag-3.pdf"), QStringLiteral("Clase 5 B-pag-4.pdf")}));

        emit form->segmentPicked(QStringLiteral("format"), 1);
        emit form->segmentPicked(QStringLiteral("type"), 1);
        emit form->segmentPicked(QStringLiteral("quality"), 0);
        QVERIFY(sheet.exportTo(folder));
        QTRY_VERIFY_WITH_TIMEOUT(!sheet.busy(), 20000);
        QCOMPARE(QDir(folder).entryList({QStringLiteral("*.jpg")}, QDir::Files).size(), 3);
        const QSize size = QImageReader(QDir(folder).filePath(QStringLiteral("Clase 5 B-pag-2.jpg"))).size();
        QCOMPARE(std::max(size.width(), size.height()), 1600);
    }

    // Lo guardado para mostrar después sirve de práctica: un PDF con el hueco y otro con la respuesta.
    void exportLeavesBlanksForPractice() {
        const ScopedTestPaths paths;
        NotebookDocument made;
        made.resetNew();
        ShapeItem seen = makeShape(ShapeKind::Rectangle, {{100, -300}, {200, -200}});
        ShapeItem answer = makeShape(ShapeKind::Rectangle, {{100, 200}, {200, 300}});
        seen.color = answer.color = Qt::red;
        seen.size = answer.size = 12.0;
        answer.step = 1;
        made.shapes() = {seen, answer};
        const QString path = paths.path(QStringLiteral("practica.finily"));
        QVERIFY(made.saveToFile(path, {}));
        QWidget host;
        host.resize(1200, 800);
        CanvasWidget c(&host);
        QVERIFY(c.loadFromFile(path));
        const auto reds = [](const QString& pdf) { // cuánto rojo hay arriba y abajo
            const QImage page = PdfPageCache::renderSync(pdf, 0, QSize(700, 990));
            QPair<int, int> n;
            for (int y = 0; y < page.height(); ++y)
                for (int x = 0; x < page.width(); ++x)
                    if (const QColor at = page.pixelColor(x, y); at.red() > 180 && at.green() < 90)
                        ++(y < page.height() / 2 ? n.first : n.second);
            return n;
        };
        EditorExportSheet sheet(&c, &host);
        sheet.resize(host.size());
        host.show();
        for (const PageFormat format : {PageFormat::A4, PageFormat::Infinite}) {
            c.setPageFormat(format);
            const QString name = QStringLiteral("clase%1").arg(int(format));
            sheet.openExport(EditorExportSheet::Pdf);
            emit sheet.findChild<EditorForm*>()->segmentPicked(QStringLiteral("practice"), EditorExportSheet::Both);
            QVERIFY(sheet.exportTo(paths.path(name + ".pdf")));
            QTRY_VERIFY_WITH_TIMEOUT(!sheet.busy(), 20000);
            const auto blank = reds(paths.path(name + ".pdf")), full = reds(paths.path(name + " - respuestas.pdf"));
            QVERIFY2(blank.first > 100 && blank.second == 0, qPrintable(QStringLiteral("%1 %2").arg(blank.first).arg(blank.second)));
            QVERIFY(full.first > 100 && full.second > 100);
        }
        QCOMPARE(c.pageDataAt(0)->shapes.size(), 2); // la hoja no cambia
        QVERIFY(sheet.exportTo(paths.path(QStringLiteral("clase.pdf"))));
        QTRY_VERIFY_WITH_TIMEOUT(!sheet.busy(), 20000);
        c.removeStep(1); // sin nada guardado no se ofrece, y sale todo
        emit sheet.findChild<EditorForm*>()->segmentPicked(QStringLiteral("practice"), EditorExportSheet::Blanks);
        QVERIFY(sheet.exportTo(paths.path(QStringLiteral("sin.pdf"))));
        QTRY_VERIFY_WITH_TIMEOUT(!sheet.busy(), 20000);
        QVERIFY(reds(paths.path(QStringLiteral("sin.pdf"))).second > 100);
    }

    void libraryFiltersBySizePagesAndAge() {
        NotebookMeta light, heavy;
        light.bytes = 200 * 1024;
        light.pages = 1;
        light.modified = QDateTime::currentDateTime();
        heavy.bytes = 30 * 1024 * 1024;
        heavy.pages = 45;
        heavy.modified = QDateTime::currentDateTime().addYears(-2);
        LibraryFilter f;
        QVERIFY(f.acceptsDocument(light) && f.acceptsDocument(heavy) && f.acceptsFolders());
        f.size = LibraryFilter::Heavy;
        QVERIFY(!f.acceptsDocument(light) && f.acceptsDocument(heavy) && !f.acceptsFolders());
        f.pages = LibraryFilter::OnePage;
        QVERIFY(!f.acceptsDocument(heavy));
        f = {};
        f.date = LibraryFilter::Older;
        QVERIFY(!f.acceptsDocument(light) && f.acceptsDocument(heavy));
        f.date = LibraryFilter::ThisYear;
        QVERIFY(f.acceptsDocument(light) && !f.acceptsDocument(heavy));
    }

    void handwritingAfterPauseContinuesTheSameLine() {
        ScopedTestPaths paths;
        qputenv("FINILY_TEXT_OCR_MODEL_DIR",
                QFile::encodeName(QDir::homePath() + QStringLiteral("/.local/share/Finily/models/ppocrv6-small")));
        const auto restore = qScopeGuard([] { qunsetenv("FINILY_TEXT_OCR_MODEL_DIR"); });
        auto& engine = TextOcrEngine::instance();
        if (!engine.isRuntimeAvailable() || !engine.isModelReady())
            QSKIP("Motor de escritura no instalado");

        CanvasWidget c;
        c.resize(900, 500);
        HandwritingBeautifyConfig cfg;
        cfg.autoEnabled = true;
        cfg.snapToPaperLines = false;
        c.setHandwritingConfig(cfg);
        c.setTool(ToolType::Pen);
        const auto line = [&](const QVector<QPointF>& pts) {
            mouse(c, QEvent::MouseButtonPress, pts.first());
            for (qsizetype i = 1; i < pts.size(); ++i) {
                for (int k = 1; k <= 4; ++k)
                    mouse(c, QEvent::MouseMove, pts[i - 1] + (pts[i] - pts[i - 1]) * (k / 4.0));
            }
            mouse(c, QEvent::MouseButtonRelease, pts.last());
        };
        const auto hola = [&](double x, double y) {
            QVector<QPointF> o, a;
            for (int i = 0; i <= 16; ++i) {
                const double t = 2.0 * M_PI * i / 16.0;
                o.append({x + 38 + 7 * std::cos(t), y + 26 + 10 * std::sin(t)});
                a.append({x + 68 + 6.5 * std::cos(t), y + 26 + 10 * std::sin(t)});
            }
            line({{x + 10, y}, {x + 10, y + 36}});
            line({{x + 10, y + 20}, {x + 15, y + 16}, {x + 22, y + 18}, {x + 24, y + 36}});
            line(o);
            line({{x + 54, y}, {x + 54, y + 36}});
            line(a);
            line({{x + 74.5, y + 16}, {x + 74.5, y + 36}});
        };
        const auto texts = [&] { return c.exportSession().pages.at(c.currentPageIndex()).texts; };
        const auto convert = [&] {
            c.flushPendingHandwritingParagraph();
            QTRY_VERIFY_WITH_TIMEOUT(c.exportSession().pages.at(c.currentPageIndex()).strokes.isEmpty(), 5000);
        };

        hola(60, 100);
        convert();
        QCOMPARE(texts().size(), 1);
        const QString first = texts().first().text;

        hola(200, 100); // a la derecha: la misma frase
        convert();
        QCOMPARE(texts().size(), 1);
        QCOMPARE(texts().first().text, first + u' ' + first);

        hola(70, 160); // debajo: otro renglón, del mismo tamaño
        convert();
        QCOMPARE(texts().size(), 2);
        QCOMPARE(texts().last().fontSize, texts().first().fontSize);

        c.undo();
        c.undo();
        QVERIFY(texts().size() >= 1);
        engine.unloadModel();
    }

    void handwritingConfigPersistsAndPolishCreatesSingleUndo() {
        ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 600);

        HandwritingBeautifyConfig cfg;
        cfg.autoEnabled = true;
        cfg.mode = HandwritingMode::PolishStrokes;
        cfg.fontIndex = 11;
        cfg.followWriting = false;
        cfg.uniformFontSize = 30.0;
        cfg.uniformLineHeight = 1.4;
        cfg.snapToPaperLines = false;
        c.setHandwritingConfig(cfg);

        {
            CanvasWidget c2;
            const HandwritingBeautifyConfig loaded = c2.handwritingConfig();
            QCOMPARE(loaded.autoEnabled, true);
            QCOMPARE(loaded.mode, HandwritingMode::PolishStrokes);
            QCOMPARE(loaded.fontIndex, 11);
            QCOMPARE(loaded.followWriting, false);
            QCOMPARE(loaded.uniformFontSize, 30.0);
            QVERIFY(std::abs(loaded.uniformLineHeight - 1.4) < 1e-6);
            QCOMPARE(loaded.snapToPaperLines, false);
        }

        // Draw two crooked strokes with the pen, select them via Select tool, beautify (PolishStrokes), undo once.
        c.setTool(ToolType::Pen);
        const auto stroke = [&](QPointF a, QPointF b) {
            mouse(c, QEvent::MouseButtonPress, a);
            for (int i = 1; i <= 8; ++i) {
                const double t = double(i) / 8.0;
                mouse(c, QEvent::MouseMove, a + (b - a) * t);
            }
            mouse(c, QEvent::MouseButtonRelease, b);
        };
        stroke(QPointF(100, 120), QPointF(108, 162));
        stroke(QPointF(140, 134), QPointF(144, 170));
        c.clearPendingHandwriting();

        const auto before = c.exportSession().pages.at(c.currentPageIndex()).strokes;
        QCOMPARE(before.size(), 2);

        c.setTool(ToolType::Select);
        c.selectAll();
        QVERIFY(c.hasSelectedStrokes());
        QVERIFY(c.beautifySelectedStrokes());

        // Wait for the 220 ms polish morph transition to finish and match fullFrame.
        QTest::qWait(280);
        QCOMPARE_LE(maxDifference(frame(c), fullFrame(c)), 2);

        const auto after = c.exportSession().pages.at(c.currentPageIndex()).strokes;
        QCOMPARE(after.size(), 2);
        QVERIFY(after[0].bounds != before[0].bounds || after[1].bounds != before[1].bounds);

        c.undo();
        const auto undone = c.exportSession().pages.at(c.currentPageIndex()).strokes;
        QCOMPARE(undone.size(), 2);
        QCOMPARE(undone[0].bounds, before[0].bounds);
        QCOMPARE(undone[1].bounds, before[1].bounds);

        // Switching handwriting style on a selected text preserves visual height and uses one undo step.
        NotebookDocument doc;
        doc.resetNew();
        TextItem ti;
        ti.id = QStringLiteral("hw_style_test");
        ti.text = QStringLiteral("Hola mundo");
        ti.pos = QPointF(120, 200);
        ti.fontFamilyIndex = 10; // Patrick Hand
        ti.fontSize = 28.0;
        ti.bounds = computeTextWorldBounds(ti);
        doc.texts().append(ti);
        const QString docPath = paths.path(QStringLiteral("hw_style.finily"));
        QVERIFY(doc.saveToFile(docPath, {}));
        QVERIFY(c.loadFromFile(docPath));
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Select);
        const QPointF textCenter = c.pageDataAt(0)->texts.first().bounds.center();
        mouse(c, QEvent::MouseButtonPress, textCenter);
        mouse(c, QEvent::MouseButtonRelease, textCenter);
        QVERIFY(c.hasSelectedText());

        auto inkHeight = [](const TextItem& item) {
            constexpr double kRef = 64.0;
            QFont f = makeCatalogFont(item.fontFamilyIndex, kRef, item.bold, item.italic);
            f.setHintingPreference(QFont::PreferNoHinting);
            QPainterPath path;
            path.addText(QPointF(0.0, QFontMetricsF(f).ascent()), f, item.text);
            return path.boundingRect().height() * (item.fontSize / kRef);
        };
        const double hBefore = inkHeight(c.pageDataAt(0)->texts.first());
        c.applyHandwritingStyleToSelectedText(11); // Dancing Script
        const TextItem styled = c.pageDataAt(0)->texts.first();
        QCOMPARE(styled.fontFamilyIndex, 11);
        const double hAfter = inkHeight(styled);
        QVERIFY2(std::abs(hAfter - hBefore) <= hBefore * 0.10,
                 qPrintable(QString("Style switch changed height: %1 -> %2").arg(hBefore).arg(hAfter)));
        c.undo();
        const TextItem restored = c.pageDataAt(0)->texts.first();
        QCOMPARE(restored.fontFamilyIndex, 10);
        QVERIFY(std::abs(restored.fontSize - 28.0) < 1e-4);

        // Text size can now go below 10.0 down to 2.0 (important for high-zoom handwriting text).
        const QPointF reselectCenter = c.pageDataAt(0)->texts.first().bounds.center();
        mouse(c, QEvent::MouseButtonPress, reselectCenter);
        mouse(c, QEvent::MouseButtonRelease, reselectCenter);
        QVERIFY(c.hasSelectedText());
        QVERIFY(c.setInlineTextStyle(10, 4.5, false, false));
        QVERIFY(std::abs(c.pageDataAt(0)->texts.first().fontSize - 4.5) < 1e-4);
    }

    void panningWithSelectionDoesNotRebuildStaticCache() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        for (int i = 0; i < 25; ++i)
            doc.strokes().append(makeLineStroke(QPointF(40, 30 + i * 20), QPointF(800, 36 + i * 20), 20));
        TextItem ti;
        ti.id = QStringLiteral("sel_pan_text");
        ti.text = QStringLiteral("Texto seleccionado");
        ti.pos = QPointF(220, 180);
        ti.fontFamilyIndex = 10;
        ti.fontSize = 26.0;
        ti.bounds = computeTextWorldBounds(ti);
        doc.texts().append(ti);

        const QString path = paths.path(QStringLiteral("pan_sel.finily"));
        QVERIFY(doc.saveToFile(path, {}));
        CanvasWidget c;
        c.resize(900, 600);
        c.show();
        QVERIFY(c.loadFromFile(path));
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Select);
        const QPointF center = c.pageDataAt(0)->texts.first().bounds.center();
        mouse(c, QEvent::MouseButtonPress, center);
        mouse(c, QEvent::MouseButtonRelease, center);
        QVERIFY(c.hasSelectedText());

        frame(c);
        const quint64 before = c.staticCacheRebuilds();
        for (int i = 0; i < 10; ++i) {
            c.touchScroll(QPointF(12.0, 8.0));
            frame(c);
        }
        QCOMPARE(c.staticCacheRebuilds(), before);
        QCOMPARE_LE(maxDifference(frame(c), fullFrame(c)), 2);
    }

    void formulaAutoPersistsMutuallyExclusiveWithHandwritingAndLatexAltUndo() {
        ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 600);

        HandwritingBeautifyConfig hw;
        hw.autoEnabled = true;
        c.setHandwritingConfig(hw);
        QVERIFY(c.handwritingConfig().autoEnabled);
        QVERIFY(!c.formulaAutoEnabled());

        c.setFormulaAutoEnabled(true);
        QVERIFY(c.formulaAutoEnabled());
        QVERIFY(!c.handwritingConfig().autoEnabled);

        {
            CanvasWidget c2;
            QVERIFY(c2.formulaAutoEnabled());
            QVERIFY(!c2.handwritingConfig().autoEnabled);
        }

        // Re-enabling Letra bonita auto disables formula auto cleanly.
        hw.autoEnabled = true;
        c.setHandwritingConfig(hw);
        QVERIFY(c.handwritingConfig().autoEnabled);
        QVERIFY(!c.formulaAutoEnabled());

        // applySelectedLatexAlternative must restore previous LaTeX cleanly on Undo (COW guard).
        NotebookDocument doc;
        doc.resetNew();
        TextItem formula;
        formula.id = QStringLiteral("latex_alt_test");
        formula.text = QStringLiteral("x^2 + 1");
        formula.isLatex = true;
        formula.fontSize = 32.0;
        formula.pos = QPointF(200, 200);
        formula.bounds = computeTextWorldBounds(formula);
        doc.texts().append(formula);
        const QString docPath = paths.path(QStringLiteral("latex_undo.finily"));
        QVERIFY(doc.saveToFile(docPath, {}));
        QVERIFY(c.loadFromFile(docPath));
        c.setViewport({0, 0, 1});
        c.setTool(ToolType::Select);
        const QPointF center = c.pageDataAt(0)->texts.first().bounds.center();
        mouse(c, QEvent::MouseButtonPress, center);
        mouse(c, QEvent::MouseButtonRelease, center);
        QVERIFY(c.hasSelectedText());

        c.applySelectedLatexAlternative(QStringLiteral("\\alpha + \\beta"));
        QCOMPARE(c.pageDataAt(0)->texts.first().text, QStringLiteral("\\alpha + \\beta"));
        c.undo();
        QCOMPARE(c.pageDataAt(0)->texts.first().text, QStringLiteral("x^2 + 1"));
    }

    void erasingSmartCalcSourceRemovesResult() {
        const auto makeCalcDoc = [](const QString& docPath) {
            NotebookDocument doc;
            doc.resetNew();
            auto addStroke = [&](const QString& id, QPointF a, QPointF b) {
                Stroke s;
                s.id = id;
                s.tool = ToolType::Pen;
                s.size = 3.0;
                s.color = Qt::black;
                s.points.push_back({a.x(), a.y(), 0.7, 10, 0.0, 0.0});
                s.points.push_back({b.x(), b.y(), 0.7, 20, 0.0, 0.0});
                s.bounds = computeBounds(s.points, s.size);
                doc.strokes().append(s);
            };
            addStroke(QStringLiteral("sc-a"), {100, 100}, {140, 100});
            addStroke(QStringLiteral("sc-b"), {160, 100}, {200, 100});
            addStroke(QStringLiteral("sc-eq"), {220, 100}, {260, 100});
            TextItem result;
            result.id = QStringLiteral("sc-res");
            result.text = QStringLiteral("6");
            result.fontSize = 28.0;
            result.pos = QPointF(280, 100);
            result.bounds = computeTextWorldBounds(result);
            result.isCalcResult = true;
            result.calcSourceStrokeIds = {QStringLiteral("sc-a"), QStringLiteral("sc-b"), QStringLiteral("sc-eq")};
            doc.texts().append(result);
            return doc.saveToFile(docPath, {});
        };

        // 1) Stroke eraser mode
        {
            ScopedTestPaths paths;
            const QString docPath = paths.path(QStringLiteral("calc_erase_stroke.finily"));
            QVERIFY(makeCalcDoc(docPath));
            CanvasWidget c;
            c.resize(900, 600);
            QVERIFY(c.loadFromFile(docPath));
            c.setViewport({0, 0, 1});
            c.setTool(ToolType::Eraser);
            c.setEraserMode(EraserMode::Stroke);
            mouse(c, QEvent::MouseButtonPress, {120, 100});
            mouse(c, QEvent::MouseButtonRelease, {120, 100});
            QVERIFY(c.pageDataAt(0)->texts.isEmpty());
            QCOMPARE(c.pageDataAt(0)->strokes.size(), 2);
            c.undo();
            QCOMPARE(c.pageDataAt(0)->texts.size(), 1);
            QCOMPARE(c.pageDataAt(0)->texts.first().text, QStringLiteral("6"));
            QCOMPARE(c.pageDataAt(0)->strokes.size(), 3);
        }

        // 2) Partial eraser mode
        {
            ScopedTestPaths paths;
            const QString docPath = paths.path(QStringLiteral("calc_erase_partial.finily"));
            QVERIFY(makeCalcDoc(docPath));
            CanvasWidget c;
            c.resize(900, 600);
            QVERIFY(c.loadFromFile(docPath));
            c.setViewport({0, 0, 1});
            c.setTool(ToolType::Eraser);
            c.setEraserMode(EraserMode::Partial);
            mouse(c, QEvent::MouseButtonPress, {120, 100});
            mouse(c, QEvent::MouseButtonRelease, {120, 100});
            QVERIFY(c.pageDataAt(0)->texts.isEmpty());
            c.undo();
            QCOMPARE(c.pageDataAt(0)->texts.size(), 1);
            QCOMPARE(c.pageDataAt(0)->texts.first().text, QStringLiteral("6"));
        }

        // 3) Select + deleteSelection()
        {
            ScopedTestPaths paths;
            const QString docPath = paths.path(QStringLiteral("calc_delete_sel.finily"));
            QVERIFY(makeCalcDoc(docPath));
            CanvasWidget c;
            c.resize(900, 600);
            QVERIFY(c.loadFromFile(docPath));
            c.setViewport({0, 0, 1});
            c.setTool(ToolType::Select);
            mouse(c, QEvent::MouseButtonPress, {90, 80});
            mouse(c, QEvent::MouseMove, {120, 110});
            mouse(c, QEvent::MouseButtonRelease, {150, 120});
            QVERIFY(c.hasSelection());
            c.deleteSelection();
            QVERIFY(c.pageDataAt(0)->texts.isEmpty());
            c.undo();
            QCOMPARE(c.pageDataAt(0)->texts.size(), 1);
            QCOMPARE(c.pageDataAt(0)->texts.first().text, QStringLiteral("6"));
            QCOMPARE(c.pageDataAt(0)->strokes.size(), 3);
        }
    }

    void handwritingButtonTogglesAndLongPressOpensSettings() {
        const ScopedTestPaths paths;
        QWidget window;
        window.resize(900, 600);
        CanvasWidget c(&window);
        c.resize(window.size());
        c.setTool(ToolType::Pen);
        c.setFormulaAutoEnabled(true);
        HandwritingBeautifyConfig hw = c.handwritingConfig();
        hw.autoEnabled = false;
        hw.mode = HandwritingMode::PolishStrokes; // no descarga nada
        c.setHandwritingConfig(hw);
        window.show();

        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        bar.show();
        auto* options = bar.findChild<EditorOptionsBar*>();
        QVERIFY(options);
        QSignalSpy panelSpy(options, &EditorOptionsBar::handwritingPanelRequested);

        const auto hwPos = [&] {
            return options->itemRect(QStringLiteral("handwriting")).center() - options->pos();
        };

        // 1) Left click toggles Letra bonita ON and disables formula auto.
        QTest::mouseClick(options, Qt::LeftButton, {}, hwPos());
        QVERIFY(c.handwritingConfig().autoEnabled);
        QVERIFY(!c.formulaAutoEnabled());
        QCOMPARE(panelSpy.count(), 0);

        // 2) Right click opens settings panel without toggling.
        QTest::mouseClick(options, Qt::RightButton, {}, hwPos());
        QCOMPARE(panelSpy.count(), 1);
        QVERIFY(c.handwritingConfig().autoEnabled);

        // 3) Long press (mouse / S Pen hold >= 600 ms) opens settings panel without toggling.
        QTest::mousePress(options, Qt::LeftButton, {}, hwPos());
        QTest::qWait(680);
        QTest::mouseRelease(options, Qt::LeftButton, {}, hwPos());
        QCOMPARE(panelSpy.count(), 2);
        QVERIFY(c.handwritingConfig().autoEnabled);

        // 4) Single left click toggles Letra bonita OFF.
        QTest::mouseClick(options, Qt::LeftButton, {}, hwPos());
        QVERIFY(!c.handwritingConfig().autoEnabled);

        // 5) Si hace falta descargar un lector, primero se pregunta: ni se enciende ni baja nada solo.
        hw = c.handwritingConfig();
        hw.mode = HandwritingMode::Font;
        c.setHandwritingConfig(hw);
        QTest::mouseClick(options, Qt::LeftButton, {}, hwPos());
        QTest::mouseClick(options, Qt::LeftButton, {}, options->itemRect(QStringLiteral("formulaAuto")).center() - options->pos());
        QVERIFY(!c.handwritingConfig().autoEnabled && !c.formulaAutoEnabled());
        QVERIFY(!OcrModelDownloader::instance().isDownloading());
    }

    void editingMidWordOrFormulaPreservesPendingAutoInk() {
        const auto drawStroke = [](CanvasWidget& c, QPointF a, QPointF b) {
            mouse(c, QEvent::MouseButtonPress, a);
            mouse(c, QEvent::MouseMove, 0.5 * (a + b));
            mouse(c, QEvent::MouseButtonRelease, b);
        };

        // 1) Letra bonita: write 4 strokes, switch to Eraser (Stroke), erase 4th, switch back, rewrite 4th.
        {
            const ScopedTestPaths paths;
            CanvasWidget c;
            c.resize(900, 600);
            c.newDocument();
            c.setViewport({0, 0, 1});
            c.setSmartCalcEnabled(false);
            c.setHoldToShapeEnabled(false);
            HandwritingBeautifyConfig hw = c.handwritingConfig();
            hw.autoEnabled = true;
            c.setHandwritingConfig(hw);
            c.setTool(ToolType::Pen);

            drawStroke(c, {100, 100}, {100, 140}); // h
            drawStroke(c, {130, 120}, {150, 140}); // o
            drawStroke(c, {170, 100}, {170, 140}); // l
            drawStroke(c, {200, 120}, {225, 140}); // a
            QCOMPARE(c.pendingHandwritingStrokeCount(), 4);

            c.setTool(ToolType::Eraser);
            c.setEraserMode(EraserMode::Stroke);
            QCOMPARE(c.pendingHandwritingStrokeCount(), 4);
            drawStroke(c, {212, 120}, {212, 140}); // erase 'a'
            QCOMPARE(c.pendingHandwritingStrokeCount(), 3);

            c.setTool(ToolType::Pen);
            QCOMPARE(c.pendingHandwritingStrokeCount(), 3);
            drawStroke(c, {200, 120}, {225, 142}); // rewrite 'a'
            QCOMPARE(c.pendingHandwritingStrokeCount(), 4);

            // Undo removing the last raw stroke drops pending count without wiping the whole word.
            c.undo(); // removes rewritten 'a'
            QCOMPARE(c.pendingHandwritingStrokeCount(), 3);

            // Rewrite 'a' and test partial erase keeps surviving strokes + split fragment pending.
            drawStroke(c, {200, 120}, {225, 142});
            QCOMPARE(c.pendingHandwritingStrokeCount(), 4);
            c.setTool(ToolType::Eraser);
            c.setEraserMode(EraserMode::Partial);
            c.setEraserSize(8.0);
            mouse(c, QEvent::MouseButtonPress, {170, 120});
            mouse(c, QEvent::MouseButtonRelease, {170, 120});
            QVERIFY(c.pendingHandwritingStrokeCount() >= 4);
        }

        // 2) Formula auto: 3 strokes + '=' + 'ω', erase 'ω', draw 'θ' -> all 5 remain pending.
        {
            const ScopedTestPaths paths;
            CanvasWidget c;
            c.resize(900, 600);
            c.newDocument();
            c.setViewport({0, 0, 1});
            c.setSmartCalcEnabled(false);
            c.setHoldToShapeEnabled(false);
            c.setFormulaAutoEnabled(true);
            c.setTool(ToolType::Pen);

            drawStroke(c, {100, 110}, {120, 130}); // α
            drawStroke(c, {140, 120}, {160, 120}); // +
            drawStroke(c, {180, 100}, {195, 140}); // β
            drawStroke(c, {215, 115}, {245, 115}); // =
            drawStroke(c, {265, 115}, {290, 135}); // ω
            QCOMPARE(c.pendingFormulaStrokeCount(), 5);

            c.setTool(ToolType::Eraser);
            c.setEraserMode(EraserMode::Stroke);
            drawStroke(c, {277, 110}, {277, 140}); // erase ω
            QCOMPARE(c.pendingFormulaStrokeCount(), 4);

            c.setTool(ToolType::Pen);
            drawStroke(c, {265, 110}, {290, 140}); // draw θ
            QCOMPARE(c.pendingFormulaStrokeCount(), 5);
        }
    }

    void dropdownMenuIgnoresPropagatedStylusTapInside() {
        QWidget parent;
        parent.resize(600, 400);
        parent.show();
        QVERIFY(QTest::qWaitForWindowExposed(&parent));

        EditorDropdownMenu menu(&parent);
        int pickedId = -1;
        const QVector<EditorDropdownItem> items = {
            {1, QStringLiteral("Papel"), {}, QStringLiteral("paper")},
            {2, QStringLiteral("Ajustes"), {}, QStringLiteral("gear")},
        };
        menu.openMenu(items, QRect(400, 20, 40, 40), parent.size(),
                      [&](int id) { pickedId = id; });
        QVERIFY(menu.isVisible());

        // Simular la propagación real de QTabletEvent desde el menú ignorado hacia su padre.
        const QPoint localRow(menu.width() / 2, menu.height() - 20);
        const QPoint parentRow = menu.mapTo(&parent, localRow);
        const QPoint globalRow = menu.mapToGlobal(localRow);
        static const QPointingDevice pen(QStringLiteral("lápiz"), 99, QInputDevice::DeviceType::Stylus,
                                         QPointingDevice::PointerType::Pen,
                                         QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        QTabletEvent pressOnMenu(QEvent::TabletPress, &pen, localRow, globalRow,
                                 0.5, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::LeftButton, Qt::LeftButton);
        QCoreApplication::sendEvent(&menu, &pressOnMenu);
        QTabletEvent pressPropagated(QEvent::TabletPress, &pen, parentRow, globalRow,
                                     0.5, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::LeftButton, Qt::LeftButton);
        QCoreApplication::sendEvent(&parent, &pressPropagated);
        QVERIFY(menu.isVisible());

        QTest::mouseClick(&menu, Qt::LeftButton, {}, localRow);
        QCOMPARE(pickedId, 2);
        QVERIFY(!menu.isVisible());

        // Tocar fuera del menú en el padre sigue cerrándolo limpiamente.
        menu.openMenu(items, QRect(400, 20, 40, 40), parent.size(),
                      [&](int id) { pickedId = id; });
        QVERIFY(menu.isVisible());
        const QPoint outside(20, 20);
        QTabletEvent pressOutside(QEvent::TabletPress, &pen, outside, parent.mapToGlobal(outside),
                                  0.5, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::LeftButton, Qt::LeftButton);
        QCoreApplication::sendEvent(&parent, &pressOutside);
        QVERIFY(!menu.isVisible());
    }

    void zoomLockBlocksZoomButAllowsPanAndReset() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 600);
        c.newDocument();
        c.setViewport({0, 0, 1.0});
        QSignalSpy blockedSpy(&c, &CanvasWidget::zoomBlocked);

        c.setZoomLocked(true);
        QVERIFY(c.isZoomLocked());
        c.zoomByFactor(1.5, QPointF(450, 300));
        QCOMPARE(c.viewport().zoom, 1.0);
        QCOMPARE(blockedSpy.count(), 1);

        c.zoomIn();
        QCOMPARE(c.viewport().zoom, 1.0);
        QCOMPARE(blockedSpy.count(), 2);

        const double xBefore = c.viewport().x;
        c.touchScroll(QPointF(25.0, 15.0));
        QVERIFY(std::abs(c.viewport().x - xBefore - 25.0) < 1.0);

        c.setZoomLocked(false);
        QVERIFY(!c.isZoomLocked());
        c.zoomByFactor(1.5, QPointF(450, 300));
        QVERIFY(std::abs(c.viewport().zoom - 1.5) < 0.01);

        c.setZoomLocked(true);
        c.resetViewport();
        QTRY_VERIFY(std::abs(c.viewport().zoom - 1.5) > 0.01 || std::abs(c.viewport().x) < 0.1);
    }

    void selectionMoreMenuAvailableForMultiShapes() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        auto addRect = [&](const QString& id, QPointF a, QPointF b) {
            ShapeItem s;
            s.id = id;
            s.kind = ShapeKind::Rectangle;
            s.vertices = {a, b};
            s.size = 3.0;
            s.color = Qt::black;
            s.bounds = QRectF(a, b).normalized().adjusted(-4, -4, 4, 4);
            doc.shapes().append(s);
        };
        addRect(QStringLiteral("r1"), {120, 120}, {220, 220});
        addRect(QStringLiteral("r2"), {300, 120}, {400, 220});
        const QString docPath = paths.path(QStringLiteral("sel_more.finily"));
        QVERIFY(doc.saveToFile(docPath, {}));

        QWidget window;
        window.resize(900, 600);
        CanvasWidget c(&window);
        c.resize(window.size());
        QVERIFY(c.loadFromFile(docPath));
        c.setViewport({0, 0, 1.0});
        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {80, 80});
        mouse(c, QEvent::MouseMove, {250, 170});
        mouse(c, QEvent::MouseButtonRelease, {440, 260});
        QCOMPARE(c.selectedElementCount(), 2);

        window.show();
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        bar.show();
        bar.refreshFromCanvas();
        auto* options = bar.findChild<EditorOptionsBar*>();
        QVERIFY(options);
        QTRY_VERIFY(options->hasItem(QStringLiteral("selMore")));

        QVERIFY(c.canGroupSelection());
        c.groupSelection();
        QVERIFY(c.canUngroupSelection());
        c.toggleLockSelection();
        QVERIFY(c.isSelectionLocked());
    }

    void pagesPopoverStripHasIndexAddMultipleAndDragReorder() {
        const bool hadTablet = qEnvironmentVariableIsSet("FINILY_TABLET");
        const QByteArray prevTablet = qgetenv("FINILY_TABLET");
        qputenv("FINILY_TABLET", "1");
        const auto restoreTablet = qScopeGuard([hadTablet, prevTablet] {
            if (hadTablet) qputenv("FINILY_TABLET", prevTablet);
            else qunsetenv("FINILY_TABLET");
        });
        EditorPagesPopover pop;
        QVector<PageData> pages(3);
        pages[0].title = QStringLiteral("Intro");
        pages[1].title = QStringLiteral("Tema 1");
        pages[1].marked = true;
        pages[2].title = QStringLiteral("Resumen");

        EditorPagesPopover::Source src;
        src.count = pages.size();
        src.current = 0;
        src.canExpand = true;
        src.canAdd = true;
        src.page = [&pages](int i) { return (i >= 0 && i < pages.size()) ? &pages[i] : nullptr; };
        pop.load(src, 700, false);
        QVERIFY(pop.width() >= 250);

        auto* seg = pop.findChild<EditorSegControl*>();
        QVERIFY(seg);
        QVERIFY(seg->isVisibleTo(&pop));
        EditorLineEdit* number = nullptr;
        for (EditorLineEdit* le : pop.findChildren<EditorLineEdit*>()) {
            if (const auto* v = qobject_cast<const QIntValidator*>(le->validator()); v && v->top() == 100) {
                number = le;
                break;
            }
        }
        QVERIFY(number);

        QSignalSpy addSpy(&pop, &EditorPagesPopover::addRequested);
        EditorIconButton* addBtnIcon = nullptr;
        for (EditorIconButton* btn : pop.findChildren<EditorIconButton*>()) {
            if (btn->toolTip().contains(QStringLiteral("Agregar"))) {
                addBtnIcon = btn;
                break;
            }
        }
        QVERIFY(addBtnIcon);
        emit addBtnIcon->clicked();
        QVERIFY(number->isVisibleTo(&pop));
        number->setText(QStringLiteral("10"));
        emit number->returnPressed();
        QCOMPARE(addSpy.count(), 1);
        QCOMPARE(addSpy.first().first().toInt(), 10);

        QSignalSpy moveSpy(&pop, &EditorPagesPopover::moveRequested);
        emit pop.moveRequested(0, 3);
        QCOMPARE(moveSpy.count(), 1);
        QCOMPARE(moveSpy.first().at(0).toInt(), 0);
        QCOMPARE(moveSpy.first().at(1).toInt(), 3);

        QSignalSpy tagSpy(&pop, &EditorPagesPopover::renameRequested);
        pop.editTag(1);
        EditorLineEdit* tagEdit = nullptr;
        for (EditorLineEdit* le : pop.findChildren<EditorLineEdit*>()) {
            if (le->placeholderText().contains(QStringLiteral("Etiqueta"))) {
                tagEdit = le;
                break;
            }
        }
        QVERIFY(tagEdit);
        QVERIFY(tagEdit->isVisibleTo(&pop));
        tagEdit->setText(QStringLiteral("Derivadas"));
        emit tagEdit->returnPressed();
        QCOMPARE(tagSpy.count(), 1);
        QCOMPARE(tagSpy.first().at(0).toInt(), 1);
        QCOMPARE(tagSpy.first().at(1).toString(), QStringLiteral("Derivadas"));

        QSignalSpy markSpy(&pop, &EditorPagesPopover::markToggled);
        emit pop.markToggled(1);
        QCOMPARE(markSpy.count(), 1);
        QCOMPARE(markSpy.first().first().toInt(), 1);

        // El wheelEvent debe ignorarse mientras la lista tiene una hoja levantada (para que TouchInput no corte el arrastre).
        auto* list = pop.findChild<EditorScrollView*>();
        QVERIFY(list);
        pop.show();
        QTest::qWait(20);
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(120, 60), list->mapToGlobal(QPointF(120, 60)),
                          Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(list, &press);
        QTest::qWait(260);
        QWheelEvent wheel(QPointF(120, 60), list->mapToGlobal(QPointF(120, 60)), QPoint(0, 30), QPoint(0, 120),
                          Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
        wheel.setAccepted(true);
        QApplication::sendEvent(list, &wheel);
        QVERIFY(!wheel.isAccepted());
        QMouseEvent release(QEvent::MouseButtonRelease, QPointF(120, 60), list->mapToGlobal(QPointF(120, 60)),
                            Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(list, &release);
    }

    void paperStyleSinglePageVsWholeNotebook() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 600);
        c.setThemeId(ThemeId::PaperLight);
        c.insertBlankPages(1, 1);
        c.goToPage(0);
        QVERIFY(!c.isCurrentSheetDark());

        c.applyPaperStyle(QColor(QStringLiteral("#1A1B22")), BackgroundTemplate::Dots, 1.25, PageFormat::A4Landscape, true);
        QVERIFY(c.currentPageHasCustomStyle());
        QVERIFY(c.isCurrentSheetDark());
        QCOMPARE(c.paperColor(), QColor(QStringLiteral("#1A1B22")));
        QCOMPARE(c.backgroundTemplate(), BackgroundTemplate::Dots);
        QCOMPARE(c.pageFormat(), PageFormat::A4Landscape);
        QCOMPARE(c.templateScale(), 1.25);

        c.goToPage(1);
        QVERIFY(!c.currentPageHasCustomStyle());
        QVERIFY(!c.isCurrentSheetDark());
        QCOMPARE(c.paperColor(), QColor(QStringLiteral("#FFFFFF")));

        c.goToPage(0);
        c.undo();
        QVERIFY(!c.isCurrentSheetDark());

        c.applyPaperStyle(QColor(QStringLiteral("#F8F4E8")), BackgroundTemplate::Ruled, 1.0, PageFormat::A4, true);
        c.applyPaperStyle(QColor(QStringLiteral("#16302A")), BackgroundTemplate::Grid, 1.4, PageFormat::A4, false);
        QVERIFY(c.isCurrentSheetDark());
        QVERIFY(!c.currentPageHasCustomStyle());
        QCOMPARE(c.backgroundTemplate(), BackgroundTemplate::Grid);
        c.goToPage(1);
        QVERIFY(c.isCurrentSheetDark());
        QCOMPARE(c.paperColor(), QColor(QStringLiteral("#16302A")));
        QCOMPARE(c.backgroundTemplate(), BackgroundTemplate::Grid);

        EditorPaperSheet paperSheet(&c);
        paperSheet.resize(980, 680);
        paperSheet.openPaper();
        QVERIFY(paperSheet.isVisible());
        for (EditorSegControl* seg : paperSheet.findChildren<EditorSegControl*>()) {
            if (seg->isVisibleTo(&paperSheet) && seg->currentIndex() >= 0) {
                seg->setCurrentIndex(1);
            }
        }
        paperSheet.closeSheet();
        QVERIFY(!paperSheet.isVisible());
    }

    void latexSelectionOmitsEditAndCopyLatexButtons() {
        const ScopedTestPaths paths;
        NotebookDocument doc;
        doc.resetNew();
        TextItem tx;
        tx.id = QStringLiteral("f1");
        tx.pos = QPointF(160, 140);
        tx.text = QStringLiteral("x^2 + 1");
        tx.isLatex = true;
        tx.fontSize = 26.0;
        tx.color = Qt::black;
        tx.bounds = QRectF(150, 130, 140, 50);
        doc.texts().append(tx);
        const QString docPath = paths.path(QStringLiteral("latex_sel.finily"));
        QVERIFY(doc.saveToFile(docPath, {}));

        QWidget window;
        window.resize(900, 600);
        CanvasWidget c(&window);
        c.resize(window.size());
        QVERIFY(c.loadFromFile(docPath));
        c.setViewport({0, 0, 1.0});
        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {200, 155});
        mouse(c, QEvent::MouseButtonRelease, {200, 155});
        QVERIFY(c.hasSelectedText());
        QVERIFY(c.inlineTextState().isLatex);

        window.show();
        FloatingToolbar bar(&c, &window);
        bar.resize(window.size());
        bar.show();
        bar.refreshFromCanvas();
        auto* options = bar.findChild<EditorOptionsBar*>();
        QVERIFY(options);
        QVERIFY(!options->hasItem(QStringLiteral("edit")));
        QVERIFY(!options->hasItem(QStringLiteral("copyLatex")));
    }

    void magnifierMapsInkToWorldAndAdvancesLine() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(900, 600);
        c.setTool(ToolType::Pen);
        c.setViewport({0, 0, 1.0});

        EditorMagnifier mag(&c);
        mag.resize(640, 240);
        mag.openAtDefault();
        QVERIFY(mag.isOpen());
        const QRectF initialRect = mag.targetWorldRect();
        QVERIFY(!initialRect.isEmpty());

        QWidget* view = nullptr;
        for (QWidget* child : mag.findChildren<QWidget*>()) {
            if (child->parentWidget() == &mag && child->height() >= 140) {
                view = child;
                break;
            }
        }
        QVERIFY(view);
        const auto sendMouse = [view](QEvent::Type type, const QPointF& p) {
            const Qt::MouseButtons btns = (type == QEvent::MouseButtonRelease) ? Qt::NoButton : Qt::LeftButton;
            QMouseEvent ev(type, p, view->mapToGlobal(p),
                           type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, btns, Qt::NoModifier);
            QApplication::sendEvent(view, &ev);
        };
        sendMouse(QEvent::MouseButtonPress, {80, 70});
        sendMouse(QEvent::MouseMove, {160, 80});
        // Separación de fondo estático + overlay vivo produce la misma tinta que renderWorldRegion(..., true).
        QImage splitImg(320, 120, QImage::Format_ARGB32_Premultiplied);
        QImage fullImg(320, 120, QImage::Format_ARGB32_Premultiplied);
        splitImg.fill(Qt::transparent);
        fullImg.fill(Qt::transparent);
        {
            QPainter sp(&splitImg);
            c.renderWorldRegion(sp, initialRect, QRectF(0, 0, 320, 120), false);
            c.renderWorldActiveOverlay(sp, initialRect, QRectF(0, 0, 320, 120));
        }
        {
            QPainter fp(&fullImg);
            c.renderWorldRegion(fp, initialRect, QRectF(0, 0, 320, 120), true);
        }
        QCOMPARE(splitImg, fullImg);
        sendMouse(QEvent::MouseButtonRelease, {220, 75});
        QVERIFY(!c.pageDataAt(0)->strokes.isEmpty());
        QVERIFY(initialRect.contains(c.pageDataAt(0)->strokes.constFirst().bounds.center()));

        // Botón lateral del S Pen (HoldEraser) en hover no debe desplazar la hoja.
        c.setStylusLowerAction(TabletAction::HoldEraser);
        static const QPointingDevice stylus(QStringLiteral("spen"), 0xF1, QInputDevice::DeviceType::Stylus,
                                            QPointingDevice::PointerType::Pen,
                                            QPointingDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        const auto sendTablet = [view](QEvent::Type type, const QPointF& p, double pressure,
                                       Qt::MouseButton btn, Qt::MouseButtons btns) {
            QTabletEvent ev(type, &stylus, p, view->mapToGlobal(p), pressure, 0, 0, 0, 0, 0,
                            Qt::NoModifier, btn, btns);
            QApplication::sendEvent(view, &ev);
        };
        const Viewport vpBefore = c.viewport();
        sendTablet(QEvent::TabletPress, {120, 70}, 0.0, Qt::MiddleButton, Qt::MiddleButton);
        sendTablet(QEvent::TabletMove, {120, 30}, 0.0, Qt::NoButton, Qt::MiddleButton);
        sendTablet(QEvent::TabletRelease, {120, 30}, 0.0, Qt::MiddleButton, Qt::NoButton);
        QCOMPARE(c.viewport().x, vpBefore.x);
        QCOMPARE(c.viewport().y, vpBefore.y);
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 1);

        // Botón lateral + punta apoyada borra el trazo sin desplazar ni avanzar automáticamente.
        const QRectF rectBeforeErase = mag.targetWorldRect();
        sendTablet(QEvent::TabletPress, {70, 70}, 0.5, Qt::MiddleButton, Qt::LeftButton | Qt::MiddleButton);
        sendTablet(QEvent::TabletMove, {160, 80}, 0.5, Qt::NoButton, Qt::LeftButton | Qt::MiddleButton);
        sendTablet(QEvent::TabletMove, {230, 75}, 0.5, Qt::NoButton, Qt::LeftButton | Qt::MiddleButton);
        sendTablet(QEvent::TabletRelease, {230, 75}, 0.0, Qt::LeftButton, Qt::MiddleButton);
        QCOMPARE(c.viewport().x, vpBefore.x);
        QCOMPARE(c.viewport().y, vpBefore.y);
        QVERIFY(c.pageDataAt(0)->strokes.isEmpty());
        QCOMPARE(mag.targetWorldRect(), rectBeforeErase);

        mag.setZoom(3.0);
        QCOMPARE(readAppSetting(QStringLiteral("magnifier/zoom"), 0.0).toDouble(), 3.0);
        mag.advanceRight();
        QTRY_VERIFY(mag.targetWorldRect().left() > initialRect.left() + 1.0);
        const double afterRightTop = mag.targetWorldRect().top();
        const double lineStep = c.currentPaperLineStepWorld();
        mag.nextLine();
        QTRY_VERIFY(mag.targetWorldRect().top() > afterRightTop + 1.0);
        if (lineStep > 4.0) {
            const double dy = mag.targetWorldRect().top() - afterRightTop;
            const double remainder = std::abs(dy - std::round(dy / lineStep) * lineStep);
            QVERIFY2(remainder < 0.05, qPrintable(QStringLiteral("dy=%1 lineStep=%2").arg(dy).arg(lineStep)));
        }
        mag.closeMagnifier();
        QVERIFY(!mag.isOpen());

        // Auto-avance tranquilo (zona derecha >= 80%, pausa de 520 ms cancelable si sigues escribiendo).
        mag.openAtDefault();
        mag.setZoom(2.5);
        const QRectF beforeBlue = mag.targetWorldRect();
        const double blueStart = view->width() * 0.45;
        const double blueEnd = view->width() * 0.86;
        sendMouse(QEvent::MouseButtonPress, {blueStart, 70});
        sendMouse(QEvent::MouseMove, {blueEnd, 70});
        sendMouse(QEvent::MouseButtonRelease, {blueEnd, 70});
        // Empezar un nuevo trazo antes de 520 ms cancela el avance (no interrumpe la palabra).
        QTest::qWait(150);
        QCOMPARE(mag.targetWorldRect().left(), beforeBlue.left());
        sendMouse(QEvent::MouseButtonPress, {blueStart, 75});
        sendMouse(QEvent::MouseMove, {blueStart + 20, 75});
        sendMouse(QEvent::MouseButtonRelease, {blueStart + 20, 75});
        QTest::qWait(650);
        QCOMPARE(mag.targetWorldRect().left(), beforeBlue.left());

        // Entrar en >= 80% y levantar el lápiz avanza suavemente ~62% tras 520 ms.
        sendMouse(QEvent::MouseButtonPress, {blueStart, 70});
        sendMouse(QEvent::MouseMove, {blueEnd, 70});
        sendMouse(QEvent::MouseButtonRelease, {blueEnd, 70});
        QTRY_VERIFY_WITH_TIMEOUT(mag.targetWorldRect().left() > beforeBlue.left() + beforeBlue.width() * 0.55, 1200);
        QTest::qWait(260); // esperar a que concluya la animación de deslizamiento (200 ms)
        const double movedFrac = (mag.targetWorldRect().left() - beforeBlue.left()) / beforeBlue.width();
        QVERIFY2(movedFrac >= 0.58 && movedFrac <= 0.66,
                 qPrintable(QStringLiteral("Expected step ~0.62, got %1").arg(movedFrac)));
        mag.closeMagnifier();

        // Posición vertical libre de la regla y acople magnético inferior.
        mag.resize(1400, 240);
        mag.setPreferredY(300, 900, 64);
        QVERIFY(!mag.isDockedBottom());
        QCOMPARE(readAppSetting(QStringLiteral("magnifier/dockedBottom"), true).toBool(), false);
        QCOMPARE(mag.preferredY(900, 64, 240), 300);
        mag.setPreferredY(900 - 240 - 10, 900, 64); // dentro del umbral magnético (18 px)
        QVERIFY(mag.isDockedBottom());
        QCOMPARE(readAppSetting(QStringLiteral("magnifier/dockedBottom"), false).toBool(), true);
        QCOMPARE(mag.preferredY(900, 64, 240), 900 - 240);

        // En FloatingToolbar la lupa se acopla como regla de ancho completo en la parte inferior.
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget hc(&host);
        hc.setGeometry(host.rect());
        hc.newDocument();
        FloatingToolbar bar(&hc, &host);
        bar.setGeometry(host.rect());
        host.show();
        auto* dockedMag = bar.findChild<EditorMagnifier*>();
        QVERIFY(dockedMag);
        dockedMag->setGeometry(0, 900 - dockedMag->preferredHeight(900), 1400, dockedMag->preferredHeight(900));
        dockedMag->openAtDefault();
        bar.refreshFromCanvas();
        QCOMPARE(dockedMag->x(), 0);
        QCOMPARE(dockedMag->width(), 1400);
        QCOMPARE(dockedMag->geometry().bottom(), 899);
        dockedMag->closeMagnifier();
    }

    void imeBottomInsetKeepsSheetsAndPopoversAboveKeyboard() {
        const ScopedTestPaths paths;
        QWidget host;
        host.resize(1408, 880); // dimensiones lógicas de SM-X400 en horizontal (dpr=1.5)
        host.show();
        constexpr int kImePx = 411;
        constexpr int kSafeBottom = 880 - kImePx;

        NewBoardSheet board(&host);
        board.openCreate({}, homePaletteFor(false), false);
        board.setImeBottomInset(kImePx);
        QApplication::processEvents();
        auto* boardName = board.findChild<QLineEdit*>(QStringLiteral("finilySheetName"));
        QVERIFY(boardName);
        const int boardNameBottom = boardName->mapTo(&host, QPoint(0, boardName->height())).y();
        QVERIFY2(boardNameBottom <= kSafeBottom,
                 qPrintable(QStringLiteral("NewBoardSheet name bottom=%1 > %2").arg(boardNameBottom).arg(kSafeBottom)));
        board.setImeBottomInset(0);
        board.hide();

        NewNotebookSheet nb(&host);
        nb.openCreate({}, homePaletteFor(false), false);
        nb.setImeBottomInset(kImePx);
        QApplication::processEvents();
        auto* nbName = nb.findChild<QLineEdit*>(QStringLiteral("finilySheetName"));
        QVERIFY(nbName);
        const int nbNameBottom = nbName->mapTo(&host, QPoint(0, nbName->height())).y();
        QVERIFY2(nbNameBottom <= kSafeBottom,
                 qPrintable(QStringLiteral("NewNotebookSheet name bottom=%1 > %2").arg(nbNameBottom).arg(kSafeBottom)));
        nb.setImeBottomInset(0);
        nb.hide();

        CanvasWidget hc(&host);
        hc.setGeometry(host.rect());
        hc.newDocument();

        EditorExportSheet exp(&hc, &host);
        exp.setGeometry(host.rect());
        exp.openExport();
        exp.setImeBottomInset(kImePx);
        QApplication::processEvents();
        QVERIFY(exp.card());
        QVERIFY2(exp.card()->geometry().bottom() <= kSafeBottom,
                 qPrintable(QStringLiteral("EditorExportSheet bottom=%1 > %2")
                                .arg(exp.card()->geometry().bottom()).arg(kSafeBottom)));
        exp.closeSheet();

        FloatingToolbar bar(&hc, &host);
        bar.setGeometry(host.rect());
        bar.show();
        auto* colorPop = bar.findChild<EditorColorPopover*>();
        QVERIFY(colorPop);
        bar.openCardAt(QRect(600, 820, 40, 40), colorPop);
        bar.setImeBottomInset(kImePx);
        QApplication::processEvents();
        QVERIFY2(colorPop->geometry().bottom() <= kSafeBottom,
                 qPrintable(QStringLiteral("EditorColorPopover bottom=%1 > %2")
                                .arg(colorPop->geometry().bottom()).arg(kSafeBottom)));
        bar.setImeBottomInset(0);
    }

    void defaultTriangleToolCreatesFreeScaleneTriangle() {
        const ScopedTestPaths paths;
        QWidget host;
        host.resize(1400, 900);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        auto* options = bar.findChild<EditorOptionsBar*>();
        auto* panel = bar.findChild<EditorShapesPanel*>();
        QVERIFY(options && panel);

        bar.selectTool(ToolType::Pen);
        bar.selectTool(ToolType::Shape);
        QTest::mouseClick(options, Qt::LeftButton, {}, options->itemRect(QStringLiteral("figures")).center() - options->pos());
        QVERIFY(panel->isVisible());
        const QPoint at = panel->showFigure(2).toPoint(); // "Triángulo"
        QWidget* list = panel->childAt(at);
        QVERIFY(list);
        QTest::mouseClick(list, Qt::LeftButton, {}, list->mapFrom(panel, at));
        bar.closeTransientPopovers();

        mouse(c, QEvent::MouseButtonPress, {400, 200});
        mouse(c, QEvent::MouseMove, {520, 320});
        mouse(c, QEvent::MouseMove, {620, 380});
        mouse(c, QEvent::MouseButtonRelease, {620, 380});

        QCOMPARE(c.pageDataAt(0)->shapes.size(), 1);
        ShapeItem tri = c.pageDataAt(0)->shapes.last();
        QCOMPARE(tri.kind, ShapeKind::Triangle);
        QCOMPARE(tri.shapeVariant, 0);
        const QPointF origV1 = tri.vertices[1];
        const QPointF origV2 = tri.vertices[2];
        const QPointF moved = tri.vertices[0] + QPointF(35, -20);
        applyHandleDrag(tri, 0, moved);
        QCOMPARE(tri.vertices[0], moved);
        QCOMPARE(tri.vertices[1], origV1);
        QCOMPARE(tri.vertices[2], origV2);
    }

    void tabletPresentationModeAndVisiblePenCursor() {
        const ScopedTestPaths paths;
        const bool hadTablet = qEnvironmentVariableIsSet("FINILY_TABLET");
        const QByteArray oldTablet = qgetenv("FINILY_TABLET");
        qputenv("FINILY_TABLET", "1");
        auto restore = qScopeGuard([hadTablet, oldTablet] {
            if (hadTablet)
                qputenv("FINILY_TABLET", oldTablet);
            else
                qunsetenv("FINILY_TABLET");
        });

        QWidget host;
        host.resize(1200, 800);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        auto* top = bar.findChild<EditorTopBar*>();
        auto* tools = bar.findChild<EditorToolsBar*>();
        auto* options = bar.findChild<EditorOptionsBar*>();
        QVERIFY(top && tools && options);
        QVERIFY(top->isVisible());

        bar.setPresentationMode(true);
        QVERIFY(bar.presentationMode());
        QVERIFY(c.presentationMode());
        QVERIFY(!top->isVisible());
        QVERIFY(!tools->isVisible());
        QVERIFY(!options->isVisible());

        // Puntero personalizado desactivado por defecto en tableta al salir de Modo enfoque,
        // y visible por herramienta cuando se activa (o dentro de Modo enfoque).
        QVERIFY(!c.tabletPointerVisible());
        c.setTabletPointerVisible(true);
        QVERIFY(c.tabletPointerVisible());

        static const QPointingDevice dev(QStringLiteral("spen"), 88, QInputDevice::DeviceType::Stylus,
                                         QPointingDevice::PointerType::Pen,
                                         QInputDevice::Capability::Position | QInputDevice::Capability::Pressure, 1, 3);
        for (const ToolType tool : {ToolType::Pen, ToolType::Highlighter, ToolType::Shape, ToolType::Text, ToolType::Laser}) {
            c.setTool(tool);
            QTabletEvent hover(QEvent::TabletMove, &dev, {400, 300}, {400, 300},
                               0.0, 0, 0, 0, 0, 0, Qt::NoModifier, Qt::NoButton, Qt::NoButton);
            QApplication::sendEvent(&c, &hover);
            const QPixmap pm = c.grab();
            QVERIFY(!pm.isNull());
        }
        c.setTabletPointerVisible(false);
        QVERIFY(!c.tabletPointerVisible());

        bar.setPresentationMode(false);
        QVERIFY(!bar.presentationMode());
        QVERIFY(!c.presentationMode());
        QVERIFY(top->isVisible());
    }

    void layersVisibilityLockEraseSelectionAndUndoRedo() {
        const ScopedTestPaths paths;
        const bool hadTablet = qEnvironmentVariableIsSet("FINILY_TABLET");
        const QByteArray oldTablet = qgetenv("FINILY_TABLET");
        qputenv("FINILY_TABLET", "1");
        auto restore = qScopeGuard([hadTablet, oldTablet] {
            if (hadTablet)
                qputenv("FINILY_TABLET", oldTablet);
            else
                qunsetenv("FINILY_TABLET");
        });

        CanvasWidget c;
        c.resize(900, 600);
        c.newDocument();
        c.setViewport({0, 0, 1.0});
        c.setTool(ToolType::Pen);

        // Trazo en Capa 1
        mouse(c, QEvent::MouseButtonPress, {120, 150});
        mouse(c, QEvent::MouseMove, {260, 150});
        mouse(c, QEvent::MouseButtonRelease, {260, 150});
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 1);

        // Nueva capa y trazo en Capa 2
        const QString layer2 = c.addLayer(QStringLiteral("Boceto"));
        const auto layers = c.currentLayers();
        QCOMPARE(layers.size(), 2);
        const QString layer1 = layers.first().id;
        QCOMPARE(c.activeLayerId(), layer2);
        QCOMPARE(c.layerItemCount(layer1), 1);

        mouse(c, QEvent::MouseButtonPress, {120, 260});
        mouse(c, QEvent::MouseMove, {260, 260});
        mouse(c, QEvent::MouseButtonRelease, {260, 260});
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 2);
        QCOMPARE(c.layerItemCount(layer2), 1);

        // Bloquear Capa 1: ni toque, ni borrador, ni texto nuevo deben afectarla; Capa 2 sigue editable.
        QVERIFY(c.setLayerLocked(layer1, true));
        QVERIFY(!c.touchTapAt({190, 150}));
        c.setTool(ToolType::Eraser);
        c.setEraserMode(EraserMode::Stroke);
        c.setEraserSize(18.0);
        mouse(c, QEvent::MouseButtonPress, {190, 150});
        mouse(c, QEvent::MouseButtonRelease, {190, 150});
        QCOMPARE(c.layerItemCount(layer1), 1);

        c.setActiveLayer(layer1);
        c.setTool(ToolType::Text);
        mouse(c, QEvent::MouseButtonPress, {400, 150});
        mouse(c, QEvent::MouseButtonRelease, {400, 150});
        QVERIFY(!c.isInlineTextEditing());
        QVERIFY(c.pageDataAt(0)->texts.isEmpty());

        c.setActiveLayer(layer2);
        QVERIFY(c.touchTapAt({190, 260}));
        QVERIFY(c.hasLassoSelection());
        QVERIFY(c.copySelection());
        c.clearSelection();

        // Pegar sobre Capa 1 (desbloqueada) coloca la copia en la capa activa.
        QVERIFY(c.setLayerLocked(layer1, false));
        c.setActiveLayer(layer1);
        QVERIFY(c.pasteFromClipboard(QPointF(500, 320)));
        QCOMPARE(c.layerItemCount(layer1), 2);
        QCOMPARE(c.layerItemCount(layer2), 1);
        c.clearSelection();
        c.undo();
        QCOMPARE(c.layerItemCount(layer1), 1);
        c.setActiveLayer(layer2);

        // Ocultar Capa 2 cambia la imagen y bloquea selección.
        const QImage withL2 = c.grab().toImage();
        QVERIFY(c.setLayerVisible(layer2, false));
        const QImage withoutL2 = c.grab().toImage();
        QVERIFY(withL2 != withoutL2);
        QVERIFY(!c.touchTapAt({190, 260}));
        QVERIFY(c.setLayerVisible(layer2, true));

        // Opacidad, renombre, reordenamiento, combinación y Undo/Redo.
        QVERIFY(c.setLayerOpacity(layer2, 0.5));
        QVERIFY(c.renameLayer(layer2, QStringLiteral("Notas")));
        QCOMPARE(c.currentLayers()[1].name, QStringLiteral("Notas"));
        QVERIFY(c.moveLayer(1, 0));
        QCOMPARE(c.currentLayers()[0].id, layer2);
        QVERIFY(c.moveLayer(0, 1));
        QVERIFY(c.mergeLayerDown(layer2));
        QCOMPARE(c.currentLayers().size(), 1);
        QCOMPARE(c.layerItemCount(c.currentLayers().first().id), 2);
        c.undo();
        QCOMPARE(c.currentLayers().size(), 2);

        // Panel EditorLayersPopover renderiza en claro y oscuro sin fallos.
        EditorLayersPopover pop(&c);
        pop.syncFromCanvas();
        pop.applyEditorTheme(false);
        QVERIFY(!pop.grab().isNull());
        pop.applyEditorTheme(true);
        QVERIFY(!pop.grab().isNull());
    }

    void streamModePacesUpdatesAndPausesAnimatedStickers() {
        const ScopedTestPaths paths;
        const bool hadTablet = qEnvironmentVariableIsSet("FINILY_TABLET");
        const QByteArray oldTablet = qgetenv("FINILY_TABLET");
        qputenv("FINILY_TABLET", "1");
        auto restore = qScopeGuard([hadTablet, oldTablet] {
            if (hadTablet)
                qputenv("FINILY_TABLET", oldTablet);
            else
                qunsetenv("FINILY_TABLET");
        });

        CanvasWidget c;
        c.resize(900, 600);
        c.newDocument();
        c.setViewport({0, 0, 1.0});
        QVERIFY(!c.streamMode());

        // Persistencia del modo transmisión.
        c.setStreamMode(true);
        QVERIFY(c.streamMode());
        QVERIFY(readAppSetting(QStringLiteral("render/streamMode"), false).toBool());

        // Trazo, figura + arrastre de vértice y lazo renderizan limpios en modo transmisión.
        c.setTool(ToolType::Pen);
        mouse(c, QEvent::MouseButtonPress, {100, 100});
        mouse(c, QEvent::MouseMove, {220, 140});
        mouse(c, QEvent::MouseButtonRelease, {220, 140});
        QVERIFY(!c.grab().isNull());

        c.setTool(ToolType::Shape);
        c.setShapeKind(ShapeKind::Rectangle);
        mouse(c, QEvent::MouseButtonPress, {300, 120});
        mouse(c, QEvent::MouseMove, {420, 220});
        mouse(c, QEvent::MouseButtonRelease, {420, 220});
        QVERIFY(c.hasSelectedShape());
        mouse(c, QEvent::MouseButtonPress, {420, 220});
        mouse(c, QEvent::MouseMove, {460, 250});
        mouse(c, QEvent::MouseButtonRelease, {460, 250});
        QVERIFY(!c.grab().isNull());

        c.setTool(ToolType::Lasso);
        mouse(c, QEvent::MouseButtonPress, {80, 80});
        mouse(c, QEvent::MouseMove, {260, 80});
        mouse(c, QEvent::MouseMove, {260, 200});
        mouse(c, QEvent::MouseButtonRelease, {80, 200});
        QVERIFY(!c.grab().isNull());
        c.clearSelection();

        // Seguridad Z-order multicapa en appendStrokeToStaticCache: trazo nuevo en Capa 1
        // debe quedar DEBAJO de un trazo existente en Capa 2.
        c.newDocument();
        c.setViewport({0, 0, 1.0});
        c.setTool(ToolType::Pen);
        c.setToolFineWidth(ToolType::Pen, 8.0);
        const QString layer2 = c.addLayer(QStringLiteral("Arriba"));
        const QString layer1 = c.currentLayers().first().id;
        c.setActiveLayer(layer2);
        c.setInkColor(QColor("#E11D48"));
        mouse(c, QEvent::MouseButtonPress, {160, 220});
        mouse(c, QEvent::MouseMove, {340, 220});
        mouse(c, QEvent::MouseButtonRelease, {340, 220});
        const QColor topColor = c.grab().toImage().pixelColor(250, 220);

        c.setActiveLayer(layer1);
        c.setInkColor(QColor("#16A34A"));
        mouse(c, QEvent::MouseButtonPress, {250, 120});
        mouse(c, QEvent::MouseMove, {250, 320});
        mouse(c, QEvent::MouseButtonRelease, {250, 320});
        const QColor crossAfter = c.grab().toImage().pixelColor(250, 220);
        QCOMPARE(crossAfter, topColor);
        QVERIFY(crossAfter.red() > crossAfter.green());

        // Sticker GIF animado: pausado con streamMode(true) y reanudado con streamMode(false).
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // GIF89a mínimo de 2 cuadros (1x1 px, loop infinito, 100 ms por cuadro).
        static const unsigned char kTwoFrameGif[] = {
            'G','I','F','8','9','a', 0x01,0x00, 0x01,0x00, 0x80,0x00,0x00,
            0xFF,0x00,0x00, 0x00,0xFF,0x00,
            0x21,0xFF,0x0B, 'N','E','T','S','C','A','P','E','2','.','0',
            0x03,0x01, 0x00,0x00, 0x00,
            0x21,0xF9,0x04, 0x04, 0x0A,0x00, 0x00, 0x00,
            0x2C, 0x00,0x00,0x00,0x00, 0x01,0x00,0x01,0x00, 0x00,
            0x02,0x02, 0x44,0x01, 0x00,
            0x21,0xF9,0x04, 0x04, 0x0A,0x00, 0x00, 0x00,
            0x2C, 0x00,0x00,0x00,0x00, 0x01,0x00,0x01,0x00, 0x00,
            0x02,0x02, 0x4C,0x01, 0x00,
            0x3B
        };
        const QString gifPath = dir.filePath(QStringLiteral("anim.gif"));
        QFile f(gifPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(reinterpret_cast<const char*>(kTwoFrameGif), sizeof(kTwoFrameGif));
        f.close();
        if (QImageReader(gifPath).imageCount() > 1) {
            QVERIFY(c.insertStickerFile(gifPath));
            QVERIFY(!c.grab().isNull());
            const auto movies = c.findChildren<QMovie*>();
            QCOMPARE(movies.size(), 1);
            QCOMPARE(movies.first()->state(), QMovie::Paused);

            c.setStreamMode(false);
            QVERIFY(!c.grab().isNull());
            QCOMPARE(movies.first()->state(), QMovie::Running);
        } else {
            c.setStreamMode(false);
        }
        QVERIFY(!c.streamMode());
        QVERIFY(!readAppSetting(QStringLiteral("render/streamMode"), true).toBool());
    }

    void desktopUnlocksPresentationPaperLayersAndPointerToggle() {
        const ScopedTestPaths paths;
        const bool hadTablet = qEnvironmentVariableIsSet("FINILY_TABLET");
        const QByteArray oldTablet = qgetenv("FINILY_TABLET");
        qunsetenv("FINILY_TABLET");
        auto restore = qScopeGuard([hadTablet, oldTablet] {
            if (hadTablet)
                qputenv("FINILY_TABLET", oldTablet);
            else
                qunsetenv("FINILY_TABLET");
        });

        QWidget host;
        host.resize(1280, 800);
        CanvasWidget c(&host);
        c.setGeometry(host.rect());
        c.newDocument();
        FloatingToolbar bar(&c, &host);
        bar.setGeometry(host.rect());
        bar.setNotebookTabs({{"PC", false, true, false, false, {}}});
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));

        auto* top = bar.findChild<EditorTopBar*>();
        auto* paper = bar.findChild<EditorPaperSheet*>();
        auto* layers = bar.findChild<EditorLayersPopover*>();
        QVERIFY(top && paper && layers);
        QVERIFY(!top->layersButtonRect().isEmpty());

        // Capas accesible desde PC.
        bar.toggleLayers();
        QVERIFY(layers->isVisible());
        bar.closeTransientPopovers();
        QVERIFY(!layers->isVisible());

        // Diseñador de papel en vivo accesible desde PC.
        emit top->paperRequested(top->paperButtonRect());
        QVERIFY(paper->isVisible());
        bar.closeOpenModal();
        QVERIFY(!paper->isVisible());

        // Modo enfoque funciona en PC.
        bar.setPresentationMode(true);
        QVERIFY(bar.presentationMode());
        QVERIFY(c.presentationMode());
        QVERIFY(!top->isVisible());
        bar.setPresentationMode(false);
        QVERIFY(!bar.presentationMode());
        QVERIFY(top->isVisible());
    }

    void phase1UndoThemeAndLayers() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(640, 480);
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setThemeId(ThemeId::PaperLight);
        c.show();
        QVERIFY(QTest::qWaitForWindowExposed(&c));

        // Dibujar un trazo y comprobar que setCustomBackground y setThemeId conservan Undo.
        c.setTool(ToolType::Pen);
        mouse(c, QEvent::MouseButtonPress, {100, 100});
        mouse(c, QEvent::MouseMove, {220, 100});
        mouse(c, QEvent::MouseButtonRelease, {220, 100});
        QVERIFY(c.canUndo());
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 1);

        c.setCustomBackground(QColor("#FEF3C7"));
        QVERIFY(c.canUndo());
        c.setThemeId(ThemeId::DarkBoard);
        QVERIFY(c.canUndo());
        c.undo();
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 0);
        c.redo();
        QCOMPARE(c.pageDataAt(0)->strokes.size(), 1);

        // setLayerOpacity marca sucio y soporta Undo.
        const QString baseLayer = c.activeLayerId();
        c.setThemeId(ThemeId::PaperLight);
        QVERIFY(c.setLayerOpacity(baseLayer, 0.45, false));
        QVERIFY(c.hasUnsavedChanges());
        QVERIFY(c.canUndo());
        QVERIFY(std::abs(c.currentLayers().first().opacity - 0.45) < 1e-3);
        c.undo();
        QVERIFY(std::abs(c.currentLayers().first().opacity - 1.0) < 1e-3);

        // setLayerLocked invalida caché estática y mantiene visible el objeto antes seleccionado.
        c.setTool(ToolType::Shape);
        c.setShapeKind(ShapeKind::Rectangle);
        c.setInkColor(QColor("#DC2626"));
        c.setStrokeSize(6.0);
        const QImage blank = frame(c);
        mouse(c, QEvent::MouseButtonPress, {180, 180});
        mouse(c, QEvent::MouseMove, {340, 280});
        mouse(c, QEvent::MouseButtonRelease, {340, 280});
        QCOMPARE(c.pageDataAt(0)->shapes.size(), 1);
        QVERIFY(c.hasSelectedShape());
        const QString lId = c.activeLayerId();
        QVERIFY(c.setLayerLocked(lId, true));
        QVERIFY(!c.hasSelection());
        const QImage afterLock = frame(c);
        int diffPx = 0;
        for (int y = 170; y <= 290; ++y)
            for (int x = 170; x <= 350; ++x)
                if (afterLock.pixel(x, y) != blank.pixel(x, y))
                    ++diffPx;
        QVERIFY2(diffPx > 200, "Selected shape vanished after locking layer");
    }

    void phase1DragGhostPartialLinksAndFlip() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.resize(700, 500);
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setThemeId(ThemeId::PaperLight);
        c.setBackgroundTemplate(BackgroundTemplate::Blank);
        c.setSmartGuidesEnabled(false);
        c.show();
        QVERIFY(QTest::qWaitForWindowExposed(&c));

        const QImage blank = frame(c);

        // Crear un rectángulo y arrastrarlo en un solo paso: no debe quedar fantasma en el borde inicial.
        c.setTool(ToolType::Shape);
        c.setShapeKind(ShapeKind::Rectangle);
        c.setInkColor(QColor("#2563EB"));
        c.setStrokeSize(5.0);
        mouse(c, QEvent::MouseButtonPress, {80, 80});
        mouse(c, QEvent::MouseMove, {180, 160});
        mouse(c, QEvent::MouseButtonRelease, {180, 160});
        QCOMPARE(c.pageDataAt(0)->shapes.size(), 1);

        c.setTool(ToolType::Select);
        mouse(c, QEvent::MouseButtonPress, {130, 80});
        mouse(c, QEvent::MouseMove, {330, 200});
        const QImage midDrag = frame(c);
        int ghostPx = 0;
        for (int y = 74; y <= 86; ++y)
            for (int x = 90; x <= 170; ++x)
                if (midDrag.pixel(x, y) != blank.pixel(x, y))
                    ++ghostPx;
        mouse(c, QEvent::MouseButtonRelease, {330, 200});
        QCOMPARE(ghostPx, 0);

        // Relleno de triángulo sobrevive a voltear horizontalmente (winding invertido).
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setThemeId(ThemeId::PaperLight);
        c.setBackgroundTemplate(BackgroundTemplate::Blank);
        ShapeItem tri;
        tri.id = QStringLiteral("tri_1");
        tri.kind = ShapeKind::Triangle;
        tri.closed = true;
        tri.size = 4.0;
        tri.color = QColor("#111827");
        tri.vertices = {{200, 100}, {320, 260}, {140, 260}};
        tri.bounds = computeShapeBounds(tri);
        auto shade = shadedRegionForShape(tri, QColor("#22C55E"), ShadePattern::Solid);
        QVERIFY(shade.has_value());
        PageData items;
        items.shapes = {tri, *shade};
        QVERIFY(c.placeItems(items, {230, 180}));
        c.selectAll();
        c.flipSelectionHorizontal();
        bool foundShade = false;
        for (const ShapeItem& s : c.pageDataAt(0)->shapes) {
            if (s.kind == ShapeKind::ShadedRegion) {
                foundShade = true;
                QVERIFY(s.shadeVisible);
                QVERIFY(!s.vertices.isEmpty());
            }
        }
        QVERIFY(foundShade);

        // Subcaso A: marca de congruencia rígida se dibuja en vivo durante LassoMove y sin doble traslación.
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setThemeId(ThemeId::PaperLight);
        c.setBackgroundTemplate(BackgroundTemplate::Blank);
        c.setSmartGuidesEnabled(false);
        ShapeItem ln;
        ln.id = QStringLiteral("ln_a");
        ln.kind = ShapeKind::Line;
        ln.size = 4.0;
        ln.color = QColor("#111827");
        ln.vertices = {{120, 150}, {280, 150}};
        ln.bounds = computeShapeBounds(ln);
        PageData rigidItems;
        rigidItems.shapes = {ln};
        QVERIFY(c.placeItems(rigidItems, {200, 150}));
        c.setInkColor(QColor("#DC2626"));
        c.stampCongruenceMarkAt(QPointF(200, 150), edgeMarkLabel(EdgeMarkKind::Tick1));
        QPointF markBefore;
        QString placedLnId;
        for (const ShapeItem& s : c.pageDataAt(0)->shapes) {
            if (isEdgeMark(s))
                markBefore = s.bounds.center();
            else if (s.kind == ShapeKind::Line)
                placedLnId = s.id;
        }
        QVERIFY(!markBefore.isNull());
        QVERIFY(!placedLnId.isEmpty());
        // Seleccionar solo la recta (sin la marca) usando lazo que cruza su extremo izquierdo.
        c.setTool(ToolType::Lasso);
        c.setLassoRectMode(true);
        mouse(c, QEvent::MouseButtonPress, {110, 130});
        mouse(c, QEvent::MouseMove, {160, 170});
        mouse(c, QEvent::MouseButtonRelease, {160, 170});
        QVERIFY(c.hasLassoSelection());
        const QPointF startA(140, 150);
        const QImage beforeDragA = frame(c);
        mouse(c, QEvent::MouseButtonPress, startA);
        mouse(c, QEvent::MouseMove, startA + QPointF(80, 0));
        const QImage midDragA = frame(c);
        auto redBounds = [](const QImage& img) {
            QRect r;
            for (int y = 0; y < img.height(); ++y)
                for (int x = 0; x < img.width(); ++x) {
                    const QColor col = img.pixelColor(x, y);
                    if (col.red() > 160 && col.green() < 100 && col.blue() < 100)
                        r |= QRect(x, y, 1, 1);
                }
            return r;
        };
        const QRect redBeforeRect = redBounds(beforeDragA);
        const QRect redMidRect = redBounds(midDragA);
        QVERIFY(!redBeforeRect.isEmpty());
        QVERIFY(!redMidRect.isEmpty());
        QCOMPARE(redMidRect.left(), redBeforeRect.left() + 80);
        QCOMPARE(redMidRect.right(), redBeforeRect.right() + 80);
        mouse(c, QEvent::MouseButtonRelease, startA + QPointF(80, 0));
        QPointF markAfter;
        for (const ShapeItem& s : c.pageDataAt(0)->shapes)
            if (isEdgeMark(s))
                markAfter = s.bounds.center();
        QVERIFY2(QLineF(markAfter - markBefore, QPointF(80, 0)).length() < 2.0,
                 qPrintable(QStringLiteral("mark jumped: %1,%2 -> %3,%4")
                                .arg(markBefore.x()).arg(markBefore.y())
                                .arg(markAfter.x()).arg(markAfter.y())));

        // Subcaso B: LassoMove con enlace parcial (ShadedRegion entre rectángulo y recta) se actualiza en vivo.
        c.newDocument();
        c.setPageFormat(PageFormat::Infinite);
        c.setViewport({0.0, 0.0, 1.0});
        c.setThemeId(ThemeId::PaperLight);
        c.setBackgroundTemplate(BackgroundTemplate::Blank);
        c.setSmartGuidesEnabled(false);
        ShapeItem box;
        box.id = QStringLiteral("box_1");
        box.kind = ShapeKind::Rectangle;
        box.closed = true;
        box.size = 4.0;
        box.vertices = {{100, 100}, {240, 220}};
        box.bounds = computeShapeBounds(box);
        ShapeItem divider;
        divider.id = QStringLiteral("div_1");
        divider.kind = ShapeKind::Line;
        divider.size = 4.0;
        divider.vertices = {{180, 80}, {180, 240}};
        divider.bounds = computeShapeBounds(divider);
        const auto partialShade = shadedRegionAt(QPointF(140, 160), {box, divider}, QColor("#F59E0B"), ShadePattern::Solid);
        QVERIFY(partialShade.has_value());
        QVERIFY(partialShade->shadeBoundary.size() >= 2);
        PageData pItems;
        pItems.shapes = {box, divider, *partialShade};
        QVERIFY(c.placeItems(pItems, {170, 160}));
        const auto boxNow = [&]() -> const ShapeItem* {
            for (const auto& s : c.pageDataAt(0)->shapes)
                if (s.kind == ShapeKind::Rectangle)
                    return &s;
            return nullptr;
        };
        const auto shadeNow = [&]() -> const ShapeItem* {
            for (const auto& s : c.pageDataAt(0)->shapes)
                if (s.kind == ShapeKind::ShadedRegion)
                    return &s;
            return nullptr;
        };
        QVERIFY(boxNow() && shadeNow());
        const QRectF boxBefore = boxNow()->bounds;
        const QRectF shadeBefore = shadeNow()->bounds;
        // Lazo solo sobre la esquina superior izquierda del rectángulo, sin tocar la recta divisoria (x=180) ni el centro del relleno.
        c.setTool(ToolType::Lasso);
        c.setLassoRectMode(true);
        mouse(c, QEvent::MouseButtonPress, {boxBefore.left() - 15.0, boxBefore.top() - 15.0});
        mouse(c, QEvent::MouseMove, {boxBefore.left() + 25.0, boxBefore.top() + 25.0});
        mouse(c, QEvent::MouseButtonRelease, {boxBefore.left() + 25.0, boxBefore.top() + 25.0});
        QVERIFY(c.hasLassoSelection());
        const QPointF startB(boxBefore.left() + 5.0, boxBefore.center().y());
        mouse(c, QEvent::MouseButtonPress, startB);
        mouse(c, QEvent::MouseMove, startB + QPointF(20, 0));
        const QRectF shadeDuring = shadeNow()->bounds;
        mouse(c, QEvent::MouseButtonRelease, startB + QPointF(20, 0));
        const QRectF boxAfter = boxNow()->bounds;
        QVERIFY2(std::abs(shadeDuring.left() - (shadeBefore.left() + 20.0)) < 2.0,
                 qPrintable(QStringLiteral("partial shade did not update live: %1 -> %2")
                                .arg(shadeBefore.left()).arg(shadeDuring.left())));
        QVERIFY2(std::abs(boxAfter.left() - (boxBefore.left() + 20.0)) < 1.0,
                 qPrintable(QStringLiteral("box double-translated: %1 -> %2")
                                .arg(boxBefore.left()).arg(boxAfter.left())));
    }

    void phase1PagesPopoverEditTagPrefillsTitle() {
        EditorPagesPopover pop;
        PageData p0;
        p0.title = QStringLiteral("Introducción");
        EditorPagesPopover::Source src;
        src.count = 1;
        src.current = 0;
        src.page = [&](int i) -> const PageData* { return i == 0 ? &p0 : nullptr; };
        pop.load(src, 420);
        pop.editTag(0);
        const auto edits = pop.findChildren<QLineEdit*>();
        const bool foundPrefilled = std::any_of(edits.cbegin(), edits.cend(), [](QLineEdit* e) {
            return e && e->text() == QStringLiteral("Introducción");
        });
        QVERIFY2(foundPrefilled, "editTag did not prefill existing page title");
    }

    void phase2PenDownDoesNotSpamStateChangedAndHighlighterReusesCache() {
        const ScopedTestPaths paths;
        CanvasWidget c;
        c.newDocument();
        c.resize(900, 640);
        c.show();
        c.setTool(ToolType::Pen);
        c.grab();

        QSignalSpy stateSpy(&c, &CanvasWidget::stateChanged);
        mouse(c, QEvent::MouseButtonPress, {120, 160});
        QCOMPARE(stateSpy.count(), 0);
        mouse(c, QEvent::MouseMove, {260, 160});
        mouse(c, QEvent::MouseButtonRelease, {260, 160});
        c.grab();

        stateSpy.clear();
        mouse(c, QEvent::MouseButtonPress, {120, 220});
        QCOMPARE(stateSpy.count(), 0);
        mouse(c, QEvent::MouseMove, {260, 220});
        mouse(c, QEvent::MouseButtonRelease, {260, 220});
        c.grab();

        // Dos trazos de resaltador detrás de la tinta: el 2º reutiliza m_hlBackground/m_hlInk sin reconstruir.
        c.setTool(ToolType::Highlighter);
        c.setHighlighterDrawBehindInk(true);
        c.grab();
        mouse(c, QEvent::MouseButtonPress, {120, 300});
        mouse(c, QEvent::MouseMove, {280, 300});
        c.grab();
        mouse(c, QEvent::MouseButtonRelease, {280, 300});
        const QImage afterFirst = c.grab().toImage();
        const quint64 rebuildsAfterFirst = c.staticCacheRebuilds();

        mouse(c, QEvent::MouseButtonPress, {120, 380});
        mouse(c, QEvent::MouseMove, {280, 380});
        c.grab();
        mouse(c, QEvent::MouseButtonRelease, {280, 380});
        const QImage afterSecond = c.grab().toImage();
        QCOMPARE(c.staticCacheRebuilds(), rebuildsAfterFirst);
        QVERIFY2(afterFirst != afterSecond, "El segundo trazo de resaltador debe verse en pantalla");

        // Las capas separadas no deben forzar una reconstrucción al empezar a alejar.
        c.beginPinch();
        c.pinchViewport(0.25, {}, {450, 320});
        frame(c);
        QCOMPARE(c.staticCacheRebuilds(), rebuildsAfterFirst);
        c.endPinch();
        const QImage settled = frame(c);
        QCOMPARE(c.staticCacheRebuilds(), rebuildsAfterFirst + 1);
        QCOMPARE_LE(maxDifference(settled, fullFrame(c)), 2);
    }

    void phase2UserTemplatesBoundedCacheAndOpenSessionRetention() {
        const ScopedTestPaths paths;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto addAndRemove = [&](int idx) -> std::optional<BackgroundTemplate> {
            const QString pngPath = QDir(dir.path()).filePath(QStringLiteral("tpl_%1.png").arg(idx));
            QImage img(2000, 1000, QImage::Format_ARGB32_Premultiplied);
            img.fill(QColor(idx * 23 % 256, (idx * 67 + 40) % 256, (idx * 113 + 90) % 256));
            if (!img.save(pngPath))
                return std::nullopt;
            const auto tpl = addUserTemplate(pngPath);
            if (!tpl || userTemplateImage(*tpl).isNull())
                return std::nullopt;
            if (!removeUserTemplate(*tpl))
                return std::nullopt;
            return tpl;
        };

        const auto first = addAndRemove(0);
        QVERIFY(first.has_value());
        QVERIFY(userTemplates().isEmpty());
        QVERIFY(!userTemplateImage(*first).isNull());

        std::optional<BackgroundTemplate> last;
        for (int i = 1; i <= 9; ++i) {
            last = addAndRemove(i);
            QVERIFY(last.has_value());
        }
        QVERIFY(!userTemplateImage(*last).isNull());
        QVERIFY(userTemplateImage(*first).isNull());
    }

    void preparingStepsDimsNonAnimatedItems() {
        CanvasWidget canvas;
        canvas.resize(600, 400);
        NotebookSession session;
        session.pageFormat = PageFormat::Infinite;
        PageData page;
        page.id = QStringLiteral("page-steps-dim");
        page.background = BackgroundTemplate::Blank;
        auto makeBar = [](const QString& id, double y, int step) {
            Stroke s;
            s.id = id;
            s.tool = ToolType::Pen;
            s.color = QColor(15, 15, 15);
            s.size = 18.0;
            s.step = step;
            s.points = {{120, y, 0.9, 0}, {240, y, 0.9, 20}};
            s.bounds = computeBounds(s.points, 20.0);
            return s;
        };
        page.strokes.append(makeBar(QStringLiteral("fixed-bar"), 120.0, 0));
        page.strokes.append(makeBar(QStringLiteral("step-bar"), 260.0, 1));
        session.pages.append(page);

        canvas.importSession(session);
        canvas.setViewport({0, 0, 1.0});
        canvas.setThemeId(ThemeId::PaperLight);
        const QImage before = canvas.grab().toImage();
        const quint64 rebuildsBefore = canvas.staticCacheRebuilds();
        const int fixedDarkBefore = qGray(before.pixel(180, 120));
        const int stepDarkBefore = qGray(before.pixel(180, 260));
        QVERIFY(fixedDarkBefore < 80);
        QVERIFY(stepDarkBefore < 80);

        canvas.setPreparingSteps(true);
        const QImage after = canvas.grab().toImage();
        QVERIFY(canvas.staticCacheRebuilds() > rebuildsBefore);
        const int fixedDarkAfter = qGray(after.pixel(180, 120));
        const int stepDarkAfter = qGray(after.pixel(180, 260));
        // step == 0 queda claramente más claro (atenuado al 25%) que step == 1.
        QVERIFY2(fixedDarkAfter > stepDarkAfter + 80,
                 qPrintable(QStringLiteral("fixed=%1 step=%2").arg(fixedDarkAfter).arg(stepDarkAfter)));
    }

    void undoImageRoundedAndShapeEndingDoNotCorruptSnapshot() {
        CanvasWidget canvas;
        canvas.resize(600, 400);
        NotebookSession session;
        session.pageFormat = PageFormat::Infinite;
        PageData page;
        page.id = QStringLiteral("page-cow-undo");

        ImageItem img;
        img.id = QStringLiteral("img-cow-1");
        img.rect = QRectF(50, 50, 120, 80);
        img.image = QImage(40, 30, QImage::Format_ARGB32_Premultiplied);
        img.image.fill(Qt::red);
        img.rounded = false;
        page.images.append(img);

        ShapeItem line;
        line.id = QStringLiteral("line-cow-1");
        line.kind = ShapeKind::Line;
        line.vertices = {QPointF(240, 80), QPointF(420, 80)};
        line.size = 3.0;
        line.lineEnding = LineEnding::None;
        line.bounds = computeShapeBounds(line);
        page.shapes.append(line);

        session.pages.append(page);
        canvas.importSession(session);
        canvas.setViewport({0, 0, 1.0});
        canvas.setTool(ToolType::Select);

        // 1) toggleSelectedImageRounded no debe corromper el snapshot del Historial (Qt COW).
        QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(110, 90));
        QVERIFY(canvas.hasSelectedImage());
        canvas.toggleSelectedImageRounded();
        QVERIFY(canvas.pageDataAt(0)->images.first().rounded);
        canvas.undo();
        QVERIFY(!canvas.pageDataAt(0)->images.first().rounded);
        canvas.redo();
        QVERIFY(canvas.pageDataAt(0)->images.first().rounded);

        // 2) setSelectedLineEnding no debe corromper el snapshot del Historial (Qt COW).
        QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, QPoint(330, 80));
        QVERIFY(canvas.hasSelectedShape());
        canvas.setSelectedLineEnding(LineEnding::Arrow, false);
        QCOMPARE(canvas.pageDataAt(0)->shapes.first().lineEnding, LineEnding::Arrow);
        canvas.undo();
        QCOMPARE(canvas.pageDataAt(0)->shapes.first().lineEnding, LineEnding::None);
        canvas.redo();
        QCOMPARE(canvas.pageDataAt(0)->shapes.first().lineEnding, LineEnding::Arrow);
    }

    void undoLayerEditsDoNotCorruptSnapshot() {
        CanvasWidget canvas;
        canvas.resize(600, 400);
        const QString layer2 = canvas.addLayer(QStringLiteral("Capa 2"));
        QCOMPARE(canvas.currentLayers().size(), 2);

        const auto layerById = [&](const QString& id) -> PageLayer {
            for (const PageLayer& l : canvas.currentLayers()) {
                if (l.id == id)
                    return l;
            }
            return {};
        };

        QVERIFY(canvas.renameLayer(layer2, QStringLiteral("Apuntes")));
        QCOMPARE(layerById(layer2).name, QStringLiteral("Apuntes"));
        canvas.undo();
        QCOMPARE(layerById(layer2).name, QStringLiteral("Capa 2"));
        canvas.redo();
        QCOMPARE(layerById(layer2).name, QStringLiteral("Apuntes"));

        QVERIFY(canvas.setLayerVisible(layer2, false));
        QVERIFY(!layerById(layer2).visible);
        canvas.undo();
        QVERIFY(layerById(layer2).visible);

        QVERIFY(canvas.setLayerLocked(layer2, true));
        QVERIFY(layerById(layer2).locked);
        canvas.undo();
        QVERIFY(!layerById(layer2).locked);

        QVERIFY(canvas.setLayerOpacity(layer2, 0.35, true));
        QVERIFY(canvas.setLayerOpacity(layer2, 0.35, false));
        QVERIFY(std::abs(layerById(layer2).opacity - 0.35) < 1e-3);
        canvas.undo();
        QVERIFY(std::abs(layerById(layer2).opacity - 1.0) < 1e-3);
        canvas.redo();
        QVERIFY(std::abs(layerById(layer2).opacity - 0.35) < 1e-3);
    }

    void undoTextDoubleClickResetWrapWidth() {
        const ScopedTestPaths paths;
        CanvasWidget canvas;
        canvas.resize(600, 400);
        NotebookSession session;
        session.pages.append(PageData{});
        TextItem t;
        t.id = freshId();
        t.text = QStringLiteral("Texto de prueba con ancho fijo");
        t.pos = QPointF(100, 100);
        t.fontSize = 20.0;
        t.wrapWidth = 180.0;
        t.bounds = computeTextWorldBounds(t);
        session.pages[0].texts.append(t);
        canvas.importSession(session);
        canvas.setViewport({0, 0, 1.0});
        canvas.setTool(ToolType::Select);

        const QRectF b = canvas.pageDataAt(0)->texts.first().bounds;
        QTest::mouseClick(&canvas, Qt::LeftButton, Qt::NoModifier, b.center().toPoint());
        QVERIFY(canvas.hasSelectedText());

        const QPoint rightHandle(int(std::lround(b.right())), int(std::lround(b.center().y())));
        QMouseEvent dbl(QEvent::MouseButtonDblClick, QPointF(rightHandle), QPointF(rightHandle),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&canvas, &dbl);

        QCOMPARE(canvas.pageDataAt(0)->texts.first().wrapWidth, 0.0);
        canvas.undo();
        QCOMPARE(canvas.pageDataAt(0)->texts.first().wrapWidth, 180.0);
        canvas.redo();
        QCOMPARE(canvas.pageDataAt(0)->texts.first().wrapWidth, 0.0);
    }

    void ocrWorkerPoolRunsWithoutDetachedThreads() {
        std::atomic<bool> ran{false};
        ocrWorkerPool().start([&ran] { ran.store(true, std::memory_order_release); });
        QVERIFY(ocrWorkerPool().waitForDone(3000));
        QVERIFY(ran.load(std::memory_order_acquire));
    }

    void animatedPlayerTeardownAndUndoStaySafe() {
        const ScopedTestPaths paths;
        // Minimal valid 1x1 GIF89a image.
        const QByteArray tinyGif = QByteArray::fromHex(
            "47494638396101000100800000ffffff00000021f90401000000002c00000000010001000002024401003b");
        {
            CanvasWidget canvas;
            canvas.resize(400, 300);
            NotebookSession session;
            session.pages.append(PageData{});
            ImageItem img;
            img.id = freshId();
            img.rect = QRectF(40, 40, 64, 64);
            img.image = QImage(16, 16, QImage::Format_ARGB32_Premultiplied);
            img.image.fill(Qt::blue);
            img.animatedBytes = tinyGif;
            session.pages[0].images.append(img);
            canvas.importSession(session);
            canvas.repaint();
            QCoreApplication::processEvents();

            const QString layer2 = canvas.addLayer(QStringLiteral("Capa GIF"));
            QCOMPARE(canvas.currentLayers().size(), 2);
            QVERIFY(!layer2.isEmpty());
            canvas.undo();
            QCOMPARE(canvas.currentLayers().size(), 1);
            canvas.redo();
            QCOMPARE(canvas.currentLayers().size(), 2);
            QCoreApplication::processEvents();
        }
    }
};

QTEST_MAIN(TestCanvasPaint)
#include "test_canvas_paint.moc"
