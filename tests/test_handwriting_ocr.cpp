#include "TestHelpers.h"
#include "core/FontCatalog.h"
#include "core/Types.h"
#include "core/Utils.h"
#include "engine/HandwritingOcrEngine.h"
#include "engine/SpellChecker.h"
#include "engine/InkEngine.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSet>
#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

using namespace finily;

namespace {

Stroke makePolylineStroke(const QVector<QPointF>& pts,
                          double size = 2.6,
                          ToolType tool = ToolType::Pen,
                          QColor color = QColor("#f8fafc")) {
    Stroke s;
    s.id = freshId();
    s.tool = tool;
    s.color = std::move(color);
    s.size = size;
    for (qsizetype i = 0; i < pts.size(); ++i)
        s.points.push_back({pts[i].x(), pts[i].y(), 0.65, i * 12, 0.0, 0.0});
    s.bounds = computeBounds(s.points, s.size);
    return s;
}

QSet<QString> allStrokeIds(const QVector<Stroke>& strokes) {
    QSet<QString> ids;
    for (const Stroke& s : strokes)
        ids.insert(s.id);
    return ids;
}

QImage renderSpanishLineImage(const QString& text, int fontFamilyIndex = 0, double pixelSize = 34.0) {
    const QFont font = makeCatalogFont(fontFamilyIndex, pixelSize);
    const QFontMetricsF fm(font);
    const qreal textW = std::ceil(fm.horizontalAdvance(text));
    const qreal textH = std::ceil(fm.ascent() + fm.descent());
    const int marginX = 28;
    const int marginY = 18;
    const int w = std::max(96, int(textW) + marginX * 2);
    const int h = std::max(64, int(textH) + marginY * 2);

    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::white);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);
        p.setFont(font);
        p.setPen(Qt::black);
        p.drawText(QRectF(0, 0, w, h), Qt::AlignCenter, text);
    }
    return img;
}

QVector<StrokePoint> loadRecordingJson(const QString& path) {
    QVector<StrokePoint> out;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isArray())
        return out;
    const QJsonArray arr = doc.array();
    out.reserve(arr.size());
    for (const QJsonValue& v : arr) {
        const QJsonObject o = v.toObject();
        StrokePoint p;
        p.x = o.value(QStringLiteral("x")).toDouble();
        p.y = o.value(QStringLiteral("y")).toDouble();
        p.pressure = o.value(QStringLiteral("pressure")).toDouble(0.5);
        p.timestampMs = qint64(o.value(QStringLiteral("t")).toDouble());
        p.tiltX = o.value(QStringLiteral("tiltX")).toDouble();
        p.tiltY = o.value(QStringLiteral("tiltY")).toDouble();
        out.push_back(p);
    }
    return out;
}

QString findHolaLentoJsonPath() {
    const QString fromTestData = QFINDTESTDATA("data/hola_lento.json");
    if (!fromTestData.isEmpty() && QFileInfo::exists(fromTestData))
        return fromTestData;
    const QString fromSourceDir = QFileInfo(QStringLiteral(__FILE__)).absolutePath()
                                  + QStringLiteral("/data/hola_lento.json");
    if (QFileInfo::exists(fromSourceDir))
        return fromSourceDir;
    return {};
}

} // namespace

