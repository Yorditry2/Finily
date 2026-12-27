#include "TestHelpers.h"

#include "core/FontCatalog.h"
#include "core/Types.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/PdfEngine.h"
#include "engine/PageBackdrop.h"
#include "engine/TextEngine.h"

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>

using namespace finily;

class TestTextAndSlides : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        finily::registerBundledFonts();
    }

    void bundledFontsAreRegistered() {
        QCOMPARE(finily::bundledFonts().size(), 12);
        QCOMPARE(finily::bundledFonts().first().index, 0);
        QCOMPARE(finily::bundledFonts().last().index, 11);
        QVERIFY(QFile::exists(QStringLiteral(":/resources/fonts/InterVariable.ttf")));
        QVERIFY(QFile::exists(QStringLiteral(":/resources/fonts/STIXTwoText.ttf")));
        QVERIFY(QFile::exists(QStringLiteral(":/resources/fonts/PatrickHand.ttf")));
        QVERIFY(QFile::exists(QStringLiteral(":/resources/fonts/DancingScript.ttf")));
        const QFont font = finily::makeCatalogFont(3, 24.0, true, false);
        QVERIFY(font.pixelSize() > 0);
        QVERIFY(font.bold());
    }

    void layoutTextItemWrapAlignAndLists() {
        TextItem item;
        item.id = QStringLiteral("wrap");
        item.pos = QPointF(20.0, 30.0);
        item.text = QStringLiteral("La semejanza de triángulos permite resolver alturas y distancias "
                                   "sin medirlas directamente sobre el terreno.");
        item.fontSize = 22.0;
        item.wrapWidth = 240.0;
        item.color = Qt::black;

        const TextLayoutResult wrapped = layoutTextItem(item);
        QVERIFY(wrapped.lines.size() >= 3);
        // El word-wrap de QTextLayout puede diferir ligeramente respecto a horizontalAdvance.
        QVERIFY(wrapped.localBox.width() <= item.wrapWidth + 6.0);
        for (const auto& line : wrapped.lines)
            QVERIFY(line.lineRect.right() <= wrapped.localBox.right() + 1.0);

        item.align = TextAlign::Center;
        const TextLayoutResult centered = layoutTextItem(item);
        QVERIFY(centered.lines.size() == wrapped.lines.size());
        QVERIFY(centered.lines.first().baselinePos.x() >= wrapped.lines.first().baselinePos.x());

        item.align = TextAlign::Right;
        const TextLayoutResult right = layoutTextItem(item);
        QVERIFY(right.lines.first().baselinePos.x() >= centered.lines.first().baselinePos.x());

        item.align = TextAlign::Left;
        item.wrapWidth = 0.0;
        item.text = QStringLiteral("Primera\nSegunda\nTercera");
        item.listKind = TextListKind::Bullet;
        const TextLayoutResult bullets = layoutTextItem(item);
        QCOMPARE(bullets.lines.size(), 3);
        QCOMPARE(bullets.lines.first().prefix, QStringLiteral("• "));
        QVERIFY(bullets.lines.first().displayText.startsWith(QStringLiteral("• ")));

        item.listKind = TextListKind::Numbered;
        const TextLayoutResult numbered = layoutTextItem(item);
        QCOMPARE(numbered.lines.size(), 3);
        QCOMPARE(numbered.lines.first().prefix, QStringLiteral("1. "));
        QCOMPARE(numbered.lines.last().prefix, QStringLiteral("3. "));
    }

    void richTextEffectsRenderAndRotatedHitTest() {
        const TextEffect effects[] = {TextEffect::Shadow, TextEffect::Outline, TextEffect::Retro3D,
                                      TextEffect::Neon, TextEffect::Pill};
        for (TextEffect effect : effects) {
            TextItem item;
            item.id = QStringLiteral("fx");
            item.pos = QPointF(40.0, 60.0);
            item.text = QStringLiteral("Teorema α² + β²");
            item.fontSize = 28.0;
            item.color = QColor(QStringLiteral("#f8fafc"));
            item.effect = effect;

            QImage blank(420, 180, QImage::Format_ARGB32_Premultiplied);
            blank.fill(Qt::transparent);

            QImage image(420, 180, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            drawRichTextItem(painter, item, true);
            painter.end();

            QVERIFY(!image.isNull());
            QVERIFY(image != blank);
            const QRectF bounds = computeTextWorldBounds(item);
            QVERIFY(std::isfinite(bounds.left()) && std::isfinite(bounds.right()));
            QVERIFY(bounds.width() > 0.0 && bounds.height() > 0.0);
        }

        for (const double angle : {45.0, -30.0}) {
            TextItem item;
            item.id = QStringLiteral("rot");
            item.pos = QPointF(200.0, 150.0); // ancla NO nula en espacio mundo
            item.text = QStringLiteral("SEMEJANZA");
            item.fontSize = 30.0;
            item.rotationDeg = angle;
            item.bounds = computeTextWorldBounds(item);

            const QPolygonF quad = textOrientedQuad(item);
            QCOMPARE(quad.size(), 4);
            const QPointF center = quad.boundingRect().center();
            QVERIFY(hitTestTextItem(item, center, 2.0));
            // Un punto interior cercano a la esquina TL debe caer dentro tras
            // deshacer la rotación, incluso con item.pos desplazado.
            const QPointF nearCorner = quad[0] + (quad[1] - quad[0]) * 0.12
                                            + (quad[3] - quad[0]) * 0.12;
            QVERIFY(hitTestTextItem(item, nearCorner, 2.0));
            QVERIFY(!hitTestTextItem(item, center + QPointF(900.0, 900.0), 2.0));
        }
    }

    void pageBackdropPaintsGradient() {
        const QRectF sheet = sheetRectForPageFormat(PageFormat::Slide16x9);
        QVERIFY(!sheet.isEmpty());
        PageBackdrop backdrop;
        backdrop.solidColor = QColor(QStringLiteral("#132a23"));
        backdrop.gradientEndColor = QColor(QStringLiteral("#0f172a"));

        QImage canvas(640, 360, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::black);
        QPainter painter(&canvas);
        painter.setWindow(sheet.toRect());
        drawPageBackdrop(painter, sheet, backdrop);
        painter.end();
        QVERIFY(canvas.pixelColor(320, 180) != QColor(Qt::black));
        QVERIFY(canvas.pixelColor(10, 10) != canvas.pixelColor(630, 350));
    }

    void presentationRoundTripAndVectorPdfExport() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("clase.finily"));
        const ThemeConfig theme = getThemeConfig(ThemeId::PaperLight);

        PageBackdrop backdrop;
        backdrop.solidColor = QColor(QStringLiteral("#132a23"));
        backdrop.gradientEndColor = QColor(QStringLiteral("#0f172a"));
        backdrop.gradientAngleDeg = 135.0;
        // Presentación creada con una versión anterior: fondo + texto de capa base.
        PageData slide;
        slide.backdrop = backdrop;
        TextItem title = test::makeText(QPointF(-560.0, -260.0), QStringLiteral("Semejanza"), 48.0);
        title.baseLayer = true;
        slide.texts.append(title);
        const QVector<PageData> pages = {slide};

        TextItem rich = pages.first().texts.first();
        rich.id = QStringLiteral("rich-effects");
        rich.wrapWidth = 460.0;
        rich.rotationDeg = -30.0;
        rich.listKind = TextListKind::Bullet;
        rich.effect = TextEffect::Outline;
        rich.effectColor = QColor(QStringLiteral("#fbbf24"));
        rich.bounds = computeTextWorldBounds(rich);
        QVERIFY(rich.baseLayer);

        QVector<PageData> exportPages = pages;
        exportPages.first().texts.first() = rich;

        const QJsonObject settings = documentSettings(
            ShapeKind::Triangle, true, true, false, PressureProfile::Light, ThemeId::PaperLight,
            BackgroundTemplate::Blank, Viewport{}, PageFormat::Slide16x9, 1.0, -1, 0, QColor(),
            DocumentKind::Presentation);
        QVERIFY(serializeDocumentToFile(path, exportPages, 0, settings));

        const QJsonObject loaded = loadDocumentFromFile(path);
        QVERIFY(!loaded.isEmpty());
        QCOMPARE(loaded.value(QStringLiteral("docKind")).toInt(-1), int(DocumentKind::Presentation));
        const PageData restored = deserializePage(
            loaded.value(QStringLiteral("pages")).toArray().at(0).toObject());
        QVERIFY(restored.backdrop.has_value());
        QCOMPARE(restored.backdrop->gradientEndColor, backdrop.gradientEndColor);
        QVERIFY(!restored.texts.isEmpty());
        const auto it = std::find_if(restored.texts.cbegin(), restored.texts.cend(),
                                     [](const TextItem& t) { return t.id == QStringLiteral("rich-effects"); });
        QVERIFY(it != restored.texts.cend());
        QVERIFY(it->baseLayer);
        QCOMPARE(it->listKind, TextListKind::Bullet);
        QCOMPARE(it->effect, TextEffect::Outline);
        QCOMPARE(it->effectColor, QColor(QStringLiteral("#fbbf24")));
        QVERIFY(std::abs(it->rotationDeg + 30.0) < 1e-6);
        QVERIFY(std::abs(it->wrapWidth - 460.0) < 1e-6);

        const QString pdfPath = dir.filePath(QStringLiteral("clase.pdf"));
        QVERIFY(exportPagesToPdf(pdfPath, exportPages, theme, BackgroundTemplate::Blank,
                                 PageFormat::Slide16x9));
        QFile file(pdfPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray pdf = file.readAll();
        QVERIFY(pdf.startsWith(QByteArrayLiteral("%PDF-")));
        QVERIFY(pdf.size() > 1000);

        const QRegularExpression mediaBox(QStringLiteral("/MediaBox\\s*\\[\\s*[\\d.]+\\s+[\\d.]+\\s+([\\d.]+)\\s+([\\d.]+)"));
        const auto match = mediaBox.match(QString::fromLatin1(pdf.constData(), qMin(4096, pdf.size())));
        if (match.hasMatch()) {
            const double w = match.captured(1).toDouble();
            const double h = match.captured(2).toDouble();
            QVERIFY(w > h); // diapositiva 16:9 apaisada
        }
    }

    void smallWorldFontSizeScalesSmoothlyAndCalcResultRoundTrips() {
        TextItem a;
        a.id = QStringLiteral("calc-a");
        a.text = QStringLiteral("930");
        a.fontFamilyIndex = 8; // Kalam
        a.color = QColor(QStringLiteral("#0f766e"));
        a.fontSize = 4.25;
        const QRectF ba = computeTextWorldBounds(a);

        TextItem b = a;
        b.fontSize = 4.75;
        const QRectF bb = computeTextWorldBounds(b);

        // Sin cuantización a enteros: 4.75 debe ser estrictamente más ancho que 4.25.
        QVERIFY(bb.width() > ba.width() * 1.08);
        QVERIFY(bb.height() > ba.height() * 1.08);

        // Serialización y carga de un texto con fontSize < 1 (zoom 20x).
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("tiny.finily"));
        PageData page;
        TextItem tiny = a;
        tiny.id = QStringLiteral("text-tiny");
        tiny.fontSize = 0.65;
        tiny.bounds = computeTextWorldBounds(tiny);
        page.texts.append(tiny);

        const QJsonObject settings = documentSettings(
            ShapeKind::Triangle, true, true, false, PressureProfile::Light, ThemeId::PaperCream,
            BackgroundTemplate::Blank, Viewport{}, PageFormat::Infinite);
        QVERIFY(serializeDocumentToFile(path, {page}, 0, settings));
        const QJsonObject loaded = loadDocumentFromFile(path);
        const PageData restored = deserializePage(
            loaded.value(QStringLiteral("pages")).toArray().at(0).toObject());
        QCOMPARE(restored.texts.size(), 1);
        QVERIFY(std::abs(restored.texts.first().fontSize - 0.65) < 1e-6);
    }
};

QTEST_MAIN(TestTextAndSlides)
#include "test_text_and_slides.moc"
