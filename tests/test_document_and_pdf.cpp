#include "TestHelpers.h"

#include "core/Types.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/NotebookDocument.h"
#include "engine/PdfEngine.h"
#include "engine/PdfImport.h"
#include "engine/PdfPageCache.h"
#include "engine/SlideTemplates.h"
#include "engine/StickerLibrary.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QImage>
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

class TestDocumentAndPdf : public QObject {
    Q_OBJECT

private slots:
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
        QHash<QString, QVector<ImageItem>> pdfSources;
        const auto pagesArray = loaded.value("pages").toArray();
        QCOMPARE(pagesArray.size(), 1);
        const PageData restored = deserializePage(pagesArray.at(0).toObject(), pdfSources);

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
        PageData page1;
        page1.texts.push_back(TextItem{"t1", QPointF(10, 10), "Primero", QColor("#ffffff"), 16.0,
                                       QRectF(10, 10, 50, 20), QString(), false});
        QVERIFY(serializeDocumentToFile(filePath, {page1}, 0, settings, true));

        PageData page2;
        page2.texts.push_back(TextItem{"t2", QPointF(20, 20), "Segundo", QColor("#ffffff"), 16.0,
                                       QRectF(20, 20, 50, 20), QString(), false});
        QVERIFY(!serializeDocumentToFile(filePath, {page2}, 0, settings, true));

        QHash<QString, QVector<ImageItem>> pdfSources;
        const QJsonObject loaded = loadDocumentFromFile(filePath);
        const PageData restored = deserializePage(loaded.value("pages").toArray().at(0).toObject(),
                                                  pdfSources);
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
        const QJsonObject settings = documentSettings(
            ShapeKind::Line, true, true, false, PressureProfile::Light, ThemeId::DarkBoard,
            BackgroundTemplate::Engineering, Viewport{}, PageFormat::A4);
        QVERIFY(serializeDocumentToFile(filePath, {p0, p1}, 0, settings, true));
        const QJsonObject loadedRoot = loadDocumentFromFile(filePath);
        QVERIFY(!loadedRoot.isEmpty());
        QCOMPARE(loadedRoot.value("template").toInt(), int(BackgroundTemplate::Engineering));

        QHash<QString, QVector<ImageItem>> pdfSources;
        const QJsonArray pages = loadedRoot.value("pages").toArray();
        QCOMPARE(pages.size(), 2);
        const PageData dp0 = deserializePage(pages[0].toObject(), pdfSources);
        const PageData dp1 = deserializePage(pages[1].toObject(), pdfSources);
        QVERIFY(dp0.background.has_value());
        QCOMPARE(*dp0.background, BackgroundTemplate::Cornell);
        QVERIFY(dp1.background.has_value());
        QCOMPARE(*dp1.background, BackgroundTemplate::Isometric);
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

        const QStringList cats = stickerCategories();
        QVERIFY(cats.contains(QStringLiteral("Física")));
        QVERIFY(cats.contains(QStringLiteral("Química")));
        QVERIFY(cats.contains(QStringLiteral("Biología")));

        const QVector<StickerTemplate> all = allStickerTemplates();
        const ThemeConfig theme = getThemeConfig(ThemeId::DarkBoard);
        for (const QString& cat :
             {QStringLiteral("Física"), QStringLiteral("Química"), QStringLiteral("Biología")}) {
            int count = 0;
            for (const auto& tpl : all) {
                if (tpl.category == cat) {
                    ++count;
                    const InstantiatedSticker inst = instantiateSticker(
                        tpl, QPointF(0, 0), theme, StickerStyle::CleanWithTitle, 1.0);
                    QVERIFY(!inst.shapes.isEmpty());
                    const QPixmap thumb =
                        renderStickerThumbnail(tpl, QSize(160, 74), theme, StickerStyle::DiagramOnly);
                    QVERIFY(!thumb.isNull());
                }
            }
            QVERIFY(count >= 3);
        }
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
        Stroke plain = test::makeLineStroke(QPointF(0, 10), QPointF(50, 10), 6);
        plain.pressureProfile = PressureProfile::Firm;
        page.strokes = {custom, plain};
        bool valid = true;
        const QJsonObject json = serializePage(page, valid);
        QVERIFY(valid);
        QHash<QString, QVector<ImageItem>> sources;
        const PageData loaded = deserializePage(json, sources);
        QCOMPARE(loaded.strokes.size(), 2);
        QCOMPARE(loaded.strokes[0].pressureProfile, PressureProfile::Custom);
        QVERIFY(loaded.strokes[0].pressureCurve == custom.pressureCurve);
        QCOMPARE(loaded.strokes[1].pressureProfile, PressureProfile::Firm);
        QVERIFY(!json.value("strokes").toArray()[1].toObject().contains("pressureCurve"));

