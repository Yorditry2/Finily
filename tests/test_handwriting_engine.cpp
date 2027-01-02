#include "TestHelpers.h"
#include "core/FontCatalog.h"
#include "core/Types.h"
#include "engine/HandwritingRefiner.h"
#include "engine/InkEngine.h"
#include "engine/OcrModelDownloader.h"
#include "engine/SpanishLineFusion.h"
#include "engine/SpanishTextCorrector.h"
#include "engine/TextOcrEngine.h"
#include "engine/UpdateManager.h"

#include <QElapsedTimer>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QUrl>
#include <QtTest/QtTest>

#include <cmath>

using namespace finily;
using namespace finily::test;

namespace {

Stroke makePoly(const QString& id, const QVector<QPointF>& pts, double size = 2.6,
                ToolType tool = ToolType::Pen, QColor color = QColor(QStringLiteral("#18181b"))) {
    Stroke s;
    s.id = id;
    s.tool = tool;
    s.color = std::move(color);
    s.size = size;
    for (qsizetype i = 0; i < pts.size(); ++i)
        s.points.push_back({pts[i].x(), pts[i].y(), 0.6, i * 10, 0.0, 0.0});
    s.bounds = computeBounds(s.points, s.size * 0.7);
    return s;
}

QImage renderFontLine(int fontIndex, const QString& text, int pixelSize = 56) {
    QImage img(1200, 140, QImage::Format_RGB888);
    img.fill(Qt::white);
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.setPen(Qt::black);
    QFont f = makeCatalogFont(fontIndex, pixelSize);
    p.setFont(f);
    p.drawText(QRect(24, 12, 1150, 116), Qt::AlignLeft | Qt::AlignVCenter, text);
    p.end();

    // Tight crop with white margin
    int minX = img.width(), maxX = 0, minY = img.height(), maxY = 0;
    for (int y = 0; y < img.height(); ++y) {
        const uchar* row = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            if (row[3 * x] < 245) {
                minX = std::min(minX, x);
                maxX = std::max(maxX, x);
                minY = std::min(minY, y);
                maxY = std::max(maxY, y);
            }
        }
    }
    if (maxX < minX)
        return {};
    const int pad = 12;
    const QRect crop = QRect(minX - pad, minY - pad, (maxX - minX) + 2 * pad, (maxY - minY) + 2 * pad)
                           .intersected(img.rect());
    return img.copy(crop);
}

} // namespace

class TestHandwritingEngine : public QObject {
    Q_OBJECT

private slots:
    void fontCatalogIncludesHandwritingPresets() {
        const auto& fonts = bundledFonts();
        QVERIFY(fonts.size() >= 12);
        QCOMPARE(QString::fromLatin1(bundledFontAt(0).id), QStringLiteral("inter"));
        QCOMPARE(QString::fromLatin1(bundledFontAt(1).id), QStringLiteral("caveat"));
        QCOMPARE(QString::fromLatin1(bundledFontAt(8).id), QStringLiteral("kalam"));
        QCOMPARE(QString::fromLatin1(bundledFontAt(9).id), QStringLiteral("stix-two-text"));
        QCOMPARE(QString::fromLatin1(bundledFontAt(10).id), QStringLiteral("patrick-hand"));
        QCOMPARE(QString::fromLatin1(bundledFontAt(11).id), QStringLiteral("dancing-script"));

        // Verify Spanish glyphs render with non-zero bounding box in PatrickHand and DancingScript.
        for (int idx : {10, 11}) {
            const QFont f = makeCatalogFont(idx, 28.0);
            const QFontMetricsF fm(f);
            QVERIFY(fm.horizontalAdvance(QStringLiteral("¿Cómo estás, niño? áéíóúñ¡")) > 50.0);
        }
    }

