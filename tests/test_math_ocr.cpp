#include "TestHelpers.h"
#include "core/Types.h"
#include "engine/MathOcrEngine.h"
#include "engine/MathRenderEngine.h"
#include "engine/OcrModelDownloader.h"
#include "engine/UpdateManager.h"

#include <QDir>
#include <QImage>
#include <QPainter>
#include <QSet>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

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

QVector<Stroke> shiftedGlyph(const QVector<QVector<QPointF>>& polylines,
                             double dx,
                             double dy,
                             double sx = 1.0,
                             double sy = 1.0) {
    QVector<Stroke> out;
    out.reserve(polylines.size());
    for (const auto& poly : polylines) {
        QVector<QPointF> pts;
        pts.reserve(poly.size());
        for (const QPointF& p : poly)
            pts.append(QPointF(p.x() * sx + dx, p.y() * sy + dy));
        out.append(makePolylineStroke(pts));
    }
    return out;
}

QVector<QVector<QPointF>> hwX() {
    return {
        {{2, 16}, {10, 20}, {16, 33}, {22, 46}, {30, 48}},
        {{28, 16}, {20, 24}, {14, 34}, {6, 46}, {2, 48}},
    };
}

QVector<QVector<QPointF>> hw2() {
    return {{{3, 12}, {10, 4}, {20, 3}, {27, 9}, {26, 20}, {14, 34}, {2, 48}, {30, 48}}};
}

QVector<QVector<QPointF>> hwPlus() {
    return {{{15, 16}, {15, 44}}, {{2, 30}, {28, 30}}};
}

QVector<QVector<QPointF>> hw1() {
    return {{{6, 12}, {16, 2}, {16, 48}}, {{7, 48}, {25, 48}}};
}

QVector<QVector<QPointF>> hw3() {
    return {{{4, 7}, {16, 2}, {26, 8}, {24, 19}, {12, 24}, {25, 29}, {27, 41}, {16, 48}, {4, 43}}};
}

QVector<QVector<QPointF>> hwEq() {
    return {{{2, 23}, {28, 23}}, {{2, 36}, {28, 36}}};
}

QVector<QVector<QPointF>> hw7() {
    return {{{2, 4}, {28, 4}, {10, 48}}};
}

QVector<QVector<QPointF>> hwA() {
    return {
        {{23, 23}, {14, 18}, {5, 25}, {4, 38}, {10, 47}, {19, 46}, {24, 37}, {24, 24}},
        {{25, 23}, {25, 36}, {26, 46}, {31, 48}},
    };
}

// 'a' cursiva manuscrita en 1 solo trazo (óvalo antihorario + subida + tallo vertical recto hacia abajo)
QVector<QVector<QPointF>> hwACursive() {
    return {{
        {24, 22}, {15, 18}, {6, 25}, {5, 38}, {11, 47}, {20, 44},
        {25, 34}, {25, 21}, {25, 35}, {26, 46}, {31, 48},
    }};
}

// 'n' manuscrita en 1 trazo
QVector<QVector<QPointF>> hwN() {
    return {{
        {4, 18}, {4, 48}, {5, 29}, {13, 19}, {22, 22}, {25, 34}, {26, 48},
    }};
}

// '\alpha' real manuscrita (lazo cerrado a la izquierda con cruce a la derecha y dos colas)
QVector<QVector<QPointF>> hwAlpha() {
    return {{
        {32, 19}, {23, 33}, {14, 46}, {5, 43}, {3, 30}, {10, 19},
        {20, 23}, {26, 36}, {33, 47},
    }};
}

QVector<QVector<QPointF>> hwB() {
    return {{{4, 0}, {4, 48}}, {{4, 28}, {15, 20}, {25, 26}, {26, 39}, {16, 48}, {4, 44}}};
}

QVector<QVector<QPointF>> hwSqrt() {
    return {{{0, 34}, {8, 34}, {18, 56}, {34, 0}, {92, 0}}};
}

QSet<QString> allStrokeIds(const QVector<Stroke>& strokes) {
    QSet<QString> ids;
    for (const Stroke& s : strokes)
        ids.insert(s.id);
    return ids;
}

} // namespace