class TestHandwritingOcr : public QObject {
    Q_OBJECT

private slots:
    void segmentSingleAndMultiLineWithDiacritics() {
        QVector<Stroke> strokes;
        QVector<qsizetype> expectedLine1Indices;
        QVector<qsizetype> expectedLine2Indices;

        // Renglón 1 (y ~ 105..148), con cuerpos de ~40 px + punto de 'i' y tilde de 'ñ'/'á' flotando arriba
        expectedLine1Indices.append(strokes.size());
        strokes.append(makePolylineStroke({{40, 108}, {40, 148}, {40, 128}, {62, 128}, {62, 108}, {62, 148}}, 2.6, ToolType::Pen));

        // Tallo de 'i' + punto flotando encima
        expectedLine1Indices.append(strokes.size());
        strokes.append(makePolylineStroke({{95, 118}, {95, 148}}, 2.6, ToolType::Pen));
        const qsizetype dotIdx = strokes.size();
        expectedLine1Indices.append(dotIdx);
        strokes.append(makePolylineStroke({{94, 98}, {96, 100}}, 2.6, ToolType::Pen));

        // Cuerpo de 'á' + tilde aguda flotando encima
        expectedLine1Indices.append(strokes.size());
        strokes.append(makePolylineStroke({{148, 122}, {132, 122}, {128, 136}, {138, 148}, {150, 138}, {152, 122}, {154, 148}}, 2.6, ToolType::Ballpoint));
        const qsizetype acuteIdx = strokes.size();
        expectedLine1Indices.append(acuteIdx);
        strokes.append(makePolylineStroke({{138, 104}, {150, 96}}, 2.6, ToolType::Ballpoint));

        // Cuerpo de 'ñ' + virgulilla flotando encima
        expectedLine1Indices.append(strokes.size());
        strokes.append(makePolylineStroke({{182, 148}, {182, 118}, {198, 118}, {204, 148}}, 2.6, ToolType::Pen));
        const qsizetype tildeIdx = strokes.size();
        expectedLine1Indices.append(tildeIdx);
        strokes.append(makePolylineStroke({{183, 102}, {192, 97}, {202, 101}}, 2.6, ToolType::Pen));

        // Renglón 2 claramente separado verticalmente (y ~ 320..362)
        expectedLine2Indices.append(strokes.size());
        strokes.append(makePolylineStroke({{45, 322}, {45, 362}, {68, 362}}, 2.6, ToolType::Pen));
        expectedLine2Indices.append(strokes.size());
        strokes.append(makePolylineStroke({{92, 326}, {92, 362}, {114, 362}, {114, 326}, {92, 326}}, 2.6, ToolType::Ballpoint));
        expectedLine2Indices.append(strokes.size());
        strokes.append(makePolylineStroke({{140, 322}, {140, 362}, {162, 342}, {140, 322}}, 2.6, ToolType::Pen));

        // Trazos no reconocibles (Highlighter y Laser) que deben filtrarse
        const qsizetype highlighterIdx = strokes.size();
        strokes.append(makePolylineStroke({{30, 130}, {220, 130}}, 14.0, ToolType::Highlighter, QColor("#fde047")));
        const qsizetype laserIdx = strokes.size();
        strokes.append(makePolylineStroke({{35, 342}, {180, 342}}, 4.0, ToolType::Laser, QColor("#ef4444")));

        // Sin selección o solo herramientas descartadas -> vacío
        QVERIFY(HandwritingOcrEngine::segmentStrokesIntoLines(strokes, {}).isEmpty());
        QVERIFY(HandwritingOcrEngine::segmentStrokesIntoLines(
                    strokes, {strokes[highlighterIdx].id, strokes[laserIdx].id})
                    .isEmpty());

        const QVector<HandwritingLineGroup> lines =
            HandwritingOcrEngine::segmentStrokesIntoLines(strokes, allStrokeIds(strokes));

        QCOMPARE(lines.size(), 2);
        QVERIFY(lines[0].worldBounds.center().y() < lines[1].worldBounds.center().y());
        QVERIFY(lines[0].worldBounds.bottom() < lines[1].worldBounds.top());

        QSet<qsizetype> covered;
        for (const HandwritingLineGroup& group : lines) {
            for (qsizetype idx : group.strokeIndices) {
                QVERIFY(!covered.contains(idx));
                QVERIFY(idx != highlighterIdx);
                QVERIFY(idx != laserIdx);
                covered.insert(idx);
            }
        }

        // Todos los trazos de lápiz/pluma deben estar cubiertos y asociados al renglón correcto
        for (qsizetype idx : expectedLine1Indices) {
            QVERIFY(covered.contains(idx));
            QVERIFY2(lines[0].strokeIndices.contains(idx),
                     qPrintable(QStringLiteral("Diacrítico o cuerpo #%1 no quedó en el renglón 1").arg(idx)));
        }
        for (qsizetype idx : expectedLine2Indices) {
            QVERIFY(covered.contains(idx));
            QVERIFY2(lines[1].strokeIndices.contains(idx),
                     qPrintable(QStringLiteral("Trazo #%1 no quedó en el renglón 2").arg(idx)));
        }
        QVERIFY(lines[0].strokeIndices.contains(dotIdx));
        QVERIFY(lines[0].strokeIndices.contains(acuteIdx));
        QVERIFY(lines[0].strokeIndices.contains(tildeIdx));
    }