    void refinerStraightensParagraphPreservesSpanishAccentsAndSkipsDrawings() {
        // Two tilted lines with an 'i' dot and an acute accent.
        QVector<Stroke> strokes = {
            makePoly(QStringLiteral("r1_a"), {{20, 100}, {22, 132}, {36, 130}, {38, 102}}),
            makePoly(QStringLiteral("r1_i"), {{50, 106}, {52, 136}}),
            makePoly(QStringLiteral("r1_dot"), {{51, 92}, {53, 94}}),
            makePoly(QStringLiteral("r1_e"), {{68, 120}, {84, 112}, {78, 106}, {68, 118}, {82, 134}}),
            makePoly(QStringLiteral("r1_acc"), {{76, 94}, {82, 88}}),

            makePoly(QStringLiteral("r2_h"), {{22, 168}, {24, 212}, {34, 192}, {44, 210}}),
            makePoly(QStringLiteral("r2_o"), {{56, 186}, {68, 184}, {70, 208}, {56, 208}, {56, 186}}),
            makePoly(QStringLiteral("r2_l"), {{84, 170}, {86, 212}}),
            makePoly(QStringLiteral("r2_a"), {{100, 188}, {114, 186}, {114, 210}, {100, 210}, {100, 188}}),
        };
        QSet<QString> ids;
        for (const auto& s : strokes)
            ids.insert(s.id);

        QVERIFY(looksLikeHandwritingStrokes(strokes, ids));

        HandwritingRefinerOptions opts;
        opts.preserveNaturalSlant = true;
        opts.snapToPaperLines = true;
        opts.paperStepWorld = 32.0;
        opts.skipDrawings = true;

        QVERIFY(refineHandwritingStrokes(strokes, ids, opts));

        // Dot and accent must remain above their letters.
        QVERIFY(strokes[2].bounds.bottom() <= strokes[1].bounds.top() + 8.0);
        QVERIFY(strokes[4].bounds.bottom() <= strokes[3].bounds.top() + 10.0);

        // First baseline should stay very close to a multiple of 32.0 (128.0).
        const double b1 = strokes[1].bounds.bottom();
        const double distToGrid = std::abs(b1 - std::round(b1 / 32.0) * 32.0);
        QVERIFY2(distToGrid < 10.0, qPrintable(QString("Baseline %1 not snapped to 32px grid").arg(b1)));

        // Repeat pass must be nearly idempotent.
        const QRectF firstI = strokes[1].bounds;
        refineHandwritingStrokes(strokes, ids, opts);
        QVERIFY(std::abs(strokes[1].bounds.center().y() - firstI.center().y()) < 6.0);

        // Large single drawing line must be skipped when skipDrawings == true.
        QVector<Stroke> drawing = {
            makePoly(QStringLiteral("line_big"), {{10, 50}, {320, 52}}),
        };
        const QSet<QString> drawIds{QStringLiteral("line_big")};
        QVERIFY(!looksLikeHandwritingStrokes(drawing, drawIds));
        QVERIFY(!refineHandwritingStrokes(drawing, drawIds, opts));
    }

    void textOcrSegmentsParagraphKeepingAccentsAndColumns() {
        QVector<Stroke> strokes = {
            // Column 1, row 1: "né" with floating virgulilla and acute accent.
            makePoly(QStringLiteral("c1r1_n"), {{20, 60}, {20, 90}, {34, 62}, {36, 90}}),
            makePoly(QStringLiteral("c1r1_tilde"), {{21, 50}, {34, 50}}),
            makePoly(QStringLiteral("c1r1_e"), {{48, 66}, {64, 66}, {64, 90}, {48, 90}}),
            makePoly(QStringLiteral("c1r1_acc"), {{54, 48}, {62, 42}}),
            // Column 1, row 2: "la"
            makePoly(QStringLiteral("c1r2_l"), {{22, 118}, {22, 152}}),
            makePoly(QStringLiteral("c1r2_a"), {{36, 128}, {52, 128}, {52, 152}, {36, 152}}),
            // Column 2 (far right), row 1: "ok"
            makePoly(QStringLiteral("c2r1_o"), {{320, 62}, {340, 62}, {340, 90}, {320, 90}, {320, 62}}),
            makePoly(QStringLiteral("c2r1_k"), {{352, 56}, {352, 92}, {368, 72}}),
        };
        QSet<QString> ids;
        for (const auto& s : strokes)
            ids.insert(s.id);

        const auto clusters = TextOcrEngine::segmentParagraphLines(strokes, ids, true);
        QCOMPARE(clusters.size(), 2);

        // Find the left paragraph (2 lines) and verify both accents belong to line 0.
        bool foundLeft = false;
        bool foundRight = false;
        for (const auto& c : clusters) {
            if (c.strokeIds.contains(QStringLiteral("c1r1_n"))) {
                foundLeft = true;
                QCOMPARE(c.lines.size(), 2);
                QVERIFY(c.lines[0].strokeIds.contains(QStringLiteral("c1r1_tilde")));
                QVERIFY(c.lines[0].strokeIds.contains(QStringLiteral("c1r1_acc")));
                QVERIFY(c.lines[1].strokeIds.contains(QStringLiteral("c1r2_l")));
            } else if (c.strokeIds.contains(QStringLiteral("c2r1_o"))) {
                foundRight = true;
                QCOMPARE(c.lines.size(), 1);
            }
        }
        QVERIFY(foundLeft);
        QVERIFY(foundRight);
    }