class TestMathOcr : public QObject {
    Q_OBJECT

private slots:
    void cleanLatexNormalizesDelimitersAndSpaces() {
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("")), QStringLiteral(""));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("   ")), QStringLiteral(""));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("$$ \\frac { a } { b } $$")),
                 QStringLiteral("\\frac{a}{b}"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\[ x ^ { 2 } + 1 \\]")),
                 QStringLiteral("x^{2} + 1"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\( \\sqrt { x } \\)")),
                 QStringLiteral("\\sqrt{x}"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("$ y \\! = \\! a x ^ { 2 } + b x + c \\quad $")),
                 QStringLiteral("y = a x^{2} + b x + c"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\alpha x + \\beta y \\hat { }")),
                 QStringLiteral("\\alpha x + \\beta y"));

        // Nuevas reglas: estilos innecesarios, espacios al inicio/final, \left./\right. huérfanos y llaves sin cerrar
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\displaystyle \\frac{a}{b}")),
                 QStringLiteral("\\frac{a}{b}"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\textstyle \\scriptstyle a^{n} \\scriptscriptstyle")),
                 QStringLiteral("a^{n}"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\, \\quad a^{n} \\; \\,")),
                 QStringLiteral("a^{n}"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\left. a + b")),
                 QStringLiteral("a + b"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("a + b \\right.")),
                 QStringLiteral("a + b"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\left. f(x) \\right|_{0}^{1}")),
                 QStringLiteral("\\left. f(x) \\right|_{0}^{1}"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("a^{n")),
                 QStringLiteral("a^{n}"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral("\\frac{a}{b")),
                 QStringLiteral("\\frac{a}{b}"));
    }

    void confusableAlternativesRespectLatexBoundariesAndDeduplicate() {
        // Caso principal: \alpha^{n} <-> a^{n}
        {
            const QStringList alts = MathOcrEngine::buildConfusableAlternatives(
                QStringLiteral("\\alpha^{n}"),
                {QStringLiteral("\\alpha^{n}"), QStringLiteral("\\alpha^{m}"), QStringLiteral("\\alpha^{2}"), QStringLiteral("\\alpha^{h}")});
            QVERIFY(!alts.isEmpty());
            QCOMPARE(alts.first(), QStringLiteral("\\alpha^{n}"));
            QVERIFY(alts.size() <= 4);
            QVERIFY2(alts.contains(QStringLiteral("a^{n}")), qPrintable(alts.join(QStringLiteral(" | "))));
            QCOMPARE(QSet<QString>(alts.begin(), alts.end()).size(), alts.size());
        }

        // Inverso: a^{n} debe ofrecer \alpha^{n}
        {
            const QStringList alts = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("a^{n}"));
            QCOMPARE(alts.first(), QStringLiteral("a^{n}"));
            QVERIFY2(alts.contains(QStringLiteral("\\alpha^{n}")), qPrintable(alts.join(QStringLiteral(" | "))));
            QVERIFY(alts.size() <= 4);
        }

        // Nunca debe corromper comandos (\frac, \text{...}) ni pegar \alpha con la siguiente letra
        {
            const QStringList alts = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("\\frac{a}{b}"));
            QCOMPARE(alts.first(), QStringLiteral("\\frac{a}{b}"));
            QVERIFY2(alts.contains(QStringLiteral("\\frac{\\alpha}{b}")), qPrintable(alts.join(QStringLiteral(" | "))));
            for (const QString& c : alts)
                QVERIFY2(c.startsWith(QStringLiteral("\\frac{")), qPrintable(c));
        }
        {
            const QStringList alts = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("\\text{area} + ax"));
            QVERIFY2(alts.contains(QStringLiteral("\\text{area} + \\alpha x")), qPrintable(alts.join(QStringLiteral(" | "))));
        }

        // Otros pares confusables: \nu <-> v, \times <-> x (sin corromper x^{2})
        {
            const QStringList nuAlts = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("\\nu^{2}"));
            QVERIFY(nuAlts.contains(QStringLiteral("v^{2}")));

            const QStringList timesAlts = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("2 \\times 3"));
            QVERIFY(timesAlts.contains(QStringLiteral("2 x 3")));

            const QStringList mulXAlts = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("2 x 3"));
            QVERIFY(mulXAlts.contains(QStringLiteral("2 \\times 3")));

            const QStringList xSqAlts = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("x^{2} + 1"));
            QVERIFY(!xSqAlts.contains(QStringLiteral("\\times^{2} + 1")));
        }

        // Filtrado de ruido (\dagger, \bot), deduplicación visual (\mathrm, \frac a b, a^n) y corrección combinada
        {
            const QStringList alts = MathOcrEngine::buildConfusableAlternatives(
                QStringLiteral("\\alpha^{\\eta}"),
                {QStringLiteral("\\alpha^{\\eta}"), QStringLiteral("\\alpha^{\\dagger}"), QStringLiteral("\\alpha^{n}")});
            QCOMPARE(alts.first(), QStringLiteral("\\alpha^{\\eta}"));
            QVERIFY2(alts.contains(QStringLiteral("a^{n}")), qPrintable(alts.join(QStringLiteral(" | "))));
            QVERIFY2(!alts.contains(QStringLiteral("\\alpha^{\\dagger}")), qPrintable(alts.join(QStringLiteral(" | "))));
        }
        {
            const QStringList fracAlts = MathOcrEngine::buildConfusableAlternatives(
                QStringLiteral("\\frac{a}{b}"),
                {QStringLiteral("\\frac{a}{b}"), QStringLiteral("\\mathrm{\\frac{a}{b}}"), QStringLiteral("\\frac a b")});
            QVERIFY2(!fracAlts.contains(QStringLiteral("\\mathrm{\\frac{a}{b}}")), qPrintable(fracAlts.join(QStringLiteral(" | "))));
            QVERIFY2(!fracAlts.contains(QStringLiteral("\\frac a b")), qPrintable(fracAlts.join(QStringLiteral(" | "))));
        }

        // Aprendizaje ligero de preferencias del usuario aislado en ScopedTestPaths
        {
            finily::test::ScopedTestPaths paths;
            QVERIFY(paths.isValid());
            auto settings = appSettings();
            settings->remove(QStringLiteral("mathOcr/bias"));
            settings->sync();

            QCOMPARE(MathOcrEngine::confusableUserBias(QStringLiteral("\\alpha"), QStringLiteral("a")), 0);
            MathOcrEngine::recordUserCorrection(QStringLiteral("\\alpha^{n}"), QStringLiteral("a^{n}"));
            MathOcrEngine::recordUserCorrection(QStringLiteral("\\alpha^{2}"), QStringLiteral("a^{2}"));
            QCOMPARE(MathOcrEngine::confusableUserBias(QStringLiteral("\\alpha"), QStringLiteral("a")), 2);
            QCOMPARE(MathOcrEngine::confusableUserBias(QStringLiteral("a"), QStringLiteral("\\alpha")), -2);

            const QStringList learnedAlts = MathOcrEngine::buildConfusableAlternatives(
                QStringLiteral("\\alpha^{n}"),
                {QStringLiteral("\\alpha^{n}"), QStringLiteral("\\alpha^{\\eta}"), QStringLiteral("a^{n}")});
            QCOMPARE(learnedAlts.first(), QStringLiteral("\\alpha^{n}"));
            QCOMPARE(learnedAlts.at(1), QStringLiteral("a^{n}"));

            settings->remove(QStringLiteral("mathOcr/bias"));
            settings->sync();
        }
    }

    void tokenizerDecodesByteLevelAndSentencePiece() {
        MathOcrTokenizer byteTok;
        const QByteArray byteLevelJson = QByteArrayLiteral(R"({
            "added_tokens": [
                {"id": 0, "content": "<pad>", "special": true},
                {"id": 1, "content": "<s>", "special": true},
                {"id": 2, "content": "</s>", "special": true},
                {"id": 3, "content": "<unk>", "special": true}
            ],
            "decoder": {"type": "ByteLevel"},
            "model": {
                "type": "BPE",
                "vocab": {
                    "<pad>": 0,
                    "<s>": 1,
                    "</s>": 2,
                    "<unk>": 3,
                    "\\frac": 5,
                    "Ġ{": 6,
                    "Ġa": 7,
                    "Ġ}": 8,
                    "Ġb": 9
                }
            }
        })");
        QString err;
        QVERIFY2(byteTok.loadFromJson(byteLevelJson, &err), qPrintable(err));
        QVERIFY(byteTok.isValid());
        QCOMPARE(byteTok.decode({1, 5, 6, 7, 8, 6, 9, 8, 2, 0}),
                 QStringLiteral("\\frac { a } { b }"));

        MathOcrTokenizer spTok;
        const QByteArray spJson = QByteArrayLiteral(R"({
            "added_tokens": [
                {"id": 0, "content": "<pad>", "special": true},
                {"id": 1, "content": "<s>", "special": true},
                {"id": 2, "content": "</s>", "special": true}
            ],
            "decoder": {"type": "Metaspace"},
            "model": {
                "type": "Unigram",
                "vocab": [
                    ["<pad>", 0.0],
                    ["<s>", 0.0],
                    ["</s>", 0.0],
                    ["<unk>", 0.0],
                    ["▁x", -1.0],
                    ["▁+", -1.0],
                    ["▁1", -1.0]
                ]
            }
        })");
        QVERIFY2(spTok.loadFromJson(spJson, &err), qPrintable(err));
        QCOMPARE(spTok.decode({1, 4, 5, 6, 2}), QStringLiteral("x + 1"));

        MathOcrTokenizer invalidTok;
        QVERIFY(!invalidTok.loadFromJson(QByteArrayLiteral("{not json"), &err));
        QVERIFY(!err.isEmpty());
    }

    void rasterizeFiltersToolsAndProducesCrispBlackOnWhite() {
        const Stroke pen = makePolylineStroke({{0, 0}, {40, 40}, {80, 0}}, 2.6, ToolType::Pen, QColor("#f8fafc"));
        const Stroke hl = makePolylineStroke({{0, 20}, {80, 20}}, 12.0, ToolType::Highlighter, QColor("#fde047"));
        const Stroke laser = makePolylineStroke({{10, 10}, {70, 30}}, 4.0, ToolType::Laser, QColor("#ef4444"));
        const Stroke dot = makePolylineStroke({{40, -12}}, 2.6, ToolType::Ballpoint, QColor("#38bdf8"));

        const QVector<Stroke> all = {pen, hl, laser, dot};

        // Selección vacía -> imagen nula
        QVERIFY(MathOcrEngine::rasterizeStrokesForOcr(all, {}).isNull());

        // Solo resaltador/láser -> imagen nula
        QVERIFY(MathOcrEngine::rasterizeStrokesForOcr(all, {hl.id, laser.id}).isNull());

        // Mezcla -> ignora resaltador/láser y dibuja tinta en negro puro sobre blanco puro
        const QImage img = MathOcrEngine::rasterizeStrokesForOcr(all, {pen.id, hl.id, laser.id, dot.id});
        QVERIFY(!img.isNull());
        QVERIFY(img.width() >= 32 && img.width() <= 384);
        QVERIFY(img.height() >= 32 && img.height() <= 384);

        // Esquina debe ser blanca
        QCOMPARE(img.pixelColor(0, 0), QColor(Qt::white));

        // Debe existir tinta oscura (negra) en el lienzo
        int darkPixels = 0;
        for (int y = 0; y < img.height(); ++y) {
            for (int x = 0; x < img.width(); ++x) {
                if (qGray(img.pixel(x, y)) < 64)
                    ++darkPixels;
            }
        }
        QVERIFY(darkPixels > 40);
    }

    void defaultPathsAndInvalidInputsBehaveSafely() {
        finily::test::ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        const QString defDir = MathOcrEngine::defaultModelDir();
        QVERIFY(defDir.endsWith(QStringLiteral("/Finily/models/texteller-3-int8")));
        QVERIFY(!MathOcrEngine::instance().isModelReady(defDir));

        const QString customDir = paths.path(QStringLiteral("custom_model"));
        QDir().mkpath(customDir);
        qputenv("FINILY_MATH_MODEL_DIR", customDir.toUtf8());
        QCOMPARE(MathOcrEngine::defaultModelDir(), customDir);
        qunsetenv("FINILY_MATH_MODEL_DIR");

        const MathOcrResult emptyImgRes = MathOcrEngine::instance().recognizeImage(QImage());
        QVERIFY(!emptyImgRes.ok);
        QVERIFY(!emptyImgRes.error.isEmpty());

        const MathOcrResult emptyStrokeRes = MathOcrEngine::instance().recognizeStrokes({}, {});
        QVERIFY(!emptyStrokeRes.ok);
        QVERIFY(!emptyStrokeRes.error.isEmpty());
    }

    void ocrModelDownloaderSpecsAreTrusted() {
        QVERIFY(kMathOcrIncluded);
        QVERIFY(!MathOcrEngine::defaultModelDir().isEmpty());
        for (const OcrModelPack pack : {OcrModelPack::Math, OcrModelPack::Handwriting}) {
            const auto files = OcrModelDownloader::filesForPack(pack);
            QVERIFY(!files.isEmpty());
            const QString targetDir = OcrModelDownloader::targetDirForPack(pack);
            QVERIFY(!targetDir.isEmpty());
            for (const auto& f : files) {
                QVERIFY(isSafeInstallerAssetName(f.assetName));
                QVERIFY(isSafeInstallerAssetName(f.localFileName));
                QVERIFY(f.sizeBytes > 0);
                QCOMPARE(f.sha256.size(), 64);
                const QUrl url(f.directUrl.isEmpty()
                                   ? OcrModelDownloader::baseReleaseUrl() + QLatin1Char('/') + f.assetName
                                   : f.directUrl);
                QVERIFY(OcrModelDownloader::isTrustedModelUrl(url));
            }
        }
    }

    // Letra ancha y baja: se leía "1 \\leq -b1 < \\alpha \\ll \\zeta + i\\zeta". El tamaño no debe influir.
    void wideHandwritingReadsRightAtAnySize() {
        auto& engine = MathOcrEngine::instance();
        if (!engine.isRuntimeAvailable() || !engine.isModelReady())
            QSKIP("Modelo matemático no instalado en defaultModelDir()");
        QFile file(QFINDTESTDATA("data/letra_apaisada.json"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QJsonObject formulas = QJsonDocument::fromJson(file.readAll()).object();
        QVERIFY(!formulas.isEmpty());
        for (auto it = formulas.begin(); it != formulas.end(); ++it) {
            for (const double zoom : {1.0, 3.0}) {
                QVector<Stroke> strokes;
                QSet<QString> ids;
                for (const QJsonValue& line : it.value().toArray()) {
                    Stroke stroke;
                    stroke.id = QString::number(strokes.size());
                    stroke.tool = ToolType::Pen;
                    for (const QJsonValue& p : line.toArray())
                        stroke.points.push_back({p[0].toDouble() * zoom, p[1].toDouble() * zoom, 0.6, 0, 0.0, 0.0});
                    ids.insert(stroke.id);
                    strokes.append(stroke);
                }
                QCOMPARE(engine.recognizeStrokes(strokes, ids).latex.remove(u' '), it.key());
            }
        }
    }

    void realInferenceWhenModelInstalled() {
        auto& engine = MathOcrEngine::instance();

        QString rtErr;
        if (!engine.isRuntimeAvailable(&rtErr))
            QSKIP(qPrintable(QStringLiteral("ONNX Runtime no disponible: %1").arg(rtErr)));

        if (!engine.isModelReady())
            QSKIP("Modelo matemático no instalado en defaultModelDir()");

        QString loadErr;
        QVERIFY2(engine.loadModel({}, &loadErr), qPrintable(loadErr));

        auto verifyCommonResult = [](const MathOcrResult& res) {
            QVERIFY2(res.ok, qPrintable(res.error));
            QVERIFY(!res.latex.isEmpty());
            QVERIFY(!res.candidates.isEmpty());
            QCOMPARE(res.candidates.first(), res.latex);
            QVERIFY(res.candidates.size() <= 4);
            for (const QString& cand : res.candidates) {
                QString parseErr;
                QVERIFY2(validateLatexFormula(cand, &parseErr),
                         qPrintable(QStringLiteral("Candidato inválido en MicroTeX '%1': %2").arg(cand, parseErr)));
            }
        };

        // 1) x^2 + 1
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwX(), 0, 10);
            strokes += shiftedGlyph(hw2(), 38, -6, 0.55, 0.55);
            strokes += shiftedGlyph(hwPlus(), 68, 10);
            strokes += shiftedGlyph(hw1(), 108, 10);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR x^2 + 1]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY(res.latex.contains(u'x'));
            QVERIFY(res.latex.contains(u'2'));
            QVERIFY(res.latex.contains(u'+'));
            QVERIFY(res.latex.contains(u'1'));
        }

        // 2) a / b
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwA(), 15, 0);
            strokes.append(makePolylineStroke({{0, 62}, {64, 62}}));
            strokes += shiftedGlyph(hwB(), 15, 76);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR a / b]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QCOMPARE(res.latex, QStringLiteral("\\frac{a}{b}"));
        }

        // 3) sqrt(x)
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwSqrt(), 0, 0);
            strokes += shiftedGlyph(hwX(), 42, 8);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR sqrt(x)]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY(res.latex.contains(QStringLiteral("\\sqrt")));
            QVERIFY(res.latex.contains(u'x'));
        }

        // 4) 2x + 3 = 7
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hw2(), 0, 0);
            strokes += shiftedGlyph(hwX(), 38, 0);
            strokes += shiftedGlyph(hwPlus(), 78, 0);
            strokes += shiftedGlyph(hw3(), 116, 0);
            strokes += shiftedGlyph(hwEq(), 156, 0);
            strokes += shiftedGlyph(hw7(), 196, 0);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR 2x + 3 = 7]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY(res.latex.contains(u'2'));
            QVERIFY(res.latex.contains(u'x'));
            QVERIFY(res.latex.contains(u'+'));
            QVERIFY(res.latex.contains(u'3'));
            QVERIFY(res.latex.contains(u'='));
            QVERIFY(res.latex.contains(u'7'));
        }

        // 5) a^n con 'a' en 2 trazos (hwA + hwN)
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwA(), 0, 14);
            strokes += shiftedGlyph(hwN(), 36, -6, 0.58, 0.58);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR a^n (2-stroke)]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY2(res.latex == QStringLiteral("a^{n}") || res.latex == QStringLiteral("a^n"),
                     qPrintable(QStringLiteral("Obtenido: %1 | cands: %2").arg(res.latex, res.candidates.join(QStringLiteral(", ")))));
            QVERIFY2(res.candidates.contains(QStringLiteral("\\alpha^{n}"))
                         || res.candidates.contains(QStringLiteral("\\alpha^n")),
                     qPrintable(res.candidates.join(QStringLiteral(", "))));
        }

        // 6) a^n con 'a' cursiva de 1 solo trazo (escritura natural en pizarra)
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwACursive(), 0, 14);
            strokes += shiftedGlyph(hwN(), 36, -6, 0.58, 0.58);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR a^n (1-stroke cursive)]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY2(res.latex == QStringLiteral("a^{n}") || res.latex == QStringLiteral("a^n"),
                     qPrintable(QStringLiteral("Obtenido: %1 | cands: %2").arg(res.latex, res.candidates.join(QStringLiteral(", ")))));
            QVERIFY2(res.candidates.contains(QStringLiteral("\\alpha^{n}"))
                         || res.candidates.contains(QStringLiteral("\\alpha^n")),
                     qPrintable(res.candidates.join(QStringLiteral(", "))));
        }

        // 7) a^n escrito 2.5x más grande en lienzo (invarianza a escala / grosor adaptativo)
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwACursive(), 0, 35, 2.5, 2.5);
            strokes += shiftedGlyph(hwN(), 90, -15, 2.5 * 0.58, 2.5 * 0.58);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR a^n (2.5x large)]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY2(res.latex == QStringLiteral("a^{n}") || res.latex == QStringLiteral("a^n"),
                     qPrintable(QStringLiteral("Obtenido: %1 | cands: %2").arg(res.latex, res.candidates.join(QStringLiteral(", ")))));
        }

        // 8) \alpha^n real (lazo de alfa con cruce y dos colas)
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwAlpha(), 0, 14);
            strokes += shiftedGlyph(hwN(), 38, -6, 0.58, 0.58);

            const MathOcrResult res = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR alpha^n]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY2(res.latex == QStringLiteral("\\alpha^{n}") || res.latex == QStringLiteral("\\alpha^n"),
                     qPrintable(QStringLiteral("Obtenido: %1 | cands: %2").arg(res.latex, res.candidates.join(QStringLiteral(", ")))));
            QVERIFY2(res.candidates.contains(QStringLiteral("a^{n}"))
                         || res.candidates.contains(QStringLiteral("a^n")),
                     qPrintable(res.candidates.join(QStringLiteral(", "))));
        }

        // 9) Imagen con canal alfa transparente (debe aplanarse a blanco)
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hwSqrt(), 0, 0);
            strokes += shiftedGlyph(hwX(), 42, 8);
            const QImage rgb = MathOcrEngine::rasterizeStrokesForOcr(strokes, allStrokeIds(strokes));
            QImage argb(rgb.size(), QImage::Format_ARGB32);
            argb.fill(Qt::transparent);
            for (int y = 0; y < rgb.height(); ++y) {
                for (int x = 0; x < rgb.width(); ++x) {
                    const int g = qGray(rgb.pixel(x, y));
                    if (g < 240)
                        argb.setPixelColor(x, y, QColor(0, 0, 0, 255 - g));
                }
            }
            const MathOcrResult res = engine.recognizeImage(argb);
            qInfo() << "[OCR ARGB sqrt(x)]" << res.latex << "candidates=" << res.candidates << "elapsedMs=" << res.elapsedMs;
            verifyCommonResult(res);
            QVERIFY(res.latex.contains(QStringLiteral("\\sqrt")));
        }

        // 10) Modo rápido greedy (SmartCalc)
        {
            QVector<Stroke> strokes;
            strokes += shiftedGlyph(hw2(), 0, 10);
            strokes += shiftedGlyph(hwPlus(), 38, 10);
            strokes += shiftedGlyph(hw3(), 78, 10);
            const MathOcrResult fastRes = engine.recognizeStrokesFast(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR FAST 2 + 3]" << fastRes.latex << "elapsedMs=" << fastRes.elapsedMs;
            QVERIFY2(fastRes.ok, qPrintable(fastRes.error));
            QVERIFY(fastRes.latex.contains(u'2'));
            QVERIFY(fastRes.latex.contains(u'+'));
            QVERIFY(fastRes.latex.contains(u'3'));
        }

        // 11) Selección grande multilínea (2 ecuaciones apiladas -> \begin{aligned}...\end{aligned})
        {
            QVector<Stroke> strokes;
            // Línea 1: x + 1
            strokes += shiftedGlyph(hwX(), 0, 0);
            strokes += shiftedGlyph(hwPlus(), 42, 0);
            strokes += shiftedGlyph(hw1(), 84, 0);
            // Línea 2 separada verticalmente: 2 + 3
            strokes += shiftedGlyph(hw2(), 0, 120);
            strokes += shiftedGlyph(hwPlus(), 42, 120);
            strokes += shiftedGlyph(hw3(), 84, 120);

            const MathOcrResult multiRes = engine.recognizeStrokes(strokes, allStrokeIds(strokes));
            qInfo() << "[OCR MULTI-LINE]" << multiRes.latex << "elapsedMs=" << multiRes.elapsedMs;
            verifyCommonResult(multiRes);
            QVERIFY(multiRes.latex.contains(QStringLiteral("\\begin{aligned}")));
            QVERIFY(multiRes.latex.contains(QStringLiteral("\\\\")));
        }

        // 12) Descarga y recarga segura de sesiones
        QVERIFY(engine.isModelLoaded());
        engine.unloadModel();
        QVERIFY(!engine.isModelLoaded());
        QString badErr;
        QVERIFY(!engine.loadModel(QStringLiteral("/tmp/nonexistent_finily_math_model_dir_xyz"), &badErr));
        QVERIFY(!badErr.isEmpty());
        QVERIFY2(engine.loadModel({}, &loadErr), qPrintable(loadErr));
        QVERIFY(engine.isModelLoaded());
    }

    void phiThetaConfusablesAndLargeMathSegmentation() {
        finily::test::ScopedTestPaths paths;
        QVERIFY(paths.isValid());

        // \theta -> debe ofrecer \phi inmediatamente como alternativa #2 (y viceversa)
        const QStringList fromTheta = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("\\theta = 30"));
        QVERIFY(fromTheta.size() >= 2);
        QCOMPARE(fromTheta[0], QStringLiteral("\\theta= 30"));
        QCOMPARE(fromTheta[1], QStringLiteral("\\phi= 30"));

        const QStringList fromPhi = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("\\phi = 30"));
        QVERIFY(fromPhi.size() >= 2);
        QCOMPARE(fromPhi[0], QStringLiteral("\\phi= 30"));
        QCOMPARE(fromPhi[1], QStringLiteral("\\theta= 30"));

        // Tras corregir `\theta -> \phi`, el sesgo aprendido sube y mantiene `\phi` como sugerencia principal
        MathOcrEngine::recordUserCorrection(QStringLiteral("\\theta"), QStringLiteral("\\phi"));
        MathOcrEngine::recordUserCorrection(QStringLiteral("\\theta"), QStringLiteral("\\phi"));
        QVERIFY(MathOcrEngine::confusableUserBias(QStringLiteral("\\theta"), QStringLiteral("\\phi")) >= 2);
        const QStringList learned = MathOcrEngine::buildConfusableAlternatives(QStringLiteral("\\theta = 30"));
        QVERIFY(learned.size() >= 2);
        QCOMPARE(learned[0], QStringLiteral("\\theta= 30"));
        QCOMPARE(learned[1], QStringLiteral("\\phi= 30"));

        // Segmentación: fracción vertical a/b debe quedarse como 1 solo bloque
        {
            QVector<Stroke> frac;
            frac += shiftedGlyph(hwA(), 10, 0);
            frac.append(makePolylineStroke({{0, 44}, {70, 44}}));
            frac += shiftedGlyph(hwB(), 12, 54);
            const auto seg = MathOcrEngine::segmentStrokesForLargeMath(frac, allStrokeIds(frac));
            QCOMPARE(seg.size(), 1);
            QCOMPARE(seg[0].size(), 1);
        }

        // Segmentación: 2 líneas apiladas con separación clara -> 2 renglones
        {
            QVector<Stroke> twoLines;
            twoLines += shiftedGlyph(hwX(), 0, 0);
            twoLines += shiftedGlyph(hwPlus(), 40, 0);
            twoLines += shiftedGlyph(hw1(), 80, 0);
            twoLines += shiftedGlyph(hw2(), 0, 120);
            twoLines += shiftedGlyph(hwPlus(), 40, 120);
            twoLines += shiftedGlyph(hw3(), 80, 120);
            const auto seg = MathOcrEngine::segmentStrokesForLargeMath(twoLines, allStrokeIds(twoLines));
            QCOMPARE(seg.size(), 2);
            QCOMPARE(seg[0].size(), 1);
            QCOMPARE(seg[1].size(), 1);
        }

        // Segmentación: 10 símbolos separados por mucho aire se mantienen en 1 trozo; 30 se dividen en >= 2.
        {
            QVector<Stroke> wide;
            for (int i = 0; i < 10; ++i)
                wide += shiftedGlyph((i % 2 == 0) ? hwX() : hwPlus(), i * 65.0, 0.0);
            QCOMPARE(MathOcrEngine::segmentStrokesForLargeMath(wide, allStrokeIds(wide))[0].size(), 1);
            for (int i = 10; i < 30; ++i)
                wide += shiftedGlyph((i % 2 == 0) ? hwX() : hwPlus(), i * 65.0, 0.0);
            const auto seg = MathOcrEngine::segmentStrokesForLargeMath(wide, allStrokeIds(wide));
            QCOMPARE(seg.size(), 1);
            QVERIFY2(seg[0].size() >= 2, qPrintable(QStringLiteral("chunks=%1").arg(seg[0].size())));
        }
    }

    void phase3CleanLatexMicroTexCompatAndSpanishText() {
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral(R"(\begin{align*} x+1 &= 2 \tag{1} \label{eq1} \notag \\ y &= 3 \end{align*})")),
                 QStringLiteral(R"(\begin{align} x+1 &= 2 \\ y &= 3 \end{align})"));
        QCOMPARE(MathOcrEngine::cleanRecognizedLatex(QStringLiteral(R"(\operatorname*{lim}_{x\to 0} x)")),
                 QStringLiteral(R"(\operatorname{lim}_{x\to 0} x)"));
        const QString unmatched = MathOcrEngine::cleanRecognizedLatex(QStringLiteral(R"(\left(x+1}})"));
        QVERIFY(!unmatched.contains(QStringLiteral("\\left")));
        QCOMPARE(unmatched.count(u'{'), unmatched.count(u'}'));
        QVERIFY(validateLatexFormula(QStringLiteral(R"(\text{función años})")));
        const QSizeF sz = measureLatexFormula(QStringLiteral(R"(\text{función años})"), 24.0, true);
        QVERIFY(sz.isValid() && sz.width() > 10.0 && sz.height() > 10.0);
    }
};

QTEST_MAIN(TestMathOcr)
#include "test_math_ocr.moc"
