#include "TestHelpers.h"

#include "core/Types.h"
#include "core/Utils.h"
#include "engine/AudioNotesStore.h"
#include "engine/DocumentSerializer.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/NotebookDocument.h"
#include "engine/PdfEngine.h"
#include "engine/PdfImport.h"
#include "engine/PdfKeeper.h"
#include "engine/PdfPageCache.h"
#include "engine/PageBackdrop.h"
#include "engine/StickerLibrary.h"
#include "engine/SealLibrary.h"

#include <QBuffer>
#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
#include <QImageWriter>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPdfDocument>
#include <QPdfWriter>
#include <QPixmap>
#include <QPolygonF>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>
#include <limits>
#include <thread>
#include <vector>

using namespace finily;
using finily::test::ScopedTestPaths;
using finily::test::makeLineStroke;
using finily::test::makeShape;
using finily::test::makeText;

static int undoEverything(NotebookDocument& doc) {
    int count = 0;
    while (doc.canUndo() && doc.undo().applied)
        ++count;
    return count;
}

class TestDocumentAndPdf : public QObject {
    Q_OBJECT

private slots:
    // Un Finily anterior ve la hoja de tableta como una Legal donde cabe todo, no como pizarra sin fin.
    void tabletSheetsOpenInOlderVersions() {
        const ScopedTestPaths paths;
        for (const auto& [format, older] : {std::pair{PageFormat::Tablet, PageFormat::LegalLandscape},
                                            std::pair{PageFormat::TabletPortrait, PageFormat::Legal},
                                            std::pair{PageFormat::A4, PageFormat::A4}}) {
            const QString path = paths.path(QStringLiteral("hoja%1.finily").arg(int(format)));
            NotebookDocument doc;
            doc.resetNew();
            doc.setPageFormat(format);
            QVERIFY(doc.saveToFile(path, {}));
            const QJsonObject root = loadDocumentFromFile(path);
            QCOMPARE(root.value("pageFormat").toInt(), int(older));
            QVERIFY(sheetRectForPageFormat(older).contains(sheetRectForPageFormat(format)));
            NotebookDocument again;
            QVERIFY(again.loadFromFile(path));
            QCOMPARE(again.pageFormat(), format);
            QCOMPARE(storedPageFormat(QJsonObject{{"pageFormat", int(format)}}), format); // los de la prueba 3
            QCOMPARE(storedPageFormat(QJsonObject{{"pageFormat", int(older)}, {"pageFormatExact", 99}}), older); // de uno más nuevo
        }
    }

    // Vista dividida: el lienzo va de un documento a otro y cada uno conserva lo suyo, también Deshacer.
    void historyTravelsWithItsOwnDocument() {
        QTemporaryDir dir;
        const auto add = [](NotebookDocument& doc, const QString& id, double x) {
            Stroke s;
            s.id = id;
            s.points = {{x, 1.0, 0.5}, {x + 9.0, 7.0, 0.8}};
            doc.appendStrokeWithUndo(s);
        };
        const auto ids = [](const NotebookDocument& doc) {
            QStringList out;
            for (int p = 0; p < doc.pageCount(); ++p)
                for (const Stroke& s : doc.page(p).strokes)
                    out << QStringLiteral("%1:%2:%3").arg(p).arg(s.id).arg(s.points.first().x);
            return out;
        };
        NotebookDocument canvas;
        NotebookSession b;
        b.pages = {PageData{}, PageData{}};
        b.currentPageIndex = 1;
        b.filePath = dir.filePath("b.finily");

        canvas.setFilePath(dir.filePath("a.finily"));
        add(canvas, "a1", 1);
        add(canvas, "a2", 2);
        canvas.insertPages(1, {PageData{}});
        add(canvas, "a3", 3);
        QVERIFY(canvas.undo().applied); // a3 queda para Rehacer
        const QStringList aNow = ids(canvas);
        const auto job = canvas.prepareAutosave({}, std::nullopt, false); // un guardado de A que acaba tarde
        NotebookSession a = canvas.leaveSession();
        QVERIFY(a.history && a.dirty);
        QVERIFY(!canvas.canUndo() && !canvas.canRedo());

        canvas.importSession(b);
        QVERIFY(!canvas.canUndo() && !canvas.canRedo() && !canvas.isDirty());
        add(canvas, "b1", 11);
        BackgroundSave::apply(canvas, job, false, true);
        QVERIFY2(canvas.isDirty(), "el guardado de A no puede dar por guardado B");
        add(canvas, "b2", 12);
        const QStringList bNow = ids(canvas);
        b = canvas.leaveSession();

        canvas.importSession(a);
        QCOMPARE(ids(canvas), aNow);
        QVERIFY(canvas.isDirty() && canvas.filePath().endsWith("a.finily"));
        BackgroundSave::apply(canvas, job, false, true);
        QVERIFY2(canvas.isDirty(), "ese guardado es de antes del traslado");
        QVERIFY(!a.history || canvas.canUndo()); // el historial se mudó, no se copió
        QVERIFY(canvas.redo().applied);
        QCOMPARE(ids(canvas), QStringList(aNow) << "1:a3:3");
        for (int i = 0; i < 4; ++i)
            QVERIFY(canvas.undo().applied);
        QVERIFY(!canvas.canUndo());
        QCOMPARE(ids(canvas), QStringList());
        QCOMPARE(canvas.pageCount(), 1);
        for (int i = 0; i < 4; ++i)
            QVERIFY(canvas.redo().applied);
        QCOMPARE(ids(canvas), QStringList(aNow) << "1:a3:3");
        a = canvas.leaveSession();

        canvas.importSession(b);
        QCOMPARE(ids(canvas), bNow);
        QVERIFY(canvas.undo().applied);
        QVERIFY(canvas.undo().applied);
        QVERIFY2(!canvas.canUndo(), "en B no queda nada de A por deshacer");
        QCOMPARE(ids(canvas), QStringList());
        QCOMPARE(canvas.pageCount(), 2);
        QVERIFY(canvas.redo().applied);
        QVERIFY(canvas.redo().applied);
        QCOMPARE(ids(canvas), bNow);

        // Lo que llega al disco es lo de cada uno, sin historial.
        QVERIFY(canvas.saveToFile(canvas.filePath(), {}));
        canvas.importSession(a);
        QVERIFY(canvas.saveToFile(canvas.filePath(), {}));
        NotebookDocument again;
        QVERIFY(again.loadFromFile(dir.filePath("a.finily")));
        QCOMPARE(ids(again), QStringList(aNow) << "1:a3:3");
        QVERIFY(again.loadFromFile(dir.filePath("b.finily")));
        QCOMPARE(ids(again), bNow);
    }
    void documentSerializerRoundTrip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath("roundtrip.finily");

        PageData page;
        Stroke s;
        s.id = "st1";
        s.tool = ToolType::Pen;
        s.tipStyle = 3; // Tiza
        s.pressureSensitivity = 0.8;
        s.opacity = 0.9;
        s.color = QColor("#fde047");
        s.size = 4.5;
        s.points = {{10, 20, 0.6, 1, 0, 0}, {40, 25, 0.8, 20, 0, 0}};
        page.strokes.push_back(s);

        ShapeItem tri;
        tri.id = "tri1";
        tri.kind = ShapeKind::Triangle;
        tri.size = 2.0;
        tri.vertices = {{0, 0}, {100, 0}, {50, 80}};
        tri.closed = true;
        tri.bounds = computeShapeBounds(tri);

        auto regionOpt = shadedRegionForShape(tri, QColor("#38bdf8"), ShadePattern::Diagonal);
        QVERIFY(regionOpt.has_value());
        ShapeItem region = *regionOpt;
        region.id = "reg1";
        region.shadeLayer = 1;
        page.shapes.push_back(region);

        const QJsonObject settings = documentSettings(
            ShapeKind::Triangle, true, true, false, PressureProfile::Normal, ThemeId::DarkBoard,
            BackgroundTemplate::Dots, Viewport{}, PageFormat::Infinite);
        QVERIFY(serializeDocumentToFile(filePath, {page}, 0, settings));

        const QJsonObject loaded = loadDocumentFromFile(filePath);
        QVERIFY(!loaded.isEmpty());
        const auto pagesArray = loaded.value("pages").toArray();
        QCOMPARE(pagesArray.size(), 1);
        const PageData restored = deserializePage(pagesArray.at(0).toObject());

        QCOMPARE(restored.strokes.size(), 1);
        QCOMPARE(restored.strokes[0].tipStyle, 3);
        QVERIFY(std::abs(restored.strokes[0].pressureSensitivity - 0.8) < 1e-6);
        QVERIFY(std::abs(restored.strokes[0].opacity - 0.9) < 1e-6);