    void wideGapsStayInOneLineAndRowsBelowStaySeparate() {
        // Una "palabra" de cuatro letras de 20 px de alto.
        const auto word = [](const QString& id, double x, double y) {
            QVector<Stroke> out;
            for (int i = 0; i < 4; ++i) {
                const double l = x + i * 18.0;
                out.append(makePoly(id + QString::number(i),
                                    {{l, y}, {l + 12, y}, {l + 12, y + 20}, {l, y + 20}, {l, y}}));
            }
            return out;
        };
        const auto segment = [](const QVector<Stroke>& strokes) {
            QSet<QString> ids;
            for (const Stroke& s : strokes)
                ids.insert(s.id);
            return TextOcrEngine::segmentParagraphLines(strokes, ids, false, false, 1.0);
        };

        // Huecos de cinco alturas y la segunda palabra algo más arriba: un solo renglón.
        const QVector<Stroke> sentence = word("a", 0, 100) + word("b", 170, 86) + word("c", 340, 100);
        auto clusters = segment(sentence);
        QCOMPARE(clusters.size(), 1);
        QCOMPARE(clusters.first().lines.size(), 1);
        QCOMPARE(clusters.first().lines.first().strokeIds.size(), 12);

        // Para leerla, los huecos se recortan y la palabra baja con las demás.
        const QVector<Stroke> tidy =
            TextOcrEngine::tidyLineStrokes(sentence, clusters.first().lines.first().strokeIds);
        QCOMPARE(tidy.size(), sentence.size());
        QVERIFY(tidy.last().bounds.right() < 300.0);
        QVERIFY(std::abs(tidy[4].bounds.bottom() - tidy[0].bounds.bottom()) < 1.0);

        // Debajo es otro renglón, aunque empiece más a la derecha («ángulo / interior»).
        clusters = segment(word("a", 0, 100) + word("b", 30, 140));
        QCOMPARE(clusters.size(), 1);
        QCOMPARE(clusters.first().lines.size(), 2);

        // Lista apretada: no se pierde ni se mezcla ningún renglón.
        QVector<Stroke> list;
        for (int row = 0; row < 8; ++row)
            list += word(QString::number(row) + u'_', row % 2 * 8.0, row * 30.0);
        int lines = 0;
        for (const auto& cluster : segment(list))
            lines += int(cluster.lines.size());
        QCOMPARE(lines, 8);

        // Muy lejos, o dos columnas alineadas, siguen siendo textos aparte.
        QCOMPARE(segment(word("a", 0, 100) + word("b", 400, 100)).size(), 2);
        QCOMPARE(segment(word("a", 0, 100) + word("b", 190, 100) + word("c", 0, 140) + word("d", 190, 140)).size(), 2);
    }

    void textOcrRejectsDrawingsAndFormulas() {
        // Large closed rectangle (drawing)
        QVector<Stroke> rect = {
            makePoly(QStringLiteral("box"), {{10, 10}, {300, 10}, {300, 220}, {10, 220}, {10, 10}}),
        };
        QVERIFY(TextOcrEngine::segmentParagraphLines(rect, {QStringLiteral("box")}, true).isEmpty());

        // Long horizontal line
        QVector<Stroke> hline = {
            makePoly(QStringLiteral("hl"), {{10, 80}, {260, 82}}),
        };
        QVERIFY(TextOcrEngine::segmentParagraphLines(hline, {QStringLiteral("hl")}, true).isEmpty());

        // Math expression ending with '='
        QVector<Stroke> eq = {
            makePoly(QStringLiteral("t1"), {{20, 40}, {38, 40}, {20, 68}, {40, 68}}),
            makePoly(QStringLiteral("p1"), {{52, 54}, {72, 54}}),
            makePoly(QStringLiteral("p2"), {{62, 44}, {62, 64}}),
            makePoly(QStringLiteral("t2"), {{84, 42}, {84, 68}}),
            makePoly(QStringLiteral("e1"), {{104, 48}, {132, 48}}),
            makePoly(QStringLiteral("e2"), {{104, 60}, {132, 60}}),
        };
        QSet<QString> eqIds;
        for (const auto& s : eq)
            eqIds.insert(s.id);
        QVERIFY(TextOcrEngine::segmentParagraphLines(eq, eqIds, true).isEmpty());
    }