        // Trazo viejo sin campos: sigue cargando con su perfil y curva por defecto.
        QJsonObject legacy = json.value("strokes").toArray()[1].toObject();
        legacy.remove("pressureProfile");
        legacy.remove("pressureCurve");
        QJsonObject legacyPage{{"strokes", QJsonArray{legacy}}};
        const PageData old = deserializePage(legacyPage, sources);
        QCOMPARE(old.strokes.size(), 1);
        QCOMPARE(old.strokes[0].pressureProfile, PressureProfile::Light);
        QVERIFY(old.strokes[0].pressureCurve == PressureCurve{});

        // Custom sin curva válida degrada a Light en vez de descartar el trazo.
        QJsonObject broken = json.value("strokes").toArray()[0].toObject();
        broken.remove("pressureCurve");
        const PageData degraded = deserializePage(QJsonObject{{"strokes", QJsonArray{broken}}}, sources);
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
        QHash<QString, QVector<ImageItem>> pdfSources;
        const PageData restored =
            deserializePage(loaded.value(QStringLiteral("pages")).toArray().at(0).toObject(), pdfSources);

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
            QCOMPARE(loaded->shapes[0].solidKind, 9);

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
        richPage.texts.push_back(TextItem{QStringLiteral("empty_txt"), QPointF(10.0, 10.0),
                                          QString(), Qt::black, 0.0, QRectF(), QString(), false});
        richPage.texts.push_back(TextItem{QStringLiteral("zero_font"), QPointF(20.0, 20.0),
                                          QStringLiteral("ZeroFont"), Qt::black, -4.0,
                                          QRectF(), QString(), false});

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
        page.images.push_back(img);

        const auto settings = documentSettings(ShapeKind::Triangle, true, true, false,
                                               PressureProfile::Light, ThemeId::PaperLight,
                                               BackgroundTemplate::Grid, Viewport{},
                                               PageFormat::A4, 1.0, -1, 0, QColor());
        QVERIFY(serializeDocumentToFile(path, {page}, 0, settings));

        QHash<QString, QVector<ImageItem>> pdfSources;
        const QJsonObject loaded = loadDocumentFromFile(path);
        const QJsonArray pagesArr = loaded.value(QStringLiteral("pages")).toArray();
        QCOMPARE(pagesArr.size(), 1);
        const PageData restored = deserializePage(pagesArr.at(0).toObject(), pdfSources);
        QCOMPARE(restored.texts.size(), 1);
        QCOMPARE(restored.texts[0].fontFamilyIndex, 2);
        QCOMPARE(restored.texts[0].bold, true);
        QCOMPARE(restored.texts[0].italic, true);
        QCOMPARE(restored.images.size(), 1);
        QVERIFY(std::abs(restored.images[0].opacity - 0.45) < 1e-4);
    }
    void presentationBackdropAndTextEffectsRoundTrip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("diapositivas.finily"));
        const ThemeConfig theme = getThemeConfig(ThemeId::PaperCream);

        PageBackdrop backdrop;
        backdrop.solidColor = QColor(QStringLiteral("#f8f4e8"));
        backdrop.gradientEndColor = QColor(QStringLiteral("#fde68a"));
        backdrop.gradientAngleDeg = 135.0;
        PageData slide = buildSlidePage(SlideLayoutKind::ProblemHalfBoard, theme, 3,
                                        QStringLiteral("RM"), QStringLiteral("Semejanza"), backdrop);
        QVERIFY(slide.backdrop.has_value());

        TextItem fx = slide.texts.first();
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

        QHash<QString, QVector<ImageItem>> pdfSources;
        const PageData restored = deserializePage(
            loaded.value(QStringLiteral("pages")).toArray().at(0).toObject(), pdfSources);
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
        QVERIFY(exportPagesToPdf(pdfPath, {slide}, theme, BackgroundTemplate::Blank,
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

            auto paint = [&] {
                QImage canvas(pixels, QImage::Format_ARGB32_Premultiplied);
                canvas.setDevicePixelRatio(c.dpr);
                canvas.fill(Qt::white);
                QPainter p(&canvas);
                p.translate(vp.x, vp.y);
                p.scale(vp.zoom, vp.zoom);
                p.setRenderHint(QPainter::SmoothPixmapTransform, true);
                drawPdfPage(p, page, vp, c.dpr, visible);
                p.end();
                return canvas;
            };
            QSignalSpy rendered(&PdfPageCache::instance(), &PdfPageCache::pageRendered);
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
                           1.0, CoverStyle{-1, 0});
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
        QVERIFY(reopened.saveToFile(nbPath, NotebookDocument::DocumentToolSettings{}, false));

        NotebookDocument reloadedTitles;
        QVERIFY(reloadedTitles.loadFromFile(nbPath, nullptr, false));
        QCOMPARE(reloadedTitles.pageTitle(0), QStringLiteral("Triángulos notables"));
        QCOMPARE(reloadedTitles.pageTitle(4), QStringLiteral("Teorema de Poncelet"));
        QVERIFY(reloadedTitles.pageTitle(1).isEmpty());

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
};

QTEST_MAIN(TestDocumentAndPdf)
#include "test_document_and_pdf.moc"