        QCOMPARE(restored.shapes.size(), 1);
        QCOMPARE(restored.shapes[0].shadePattern, ShadePattern::Diagonal);
        QCOMPARE(restored.shapes[0].shadeLayer, 1);
    }

    void documentSerializerNewFileDoesNotOverwriteExisting() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath("cuaderno.finily");

        const QJsonObject settings = documentSettings(
            ShapeKind::Triangle, true, true, false, PressureProfile::Normal, ThemeId::DarkBoard,
            BackgroundTemplate::Dots, Viewport{}, PageFormat::Infinite);
        auto textAt = [](const QString& id, QPointF pos, const QString& text,
                         QColor color, double size, QRectF bounds) {
            TextItem item;
            item.id = id;
            item.pos = pos;
            item.text = text;
            item.color = color;
            item.fontSize = size;
            item.bounds = bounds;
            item.isLatex = false;
            return item;
        };
        PageData page1;
        page1.texts.push_back(textAt(QStringLiteral("t1"), QPointF(10, 10), QStringLiteral("Primero"),
                                     QColor("#ffffff"), 16.0, QRectF(10, 10, 50, 20)));
        QVERIFY(serializeDocumentToFile(filePath, {page1}, 0, settings, true));

        PageData page2;
        page2.texts.push_back(textAt(QStringLiteral("t2"), QPointF(20, 20), QStringLiteral("Segundo"),
                                     QColor("#ffffff"), 16.0, QRectF(20, 20, 50, 20)));
        QVERIFY(!serializeDocumentToFile(filePath, {page2}, 0, settings, true));

        const QJsonObject loaded = loadDocumentFromFile(filePath);
        const PageData restored = deserializePage(loaded.value("pages").toArray().at(0).toObject());
        QCOMPARE(restored.texts.size(), 1);
        QCOMPARE(restored.texts[0].text, QStringLiteral("Primero"));
    }

    void newBackgroundTemplatesRenderAndSerializeRoundTrip() {
        const ThemeConfig theme = getThemeConfig(ThemeId::PaperLight);
        const QVector<BackgroundTemplate> newTpls = {
            BackgroundTemplate::Engineering,
            BackgroundTemplate::Isometric,
            BackgroundTemplate::Cornell,
            BackgroundTemplate::TwoColumn,
            BackgroundTemplate::School,
            BackgroundTemplate::Schedule,
            BackgroundTemplate::WeekPlan,
            BackgroundTemplate::CornellNotes,
            BackgroundTemplate::ClassBoard,
            BackgroundTemplate::TodoList,
            BackgroundTemplate::Flashcards,
        };
        for (BackgroundTemplate tpl : newTpls) {
            QImage img(800, 600, QImage::Format_ARGB32);
            img.fill(Qt::white);
            {
                QPainter p(&img);
                drawBackgroundTemplate(p, tpl, theme, Viewport{0, 0, 1.0}, QRectF(0, 0, 800, 600), 1.0);
            }
            bool anyDrawn = false;
            for (int y = 0; y < img.height() && !anyDrawn; y += 2) {
                const QRgb* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
                for (int x = 0; x < img.width(); x += 2) {
                    if (row[x] != qRgb(255, 255, 255)) {
                        anyDrawn = true;
                        break;
                    }
                }
            }
            QVERIFY(anyDrawn);
        }

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("templates_test.finily"));
        PageData p0;
        p0.background = BackgroundTemplate::Cornell;
        PageData p1;
        p1.background = BackgroundTemplate::Isometric;
        PageData p2;
        p2.background = BackgroundTemplate::Flashcards;
        const QJsonObject settings = documentSettings(
            ShapeKind::Line, true, true, false, PressureProfile::Light, ThemeId::DarkBoard,
            BackgroundTemplate::Engineering, Viewport{}, PageFormat::A4);
        QVERIFY(serializeDocumentToFile(filePath, {p0, p1, p2}, 0, settings, true));
        const QJsonObject loadedRoot = loadDocumentFromFile(filePath);
        QVERIFY(!loadedRoot.isEmpty());
        QCOMPARE(loadedRoot.value("template").toInt(), int(BackgroundTemplate::Engineering));

        const QJsonArray pages = loadedRoot.value("pages").toArray();
        QCOMPARE(pages.size(), 3);
        const PageData dp0 = deserializePage(pages[0].toObject());
        const PageData dp1 = deserializePage(pages[1].toObject());
        QVERIFY(dp0.background.has_value());
        QCOMPARE(*dp0.background, BackgroundTemplate::Cornell);
        QVERIFY(dp1.background.has_value());
        QCOMPARE(*dp1.background, BackgroundTemplate::Isometric);
        const PageData dp2 = deserializePage(pages[2].toObject());
        QVERIFY(dp2.background.has_value());
        QCOMPARE(*dp2.background, BackgroundTemplate::Flashcards);
    }

    void physicsSpringAndCourseStickersInstantiateCleanly() {
        ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        ShapeItem spring;
        spring.id = QStringLiteral("spr1");
        spring.kind = ShapeKind::Line;
        spring.size = 2.4;
        spring.label = QStringLiteral("physics:spring");
        spring.vertices = {QPointF(0, 100), QPointF(180, 100)};
        spring.bounds = computeShapeBounds(spring);
        // Las espiras deben sobresalir verticalmente respecto al eje
        QVERIFY(spring.bounds.height() > spring.size * 4.0);
        // Hit-test sobre la parte superior de una espira
        QVERIFY(hitTestShape(spring, QPointF(90, 108), 8.0));

        QVector<StickerTemplate> all = allStickerTemplates();
        all.removeIf([](const StickerTemplate& tpl) { return tpl.isCustom; });
        const ThemeConfig theme = getThemeConfig(ThemeId::DarkBoard);
        QCOMPARE(all.size(), 6); // los de Física; los demás dibujos esperan en la Tienda
        for (const auto& tpl : all) {
            const InstantiatedSticker inst = instantiateSticker(tpl, QPointF(0, 0), theme, StickerStyle::CleanWithTitle, 1.0);
            QVERIFY(!inst.shapes.isEmpty());
            QVERIFY(!renderStickerThumbnail(tpl, QSize(160, 74), theme, StickerStyle::DiagramOnly).isNull());
        }
    }

    void scaledStickerKeepsAngleArcProportion() {
        const auto tpl = findStickerTemplate(QStringLiteral("phys_inclined_plane"));
        QVERIFY(tpl.has_value());
        const ThemeConfig theme = getThemeConfig(ThemeId::DarkBoard);
        InstantiatedSticker inst =
            instantiateSticker(*tpl, QPointF(0, 0), theme, StickerStyle::DiagramOnly, 1.0);
        QVector<Stroke> strokes;
        QSet<QString> ids;
        for (const auto& sh : inst.shapes)
            ids.insert(sh.id);
        const QVector<ShapeItem> original = inst.shapes;
        auto armOf = [](const QVector<ShapeItem>& shapes) {
            for (const auto& sh : shapes)
                if (sh.kind == ShapeKind::AngleMarker && sh.vertices.size() == 3)
                    return QLineF(sh.vertices[0], sh.vertices[1]).length();
            return 0.0;
        };
        const double before = armOf(original);
        QVERIFY(before > 0.0);
        scaleSelection(strokes, inst.shapes, {}, ids, QPointF(0, 0), 3.0, 3.0, nullptr, nullptr);
        updateShapeLinks(inst.shapes, original, ids);
        QVERIFY2(armOf(inst.shapes) > before * 2.0, "el arco del ángulo debe escalar junto con la figura");
    }

    void sealsFitTheirFrame() {
        const ThemeConfig dark = getThemeConfig(ThemeId::DarkBoard);
        const ThemeConfig light = getThemeConfig(ThemeId::PaperCream);
        QVERIFY(sealPresets().size() >= 9);
        for (const ThemeConfig& theme : {dark, light}) {
            const InstantiatedSticker inst =
                instantiateSeal(QStringLiteral("Ejercicio"), QColor("#c2452d"), QPointF(100, 100), theme, 1.0);
            QCOMPARE(inst.texts.size(), 1);
            QCOMPARE(inst.shapes.size(), 1);
            QCOMPARE(inst.texts[0].groupId, inst.groupId);
            QCOMPARE(inst.shapes[0].groupId, inst.groupId);
            // El texto queda centrado en el punto de inserción.
            QVERIFY(qAbs(inst.texts[0].bounds.center().x() - 100.0) < 2.0);
            QVERIFY(!renderSealThumbnail(QStringLiteral("Ejercicio"), QColor("#c2452d"), QSize(120, 40), theme).isNull());
        }
        // Los sellos oscuros se aclaran sobre fondo oscuro.
        const auto onDark = instantiateSeal(QStringLiteral("X"), QColor("#1f5fa6"),
                                            QPointF(), dark);
        QVERIFY(onDark.texts[0].color.lightness() > QColor("#1f5fa6").lightness());
    }

    void notebookDocumentAddDeleteReorderPages() {
        auto makeTaggedPage = [](const QString& tag) {
            PageData page;
            page.texts.push_back(makeText(QPointF(10.0, 10.0), tag));
            return page;
        };

        NotebookDocument doc;
        doc.texts().push_back(makeText(QPointF(10.0, 10.0), QStringLiteral("P0")));

        QVERIFY(doc.insertPages(1, {makeTaggedPage(QStringLiteral("P1")),
                                    makeTaggedPage(QStringLiteral("P2"))}));
        QCOMPARE(doc.pageCount(), 3);
        QCOMPARE(doc.currentPageIndex(), 1);
        QCOMPARE(doc.page(0).texts[0].text, QStringLiteral("P0"));
        QCOMPARE(doc.page(1).texts[0].text, QStringLiteral("P1"));
        QCOMPARE(doc.page(2).texts[0].text, QStringLiteral("P2"));

        // Move P2 (index 2) to the front (destination 0).
        QVERIFY(doc.movePages({2}, 0));
        QCOMPARE(doc.currentPageIndex(), 0);
        QCOMPARE(doc.page(0).texts[0].text, QStringLiteral("P2"));
        QCOMPARE(doc.page(1).texts[0].text, QStringLiteral("P0"));
        QCOMPARE(doc.page(2).texts[0].text, QStringLiteral("P1"));

        // Move P2 (index 0) to the end (destination 3 -> target 2).
        QVERIFY(doc.movePages({0}, 3));
        QCOMPARE(doc.currentPageIndex(), 2);
        QCOMPARE(doc.page(0).texts[0].text, QStringLiteral("P0"));
        QCOMPARE(doc.page(1).texts[0].text, QStringLiteral("P1"));
        QCOMPARE(doc.page(2).texts[0].text, QStringLiteral("P2"));

        // Delete middle page while current is last -> current clamps cleanly to index 1.
        QVERIFY(doc.deletePages({1}));
        QCOMPARE(doc.pageCount(), 2);
        QCOMPARE(doc.currentPageIndex(), 1);
        QCOMPARE(doc.page(0).texts[0].text, QStringLiteral("P0"));
        QCOMPARE(doc.page(1).texts[0].text, QStringLiteral("P2"));

        // Deleting all pages restores one blank page with fallback viewport.
        const Viewport fallback{12.0, -34.0, 1.5};
        QVERIFY(doc.deletePages({0, 1}, fallback));
        QCOMPARE(doc.pageCount(), 1);
        QCOMPARE(doc.currentPageIndex(), 0);
        QVERIFY(doc.currentPage().texts.isEmpty());
        QCOMPARE(doc.viewport().zoom, 1.5);
        QCOMPARE(doc.viewport().x, 12.0);
        QCOMPARE(doc.viewport().y, -34.0);
    }

    void notebookDocumentStructuralUndoTruncatesStalePrefix() {
        NotebookDocument doc;
        PageData p1;
        p1.strokes.push_back(makeLineStroke(QPointF(0, 0), QPointF(20, 0)));
        PageData p2;
        p2.strokes.push_back(makeLineStroke(QPointF(0, 10), QPointF(20, 10)));
        QVERIFY(doc.insertPages(1, {p1, p2}));
        QCOMPARE(doc.pageCount(), 3);

        // Create a single-page undo snapshot tied to page index 2.
        QVERIFY(doc.goToPage(2));
        const DocumentSnapshot beforeEdit = doc.currentSnapshot();
        doc.texts().push_back(makeText(QPointF(5.0, 5.0), QStringLiteral("OnPage2")));
        doc.pushUndoSnapshot(beforeEdit);

        // Shrink back to 1 page, then exceed kMaxFullPageHistoryEntries (12) so prefix
        // truncation drops the evicted structural snapshot and the older pageIndex=2 entry.
        QVERIFY(doc.deletePages({1, 2}));
        QCOMPARE(doc.pageCount(), 1);
        for (int i = 0; i < 14; ++i) {
            PageData extra;
            extra.texts.push_back(makeText(QPointF(0.0, double(i)), QString::number(i)));
            QVERIFY(doc.insertPages(1, {extra}));
            QVERIFY(doc.deletePages({1}));
            doc.pushPageHistory();
        }

        int undoCount = 0;
        while (doc.canUndo()) {
            const auto res = doc.undo();
            QVERIFY(res.applied);
            QVERIFY(doc.currentPageIndex() >= 0);
            QVERIFY(doc.currentPageIndex() < doc.pageCount());
            QCOMPARE(res.pageIndex, doc.currentPageIndex());
            ++undoCount;
            QVERIFY(undoCount <= 50);
        }
        QVERIFY(undoCount > 0);
        QVERIFY(undoCount <= 12);

        while (doc.canRedo()) {
            const auto res = doc.redo();
            QVERIFY(res.applied);
            QVERIFY(doc.currentPageIndex() >= 0);
            QVERIFY(doc.currentPageIndex() < doc.pageCount());
        }
    }

    void notebookDocumentAutosaveSessionEpochAndRestore() {
        ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        const QString nbPath = paths.path(QStringLiteral("notebooks/session.finily"));
        NotebookDocument::DocumentToolSettings ts;
        ts.shapeKind = ShapeKind::Rectangle;
        ts.holdToShapeEnabled = false;
        ts.smartGuidesEnabled = true;
        ts.swapPenButtons = true;
        ts.pressureProfile = PressureProfile::Firm;

        NotebookDocument doc;
        QVERIFY(doc.createNotebook(nbPath, ThemeId::GreenBoard, BackgroundTemplate::Cornell,
                                   PageFormat::A4, Viewport{10.0, 20.0, 1.25}, ts));
        const uint64_t epochAfterOpen = doc.sessionEpoch();
        QCOMPARE(doc.filePath(), nbPath);
        QVERIFY(!doc.isDirty());

        doc.strokes().push_back(makeLineStroke(QPointF(0, 0), QPointF(100, 50)));
        doc.markDirty();
        QVERIFY(doc.isDirty());

        const NotebookDocument::AutosaveJob job = doc.prepareAutosave(ts, std::nullopt, true);
        QCOMPARE(job.autosaveFile, autosavePath());
        QCOMPARE(job.notebookFile, nbPath);
        QVERIFY(job.writeNotebook);
        QCOMPARE(job.sessionEpoch, epochAfterOpen);
        QCOMPARE(job.revision, doc.revision());
        QVERIFY(!job.sessionDirty);
        QVERIFY(!job.coverThumb.isNull());

        QVERIFY(NotebookDocument::executeAutosaveJob(job));
        QVERIFY(QFileInfo::exists(autosavePath()));

        // Simulate switching session before an async autosave completion callback fires:
        // sessionEpoch advances so the stale job's epoch no longer matches.
        doc.resetNew();
        QVERIFY(doc.sessionEpoch() > job.sessionEpoch);
        doc.markDirty();
        const uint64_t newRev = doc.revision();
        if (doc.sessionEpoch() == job.sessionEpoch)
            doc.markSaved(job.revision);
        QVERIFY(doc.isDirty());
        QCOMPARE(doc.revision(), newRev);

        // Restoring from autosave with isAutosaveRestore=true preserves sessionFilePath.
        NotebookDocument restored;
        NotebookDocument::DocumentToolSettings restoredTs;
        QVERIFY(restored.loadFromFile(autosavePath(), &restoredTs, /*isAutosaveRestore=*/true));
        QCOMPARE(restored.filePath(), nbPath);
        QCOMPARE(restored.themeId(), ThemeId::GreenBoard);
        QCOMPARE(restored.defaultTemplate(), BackgroundTemplate::Cornell);
        QCOMPARE(restored.pageFormat(), PageFormat::A4);
        QCOMPARE(restored.strokes().size(), 1);
        QVERIFY(!restored.isDirty());
        QCOMPARE(restoredTs.shapeKind, ShapeKind::Rectangle);
        QCOMPARE(restoredTs.pressureProfile, PressureProfile::Firm);

        // Unsaved document autosave preserves empty sessionFilePath and dirty flag.
        NotebookDocument unsaved;
        unsaved.texts().push_back(makeText(QPointF(15.0, 25.0), QStringLiteral("Draft")));
        unsaved.markDirty();
        const auto unsavedJob = unsaved.prepareAutosave(ts, std::nullopt, false);
        QVERIFY(!unsavedJob.writeNotebook);
        QVERIFY(unsavedJob.sessionDirty);
        QVERIFY(NotebookDocument::executeAutosaveJob(unsavedJob));

        NotebookDocument restoredUnsaved;
        QVERIFY(restoredUnsaved.loadFromFile(autosavePath(), nullptr, /*isAutosaveRestore=*/true));
        QVERIFY(restoredUnsaved.filePath().isEmpty());
        QVERIFY(restoredUnsaved.isDirty());
        QCOMPARE(restoredUnsaved.texts().size(), 1);
        QCOMPARE(restoredUnsaved.texts()[0].text, QStringLiteral("Draft"));
    }

    void customPressureProfileRoundTripAndLegacyStroke() {
        // Trazo Custom: la curva viaja con el trazo (serializePage -> deserializePage).
        PageData page;
        Stroke custom = test::makeLineStroke(QPointF(0, 0), QPointF(50, 0), 6);
        custom.pressureProfile = PressureProfile::Custom;
        custom.pressureCurve = PressureCurve{0.12f, 0.80f, 1.4f};
        custom.fluid = true;
        Stroke plain = test::makeLineStroke(QPointF(0, 10), QPointF(50, 10), 6);
        plain.pressureProfile = PressureProfile::Firm;
        page.strokes = {custom, plain};
        bool valid = true;
        const QJsonObject json = serializePage(page, valid);
        QVERIFY(valid);
        const PageData loaded = deserializePage(json);
        QCOMPARE(loaded.strokes.size(), 2);
        QCOMPARE(loaded.strokes[0].pressureProfile, PressureProfile::Custom);
        QVERIFY(loaded.strokes[0].pressureCurve == custom.pressureCurve);
        QVERIFY(loaded.strokes[0].fluid);
        QVERIFY(!loaded.strokes[1].fluid);
        QCOMPARE(loaded.strokes[1].pressureProfile, PressureProfile::Firm);
        QVERIFY(!json.value("strokes").toArray()[1].toObject().contains("pressureCurve"));

        // Trazo viejo sin campos: sigue cargando con su perfil y curva por defecto.
        QJsonObject legacy = json.value("strokes").toArray()[1].toObject();
        legacy.remove("pressureProfile");
        legacy.remove("pressureCurve");
        QJsonObject legacyPage{{"strokes", QJsonArray{legacy}}};
        const PageData old = deserializePage(legacyPage);
        QCOMPARE(old.strokes.size(), 1);
        QCOMPARE(old.strokes[0].pressureProfile, PressureProfile::Light);
        QVERIFY(old.strokes[0].pressureCurve == PressureCurve{});

        // Custom sin curva válida degrada a Light en vez de descartar el trazo.
        QJsonObject broken = json.value("strokes").toArray()[0].toObject();
        broken.remove("pressureCurve");
        const PageData degraded = deserializePage(QJsonObject{{"strokes", QJsonArray{broken}}});
        QCOMPARE(degraded.strokes.size(), 1);
        QCOMPARE(degraded.strokes[0].pressureProfile, PressureProfile::Light);

        // Ajustes del documento: perfil Custom + curva sobreviven a guardar/cargar.
        ScopedTestPaths paths;
        QVERIFY(paths.isValid());
        NotebookDocument::DocumentToolSettings ts;
        ts.pressureProfile = PressureProfile::Custom;
        ts.pressureCurve = PressureCurve{0.10f, 0.75f, 0.9f};
        const QString nbPath = paths.path(QStringLiteral("notebooks/custom_pressure.finily"));
        NotebookDocument doc;
        QVERIFY(doc.createNotebook(nbPath, ThemeId::DarkBoard, BackgroundTemplate::Grid,
                                   PageFormat::A4, Viewport{0.0, 0.0, 1.0}, ts));
        NotebookDocument reopened;
        NotebookDocument::DocumentToolSettings back;
        QVERIFY(reopened.loadFromFile(nbPath, &back, false));
        QCOMPARE(back.pressureProfile, PressureProfile::Custom);
        QVERIFY(back.pressureCurve == ts.pressureCurve);

        // Curva: extremos del rango efectivo mapean a 0 y 1; gamma mueve el medio.
        const PressureCurve c{0.2f, 0.8f, 1.0f};
        QCOMPARE(applyPressureCurve(0.1, c), 0.0);
        QCOMPARE(applyPressureCurve(0.95, c), 1.0);
        QVERIFY(std::abs(applyPressureCurve(0.5, c) - 0.5) < 1e-6);
    }

    void documentSerializerReadNotebookMetadataHandlesLargePagesFirst() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("large_meta.finily"));

        PageData page;
        for (int i = 0; i < 120; ++i) {
            page.strokes.push_back(
                makeLineStroke(QPointF(i * 4.0, 0.0), QPointF(i * 4.0 + 30.0, 40.0), 8));
        }

        const QJsonObject settings = documentSettings(
            ShapeKind::Circle, true, true, false, PressureProfile::Normal, ThemeId::PaperCream,
            BackgroundTemplate::Isometric, Viewport{}, PageFormat::Slide16x9);
        QVERIFY(serializeDocumentToFile(filePath, {page}, 0, settings));

        QFile f(filePath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray raw = f.readAll();
        QVERIFY(raw.size() > 4096);
        const qsizetype pagesIdx = raw.indexOf("\"pages\"");
        const qsizetype themeIdx = raw.indexOf("\"theme\"");
        const qsizetype tplIdx = raw.indexOf("\"template\"");
        QVERIFY(pagesIdx >= 0);
        QVERIFY(themeIdx > pagesIdx);
        QVERIFY(tplIdx > pagesIdx);

        const NotebookFileMeta meta = readNotebookMetadata(filePath);
        QVERIFY(meta.found);
        QCOMPARE(meta.themeId, ThemeId::PaperCream);
        QCOMPARE(meta.tpl, BackgroundTemplate::Isometric);
        QCOMPARE(meta.pageFormat, PageFormat::Slide16x9);
    }

    void documentSerializerSkipsNullImageAndRoundTripsLongShapeLabel() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString filePath = dir.filePath(QStringLiteral("images_and_labels.finily"));

        PageData page;
        ImageItem nullImg;
        nullImg.id = freshId();
        nullImg.rect = QRectF(0.0, 0.0, 100.0, 80.0);
        nullImg.isPdfPage = false;

        QImage validBmp(8, 8, QImage::Format_ARGB32);
        validBmp.fill(QColor(QStringLiteral("#38bdf8")));
        ImageItem validImg;
        validImg.id = freshId();
        validImg.rect = QRectF(20.0, 30.0, 64.0, 64.0);
        validImg.image = validBmp;

        page.images = {nullImg, validImg};

        const QString label512 = QString(512, QLatin1Char('L'));
        const QString label600 = QString(600, QLatin1Char('X'));
        page.shapes.push_back(makeShape(ShapeKind::Line, {QPointF(0, 0), QPointF(100, 0)}, label512));
        page.shapes.push_back(makeShape(ShapeKind::Line, {QPointF(0, 50), QPointF(100, 50)}, label600));

        const QJsonObject settings = documentSettings(
            ShapeKind::Line, true, true, false, PressureProfile::Light, ThemeId::DarkBoard,
            BackgroundTemplate::Dots, Viewport{}, PageFormat::Infinite);
        QVERIFY(serializeDocumentToFile(filePath, {page}, 0, settings));

        const QJsonObject loaded = loadDocumentFromFile(filePath);
        QVERIFY(!loaded.isEmpty());
        const PageData restored =
            deserializePage(loaded.value(QStringLiteral("pages")).toArray().at(0).toObject());

        QCOMPARE(restored.images.size(), 1);
        QCOMPARE(restored.images[0].id, validImg.id);
        QVERIFY(!restored.images[0].image.isNull());

        QCOMPARE(restored.shapes.size(), 2);
        QCOMPARE(restored.shapes[0].label, label512);
        QCOMPARE(restored.shapes[0].label.size(), 512);
        QCOMPARE(restored.shapes[1].label.size(), 512);
        QCOMPARE(restored.shapes[1].label, label600.left(512));
    }

    void documentSerializerConcurrentThumbnailsAreRaceFree() {
        auto buildSamplePage = [](int variant) {
            PageData page;
            Stroke graphite = makeLineStroke(QPointF(10, 10), QPointF(180, 90), 10, 4.0,
                                             ToolType::Pen, QColor(QStringLiteral("#fde047")));
            graphite.tipStyle = 2; // Graphite textured brush cache
            Stroke chalk = makeLineStroke(QPointF(15, 110), QPointF(200, 140), 10, 5.0,
                                          ToolType::Pen, QColor(QStringLiteral("#38bdf8")));
            chalk.tipStyle = 3; // Chalk textured brush cache
            page.strokes = {graphite, chalk};

            ShapeItem tri = makeShape(ShapeKind::Triangle,
                                      {QPointF(20, 20), QPointF(140, 20), QPointF(80, 110)});
            tri.closed = true;
            page.shapes.push_back(tri);
            if (auto region = shadedRegionForShape(tri, QColor(QStringLiteral("#4ade80")),
                                                   ShadePattern::Crosshatch)) {
                page.shapes.push_back(*region);
            }
            page.texts.push_back(makeText(QPointF(30.0, 150.0),
                                          QStringLiteral("Thread %1").arg(variant)));
            return page;
        };

        constexpr int kThreads = 4;
        constexpr int kIterations = 8;
        std::vector<std::thread> workers;
        std::vector<int> okCounts(kThreads, 0);

        for (int t = 0; t < kThreads; ++t) {
            workers.emplace_back([t, &okCounts, &buildSamplePage]() {
                for (int i = 0; i < kIterations; ++i) {
                    const PageData page = buildSamplePage(t * kIterations + i);
                    const ThemeId theme = (i % 2 == 0) ? ThemeId::DarkBoard : ThemeId::PaperLight;
                    const QImage thumb = renderPageThumbnail(
                        page, theme, BackgroundTemplate::Grid, PageFormat::A4, QSize(132, 170));
                    if (!thumb.isNull() && thumb.size() == QSize(264, 340))
                        ++okCounts[size_t(t)];
                }
            });
        }
        for (auto& worker : workers)
            worker.join();

        for (int t = 0; t < kThreads; ++t)
            QCOMPARE(okCounts[size_t(t)], kIterations);
    }

    void stickerLibraryCustomCategoryAndClampingOnLoad() {
        {
            ScopedTestPaths paths;
            QVERIFY(paths.isValid());

            const QVector<ShapeItem> shapes{
                makeShape(ShapeKind::Line, {QPointF(0, 0), QPointF(80, 0)})};
            QString customId;
            QVERIFY(saveCustomSticker(QStringLiteral("Mi Vector"), QStringLiteral("Álgebra"),
                                      {}, shapes, {}, &customId));
            QVERIFY(!customId.isEmpty());

            const auto found = findStickerTemplate(customId);
            QVERIFY(found.has_value());
            QVERIFY(found->isCustom);
            QCOMPARE(found->category, QStringLiteral("Álgebra"));
            QCOMPARE(found->title, QStringLiteral("Mi Vector"));
        }

        // Fresh ScopedTestPaths gives a distinct AppDataLocation path so cache reloads from disk.
        {
            ScopedTestPaths paths;
            QVERIFY(paths.isValid());

            const QString appData = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
            QVERIFY(QDir().mkpath(appData));
            const QString stickersFile = appData + QStringLiteral("/stickers.json");

            const QByteArray malformed = QByteArrayLiteral(
                "{\"version\":1,\"stickers\":[{"
                "\"id\":\"custom_clamped\","
                "\"title\":\"Clamped\","
                "\"category\":\"Geometría Custom\","
                "\"strokes\":[{\"tool\":999,\"linePattern\":-5,\"pressureProfile\":99,"
                "\"tipStyle\":42,\"size\":-10.0,\"opacity\":5.0,\"points\":[[0,0,2.5,0,90,-90]]}],"
                "\"shapes\":[{\"kind\":999,\"linePattern\":99,\"lineEnding\":-1,"
                "\"shadePattern\":99,\"shadeLayer\":5,\"solidKind\":99,"
                "\"vertices\":[[0,0],[50,0],[25,40]]}],"
                "\"texts\":["
                "{\"x\":0,\"y\":0,\"text\":\"Small\",\"fontSize\":-50.0},"
                "{\"x\":0,\"y\":20,\"text\":\"Huge\",\"fontSize\":50000.0}"
                "]"
                "}]}");
            QFile f(stickersFile);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(f.write(malformed), malformed.size());
            f.close();

            const auto loaded = findStickerTemplate(QStringLiteral("custom_clamped"));
            QVERIFY(loaded.has_value());
            QCOMPARE(loaded->category, QStringLiteral("Geometría Custom"));

            QCOMPARE(loaded->strokes.size(), 1);
            QCOMPARE(loaded->strokes[0].tool, ToolType::Highlighter);
            QCOMPARE(loaded->strokes[0].linePattern, LinePattern::Solid);
            QCOMPARE(loaded->strokes[0].pressureProfile, PressureProfile::Firm);
            QCOMPARE(loaded->strokes[0].tipStyle, 2);
            QCOMPARE(loaded->strokes[0].size, 0.2);
            QCOMPARE(loaded->strokes[0].opacity, 1.0);
            QCOMPARE(loaded->strokes[0].points[0].pressure, 1.0);
            QCOMPARE(loaded->strokes[0].points[0].tiltX, 60.0);
            QCOMPARE(loaded->strokes[0].points[0].tiltY, -60.0);

            QCOMPARE(loaded->shapes.size(), 1);
            QCOMPARE(loaded->shapes[0].kind, ShapeKind::AngleMarker);
            QCOMPARE(loaded->shapes[0].linePattern, LinePattern::Dimension);
            QCOMPARE(loaded->shapes[0].lineEnding, LineEnding::None);
            QCOMPARE(loaded->shapes[0].shadePattern, ShadePattern::Grid);
            QCOMPARE(loaded->shapes[0].shadeLayer, 2);
            QCOMPARE(loaded->shapes[0].solidKind, kLastSolidKind);

            QCOMPARE(loaded->texts.size(), 2);
            QCOMPARE(loaded->texts[0].fontSize, 1.0);
            QCOMPARE(loaded->texts[1].fontSize, 1000.0);
        }
    }

    void pdfEngineExportsMultiLineTextAndSurvivesDegenerateInputs() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const ThemeConfig theme = getThemeConfig(ThemeId::PaperLight);

        PageData richPage;
        richPage.texts.push_back(
            makeText(QPointF(40.0, 60.0), QStringLiteral("Línea 1\n\nLínea 3 · α² + β²"), 18.0,
                     Qt::black));
        // Degenerate items that must be handled without crashing or producing invalid PDF state.
        TextItem emptyText;
        emptyText.id = QStringLiteral("empty_txt");
        emptyText.pos = QPointF(10.0, 10.0);
        emptyText.color = Qt::black;
        emptyText.fontSize = 0.0;
        richPage.texts.push_back(emptyText);

        TextItem zeroFontText;
        zeroFontText.id = QStringLiteral("zero_font");
        zeroFontText.pos = QPointF(20.0, 20.0);
        zeroFontText.text = QStringLiteral("ZeroFont");
        zeroFontText.color = Qt::black;
        zeroFontText.fontSize = -4.0;
        richPage.texts.push_back(zeroFontText);

        Stroke emptyStroke;
        emptyStroke.id = QStringLiteral("empty_st");
        emptyStroke.size = 0.0;

        Stroke nanStroke;
        nanStroke.id = QStringLiteral("nan_st");
        nanStroke.size = 0.0;
        nanStroke.points = {{std::numeric_limits<double>::quiet_NaN(), 0.0, 0.5, 0, 0.0, 0.0}};

        richPage.strokes = {emptyStroke, nanStroke};
        richPage.shapes.push_back(makeShape(ShapeKind::Line, {QPointF(50, 50), QPointF(50, 50)},
                                            QString(), 0.0, Qt::black));

        ImageItem zeroImage;
        zeroImage.id = QStringLiteral("zero_img");
        zeroImage.rect = QRectF(0.0, 0.0, 0.0, 0.0);
        richPage.images.push_back(zeroImage);

        const QString pdfPath = dir.filePath(QStringLiteral("multiline_degenerate.pdf"));
        QVERIFY(exportPagesToPdf(pdfPath, {richPage, PageData{}}, theme,
                                 BackgroundTemplate::Ruled, PageFormat::A4));
        QFile pdfFile(pdfPath);
        QVERIFY(pdfFile.exists());
        QVERIFY(pdfFile.open(QIODevice::ReadOnly));
        const QByteArray header = pdfFile.read(5);
        QCOMPARE(header, QByteArrayLiteral("%PDF-"));
        QVERIFY(pdfFile.size() > 200);

        const QString emptyDocPdf = dir.filePath(QStringLiteral("empty_pages.pdf"));
        QVERIFY(exportPagesToPdf(emptyDocPdf, {}, theme, BackgroundTemplate::Blank,
                                 PageFormat::Infinite));
        QVERIFY(QFileInfo(emptyDocPdf).size() > 100);

        QVERIFY(!exportPagesToPdf(QString(), {richPage}, theme, BackgroundTemplate::Blank));
    }

    void autosaveDeferredCoverThumbAndPageDirtyTracking() {
        ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        const QString nbPath = paths.path(QStringLiteral("clase_meet.finily"));
        NotebookDocument::DocumentToolSettings ts;
        NotebookDocument doc;
        QVERIFY(doc.createNotebook(nbPath, ThemeId::DarkBoard, BackgroundTemplate::Dots,
                                   PageFormat::Infinite, Viewport{}, ts));

        PageData second;
        QVERIFY(doc.insertPages(1, {second}));
        QVERIFY(doc.goToPage(0));
        doc.pushUndoSnapshot(doc.currentSnapshot());
        doc.strokes().push_back(makeLineStroke(QPointF(10, 10), QPointF(120, 40)));
        QVERIFY(doc.saveToFile(nbPath, ts));
        QVERIFY(!doc.isCoverThumbDirty());

        // Editar página 2 NO ensucia la portada (página 1) durante el autoguardado periódico.
        QVERIFY(doc.goToPage(1));
        doc.pushUndoSnapshot(doc.currentSnapshot());
        doc.strokes().push_back(makeLineStroke(QPointF(20, 20), QPointF(160, 80)));
        QVERIFY(!doc.isCoverThumbDirty());

        const auto p2Job = doc.prepareAutosave(ts, std::nullopt, doc.isCoverThumbDirty(), true);
        QVERIFY(p2Job.writeNotebook);
        QVERIFY(!p2Job.saveCoverThumb);

        // Editar página 1 sí marca portada sucia y difiere el render al hilo trabajador.
        QVERIFY(doc.goToPage(0));
        doc.pushUndoSnapshot(doc.currentSnapshot());
        doc.strokes().push_back(makeLineStroke(QPointF(10, 80), QPointF(150, 90)));
        QVERIFY(doc.isCoverThumbDirty());

        const auto p1Job = doc.prepareAutosave(ts, std::nullopt, true, /*deferCoverRender=*/true);
        QVERIFY(p1Job.saveCoverThumb);
        QVERIFY(p1Job.deferCoverThumb);
        QVERIFY(p1Job.coverThumb.isNull());

        QFile::remove(coverThumbnailPath(nbPath));
        QVERIFY(NotebookDocument::executeAutosaveJob(p1Job));
        QVERIFY(QFileInfo::exists(coverThumbnailPath(nbPath)));
        doc.markCoverThumbSaved(p1Job.revision);
        QVERIFY(!doc.isCoverThumbDirty());
    }

    void textStyleAndImageOpacityRoundTrip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("styles.finily"));

        PageData page;
        TextItem txt = makeText(QPointF(30.0, 40.0), QStringLiteral("E = mc^2"), 22.0, QColor("#18181B"));
        txt.fontFamilyIndex = 2; // Mono
        txt.bold = true;
        txt.italic = true;
        txt.bounds = textBounds(txt);
        page.texts.push_back(txt);

        ImageItem img;
        img.id = freshId();
        img.rect = QRectF(100.0, 120.0, 80.0, 60.0);
        img.image = QImage(16, 12, QImage::Format_ARGB32);
        img.image.fill(Qt::blue);
        img.opacity = 0.45;
        img.rounded = true;
        page.images.push_back(img);

        const auto settings = documentSettings(ShapeKind::Triangle, true, true, false,
                                               PressureProfile::Light, ThemeId::PaperLight,
                                               BackgroundTemplate::Grid, Viewport{},
                                               PageFormat::A4, 1.0, -1, 0, QColor());
        QVERIFY(serializeDocumentToFile(path, {page}, 0, settings));

        const QJsonObject loaded = loadDocumentFromFile(path);
        const QJsonArray pagesArr = loaded.value(QStringLiteral("pages")).toArray();
        QCOMPARE(pagesArr.size(), 1);
        const PageData restored = deserializePage(pagesArr.at(0).toObject());
        QCOMPARE(restored.texts.size(), 1);
        QCOMPARE(restored.texts[0].fontFamilyIndex, 2);
        QCOMPARE(restored.texts[0].bold, true);
        QCOMPARE(restored.texts[0].italic, true);
        QCOMPARE(restored.images.size(), 1);
        QVERIFY(std::abs(restored.images[0].opacity - 0.45) < 1e-4);
        QVERIFY(restored.images[0].rounded);
    }
    void presentationBackdropAndTextEffectsRoundTrip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("diapositivas.finily"));

        PageBackdrop backdrop;
        backdrop.solidColor = QColor(QStringLiteral("#f8f4e8"));
        backdrop.gradientEndColor = QColor(QStringLiteral("#fde68a"));
        backdrop.gradientAngleDeg = 135.0;
        PageData slide;
        slide.backdrop = backdrop;

        TextItem fx = test::makeText(QPointF(-560.0, -260.0), QStringLiteral("Semejanza"), 32.0);
        fx.id = QStringLiteral("fx-pill");
        fx.text = QStringLiteral("PROBLEMA 03 · Semana 04");
        fx.effect = TextEffect::Pill;
        fx.effectColor = QColor(QStringLiteral("#34d399"));
        fx.listKind = TextListKind::Numbered;
        fx.wrapWidth = 420.0;
        fx.rotationDeg = 15.0;
        fx.baseLayer = true;
        fx.bounds = computeTextWorldBounds(fx);
        slide.texts.prepend(fx);

        const auto settings = documentSettings(
            ShapeKind::Line, true, true, false, PressureProfile::Light, ThemeId::PaperCream,
            BackgroundTemplate::Blank, Viewport{}, PageFormat::Slide16x9, 1.0, -1, 0, QColor(),
            DocumentKind::Presentation);
        QVERIFY(serializeDocumentToFile(path, {slide}, 0, settings));

        const QJsonObject loaded = loadDocumentFromFile(path);
        QVERIFY(!loaded.isEmpty());
        QCOMPARE(loaded.value(QStringLiteral("docKind")).toInt(-1), int(DocumentKind::Presentation));
        QCOMPARE(loaded.value(QStringLiteral("pageFormat")).toInt(-1), int(PageFormat::Slide16x9));

        const PageData restored = deserializePage(
            loaded.value(QStringLiteral("pages")).toArray().at(0).toObject());
        QVERIFY(restored.backdrop.has_value());
        QCOMPARE(restored.backdrop->gradientEndColor, backdrop.gradientEndColor);
        QVERIFY(std::abs(restored.backdrop->gradientAngleDeg - 135.0) < 1e-6);
        QVERIFY(std::any_of(restored.texts.cbegin(), restored.texts.cend(), [](const TextItem& t) {
            return t.id == QStringLiteral("fx-pill") && t.baseLayer
                && t.effect == TextEffect::Pill && t.listKind == TextListKind::Numbered
                && t.effectColor == QColor(QStringLiteral("#34d399"))
                && std::abs(t.wrapWidth - 420.0) < 1e-6
                && std::abs(t.rotationDeg - 15.0) < 1e-6;
        }));

        const QString pdfPath = dir.filePath(QStringLiteral("diapositivas.pdf"));
        QVERIFY(exportPagesToPdf(pdfPath, {slide}, getThemeConfig(ThemeId::PaperCream), BackgroundTemplate::Blank,
                                 PageFormat::Slide16x9));
        QFile pdf(pdfPath);
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        const QByteArray bytes = pdf.readAll();
        QVERIFY(bytes.startsWith(QByteArrayLiteral("%PDF-")));
        QVERIFY(bytes.size() > 1000);
    }
    // El PDF importado debe verse en pantalla igual que un render directo de PDFium a la
    // misma escala (nítido, sin remuestreo), no como la vista previa estirada.
    void pdfPageRendersPixelExactAtAnyZoom() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString pdfPath = dir.filePath(QStringLiteral("texto.pdf"));
        {
            QPdfWriter writer(pdfPath);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setResolution(72);
            QPainter painter(&writer);
            QFont font(QStringLiteral("Serif"));
            font.setPixelSize(11);
            painter.setFont(font);
            for (int line = 0; line < 60; ++line)
                painter.drawText(QPointF(40, 40 + line * 12),
                                 QStringLiteral("1.%1 Asignatura : Análisis III — fórmula (ln u)' = u'/u").arg(line));
        }
        const auto pages = importPdfPages(pdfPath, 0.0);
        QCOMPARE(pages.size(), 1);
        const ImageItem page = pages.first();
        QVERIFY(page.image.width() <= 1400); // la importación guarda solo una vista previa liviana

        QPdfDocument reference;
        QCOMPARE(reference.load(pdfPath), QPdfDocument::Error::None);

        struct Case { double zoom, dpr; };
        for (const Case c : {Case{0.8, 1.0}, Case{1.37, 1.0}, Case{3.1, 1.0}, Case{2.2, 1.5}}) {
            const QSize logical(900, 600);
            const QSize pixels(qCeil(logical.width() * c.dpr), qCeil(logical.height() * c.dpr));
            // Viewport que deja el borde de la página en un píxel de dispositivo entero.
            Viewport vp;
            vp.zoom = c.zoom;
            const double originX = 37.0, originY = -211.0; // px de dispositivo
            vp.x = originX / c.dpr - page.rect.left() * vp.zoom;
            vp.y = originY / c.dpr - page.rect.top() * vp.zoom;
            const QRectF visible(QPointF(-vp.x / vp.zoom, -vp.y / vp.zoom),
                                 QSizeF(logical.width() / vp.zoom, logical.height() / vp.zoom));

            auto paint = [&](bool requestHd = true) {
                QImage canvas(pixels, QImage::Format_ARGB32_Premultiplied);
                canvas.setDevicePixelRatio(c.dpr);
                canvas.fill(Qt::white);
                QPainter p(&canvas);
                p.translate(vp.x, vp.y);
                p.scale(vp.zoom, vp.zoom);
                p.setRenderHint(QPainter::SmoothPixmapTransform, true);
                drawPdfPage(p, page, vp, c.dpr, visible, requestHd);
                p.end();
                return canvas;
            };
            QSignalSpy rendered(&PdfPageCache::instance(), &PdfPageCache::pageRendered);
            QVERIFY(!paint(false).isNull());
            QVERIFY(!rendered.wait(100));
            const QImage preview = paint();
            QVERIFY(rendered.wait(5000));
            const QImage sharp = paint();

            const QSize scaled(int(std::lround(page.rect.width() * vp.zoom * c.dpr)),
                               int(std::lround(page.rect.height() * vp.zoom * c.dpr)));
            const QImage full = reference.render(0, scaled);
            QVERIFY(!full.isNull());
            auto meanDiff = [&](const QImage& img) {
                qint64 sum = 0, n = 0;
                for (int y = 0; y < pixels.height(); ++y) {
                    const int py = y - int(originY);
                    if (py < 0 || py >= full.height())
                        continue;
                    for (int x = 0; x < pixels.width(); ++x) {
                        const int px = x - int(originX);
                        if (px < 0 || px >= full.width())
                            continue;
                        const QRgb a = img.pixel(x, y);
                        const QRgb src = full.pixel(px, py);
                        const int alpha = qAlpha(src); // render de referencia sobre blanco
                        const int ref = (qGray(src) * alpha + 255 * (255 - alpha)) / 255;
                        sum += std::abs(qGray(a) - ref);
                        ++n;
                    }
                }
                return n ? double(sum) / double(n) : 999.0;
            };
            if (qEnvironmentVariableIsSet("FINILY_PDF_DUMP")) {
                const QString d = qEnvironmentVariable("FINILY_PDF_DUMP");
                sharp.save(d + QStringLiteral("/sharp_%1.png").arg(c.zoom));
                preview.save(d + QStringLiteral("/preview_%1.png").arg(c.zoom));
                full.save(d + QStringLiteral("/full_%1.png").arg(c.zoom));
            }
            const double sharpDiff = meanDiff(sharp);
            const double previewDiff = meanDiff(preview);
            qInfo() << "zoom" << c.zoom << "dpr" << c.dpr << "diff nítido" << sharpDiff
                    << "diff vista previa" << previewDiff;
            QVERIFY2(sharpDiff < 0.5, qPrintable(QString::number(sharpDiff)));
        }
    }

    void largePdfImportAndSerializationStayLightweight() {
        ScopedTestPaths paths;
        QVERIFY(paths.isValid());
        const QString pdfPath = paths.path(QStringLiteral("libro_12p.pdf"));
        {
            QPdfWriter writer(pdfPath);
            writer.setPageSize(QPageSize(QPageSize::A4));
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.setPen(Qt::black);
            QFont f(QStringLiteral("Sans"));
            f.setPixelSize(28);
            painter.setFont(f);
            for (int p = 0; p < 12; ++p) {
                if (p > 0)
                    writer.newPage();
                painter.drawText(QPointF(60, 120), QStringLiteral("Capítulo %1").arg(p + 1));
                painter.fillRect(QRectF(60, 180, 220, 60), QColor("#1d4ed8"));
            }
        }

        const auto imported = importPdfPages(pdfPath, 0.0);
        QCOMPARE(imported.size(), 12);
        // Primeras páginas tienen vista previa liviana; el resto queda diferido (cero RAM inicial).
        QVERIFY(!imported[0].image.isNull());
        QVERIFY(imported[0].image.width() <= 720);
        QVERIFY(imported[10].image.isNull());

        const QString nbPath = paths.path(QStringLiteral("libro_12p.finily"));
        NotebookDocument doc;
        doc.configureBlank(ThemeId::PaperLight, BackgroundTemplate::Blank, PageFormat::Infinite,
                           1.0, CoverStyle{-1, 0, {}});
        doc.insertPdfPages(imported, true);
        QVERIFY(doc.saveToFile(nbPath, NotebookDocument::DocumentToolSettings{}, true));

        // Sin PNGs base64 incrustados: el .finily de 12 páginas PDF debe ocupar unos pocos KB.
        const qint64 nbBytes = QFileInfo(nbPath).size();
        QVERIFY2(nbBytes > 200 && nbBytes < 32 * 1024, qPrintable(QString::number(nbBytes)));

        // Reabrir mantiene las 12 páginas sin rasterizarlas todas en RAM.
        NotebookDocument reopened;
        QVERIFY(reopened.loadFromFile(nbPath, nullptr, false));
        QCOMPARE(reopened.pageCount(), 12);
        QCOMPARE(reopened.pages()[10].images.size(), 1);
        QVERIFY(reopened.pages()[10].images[0].isPdfPage);
        QVERIFY(reopened.pages()[10].images[0].image.isNull());

        // Miniatura y exportación siguen renderizando páginas diferidas desde el PDF origen.
        const QImage thumb = renderPageThumbnail(reopened.pages()[10], ThemeId::PaperLight,
                                                 BackgroundTemplate::Blank, PageFormat::Infinite,
                                                 QSize(184, 236));
        QVERIFY(!thumb.isNull());
        bool hasBlueInk = false;
        for (int y = 0; y < thumb.height() && !hasBlueInk; y += 2) {
            for (int x = 0; x < thumb.width(); x += 2) {
                const QColor c = thumb.pixelColor(x, y);
                if (c.blue() > c.red() + 40) {
                    hasBlueInk = true;
                    break;
                }
            }
        }
        QVERIFY(hasBlueInk);

        const QString exportedPdf = paths.path(QStringLiteral("libro_exportado.pdf"));
        QVERIFY(exportPagesToPdf(exportedPdf, {reopened.pages()[10]}, getThemeConfig(ThemeId::PaperLight),
                                 BackgroundTemplate::Blank, PageFormat::Infinite));
        QVERIFY(QFileInfo(exportedPdf).size() > 1000);

        // Etiquetas/marcadores personalizados por página sobreviven a guardar/reabrir
        QVERIFY(reopened.setPageTitle(0, QStringLiteral("Triángulos notables")));
        QVERIFY(reopened.setPageTitle(4, QStringLiteral("Teorema de Poncelet")));
        QVERIFY(reopened.setPageMarked(1, true));
        QVERIFY(reopened.setPageTitle(2, QStringLiteral("Marcador"))); // así se guardaban antes las marcas
        QVERIFY(reopened.saveToFile(nbPath, NotebookDocument::DocumentToolSettings{}, false));

        NotebookDocument reloadedTitles;
        QVERIFY(reloadedTitles.loadFromFile(nbPath, nullptr, false));
        QCOMPARE(reloadedTitles.pageTitle(0), QStringLiteral("Triángulos notables"));
        QCOMPARE(reloadedTitles.pageTitle(4), QStringLiteral("Teorema de Poncelet"));
        QVERIFY(reloadedTitles.pageTitle(1).isEmpty());
        QVERIFY(reloadedTitles.pageMarked(1) && !reloadedTitles.pageMarked(0));
        QVERIFY(reloadedTitles.pageMarked(2) && reloadedTitles.pageTitle(2).isEmpty());

        // Consultas de enlaces y marcadores PDF son seguras incluso en PDFs sin ellos
        QVERIFY(PdfPageCache::linksForPage(pdfPath, 0).isEmpty());
        QVERIFY(PdfPageCache::bookmarksFor(pdfPath).isEmpty());
    }

    void noteAnchorsSerializeAndExportClickablePdfLinksAndTextSnap() {
        ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        // 1. Verificar detección de líneas de texto PDF para resaltador inteligente
        const QString textPdfPath = paths.path(QStringLiteral("texto_biologia.pdf"));
        {
            QPdfWriter writer(textPdfPath);
            writer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), QPageLayout::Portrait,
                                             QMarginsF(0, 0, 0, 0), QPageLayout::Point));
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.setPen(Qt::black);
            QFont f(QStringLiteral("Sans"));
            f.setPixelSize(22);
            painter.setFont(f);
            painter.drawText(QPointF(72, 120), QStringLiteral("La mitocondria produce ATP celular"));
        }
        const QVector<QRectF> hlRects =
            PdfPageCache::textSelectionRects(textPdfPath, 0, QPointF(0.12, 0.135), QPointF(0.65, 0.135));
        QVERIFY2(!hlRects.isEmpty(), "textSelectionRects debe devolver al menos una línea sobre texto PDF");
        QVERIFY(hlRects.first().width() > 0.15);
        QVERIFY(hlRects.first().height() > 0.008 && hlRects.first().height() < 0.15);

        // Verificar recorte HD directo sobre el texto PDF (sin pixelación)
        const QImage hdCrop = PdfPageCache::renderCropSync(
            textPdfPath, 0, QRectF(0.10, 0.10, 0.30, 0.10), 1200);
        QVERIFY(!hdCrop.isNull());
        QVERIFY2(hdCrop.width() >= 900, qPrintable(QString::number(hdCrop.width())));

        // 2. Verificar serialización y exportación de NoteAnchors con enlaces internos reales en el PDF
        PageData slide;
        slide.id = QStringLiteral("page-slide-1");
        slide.title = QStringLiteral("1. Biología");
        NoteAnchor fwd;
        fwd.id = QStringLiteral("anchor-fwd-1");
        fwd.number = 1;
        fwd.rect = QRectF(120.0, 140.0, 260.0, 120.0);
        fwd.targetPageId = QStringLiteral("page-notes-1");
        fwd.targetAnchorId = QStringLiteral("anchor-ret-1");
        fwd.color = QColor("#2563EB");
        fwd.isReturn = false;
        slide.noteAnchors.append(fwd);

        PageData notes;
        notes.id = QStringLiteral("page-notes-1");
        notes.notesSourcePageId = slide.id;
        notes.notesSheetRect = QRectF(0.0, 0.0, 1280.0, 720.0);
        notes.title = QStringLiteral("Apuntes · Pág. 1");
        NoteAnchor ret;
        ret.id = QStringLiteral("anchor-ret-1");
        ret.number = 1;
        ret.rect = QRectF(48.0, 48.0, 196.0, 28.0);
        ret.targetPageId = slide.id;
        ret.targetAnchorId = fwd.id;
        ret.color = QColor("#2563EB");
        ret.isReturn = true;
        ret.label = QStringLiteral("↩ Volver a pág. 1");
        notes.noteAnchors.append(ret);

        const QString nbPath = paths.path(QStringLiteral("apuntes_enlazados.finily"));
        QVERIFY(serializeDocumentToFile(nbPath, {slide, notes}, 0, QJsonObject{}, true));

        NotebookDocument reopened;
        QVERIFY(reopened.loadFromFile(nbPath, nullptr, false));
        QCOMPARE(reopened.pageCount(), 2);
        QCOMPARE(reopened.page(0).id, slide.id);
        QCOMPARE(reopened.page(1).notesSourcePageId, slide.id);
        QCOMPARE(reopened.page(1).notesSheetRect, QRectF(0.0, 0.0, 1280.0, 720.0));
        QCOMPARE(reopened.page(0).noteAnchors.size(), 1);
        QCOMPARE(reopened.page(1).noteAnchors.size(), 1);
        QCOMPARE(reopened.page(0).noteAnchors[0].targetPageId, notes.id);
        QCOMPARE(reopened.page(1).noteAnchors[0].isReturn, true);

        const QString exportedPdf = paths.path(QStringLiteral("apuntes_enlazados.pdf"));
        QVERIFY(exportPagesToPdf(exportedPdf, reopened.pages(), getThemeConfig(ThemeId::PaperLight),
                                 BackgroundTemplate::Blank, PageFormat::A4));

        // Comprobar que el PDF exportado contiene los 2 links internos clicables