    void downloaderTextLatinPackTrustedAndValid() {
        const auto files = OcrModelDownloader::filesForPack(OcrModelPack::TextLatin);
        QCOMPARE(files.size(), 2);
        QVERIFY(!OcrModelDownloader::targetDirForPack(OcrModelPack::TextLatin).isEmpty());
        for (const auto& f : files) {
            QVERIFY(isSafeInstallerAssetName(f.assetName));
            QVERIFY(isSafeInstallerAssetName(f.localFileName));
            QVERIFY(f.sizeBytes > 0);
            QCOMPARE(f.sha256.size(), 64);
            QVERIFY(!f.directUrl.isEmpty());
            QVERIFY(OcrModelDownloader::isTrustedModelUrl(QUrl(f.directUrl)));
        }
        // Hugging Face official CDN and resolve-cache redirects accepted; HTTP & untrusted hosts rejected.
        QVERIFY(OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://cdn-lfs.huggingface.co/repos/ab/cd/rec.onnx"))));
        QVERIFY(OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://us.aws.cdn.hf.co/xet-bridge-us/68e48283/rec.onnx"))));
        QVERIFY(OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://huggingface.co/api/resolve-cache/models/monkt/paddleocr-onnx/7b02d0a3/languages%2Flatin%2Fdict.txt"))));
        QVERIFY(OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://huggingface.co/monkt/paddleocr-onnx/resolve/main/languages/latin/dict.txt"))
                .resolved(QUrl(QStringLiteral("/api/resolve-cache/models/monkt/paddleocr-onnx/7b02d0a3/languages%2Flatin%2Fdict.txt")))));
        QVERIFY(!OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://huggingface.co/api/resolve-cache/models/otro-usuario/otro-repo/dict.txt"))));
        QVERIFY(!OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://huggingface.co/api/resolve-cache/models/monkt/paddleocr-onnx/../../otro/dict.txt"))));
        QVERIFY(files.first().directUrl.contains(QStringLiteral("PP-OCRv6_small_rec_onnx")));
        QVERIFY(!OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("http://huggingface.co/monkt/paddleocr-onnx/resolve/main/languages/latin/rec.onnx"))));
        QVERIFY(!OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://evil.example.com/rec.onnx"))));
        QVERIFY(!OcrModelDownloader::isTrustedModelUrl(
            QUrl(QStringLiteral("https://huggingface.co/other-user/repo/resolve/main/rec.onnx"))));
        // Binary update URL policy remains strictly GitHub Yorditry2/Finily.
        QVERIFY(!isTrustedUpdateUrl(QUrl(files.first().directUrl)));
    }

    void realTextOcrInferenceSpanishAndReload() {
        auto& engine = TextOcrEngine::instance();
        QString rtErr;
        if (!engine.isRuntimeAvailable(&rtErr))
            QSKIP(qPrintable(QStringLiteral("ONNX Runtime no disponible: %1").arg(rtErr)));
        if (!engine.isModelReady())
            QSKIP("Modelo de escritura no instalado en defaultModelDir()");

        QString loadErr;
        QVERIFY2(engine.loadModel({}, &loadErr), qPrintable(loadErr));

        struct Case {
            int fontIdx;
            QString text;
        };
        const QVector<Case> cases = {
            {1, QStringLiteral("¿Cómo estás, niño?")},
            {8, QStringLiteral("El rápido cálculo de física")},
        };
        for (const auto& c : cases) {
            const QImage img = renderFontLine(c.fontIdx, c.text, 56);
            QVERIFY(!img.isNull());
            QElapsedTimer timer;
            timer.start();
            QString out;
            double conf = 0.0;
            QString err;
            QVERIFY2(engine.recognizeLineImage(img, out, conf, &err), qPrintable(err));
            const qint64 ms = timer.elapsed();
            QCOMPARE(out, c.text);
            QVERIFY2(conf > 0.75, qPrintable(QString("Low conf %1 for '%2'").arg(conf).arg(out)));
            QVERIFY2(ms < 400, qPrintable(QString("Slow inference %1 ms").arg(ms)));
            qInfo() << "[TEXT OCR WARM]" << c.text << "ms=" << ms << "conf=" << conf;
        }

        // Unload & reload cleanly
        engine.unloadModel();
        QVERIFY(!engine.isModelLoaded());
        QVERIFY2(engine.loadModel({}, &loadErr), qPrintable(loadErr));
        QVERIFY(engine.isModelLoaded());
        engine.unloadModel();
    }

    void spanishCorrectorFixesRealHandwritingMistakes() {
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("hola como estos fodo ben?")),
                 QStringLiteral("hola como estas todo bien?"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("ne alegia mucho")),
                 QStringLiteral("me alegra mucho"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("20+30+40+S0=X")),
                 QStringLiteral("20+30+40+50=X"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("3O+1O0=130")),
                 QStringLiteral("30+100=130"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("¿ Cómo estás ?")),
                 QStringLiteral("¿Cómo estás?"));

        // Must NOT alter lone variables, normal Spanish sentences, or masculine plural "como estos libros".
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("x + y = n")),
                 QStringLiteral("x + y = n"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("como estos libros")),
                 QStringLiteral("como estos libros"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("El rápido cálculo de física")),
                 QStringLiteral("El rápido cálculo de física"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("30° + 45′")),
                 QStringLiteral("30° + 45′"));
    }

    void superscriptDegreeAndPrimeMarksDetected() {
        auto makeCircle = [](const QString& id, QPointF c, double r) {
            QVector<QPointF> pts;
            for (int i = 0; i <= 12; ++i) {
                const double a = (2.0 * M_PI * i) / 12.0;
                pts.push_back(QPointF(c.x() + std::cos(a) * r, c.y() + std::sin(a) * r));
            }
            return makePoly(id, pts, 2.0);
        };

        // "30°"
        QVector<Stroke> deg = {
            makePoly(QStringLiteral("d3"), {{10, 40}, {28, 40}, {26, 56}, {16, 56}, {28, 72}, {10, 72}}),
            makePoly(QStringLiteral("d0"), {{36, 42}, {56, 42}, {56, 72}, {36, 72}, {36, 42}}),
            makeCircle(QStringLiteral("deg"), QPointF(65, 44), 4.5),
        };
        QSet<QString> degIds{QStringLiteral("d3"), QStringLiteral("d0"), QStringLiteral("deg")};
        const auto degMarks = TextOcrEngine::detectSuperscriptMarks(deg, degIds);
        QCOMPARE(degMarks.size(), 1);
        QCOMPARE(degMarks[0].symbol, QStringLiteral("°"));
        QCOMPARE(degMarks[0].strokeId, QStringLiteral("deg"));

        // "30′"
        QVector<Stroke> prime = {
            makePoly(QStringLiteral("p3"), {{10, 40}, {28, 40}, {26, 56}, {16, 56}, {28, 72}, {10, 72}}),
            makePoly(QStringLiteral("p0"), {{36, 42}, {56, 42}, {56, 72}, {36, 72}, {36, 42}}),
            makePoly(QStringLiteral("pr"), {{64, 38}, {61, 49}}),
        };
        QSet<QString> primeIds{QStringLiteral("p3"), QStringLiteral("p0"), QStringLiteral("pr")};
        const auto primeMarks = TextOcrEngine::detectSuperscriptMarks(prime, primeIds);
        QCOMPARE(primeMarks.size(), 1);
        QCOMPARE(primeMarks[0].symbol, QStringLiteral("′"));

        // "30″" (two adjacent primes)
        QVector<Stroke> dprime = prime;
        dprime.append(makePoly(QStringLiteral("pr2"), {{69, 38}, {66, 49}}));
        QSet<QString> dprimeIds = primeIds;
        dprimeIds.insert(QStringLiteral("pr2"));
        const auto dprimeMarks = TextOcrEngine::detectSuperscriptMarks(dprime, dprimeIds);
        QCOMPARE(dprimeMarks.size(), 1);
        QCOMPARE(dprimeMarks[0].symbol, QStringLiteral("″"));

        // Centered Spanish accents ("á", "é") and dot of "i" MUST NOT be detected as degree/prime.
        QVector<Stroke> accented = {
            makePoly(QStringLiteral("a"), {{10, 42}, {30, 42}, {30, 72}, {10, 72}, {10, 42}}),
            makePoly(QStringLiteral("acc"), {{18, 30}, {24, 37}}),
            makePoly(QStringLiteral("i_stem"), {{44, 44}, {44, 72}}),
            makeCircle(QStringLiteral("i_dot"), QPointF(44, 34), 3.0),
        };
        QSet<QString> accIds{
            QStringLiteral("a"), QStringLiteral("acc"),
            QStringLiteral("i_stem"), QStringLiteral("i_dot")
        };
        QVERIFY(TextOcrEngine::detectSuperscriptMarks(accented, accIds).isEmpty());
    }

    void zoomIndependentSmallWorldStrokes() {
        // Simulate strokes written at ~900% zoom (worldPerScreenPx = 1/9 ≈ 0.111, letter height ~4.0 world units).
        const double worldPerPx = 1.0 / 9.0;
        const double k = worldPerPx;
        QVector<Stroke> tiny = {
            makePoly(QStringLiteral("t_h"), {{10 * k, 10 * k}, {10 * k, 46 * k}, {18 * k, 28 * k}, {26 * k, 46 * k}}, 2.6 * k),
            makePoly(QStringLiteral("t_o"), {{34 * k, 24 * k}, {48 * k, 24 * k}, {48 * k, 46 * k}, {34 * k, 46 * k}, {34 * k, 24 * k}}, 2.6 * k),
            makePoly(QStringLiteral("t_l"), {{56 * k, 12 * k}, {56 * k, 46 * k}}, 2.6 * k),
            makePoly(QStringLiteral("t_a"), {{64 * k, 24 * k}, {78 * k, 24 * k}, {78 * k, 46 * k}, {64 * k, 46 * k}, {64 * k, 24 * k}}, 2.6 * k),
            makePoly(QStringLiteral("t_i"), {{92 * k, 24 * k}, {92 * k, 46 * k}}, 2.6 * k),
            makePoly(QStringLiteral("t_dot"), {{92 * k, 14 * k}, {93 * k, 15 * k}}, 2.6 * k),
            // Distant second column (~4.5 * baseH gap) must split cleanly even in tiny world coords.
            makePoly(QStringLiteral("c2_o"), {{300 * k, 24 * k}, {316 * k, 24 * k}, {316 * k, 46 * k}, {300 * k, 46 * k}, {300 * k, 24 * k}}, 2.6 * k),
        };
        QSet<QString> ids;
        for (const auto& s : tiny)
            ids.insert(s.id);

        QVERIFY(looksLikeHandwritingStrokes(tiny, ids, worldPerPx));
        const auto clusters = TextOcrEngine::segmentParagraphLines(tiny, ids, true, false, worldPerPx);
        QCOMPARE(clusters.size(), 2);

        // Verify HandWritingRefiner handles tiny world strokes too.
        HandwritingRefinerOptions opts;
        opts.worldPerScreenPx = worldPerPx;
        opts.skipDrawings = true;
        QVERIFY(refineHandwritingStrokes(tiny, ids, opts));
    }

    void autoModeRejectsMathGreekAndSingleChars() {
        QVERIFY(TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("a")));
        QVERIFY(TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("α")));
        QVERIFY(TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("α+0")));
        QVERIFY(TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("f(x)")));
        QVERIFY(TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("20=")));
        QVERIFY(TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("20+30")));
        QVERIFY(TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("x-y")));

        QVERIFY(!TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("todo bien")));
        QVERIFY(!TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("hola como")));
        QVERIFY(!TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("30°")));
        QVERIFY(!TextOcrEngine::looksLikeMathOrIsolatedSymbol(QStringLiteral("tema 1 - notas")));
    }

    void spanishLineAlternativesIncludesRunnerUpAndRaw() {
        const QStringList alts = spanishLineAlternatives(QStringLiteral("ne alegia mucho"));
        QVERIFY(alts.size() >= 2);
        QCOMPARE(alts.first(), QStringLiteral("me alegra mucho"));
        QVERIFY(alts.contains(QStringLiteral("ne alegia mucho")));
    }

    void fontSizingMatchesHandwrittenVisualHeight() {
        auto& engine = TextOcrEngine::instance();
        QString rtErr;
        if (!engine.isRuntimeAvailable(&rtErr))
            QSKIP(qPrintable(QStringLiteral("ONNX Runtime no disponible: %1").arg(rtErr)));
        if (!engine.isModelReady())
            QSKIP("Modelo de escritura no instalado en defaultModelDir()");

        auto makeHola = [](double targetSpanH, double strokeSize) {
            const double k = targetSpanH / 36.0;
            QVector<QPointF> oPts;
            QVector<QPointF> aPts;
            for (int i = 0; i <= 16; ++i) {
                const double ang = (2.0 * M_PI * i) / 16.0;
                oPts.push_back({(38.0 + 7.0 * std::cos(ang)) * k, (26.0 + 10.0 * std::sin(ang)) * k});
                aPts.push_back({(68.0 + 6.5 * std::cos(ang)) * k, (26.0 + 10.0 * std::sin(ang)) * k});
            }
            return QVector<Stroke>{
                makePoly(QStringLiteral("h1"), {{10 * k, 0 * k}, {10 * k, 36 * k}}, strokeSize),
                makePoly(QStringLiteral("h2"), {{10 * k, 20 * k}, {15 * k, 16 * k}, {22 * k, 18 * k}, {24 * k, 36 * k}}, strokeSize),
                makePoly(QStringLiteral("o"), oPts, strokeSize),
                makePoly(QStringLiteral("l"), {{54 * k, 0 * k}, {54 * k, 36 * k}}, strokeSize),
                makePoly(QStringLiteral("a1"), aPts, strokeSize),
                makePoly(QStringLiteral("a2"), {{74.5 * k, 16 * k}, {74.5 * k, 36 * k}}, strokeSize),
            };
        };

        struct ScaleCase { double height; double worldPerPx; int fontIndex; };
        const QVector<ScaleCase> cases = {
            {24.0, 1.0, 10},       // Patrick Hand @ 100%
            {24.0, 1.0, 11},       // Dancing Script @ 100%
            {4.0, 1.0 / 6.0, 10},  // Patrick Hand @ 600%
            {4.0, 1.0 / 6.0, 11},  // Dancing Script @ 600%
        };
        for (const auto& sc : cases) {
            const QVector<Stroke> strokes = makeHola(sc.height, 2.4 * sc.worldPerPx);
            QSet<QString> ids;
            for (const auto& s : strokes)
                ids.insert(s.id);
            HandwritingBeautifyConfig cfg;
            cfg.mode = HandwritingMode::Font;
            cfg.fontIndex = sc.fontIndex;
            cfg.followWriting = true;
            TextOcrOptions opts;
            opts.autoMode = false;
            opts.worldPerScreenPx = sc.worldPerPx;
            const TextOcrResult res = engine.recognizeParagraph(strokes, ids, cfg, opts);
            QVERIFY2(res.ok && !res.blocks.isEmpty(), qPrintable(res.error));
            const TextItem& item = res.blocks.first().item;
            constexpr double kRef = 64.0;
            QFont f = makeCatalogFont(item.fontFamilyIndex, kRef);
            f.setHintingPreference(QFont::PreferNoHinting);
            QPainterPath path;
            path.addText(QPointF(0.0, QFontMetricsF(f).ascent()), f, item.text);
            const double renderedH = path.boundingRect().height() * (item.fontSize / kRef);
            const double ratio = renderedH / sc.height;
            QVERIFY2(ratio >= 0.75 && ratio <= 1.25,
                     qPrintable(QString("font=%1 h=%2 text='%3' renderedH=%4 ratio=%5")
                                    .arg(sc.fontIndex).arg(sc.height).arg(item.text)
                                    .arg(renderedH).arg(ratio)));
        }
        engine.unloadModel();
    }

    void multiLineHolaComoEstasConsistentFontSize() {
        // Dos renglones escritos seguidos con ligera variación (~25-35%) deben unificarse en el refiner.
        QVector<Stroke> strokes = {
            // Línea 1 ("hola", altura ~34 px)
            makePoly(QStringLiteral("l1_h"), {{20, 40}, {20, 74}, {32, 58}, {36, 74}}),
            makePoly(QStringLiteral("l1_o"), {{46, 52}, {62, 52}, {62, 74}, {46, 74}, {46, 52}}),
            makePoly(QStringLiteral("l1_l"), {{72, 40}, {72, 74}}),
            makePoly(QStringLiteral("l1_a"), {{82, 52}, {98, 52}, {98, 74}, {82, 74}, {82, 52}}),
            // Línea 2 ("esta", altura ~24 px, ~30% más pequeña)
            makePoly(QStringLiteral("l2_e"), {{22, 118}, {36, 118}, {36, 134}, {22, 134}, {22, 118}}),
            makePoly(QStringLiteral("l2_s"), {{46, 118}, {58, 118}, {52, 126}, {58, 134}, {46, 134}}),
            makePoly(QStringLiteral("l2_t"), {{68, 110}, {68, 134}}),
            makePoly(QStringLiteral("l2_a"), {{80, 118}, {94, 118}, {94, 134}, {80, 134}, {80, 118}}),
        };
        QSet<QString> ids;
        for (const auto& s : strokes)
            ids.insert(s.id);
        HandwritingRefinerOptions opts;
        opts.skipDrawings = false;
        QVERIFY(refineHandwritingStrokes(strokes, ids, opts));
        const double h1 = strokes[1].bounds.height(); // 'o' de línea 1
        const double h2 = strokes[4].bounds.height(); // 'e' de línea 2
        const double ratio = std::max(h1, h2) / std::max(1.0, std::min(h1, h2));
        QVERIFY2(ratio < 1.32,
                 qPrintable(QString("Unbalanced line heights after refiner: h1=%1 h2=%2 ratio=%3")
                                .arg(h1).arg(h2).arg(ratio)));

        auto& engine = TextOcrEngine::instance();
        QString rtErr;
        if (!engine.isRuntimeAvailable(&rtErr) || !engine.isModelReady())
            return;
        auto makeGlyphsHola = [](double yTop, double totalH) {
            const double k = totalH / 36.0;
            QVector<QPointF> oPts, aPts;
            for (int i = 0; i <= 14; ++i) {
                const double ang = (2.0 * M_PI * i) / 14.0;
                oPts.push_back({(38.0 + 7.0 * std::cos(ang)) * k, yTop + (26.0 + 10.0 * std::sin(ang)) * k});
                aPts.push_back({(68.0 + 6.5 * std::cos(ang)) * k, yTop + (26.0 + 10.0 * std::sin(ang)) * k});
            }
            return QVector<Stroke>{
                makePoly(freshId(), {{10 * k, yTop}, {10 * k, yTop + 36 * k}}, 2.0),
                makePoly(freshId(), {{10 * k, yTop + 20 * k}, {15 * k, yTop + 16 * k}, {22 * k, yTop + 18 * k}, {24 * k, yTop + 36 * k}}, 2.0),
                makePoly(freshId(), oPts, 2.0),
                makePoly(freshId(), {{54 * k, yTop}, {54 * k, yTop + 36 * k}}, 2.0),
                makePoly(freshId(), aPts, 2.0),
                makePoly(freshId(), {{74.5 * k, yTop + 16 * k}, {74.5 * k, yTop + 36 * k}}, 2.0),
            };
        };
        QVector<Stroke> twoBlocks;
        twoBlocks += makeGlyphsHola(20.0, 32.0);
        twoBlocks += makeGlyphsHola(90.0, 26.0);
        QSet<QString> bIds;
        for (const auto& s : twoBlocks)
            bIds.insert(s.id);
        HandwritingBeautifyConfig cfg;
        cfg.mode = HandwritingMode::Font;
        cfg.fontIndex = 10;
        cfg.followWriting = true;
        const TextOcrResult res = engine.recognizeParagraph(twoBlocks, bIds, cfg, {});
        QVERIFY2(res.ok && !res.blocks.isEmpty(), qPrintable(res.error));
        if (res.blocks.size() >= 2) {
            const double fs0 = res.blocks[0].item.fontSize;
            const double fs1 = res.blocks[1].item.fontSize;
            QVERIFY2(std::abs(fs0 - fs1) < 0.01,
                     qPrintable(QString("Expected unified fontSize across lines: %1 vs %2").arg(fs0).arg(fs1)));
        }
        engine.unloadModel();
    }

    void smallAnnotationPreservesSmallSize() {
        // Anotación genuinamente pequeña (~6 px de alto) a zoom 1x.
        QVector<Stroke> tiny = {
            makePoly(QStringLiteral("n_h"), {{10, 10}, {10, 16}, {12, 13}, {14, 16}}, 0.8),
            makePoly(QStringLiteral("n_o"), {{16, 12}, {19, 12}, {19, 16}, {16, 16}, {16, 12}}, 0.8),
            makePoly(QStringLiteral("n_l"), {{22, 10}, {22, 16}}, 0.8),
            makePoly(QStringLiteral("n_a"), {{25, 12}, {28, 12}, {28, 16}, {25, 16}, {25, 12}}, 0.8),
        };
        QSet<QString> ids;
        for (const auto& s : tiny)
            ids.insert(s.id);
        QVERIFY(looksLikeHandwritingStrokes(tiny, ids, 1.0));
        const auto clusters = TextOcrEngine::segmentParagraphLines(tiny, ids, true, false, 1.0);
        QCOMPARE(clusters.size(), 1);
        HandwritingRefinerOptions opts;
        opts.worldPerScreenPx = 1.0;
        opts.skipDrawings = true;
        refineHandwritingStrokes(tiny, ids, opts);
        QVERIFY2(tiny[1].bounds.height() <= 8.5,
                 qPrintable(QString("Small annotation blown up: h=%1").arg(tiny[1].bounds.height())));
    }

    void spanishCorrectorRegressionCasesAndBenchmark() {
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("¿como estos?")),
                 QStringLiteral("¿cómo estás?"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("¿Cómo estas?")),
                 QStringLiteral("¿Cómo estás?"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("¿dónde esta?")),
                 QStringLiteral("¿dónde está?"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("¿estos bien?")),
                 QStringLiteral("¿estás bien?"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("ne alegia mucho")),
                 QStringLiteral("me alegra mucho"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("ho1a b1en a1egra 1ibro fáci1")),
                 QStringLiteral("hola bien alegra libro fácil"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("c0mo e5tás 8ien")),
                 QStringLiteral("como estás bien"));
        // Términos técnicos y unidades protegidos.
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("sen cos tan cm pdf svg 30cm 2x 1ro H2O mp3 tema1")),
                 QStringLiteral("sen cos tan cm pdf svg 30cm 2x 1ro H2O mp3 tema1"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("( hola )")),
                 QStringLiteral("(hola)"));

        // Benchmark: 100 iteraciones con palabras mal escritas.
        QElapsedTimer timer;
        timer.start();
        for (int i = 0; i < 100; ++i) {
            (void)correctRecognizedSpanishLine(QStringLiteral("hola como estos fodo ben ne alegia mucho"));
        }
        qInfo() << "[SPANISH CORRECTOR BENCH] 100 iters ms=" << timer.elapsed();
    }

    void spanishAcuteAccentNotStolenAsPrime() {
        // "ás": tilde inclinada sobre la 'a' justo a la izquierda de la 's'.
        QVector<Stroke> strokes = {
            makePoly(QStringLiteral("a"), {{10, 42}, {26, 42}, {26, 72}, {10, 72}, {10, 42}}),
            makePoly(QStringLiteral("acute"), {{28, 28}, {32, 39}}),
            makePoly(QStringLiteral("s"), {{36, 44}, {52, 44}, {44, 58}, {52, 72}, {36, 72}}),
        };
        QSet<QString> ids{QStringLiteral("a"), QStringLiteral("acute"), QStringLiteral("s")};
        QVERIFY(TextOcrEngine::detectSuperscriptMarks(strokes, ids).isEmpty());
    }

    void phase3SpanishFusionAndCleanLexicon() {
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("tambien")), QStringLiteral("también"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("manana")), QStringLiteral("mañana"));
        QCOMPARE(correctRecognizedSpanishLine(QStringLiteral("tambièn")), QStringLiteral("también"));
        QVERIFY(isProtectedSpanishTerm(QStringLiteral("tg")));
        QVERIFY(isProtectedSpanishTerm(QStringLiteral("ln")));
        QVERIFY(isProtectedSpanishTerm(QStringLiteral("ej")));
        QVERIFY(spanishLexiconRanks().contains(QStringLiteral("pitágoras")));
        QVERIFY(spanishLexiconRanks().contains(QStringLiteral("vértice")));

        // SpanishLineFusion: fusión multi-lectura y pistas de dos puntos ignorando i/l superpuesto.
        const QVector<QString> vocab = {
            QString(), QStringLiteral("a"), QStringLiteral("e"), QStringLiteral("i"),
            QStringLiteral("o"), QStringLiteral("n"), QStringLiteral("t"), QStringLiteral("x"),
            QStringLiteral(" "), QStringLiteral(":")
        };
        auto mkReading = [&](const QString& text, double prob) {
            CtcReading r;
            r.classes = vocab.size();
            r.steps = text.size() * 2;
            r.xOrigin = 0.0;
            r.xPerStep = 10.0;
            r.probs.assign(size_t(r.steps * r.classes), 0.0f);
            for (int t = 0; t < r.steps; ++t) {
                if (t % 2 == 0) {
                    const int c = vocab.indexOf(QString(text[t / 2]));
                    if (c > 0) {
                        r.probs[size_t(t * r.classes + c)] = float(prob);
                        r.probs[size_t(t * r.classes)] = float(1.0 - prob);
                        continue;
                    }
                }
                r.probs[size_t(t * r.classes)] = 1.0f;
            }
            return r;
        };
        LineInkHints hints;
        hints.colonXs = {80.0};
        hints.tolerance = 6.0;
        const FusedLine colonFixed = fuseSpanishReadings({mkReading(QStringLiteral("nota i to"), 0.92)}, vocab, hints);
        QVERIFY2(!colonFixed.text.contains(QStringLiteral("i:")), qPrintable(colonFixed.text));
        QVERIFY2(colonFixed.text.contains(u':'), qPrintable(colonFixed.text));

        // allClear no debe bloquear la corrección de una palabra que NO está en el léxico.
        const QVector<QString> v2 = {
            QString(), QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("s"),
            QStringLiteral("o"), QStringLiteral("t"), QStringLiteral("e"), QStringLiteral("m"),
            QStringLiteral("p"), QStringLiteral("n"), QStringLiteral(" ")
        };
        auto mk2 = [&](const QString& text, double prob) {
            CtcReading r;
            r.classes = v2.size();
            r.steps = text.size() * 2;
            r.xOrigin = 0.0;
            r.xPerStep = 10.0;
            r.probs.assign(size_t(r.steps * r.classes), 0.0f);
            for (int t = 0; t < r.steps; ++t) {
                if (t % 2 == 0) {
                    const int c = v2.indexOf(QString(text[t / 2]));
                    r.probs[size_t(t * r.classes + c)] = float(prob);
                    r.probs[size_t(t * r.classes)] = float(1.0 - prob);
                } else {
                    r.probs[size_t(t * r.classes)] = 1.0f;
                }
            }
            return r;
        };
        QVERIFY(!isReadingConclusive(mk2(QStringLiteral("esta"), 0.99), v2));
        QVERIFY(isReadingConclusive(mk2(QStringLiteral("caso"), 0.99), v2));
    }
};

QTEST_MAIN(TestHandwritingEngine)
#include "test_handwriting_engine.moc"