    void segmentSlopedLineEstimatesDeskewAngle() {
        const double angle10Rad = 10.0 * std::numbers::pi / 180.0;
        const double slope = std::tan(angle10Rad);

        QVector<Stroke> strokes;
        const double baseX = 100.0;
        const double baseY = 200.0;
        for (int i = 0; i < 5; ++i) {
            const double dx = i * 60.0;
            const double x = baseX + dx;
            const double yTop = baseY + dx * slope;
            const double yBot = yTop + 40.0;
            // Trazo en forma de bucle/letra de ~22x40 px siguiendo la pendiente +10°
            strokes.append(makePolylineStroke({
                {x, yTop},
                {x + 20.0, yTop + 20.0 * slope},
                {x + 22.0, yBot + 22.0 * slope},
                {x + 2.0, yBot + 2.0 * slope},
                {x, yTop}
            }));
        }

        const QVector<HandwritingLineGroup> lines =
            HandwritingOcrEngine::segmentStrokesIntoLines(strokes, allStrokeIds(strokes));

        QCOMPARE(lines.size(), 1);
        QCOMPARE(lines[0].strokeIndices.size(), 5);
        QVERIFY2(lines[0].baselineAngleRad > 0.05 && lines[0].baselineAngleRad < 0.35,
                 qPrintable(QStringLiteral("baselineAngleRad fuera de rango: %1").arg(lines[0].baselineAngleRad)));
    }