#if __has_include(<QPdfLinkModel>)
        const auto linksP0 = PdfPageCache::linksForPage(exportedPdf, 0);
        const auto linksP1 = PdfPageCache::linksForPage(exportedPdf, 1);
        QCOMPARE(linksP0.size(), 1);
        QCOMPARE(linksP0[0].targetPage, 1);
        QCOMPARE(linksP1.size(), 1);
        QCOMPARE(linksP1[0].targetPage, 0);
#else
        QFile pdfFile(exportedPdf);
        QVERIFY(pdfFile.open(QIODevice::ReadOnly));
        const QByteArray pdfBytes = pdfFile.readAll();
        QVERIFY(pdfBytes.count("/GoTo") >= 2);
#endif
    }

    void missingLinkedPdfIsPreservedAcrossLoadAndResave() {
        ScopedTestPaths paths;

        const QString missingPdf = paths.path(QStringLiteral("inexistente/apuntes.pdf"));
        const QRectF pdfRect(-500.0, -700.0, 1000.0, 1400.0);

        PageData page;
        page.id = QStringLiteral("page-missing-pdf");
        ImageItem pdfImg;
        pdfImg.id = QStringLiteral("pdf-ref-1");
        pdfImg.rect = pdfRect;
        pdfImg.isPdfPage = true;
        pdfImg.pdfPageIndex = 2;
        pdfImg.pdfSourcePath = missingPdf;
        page.images.append(pdfImg);
        page.strokes.append(makeLineStroke(QPointF(-100.0, 0.0), QPointF(100.0, 40.0), 8, 3.0,
                                           ToolType::Pen, Qt::blue));

        const QString firstFile = paths.path(QStringLiteral("missing_pdf_1.finily"));
        QVERIFY(serializeDocumentToFile(firstFile, {page}, 0, QJsonObject{}, true));

        NotebookDocument loaded;
        QVERIFY(loaded.loadFromFile(firstFile, nullptr, false));
        QCOMPARE(loaded.pageCount(), 1);
        QCOMPARE(loaded.page(0).images.size(), 1);
        QCOMPARE(loaded.page(0).images[0].isPdfPage, true);
        QCOMPARE(loaded.page(0).images[0].pdfPageIndex, 2);
        QCOMPARE(loaded.page(0).images[0].pdfSourcePath, missingPdf);
        QCOMPARE(loaded.page(0).images[0].rect, pdfRect);
        QCOMPARE(loaded.page(0).strokes.size(), 1);

        // Un autoguardado o re-guardado posterior tampoco debe eliminar la página PDF faltante.
        const QString secondFile = paths.path(QStringLiteral("missing_pdf_2.finily"));
        QVERIFY(serializeDocumentToFile(secondFile, loaded.pages(), 0, QJsonObject{}, true));

        NotebookDocument reloaded;
        QVERIFY(reloaded.loadFromFile(secondFile, nullptr, false));
        QCOMPARE(reloaded.pageCount(), 1);
        QCOMPARE(reloaded.page(0).images.size(), 1);
        QCOMPARE(reloaded.page(0).images[0].isPdfPage, true);
        QCOMPARE(reloaded.page(0).images[0].pdfPageIndex, 2);
        QCOMPARE(reloaded.page(0).images[0].pdfSourcePath, missingPdf);
        QCOMPARE(reloaded.page(0).images[0].rect, pdfRect);
        QCOMPARE(reloaded.page(0).strokes.size(), 1);
    }

    void pdfPageCacheEvictAndOverwriteExportedPdf() {
        ScopedTestPaths paths;

        PageData p0;
        p0.id = QStringLiteral("evict-p0");
        PageData p1;
        p1.id = QStringLiteral("evict-p1");
        NoteAnchor fwd;
        fwd.id = QStringLiteral("evict-fwd");
        fwd.number = 1;
        fwd.rect = QRectF(80.0, 80.0, 120.0, 40.0);
        fwd.targetPageId = p1.id;
        p0.noteAnchors.append(fwd);

        const QString pdfPath = paths.path(QStringLiteral("overwrite_target.pdf"));
        QVERIFY(exportPagesToPdf(pdfPath, {p0, p1}, getThemeConfig(ThemeId::PaperLight),
                                 BackgroundTemplate::Blank, PageFormat::A4));

        // Poblar caché síncrona de render y enlaces sobre el PDF inicial de 2 páginas.
        const QImage initialRender = PdfPageCache::renderSync(pdfPath, 0, QSize(300, 400));
        QVERIFY(!initialRender.isNull());
        QVERIFY(PdfPageCache::renderSync(pdfPath, 2, QSize(300, 400)).isNull());
        Q_UNUSED(PdfPageCache::linksForPage(pdfPath, 0));

        // Sobrescribir la misma ruta con 3 páginas (evictPath + escritura atómica con enlaces).
        PageData p2;
        p2.id = QStringLiteral("evict-p2");
        QVERIFY(exportPagesToPdf(pdfPath, {p0, p1, p2}, getThemeConfig(ThemeId::PaperLight),
                                 BackgroundTemplate::Blank, PageFormat::A4));

        const QImage page2Render = PdfPageCache::renderSync(pdfPath, 2, QSize(300, 400));
        QVERIFY2(!page2Render.isNull(), "Tras evictPath y sobrescritura debe poder renderizarse la página 3");
    }

    void undoStackRespectsMemoryBudget() {
        NotebookDocument doc;
        // Cada cambio sustituye la imagen por otra de ~21 MB: esas sí las guarda solo el historial
        // (10 estados > 190 MB). La entrada más reciente se mide al llegar la siguiente.
        for (int i = 0; i < 10; ++i) {
            const DocumentSnapshot before = doc.currentSnapshot();
            ImageItem bigImg;
            bigImg.id = QStringLiteral("big-%1").arg(i);
            bigImg.image = QImage(2300, 2300, QImage::Format_ARGB32_Premultiplied);
            bigImg.image.fill(QColor(i * 20, 40, 80));
            bigImg.rect = QRectF(0.0, 0.0, 500.0, 500.0);
            doc.images() = {bigImg};
            doc.pushUndoSnapshot(before);
        }
        const int undoCount = undoEverything(doc);
#ifdef Q_OS_ANDROID
        QVERIFY2(undoCount >= 1 && undoCount <= 4,
                 qPrintable(QStringLiteral("undoCount=%1").arg(undoCount)));
#else
        QVERIFY2(undoCount >= 5 && undoCount < 10,
                 qPrintable(QStringLiteral("undoCount=%1").arg(undoCount)));
#endif
    }

    // Una foto que sigue en la hoja no gasta historial, aunque se edite, se deshaga o se cambie de página.
    void photosThatStayDoNotShortenUndo() {
        NotebookDocument doc;
        ImageItem photo;
        photo.id = QStringLiteral("foto");
        photo.image = QImage(4000, 3000, QImage::Format_ARGB32_Premultiplied);
        photo.image.fill(Qt::darkGreen);
        photo.rect = QRectF(0.0, 0.0, 400.0, 300.0);
        ImageItem second = photo, third = photo;
        second.image.setPixelColor(0, 0, Qt::red); // copias de verdad: 3 fotos distintas, 137 MB
        third.image.setPixelColor(0, 0, Qt::blue);
        doc.images() = {photo, second, third};
        auto edit = [&doc](int i) {
            const DocumentSnapshot before = doc.currentSnapshot();
            TextItem note;
            note.id = QStringLiteral("t%1").arg(i);
            note.pos = QPointF(i, i);
            note.text = QStringLiteral("nota");
            doc.texts().append(note);
            doc.pushUndoSnapshot(before);
        };
        for (int i = 0; i < 20; ++i)
            edit(i);
        QVERIFY(doc.insertPages(1, {PageData{}}));
        for (int i = 20; i < 30; ++i)
            edit(i);
        QCOMPARE(undoEverything(doc), 31);
        int redone = 0;
        while (doc.canRedo()) {
            QVERIFY(doc.redo().applied);
            ++redone;
        }
        QCOMPARE(redone, 31);
        QCOMPARE(undoEverything(doc), 31);
        QCOMPARE(doc.images().size(), 3);
        QVERIFY(doc.texts().isEmpty());
    }

    // Mover o borrar el PDF original no deja el cuaderno en blanco.
    void movedPdfIsStillFound() {
        ScopedTestPaths paths;
        const QString pdf = paths.path(QStringLiteral("Biología.pdf"));
        {
            QPdfWriter writer(pdf);
            QPainter painter(&writer);
            painter.fillRect(QRect(0, 0, 3000, 3000), Qt::red);
        }
        NotebookDocument doc;
        doc.insertPdfPages(importPdfPages(pdf, 0.0));
        const QString notebook = paths.path(QStringLiteral("clase.finily"));
        QVERIFY(doc.saveToFile(notebook, {}));
        waitForKeptPdfs();
        QVERIFY(QFile::rename(pdf, paths.path(QStringLiteral("otro nombre.pdf"))));

        NotebookDocument reopened;
        QVERIFY(reopened.loadFromFile(notebook));
        const QString now = reopened.images().first().pdfSourcePath;
        QVERIFY(now != pdf);
        QCOMPARE(QFileInfo(now).fileName(), QStringLiteral("Biología.pdf"));
        QVERIFY(!PdfPageCache::renderSync(now, 0, QSize(100, 140)).isNull());
        QVERIFY(reopened.saveToFile(notebook, {}));
        NotebookDocument again;
        QVERIFY(again.loadFromFile(notebook));
        QCOMPARE(again.images().first().pdfSourcePath, now);
        QVERIFY(keptPdf(paths.path(QStringLiteral("nunca.pdf"))).isEmpty());
    }

    // El archivo se arma por trozos: debe ser el mismo JSON que saldría de una pieza.
    void savedFileIsCanonicalJson() {
        ScopedTestPaths paths;
        PageData page;
        TextItem trap;
        trap.id = QStringLiteral("t");
        trap.pos = QPointF(1.5, 2);
        trap.text = QStringLiteral("trampa \"pages\":\"\" ñ");
        page.texts.append(trap);
        const QString path = paths.path(QStringLiteral("trozos.finily"));
        const QJsonObject settings{{"aaa", QStringLiteral("\"pages\":\"\"")}, {"zzz", 3}};
        QVERIFY(serializeDocumentToFile(path, {page, PageData{}, page}, 7, settings));
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        const QJsonDocument parsed = QJsonDocument::fromJson(bytes);
        QCOMPARE(parsed.toJson(QJsonDocument::Compact), bytes);
        QCOMPARE(parsed["pages"].toArray().size(), 3);
        QCOMPARE(parsed["currentPageIndex"].toInt(), 2);
        QCOMPARE(parsed["aaa"].toString(), settings["aaa"].toString());
        QCOMPARE(parsed["pages"][0]["texts"][0]["text"].toString(), page.texts.first().text);
    }

    void loadDocumentFromFileReportsDistinctErrors() {
        ScopedTestPaths paths;

        // 1. Archivo inexistente
        QString errMissing;
        QVERIFY(loadDocumentFromFile(paths.path(QStringLiteral("no_existe.finily")), &errMissing).isEmpty());
        QVERIFY(errMissing.contains(QStringLiteral("No se pudo abrir")));

        // 2. JSON dañado/truncado
        const QString corruptPath = paths.path(QStringLiteral("corrupto.finily"));
        {
            QFile f(corruptPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{ \"version\": 5, \"pages\": [ ");
        }
        QString errCorrupt;
        QVERIFY(loadDocumentFromFile(corruptPath, &errCorrupt).isEmpty());
        QVERIFY(errCorrupt.contains(QStringLiteral("dañado")));

        // 3. Versión futura (> 5)
        const QString futurePath = paths.path(QStringLiteral("futuro.finily"));
        {
            QFile f(futurePath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"({"version":99,"pages":[]})");
        }
        QString errFuture;
        QVERIFY(loadDocumentFromFile(futurePath, &errFuture).isEmpty());
        QVERIFY(errFuture.contains(QStringLiteral("v99")));

        // 4. Versión 5 con pages vacío / incompleto
        const QString emptyPagesPath = paths.path(QStringLiteral("v5_vacio.finily"));
        {
            QFile f(emptyPagesPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"({"version":5,"pages":[]})");
        }
        QString errIncomplete;
        QVERIFY(loadDocumentFromFile(emptyPagesPath, &errIncomplete).isEmpty());
        QVERIFY(errIncomplete.contains(QStringLiteral("incompleto")));
    }

    void appendStrokeWithUndoAndRedoDelta() {
        NotebookDocument doc;
        QCOMPARE(doc.strokes().size(), 0);

        Stroke s1 = makeLineStroke(QPointF(0, 0), QPointF(40, 10));
        s1.id = QStringLiteral("s1");
        Stroke s2 = makeLineStroke(QPointF(10, 20), QPointF(80, 35));
        s2.id = QStringLiteral("s2");

        doc.appendStrokeWithUndo(s1);
        doc.appendStrokeWithUndo(s2);
        QCOMPARE(doc.strokes().size(), 2);
        QCOMPARE(doc.strokes().at(0).id, QStringLiteral("s1"));
        QCOMPARE(doc.strokes().at(1).id, QStringLiteral("s2"));

        const auto u1 = doc.undo();
        QVERIFY(u1.applied);
        QVERIFY(!u1.structureChanged);
        QCOMPARE(doc.strokes().size(), 1);
        QCOMPARE(doc.strokes().at(0).id, QStringLiteral("s1"));

        const auto u2 = doc.undo();
        QVERIFY(u2.applied);
        QCOMPARE(doc.strokes().size(), 0);
        QVERIFY(!doc.canUndo());

        const auto r1 = doc.redo();
        QVERIFY(r1.applied);
        QCOMPARE(doc.strokes().size(), 1);
        QCOMPARE(doc.strokes().at(0).id, QStringLiteral("s1"));

        const auto r2 = doc.redo();
        QVERIFY(r2.applied);
        QCOMPARE(doc.strokes().size(), 2);
        QCOMPARE(doc.strokes().at(1).id, QStringLiteral("s2"));
        QVERIFY(!doc.canRedo());

        // Mezcla con snapshot completo y cambio de página.
        const DocumentSnapshot beforeEdit = doc.currentSnapshot();
        doc.strokes().clear();
        doc.pushUndoSnapshot(beforeEdit);
        QCOMPARE(doc.strokes().size(), 0);
        QVERIFY(doc.undo().applied);
        QCOMPARE(doc.strokes().size(), 2);
        QVERIFY(doc.undo().applied);
        QCOMPARE(doc.strokes().size(), 1);
    }

    void savingKeepsOriginalImageBytes() {
        QTemporaryDir dir;
        QImage image(40, 30, QImage::Format_ARGB32);
        for (int y = 0; y < 30; ++y)
            for (int x = 0; x < 40; ++x)
                image.setPixelColor(x, y, QColor(x * 6, y * 8, (x * y) % 255, 255 - x));
        // Un PNG que Finily nunca escribiría igual: sin comprimir. Si lo recodifica, los bytes cambian.
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        QImageWriter writer(&buffer, "PNG");
        writer.setCompression(0);
        QVERIFY(writer.write(image));
        const QString encoded = QString::fromLatin1(png.toBase64());
        const QJsonObject root{{"version", 5}, {"pages", QJsonArray{QJsonObject{{"strokes", QJsonArray{}},
            {"images", QJsonArray{QJsonObject{{"id", "i1"}, {"rect", QJsonArray{0, 0, 40, 30}}, {"png", encoded}}}}}}}};
        const QString path = dir.filePath(QStringLiteral("imagen.finily"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(root).toJson());
        file.close();

        NotebookDocument doc;
        QVERIFY(doc.loadFromFile(path));
        QCOMPARE(doc.images().at(0).image.convertToFormat(image.format()), image);
        const auto savedPng = [&] {
            return loadDocumentFromFile(path).value("pages").toArray().at(0).toObject()
                .value("images").toArray().at(0).toObject().value("png").toString();
        };
        QVERIFY(serializeDocumentToFile(path, doc.pages(), 0, {}));
        QCOMPARE(savedPng(), encoded);

        // Si la imagen cambia, manda la nueva y no los bytes guardados.
        doc.images()[0].image.setPixelColor(3, 3, Qt::red);
        const QImage edited = doc.images().at(0).image;
        QVERIFY(serializeDocumentToFile(path, doc.pages(), 0, {}));
        QVERIFY(savedPng() != encoded);
        NotebookDocument again;
        QVERIFY(again.loadFromFile(path));
        QCOMPARE(again.images().at(0).image.convertToFormat(edited.format()), edited);
    }

    void backgroundSaveKeepsLaterEditsPending() {
        ScopedTestPaths paths;
        const QString path = paths.path(QStringLiteral("fondo.finily"));
        const NotebookDocument::DocumentToolSettings ts;
        NotebookDocument doc;
        QVERIFY(doc.createNotebook(path, ThemeId::DarkBoard, BackgroundTemplate::Dots,
                                   PageFormat::Infinite, Viewport{}, ts));
        const auto draw = [&](double y) {
            doc.appendStrokeWithUndo(makeLineStroke(QPointF(0, y), QPointF(300, y), 4000));
        };
        const auto strokesOnDisk = [&] {
            NotebookDocument saved;
            return saved.loadFromFile(path) ? saved.strokes().size() : -1;
        };

        // Editar durante el guardado: al disco va lo que había al pedirlo y lo nuevo sigue pendiente.
        BackgroundSave save;
        draw(0);
        save.start(doc.prepareAutosave(ts, std::nullopt, true, true, true), true);
        draw(10);
        QVERIFY(doc.isDirty());
        auto result = save.finish(doc);
        QVERIFY(result && result->ok && result->requested && result->current);
        QVERIFY(doc.isDirty());
        QCOMPARE(strokesOnDisk(), 1);
        QVERIFY(!save.finish(doc)); // ya anotado: no se cuenta dos veces

        // Dos seguidos: el segundo espera al primero, y el aviso atrasado del primero no cuenta.
        quint64 firstId = 0;
        save.start(doc.prepareAutosave(ts, std::nullopt, true, true, true), true, [&](quint64 id) { firstId = id; });
        draw(20);
        save.start(doc.prepareAutosave(ts, std::nullopt, true, true, true), true);
        QVERIFY(firstId != 0);
        QVERIFY(!save.finish(doc, firstId));
        QVERIFY(doc.isDirty());
        result = save.finish(doc);
        QVERIFY(result && result->ok);
        QVERIFY(!doc.isDirty());
        QCOMPARE(strokesOnDisk(), 3);

        // Cambiar de documento con un guardado en marcha: el resultado no toca al documento nuevo.
        draw(30);
        save.start(doc.prepareAutosave(ts, std::nullopt, true, true, true), true);
        doc.resetNew();
        doc.markDirty();
        result = save.finish(doc);
        QVERIFY(result && result->ok && !result->current);
        QVERIFY(doc.isDirty());
        QCOMPARE(strokesOnDisk(), 4);
    }

    void pendingSaveFinishesOnDestruction() {
        ScopedTestPaths paths;
        const QString path = paths.path(QStringLiteral("cierre.finily"));
        const NotebookDocument::DocumentToolSettings ts;
        NotebookDocument doc;
        QVERIFY(doc.createNotebook(path, ThemeId::DarkBoard, BackgroundTemplate::Dots,
                                   PageFormat::Infinite, Viewport{}, ts));
        {
            BackgroundSave save;
            doc.appendStrokeWithUndo(makeLineStroke(QPointF(0, 0), QPointF(900, 90), 20000));
            save.start(doc.prepareAutosave(ts, std::nullopt, true, true, true), true);
        }
        NotebookDocument saved;
        QVERIFY(saved.loadFromFile(path));
        QCOMPARE(saved.strokes().size(), 1);
        QCOMPARE(saved.strokes().at(0).points.size(), 20001);
        QVERIFY(QFileInfo::exists(coverThumbnailPath(path))); // y espera también a la portada
    }

    void untitledAutosaveRequiresRecoveryFile() {
        const ScopedTestPaths paths;
        QVERIFY(paths.isValid());
        NotebookDocument doc;
        doc.appendStrokeWithUndo(makeLineStroke(QPointF(0, 0), QPointF(50, 50)));
        auto job = doc.prepareAutosave({});
        QVERIFY(!job.writeNotebook);
        job.autosaveFile = paths.root(); // un directorio no sirve de archivo
        QVERIFY(!NotebookDocument::executeAutosaveJob(job));
        job.autosaveFile = paths.path(QStringLiteral("recovery.json"));
        QVERIFY(NotebookDocument::executeAutosaveJob(job));
        NotebookDocument recovered;
        QVERIFY(recovered.loadFromFile(job.autosaveFile, nullptr, true));
        QCOMPARE(recovered.strokes().size(), 1);
        QVERIFY(recovered.isDirty());
    }

    void failedBackgroundSaveStaysDirty() {
        ScopedTestPaths paths;
        QVERIFY(QDir().mkpath(paths.path(QStringLiteral("cerrada"))));
        const QString folder = paths.path(QStringLiteral("cerrada"));
        const QString path = folder + QStringLiteral("/nota.finily");
        const NotebookDocument::DocumentToolSettings ts;
        NotebookDocument doc;
        QVERIFY(doc.createNotebook(path, ThemeId::DarkBoard, BackgroundTemplate::Dots,
                                   PageFormat::Infinite, Viewport{}, ts));
        QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::ExeOwner);
        if (QFileInfo(folder).isWritable()) {
            QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
            QSKIP("Este usuario puede escribir en cualquier carpeta");
        }
        BackgroundSave save;
        // Aunque no hubiera cambios: si el usuario pidió guardar y falló, no puede quedar como guardado.
        save.start(doc.prepareAutosave(ts, std::nullopt, true, true, true), true);
        auto result = save.finish(doc);
        QVERIFY(result && !result->ok);
        QVERIFY(doc.isDirty());
        doc.appendStrokeWithUndo(makeLineStroke(QPointF(0, 0), QPointF(50, 50)));
        QVERIFY(!doc.saveToFile(path, ts));
        QVERIFY(doc.isDirty());
        QFile::setPermissions(folder, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);

        NotebookDocument previous;
        QVERIFY(previous.loadFromFile(path)); // el archivo anterior sigue entero
        NotebookDocument recovered;
        QVERIFY(recovered.loadAutosave()); // y la copia de recuperación sabe que falta guardar
        QVERIFY(recovered.isDirty());
        save.start(doc.prepareAutosave(ts, std::nullopt, true, true, true), true);
        result = save.finish(doc);
        QVERIFY(result && result->ok);
        QVERIFY(!doc.isDirty());
    }

    void coverIsRedrawnOnlyWhenFirstPageChanges() {
        ScopedTestPaths paths;
        const QString path = paths.path(QStringLiteral("portada.finily"));
        const NotebookDocument::DocumentToolSettings ts;
        NotebookDocument doc;
        QVERIFY(doc.createNotebook(path, ThemeId::DarkBoard, BackgroundTemplate::Dots,
                                   PageFormat::A4, Viewport{}, ts));
        QVERIFY(doc.insertPages(1, {PageData{}}));
        QVERIFY(doc.goToPage(0));
        doc.appendStrokeWithUndo(makeLineStroke(QPointF(10, 10), QPointF(200, 200)));
        QVERIFY(doc.saveToFile(path, ts));
        const QString thumb = coverThumbnailPath(path);
        // Una marca en lugar de la portada permite ver si se volvió a dibujar.
        QImage mark(8, 8, QImage::Format_RGB32);
        mark.fill(Qt::magenta);
        QVERIFY(mark.save(thumb, "PNG"));
        const auto age = [&] {
            QFile f(thumb);
            return f.open(QIODevice::ReadWrite)
                && f.setFileTime(QDateTime::currentDateTime().addSecs(-600), QFileDevice::FileModificationTime);
        };
        QVERIFY(age());
        QVERIFY(doc.goToPage(1));
        doc.appendStrokeWithUndo(makeLineStroke(QPointF(10, 10), QPointF(200, 200)));
        QVERIFY(doc.saveToFile(path, ts));
        QCOMPARE(loadOrGenerateCoverThumbnail(path, QFileInfo(path).lastModified()).size(), QSize(8, 8));

        QVERIFY(doc.goToPage(0));
        doc.appendStrokeWithUndo(makeLineStroke(QPointF(10, 90), QPointF(200, 90)));
        QVERIFY(doc.saveToFile(path, ts));
        QVERIFY(loadOrGenerateCoverThumbnail(path, QFileInfo(path).lastModified()).size() != QSize(8, 8));

        // «Guardar como» necesita su propia portada aunque la primera página no haya cambiado.
        const QString copy = paths.path(QStringLiteral("portada2.finily"));
        QVERIFY(doc.saveToFile(copy, ts, true));
        QVERIFY(QFileInfo::exists(coverThumbnailPath(copy)));
    }

    // Con FINILY_ROUNDTRIP_DIR=carpeta comprueba (sobre copias) que abrir y guardar no altera documentos reales.
    void realDocumentsRoundTrip() {
        const QString source = qEnvironmentVariable("FINILY_ROUNDTRIP_DIR");
        if (source.isEmpty())
            QSKIP("Sin FINILY_ROUNDTRIP_DIR");
        ScopedTestPaths paths;
        QDirIterator it(source, {QStringLiteral("*.finily")}, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        int count = 0, strokes = 0, points = 0, images = 0;
        while (it.hasNext()) {
            const QString original = it.next();
            const QString path = paths.path(QStringLiteral("copia_%1.finily").arg(++count));
            QVERIFY(QFile::copy(original, path));
            QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
            const auto name = original.toUtf8();
            const QJsonObject before = loadDocumentFromFile(path);
            QElapsedTimer t;
            t.start();
            NotebookDocument doc;
            QVERIFY2(doc.loadFromFile(path), name.constData());
            const double openMs = double(t.nsecsElapsed()) / 1e6;
            const QVector<PageData> loaded = doc.pages();
            t.start();
            BackgroundSave save;
            save.start(doc.prepareAutosave({}, std::nullopt, true, true, true), true);
            const double blockMs = double(t.nsecsElapsed()) / 1e6;
            const auto result = save.finish(doc);
            const double diskMs = double(t.nsecsElapsed()) / 1e6;
            QVERIFY2(result && result->ok, name.constData());
            const QJsonObject after = loadDocumentFromFile(path);
            qInfo("%s: abrir %.1f · bloqueo %.1f · disco %.1f ms", name.constData(), openMs, blockMs, diskMs);

            NotebookDocument again;
            QVERIFY2(again.loadFromFile(path), name.constData());
            QCOMPARE(again.pageCount(), int(loaded.size()));
            QCOMPARE(again.currentPageIndex(), doc.currentPageIndex());
            for (int p = 0; p < loaded.size(); ++p) {
                const PageData& a = loaded.at(p);
                const PageData& b = again.page(p);
                QCOMPARE(b.strokes.size(), a.strokes.size());
                QCOMPARE(b.shapes.size(), a.shapes.size());
                QCOMPARE(b.texts.size(), a.texts.size());
                QCOMPARE(b.images.size(), a.images.size());
                for (int i = 0; i < a.strokes.size(); ++i) {
                    const auto& u = a.strokes.at(i).points;
                    const auto& v = b.strokes.at(i).points;
                    QCOMPARE(v.size(), u.size());
                    for (int k = 0; k < u.size(); ++k)
                        QVERIFY(u[k].x == v[k].x && u[k].y == v[k].y && u[k].pressure == v[k].pressure
                                && u[k].timestampMs == v[k].timestampMs && u[k].tiltX == v[k].tiltX
                                && u[k].tiltY == v[k].tiltY);
                    points += int(u.size());
                }
                for (int i = 0; i < a.images.size(); ++i) {
                    QCOMPARE(b.images.at(i).image, a.images.at(i).image);
                    QCOMPARE(b.images.at(i).rect, a.images.at(i).rect);
                }
                strokes += int(a.strokes.size());
                images += int(a.images.size());
                for (int i = 0; i < a.shapes.size(); ++i)
                    QCOMPARE(b.shapes.at(i).vertices, a.shapes.at(i).vertices);
                for (int i = 0; i < a.texts.size(); ++i)
                    QCOMPARE(b.texts.at(i).text, a.texts.at(i).text);
                // Todo lo demás (colores, enlaces, estilos): el JSON que llegó al disco es el del documento abierto.
                bool valid = true;
                QVERIFY2(after.value("pages").toArray().at(p).toObject() == serializePage(a, valid) && valid,
                         name.constData());
            }
            // Las imágenes llegan al disco con los mismos bytes que tenía el archivo original.
            for (int p = 0; p < after.value("pages").toArray().size() && before.value("version").toInt() == 5; ++p) {
                const auto was = before.value("pages").toArray().at(p).toObject().value("images").toArray();
                const auto now = after.value("pages").toArray().at(p).toObject().value("images").toArray();
                QCOMPARE(now.size(), was.size());
                for (int i = 0; i < was.size(); ++i)
                    QVERIFY2(now.at(i).toObject().value("png") == was.at(i).toObject().value("png"), name.constData());
            }
            // Informativo: páginas que cambian porque al abrir se completan campos de versiones antiguas.
            const QJsonArray oldPages = before.value("pages").toArray(), newPages = after.value("pages").toArray();
            int different = 0;
            for (int p = 0; p < oldPages.size(); ++p)
                different += oldPages.at(p) != newPages.at(p);
            if (before.value("version").toInt() == 5 && different > 0)
                qInfo("  %d de %d páginas con el JSON distinto al original", different, int(oldPages.size()));
        }
        qInfo("%d documentos, %d trazos, %d puntos, %d imágenes", count, strokes, points, images);
        QVERIFY(count > 0);
    }

    void pdfCacheIsHalvedOnModestComputers() {
        constexpr qint64 gb = 1024LL * 1024 * 1024;
        const auto big = PdfPageCache::limitsFor(16 * gb);
        QCOMPARE(big.bytes, 128LL * 1024 * 1024);
        const auto small = PdfPageCache::limitsFor(4 * gb - 200LL * 1024 * 1024);
        QCOMPARE(small.bytes, big.bytes / 2);
        QCOMPARE(PdfPageCache::limitsFor(0).bytes, big.bytes); // sin dato: como siempre
    }

    void layersRoundTripPreservesVisibilityLockOpacityAndItemIds() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(QStringLiteral("capas.finily"));

        PageData page;
        page.layers = {
            {QStringLiteral("l_base"), QStringLiteral("Base"), true, true, 0.85},
            {QStringLiteral("l_top"), QStringLiteral("Notas"), false, false, 0.55},
        };
        page.activeLayerId = QStringLiteral("l_top");

        Stroke st;
        st.id = QStringLiteral("st_1");
        st.layerId = QStringLiteral("l_base");
        st.color = QColor("#111827");
        st.size = 2.0;
        st.points = {{10, 10, 0.5, 1}, {80, 10, 0.5, 2}};
        st.bounds = QRectF(10, 10, 70, 2);
        page.strokes.append(st);

        ShapeItem sh = makeShape(ShapeKind::Line, {{20, 40}, {100, 40}});
        sh.id = QStringLiteral("sh_1");
        sh.layerId = QStringLiteral("l_top");
        page.shapes.append(sh);

        TextItem tx;
        tx.id = QStringLiteral("tx_1");
        tx.layerId = QStringLiteral("l_top");
        tx.pos = {30, 60};
        tx.text = QStringLiteral("Hola");
        tx.fontSize = 18.0;
        tx.color = QColor("#111827");
        page.texts.append(tx);

        ImageItem img;
        img.id = QStringLiteral("im_1");
        img.layerId = QStringLiteral("l_base");
        img.rect = QRectF(120, 20, 40, 30);
        img.image = QImage(20, 15, QImage::Format_ARGB32_Premultiplied);
        img.image.fill(Qt::red);
        page.images.append(img);

        const QJsonObject root = documentSettings(ShapeKind::Line, true, true, false,
                                                  PressureProfile::Light, ThemeId::PaperLight,
                                                  BackgroundTemplate::Grid, Viewport{}, PageFormat::A4);
        QVERIFY(serializeDocumentToFile(file, {page}, 0, root, true));
        QString loadErr;
        const QJsonObject loadedRoot = loadDocumentFromFile(file, &loadErr);
        QVERIFY2(!loadedRoot.isEmpty(), qPrintable(loadErr));
        const QJsonArray loadedPages = loadedRoot.value(QStringLiteral("pages")).toArray();
        QCOMPARE(loadedPages.size(), 1);
        const auto decoded = decodePageImages(loadedPages);
        const PageData lp = deserializePage(loadedPages.at(0).toObject(),
                                            decoded.isEmpty() ? QVector<DecodedImage>{} : decoded.at(0));
        QCOMPARE(lp.layers.size(), 2);
        QCOMPARE(lp.activeLayerId, QStringLiteral("l_top"));
        QCOMPARE(lp.layers[0].id, QStringLiteral("l_base"));
        QCOMPARE(lp.layers[0].name, QStringLiteral("Base"));
        QVERIFY(lp.layers[0].visible);
        QVERIFY(lp.layers[0].locked);
        QVERIFY(std::abs(lp.layers[0].opacity - 0.85) < 1e-3);
        QCOMPARE(lp.layers[1].id, QStringLiteral("l_top"));
        QVERIFY(!lp.layers[1].visible);
        QVERIFY(!lp.layers[1].locked);
        QVERIFY(std::abs(lp.layers[1].opacity - 0.55) < 1e-3);
        QCOMPARE(lp.strokes.first().layerId, QStringLiteral("l_base"));
        QCOMPARE(lp.shapes.first().layerId, QStringLiteral("l_top"));
        QCOMPARE(lp.texts.first().layerId, QStringLiteral("l_top"));
        QCOMPARE(lp.images.first().layerId, QStringLiteral("l_base"));

        // Página antigua sin "layers": sigue serializando sin campos de capas y cargando vacío.
        PageData legacy;
        bool valid = true;
        const QJsonObject legacyJson = serializePage(legacy, valid);
        QVERIFY(valid);
        QVERIFY(!legacyJson.contains(QStringLiteral("layers")));
        QVERIFY(!legacyJson.contains(QStringLiteral("activeLayerId")));
        const PageData legacyLoaded = deserializePage(legacyJson);
        QVERIFY(legacyLoaded.layers.isEmpty());
        QVERIFY(legacyLoaded.activeLayerId.isEmpty());
    }

    void deletePagesPrunesNoteAnchorsAndSourceId() {
        NotebookDocument doc;
        doc.configureBlank(ThemeId::PaperLight, BackgroundTemplate::Blank, PageFormat::A4,
                           1.0, CoverStyle{});
        doc.mutablePage(0).id = QStringLiteral("p0");
        QVERIFY(doc.insertPages(1, {PageData{}}));
        doc.mutablePage(1).id = QStringLiteral("p1");
        doc.mutablePage(1).notesSourcePageId = QStringLiteral("p0");
        NoteAnchor toP1;
        toP1.id = QStringLiteral("a0");
        toP1.targetPageId = QStringLiteral("p1");
        doc.mutablePage(0).noteAnchors.append(toP1);

        NoteAnchor toP0;
        toP0.id = QStringLiteral("a1");
        toP0.targetPageId = QStringLiteral("p0");
        doc.mutablePage(1).noteAnchors.append(toP0);

        // Borrar p1: el anchor de p0 hacia p1 debe desaparecer.
        QVERIFY(doc.deletePages({1}, Viewport{}));
        QCOMPARE(doc.pageCount(), 1);
        QVERIFY(doc.page(0).noteAnchors.isEmpty());

        // Volver a crear p2 con notesSourcePageId = p0 y borrar p0: notesSourcePageId debe limpiarse.
        QVERIFY(doc.insertPages(1, {PageData{}}));
        doc.mutablePage(1).id = QStringLiteral("p2");
        doc.mutablePage(1).notesSourcePageId = QStringLiteral("p0");
        QVERIFY(doc.deletePages({0}, Viewport{}));
        QCOMPARE(doc.pageCount(), 1);
        QVERIFY(doc.page(0).notesSourcePageId.isEmpty());
    }

    void audioNotesStoreRejectsPathTraversal() {
        const ScopedTestPaths paths;
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString outside = dir.filePath(QStringLiteral("escape.finily"));
        const QString nb = dir.filePath(QStringLiteral("sub/demo.finily"));
        QVERIFY(QDir().mkpath(QFileInfo(nb).path()));
        QFile f(outside);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QVERIFY(f.write("secret") == 6);
        f.close();

        AudioRecording bad;
        bad.id = QStringLiteral("bad1");
        bad.fileName = QStringLiteral("../escape.finily");
        QVERIFY(AudioNotesStore::audioFilePath(nb, bad).isEmpty());
        QVERIFY(!AudioNotesStore::add(nb, bad));

        // También sembrar un manifest malicioso directamente y comprobar que list() y remove() lo ignoran.
        const QString audioDir = AudioNotesStore::directoryForNotebook(nb);
        QVERIFY(QDir().mkpath(audioDir));
        QFile manifest(QDir(audioDir).filePath(QStringLiteral("recordings.json")));
        QVERIFY(manifest.open(QIODevice::WriteOnly));
        manifest.write(R"([{"id":"bad1","fileName":"../../escape.finily","title":"x"}])");
        manifest.close();

        QVERIFY(AudioNotesStore::list(nb).isEmpty());
        QVERIFY(!AudioNotesStore::remove(nb, QStringLiteral("bad1")));
        QVERIFY(QFileInfo::exists(outside));
    }
};

QTEST_MAIN(TestDocumentAndPdf)
#include "test_document_and_pdf.moc"