    void rasterizeLineProducesCrisp48PxBlackOnWhite() {
        QVector<Stroke> strokes;
        strokes.append(makePolylineStroke({{20, 50}, {20, 92}, {20, 71}, {44, 71}, {44, 50}, {44, 92}}, 2.8, ToolType::Pen, QColor("#f8fafc")));
        strokes.append(makePolylineStroke({{64, 54}, {84, 54}, {84, 92}, {64, 92}, {64, 54}}, 2.8, ToolType::Pen, QColor("#38bdf8")));
        strokes.append(makePolylineStroke({{108, 50}, {108, 92}, {132, 92}}, 2.8, ToolType::Ballpoint, QColor("#f8fafc")));
        strokes.append(makePolylineStroke({{152, 92}, {166, 52}, {180, 92}, {158, 76}, {174, 76}}, 2.8, ToolType::Pen, QColor("#f8fafc")));

        const QVector<HandwritingLineGroup> lines =
            HandwritingOcrEngine::segmentStrokesIntoLines(strokes, allStrokeIds(strokes));
        QCOMPARE(lines.size(), 1);

        const QImage img = HandwritingOcrEngine::rasterizeLineForOcr(strokes, lines.first());
        QVERIFY(!img.isNull());
        QCOMPARE(img.height(), 48);
        QVERIFY(img.width() >= 64);

        // Bordes / esquinas en blanco puro (255, 255, 255)
        QCOMPARE(img.pixelColor(0, 0), QColor(Qt::white));
        QCOMPARE(img.pixelColor(img.width() - 1, 0), QColor(Qt::white));
        QCOMPARE(img.pixelColor(0, img.height() - 1), QColor(Qt::white));
        QCOMPARE(img.pixelColor(img.width() - 1, img.height() - 1), QColor(Qt::white));

        // Tinta oscura en el interior
        int darkPixels = 0;
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                if (qGray(img.pixel(x, y)) < 64)
                    ++darkPixels;
            }
        }
        QVERIFY(darkPixels > 40);

        // Grupo vacío debe devolver imagen nula de forma segura
        QVERIFY(HandwritingOcrEngine::rasterizeLineForOcr(strokes, HandwritingLineGroup{}).isNull());
    }

    void ctcDecoderCollapsesBlanksRepeatsAndProducesCandidates() {
        const QStringList charset = {
            QStringLiteral(""),
            QStringLiteral("h"),
            QStringLiteral("o"),
            QStringLiteral("l"),
            QStringLiteral("a"),
            QStringLiteral(" ")
        };
        const int numClasses = charset.size(); // 6

        // Caso 1: [h, h, blank, o, l, l, a] con alternativa competitiva 'o' en el último timestep -> "hola" y "holo"
        {
            const int seqLen = 7;
            std::vector<float> probs(size_t(seqLen * numClasses), 0.012f);
            auto setStep = [&](int t, int cls, float p) {
                const float rem = (1.0f - p) / float(numClasses - 1);
                for (int c = 0; c < numClasses; ++c)
                    probs[size_t(t * numClasses + c)] = (c == cls) ? p : rem;
            };
            setStep(0, 1, 0.94f); // h
            setStep(1, 1, 0.94f); // h
            setStep(2, 0, 0.94f); // blank
            setStep(3, 2, 0.94f); // o
            setStep(4, 3, 0.94f); // l
            setStep(5, 3, 0.94f); // l
            // Último paso: 'a' (0.60) vs 'o' (0.35), resto 0.0125 cada uno
            for (int c = 0; c < numClasses; ++c)
                probs[size_t(6 * numClasses + c)] = 0.0125f;
            probs[size_t(6 * numClasses + 4)] = 0.60f; // a
            probs[size_t(6 * numClasses + 2)] = 0.35f; // o

            const QVector<CtcDecodeCandidate> candidates =
                HandwritingOcrEngine::decodeCtcSequence(probs.data(), seqLen, numClasses, charset, true, 5, 4);

            QVERIFY(candidates.size() >= 2);
            QCOMPARE(candidates[0].text, QStringLiteral("hola"));
            QCOMPARE(candidates[1].text, QStringLiteral("holo"));
            QVERIFY(candidates[0].confidence > 0.0 && candidates[0].confidence <= 1.0);
            QVERIFY(candidates[0].confidence >= candidates[1].confidence);
        }

        // Caso 2: repetición real separada por blank: [l, blank, l] -> "ll" (no "l")
        {
            const int seqLen = 3;
            std::vector<float> probs(size_t(seqLen * numClasses), 0.01f);
            auto setPeak = [&](int t, int cls) {
                for (int c = 0; c < numClasses; ++c)
                    probs[size_t(t * numClasses + c)] = (c == cls) ? 0.95f : 0.01f;
            };
            setPeak(0, 3); // l
            setPeak(1, 0); // blank
            setPeak(2, 3); // l

            const QVector<CtcDecodeCandidate> candidates =
                HandwritingOcrEngine::decodeCtcSequence(probs.data(), seqLen, numClasses, charset, true, 5, 4);

            QVERIFY(!candidates.isEmpty());
            QCOMPARE(candidates[0].text, QStringLiteral("ll"));
        }

        // Entradas inválidas -> vacío de forma segura
        QVERIFY(HandwritingOcrEngine::decodeCtcSequence(nullptr, 4, numClasses, charset).isEmpty());
        const float dummy = 1.0f;
        QVERIFY(HandwritingOcrEngine::decodeCtcSequence(&dummy, 0, numClasses, charset).isEmpty());
    }

    void cleanTextAndPersonalCorrectionMemory() {
        finily::test::ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        // Limpieza tipográfica de espacios y puntuación española
        QCOMPARE(HandwritingOcrEngine::cleanRecognizedText(QStringLiteral("")), QStringLiteral(""));
        QCOMPARE(HandwritingOcrEngine::cleanRecognizedText(QStringLiteral("   ")), QStringLiteral(""));
        QCOMPARE(HandwritingOcrEngine::cleanRecognizedText(QStringLiteral("  hola   mundo  ")),
                 QStringLiteral("hola mundo"));
        QCOMPARE(HandwritingOcrEngine::cleanRecognizedText(QStringLiteral("hola , mundo . ¿ qué tal ? ¡ bien !")),
                 QStringLiteral("hola, mundo. ¿qué tal? ¡bien!"));

        // Aprendizaje de corrección cercana preservando mayúsculas y puntuación
        HandwritingOcrEngine::recordUserCorrection(QStringLiteral("holo mundo"), QStringLiteral("hola mundo"));
        QCOMPARE(HandwritingOcrEngine::userCorrectionForWord(QStringLiteral("holo")), QStringLiteral("hola"));
        QCOMPARE(HandwritingOcrEngine::applyUserCorrections(QStringLiteral("Holo mundo!")),
                 QStringLiteral("Hola mundo!"));

        // Ediciones demasiado lejanas (distancia de edición grande) no deben contaminar el mapa
        HandwritingOcrEngine::recordUserCorrection(QStringLiteral("murcielago"), QStringLiteral("computadora"));
        QCOMPARE(HandwritingOcrEngine::userCorrectionForWord(QStringLiteral("murcielago")), QString());
        QCOMPARE(HandwritingOcrEngine::applyUserCorrections(QStringLiteral("murcielago")),
                 QStringLiteral("murcielago"));

        HandwritingOcrEngine::recordUserCorrection(QStringLiteral("perro azul"), QStringLiteral("gato verde"));
        QCOMPARE(HandwritingOcrEngine::userCorrectionForWord(QStringLiteral("perro")), QString());
        QCOMPARE(HandwritingOcrEngine::userCorrectionForWord(QStringLiteral("azul")), QString());
    }

    void defaultPathsAndInvalidInputsBehaveSafely() {
        finily::test::ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        const QString defDir = HandwritingOcrEngine::defaultModelDir();
        QVERIFY(!defDir.isEmpty());

        auto& ocr = HandwritingOcrEngine::instance();
        QVERIFY(!ocr.isModelReady(QStringLiteral("/ruta/que/no/existe")));
        QCOMPARE(ocr.detectedBackend(QStringLiteral("/ruta/que/no/existe")), HandwritingModelBackend::None);

        const HandwritingOcrResult emptyImgRes = ocr.recognizeLineImage(QImage());
        QVERIFY(!emptyImgRes.ok);
        QVERIFY(!emptyImgRes.error.isEmpty());

        const HandwritingOcrResult emptyStrokesRes = ocr.recognizeStrokes({}, {});
        QVERIFY(!emptyStrokesRes.ok);
        QVERIFY(!emptyStrokesRes.error.isEmpty());
    }

    void realInferenceWhenModelInstalled() {
        auto& ocr = HandwritingOcrEngine::instance();

        QString rtErr;
        if (!ocr.isRuntimeAvailable(&rtErr))
            QSKIP(qPrintable(QStringLiteral("ONNX Runtime no disponible: %1").arg(rtErr)));

        if (!ocr.isModelReady())
            QSKIP("Modelo de escritura manuscrita no instalado en defaultModelDir()");

        QString loadErr;
        QVERIFY2(ocr.loadModel({}, &loadErr), qPrintable(loadErr));

        // 1) Imágenes nítidas renderizadas con QPainter (Inter negro sobre blanco) en español
        {
            const QImage img = renderSpanishLineImage(QStringLiteral("Hola mundo"), 0, 34.0);
            const HandwritingOcrResult res = ocr.recognizeLineImage(img);
            qInfo() << "[HW OCR 'Hola mundo']" << res.text << "cands=" << res.candidates << "ms=" << res.elapsedMs;
            QVERIFY2(res.ok, qPrintable(res.error));
            QVERIFY(res.elapsedMs >= 0);
            QVERIFY(!res.candidates.isEmpty());
            QCOMPARE(res.candidates.first(), res.text);
            const QString lower = res.text.toLower();
            QVERIFY2(lower.contains(QStringLiteral("hola")) && lower.contains(QStringLiteral("mundo")),
                     qPrintable(res.text));
        }
        {
            const QImage img = renderSpanishLineImage(QStringLiteral("Educación y matemáticas"), 0, 34.0);
            const HandwritingOcrResult res = ocr.recognizeLineImage(img);
            qInfo() << "[HW OCR 'Educación y matemáticas']" << res.text << "cands=" << res.candidates << "ms=" << res.elapsedMs;
            QVERIFY2(res.ok, qPrintable(res.error));
            QVERIFY(res.elapsedMs >= 0);
            QVERIFY(!res.candidates.isEmpty());
            QCOMPARE(res.candidates.first(), res.text);
            const QString lower = res.text.toLower();
            // La salida cruda del modelo puede omitir tildes; recognizeStrokes las restaura
            // con SpellChecker::autocorrectOcrText.
            auto plain = [](const QString& t) {
                QString out;
                for (const QChar c : t.normalized(QString::NormalizationForm_D))
                    if (c.category() != QChar::Mark_NonSpacing)
                        out.append(c);
                return out;
            };
            QVERIFY2(plain(lower).contains(QStringLiteral("educacion"))
                         && plain(lower).contains(QStringLiteral("matematicas")),
                     qPrintable(res.text));
            const QString fixed = SpellChecker::instance().autocorrectOcrText(res.text).toLower();
            QVERIFY2(fixed.contains(QStringLiteral("educación")) && fixed.contains(QStringLiteral("matemáticas")),
                     qPrintable(fixed));
        }
        {
            const QImage img = renderSpanishLineImage(QStringLiteral("¿Cómo estás?"), 0, 34.0);
            const HandwritingOcrResult res = ocr.recognizeLineImage(img);
            qInfo() << "[HW OCR '¿Cómo estás?']" << res.text << "cands=" << res.candidates << "ms=" << res.elapsedMs;
            QVERIFY2(res.ok, qPrintable(res.error));
            QVERIFY(res.elapsedMs >= 0);
            QVERIFY(!res.candidates.isEmpty());
            QCOMPARE(res.candidates.first(), res.text);
            const QString lower = res.text.toLower();
            const QString fixed = SpellChecker::instance().autocorrectOcrText(res.text).toLower();
            QVERIFY2(fixed.contains(QStringLiteral("como")) || fixed.contains(QStringLiteral("cómo")),
                     qPrintable(fixed));
            QVERIFY2(fixed.contains(QStringLiteral("estas")) || fixed.contains(QStringLiteral("estás")),
                     qPrintable(fixed));
        }

        // 2) Trazos manuscritos reales desde tests/data/hola_lento.json (si existe)
        const QString holaPath = findHolaLentoJsonPath();
        if (!holaPath.isEmpty()) {
            const QVector<StrokePoint> pts = loadRecordingJson(holaPath);
            QVERIFY2(!pts.isEmpty(), qPrintable(holaPath));
            Stroke s;
            s.id = freshId();
            s.tool = ToolType::Pen;
            s.color = QColor("#0f172a");
            s.size = 2.6;
            s.points = pts;
            s.bounds = computeBounds(s.points, s.size);

            const HandwritingOcrResult res = ocr.recognizeStrokes({s}, {s.id});
            qInfo() << "[HW OCR hola_lento.json]" << res.text << "cands=" << res.candidates << "ms=" << res.elapsedMs;
            QVERIFY2(res.ok, qPrintable(res.error));
            QVERIFY(res.elapsedMs >= 0);
            QVERIFY(!res.lines.isEmpty());
            QVERIFY(!res.text.trimmed().isEmpty());
            QVERIFY(!res.candidates.isEmpty());
            QCOMPARE(res.candidates.first(), res.text);
        }

        // 3) unloadModel() + loadModel() idempotente
        ocr.unloadModel();
        QString badErr;
        QVERIFY(!ocr.loadModel(QStringLiteral("/tmp/nonexistent_finily_hw_model_dir_xyz"), &badErr));
        QVERIFY(!badErr.isEmpty());
        QVERIFY2(ocr.loadModel({}, &loadErr), qPrintable(loadErr));
        QVERIFY2(ocr.loadModel({}, &loadErr), qPrintable(loadErr));
    }
};

QTEST_MAIN(TestHandwritingOcr)
#include "test_handwriting_ocr.moc"
