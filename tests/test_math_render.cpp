#include "engine/MathRenderEngine.h"
#include "engine/FormulaCatalog.h"
#include "engine/StickerLibrary.h"

#include <QColor>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QPointF>
#include <QSizeF>
#include <QString>
#include <QTemporaryDir>
#include <QThread>
#include <QtNumeric>
#include <QtTest/QtTest>

#include <atomic>
#include <cmath>
#include <vector>

using namespace finily;

namespace {

int countMatchingPixels(const QImage& img, const QColor& expected, int maxChannelDiff = 24) {
    int count = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            const QColor px = img.pixelColor(x, y);
            if (px.alpha() < 200) {
                continue;
            }
            if (std::abs(px.red() - expected.red()) <= maxChannelDiff &&
                std::abs(px.green() - expected.green()) <= maxChannelDiff &&
                std::abs(px.blue() - expected.blue()) <= maxChannelDiff) {
                ++count;
            }
        }
    }
    return count;
}

int countAnyOpaquePixels(const QImage& img) {
    int count = 0;
    for (int y = 0; y < img.height(); ++y) {
        for (int x = 0; x < img.width(); ++x) {
            if (img.pixelColor(x, y).alpha() > 0) {
                ++count;
            }
        }
    }
    return count;
}

} // namespace

class TestMathRender : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QString err;
        QVERIFY2(initMathRenderer(&err), qPrintable(err));
        QVERIFY(err.isEmpty());
    }

    void cleanup() {
        clearMathRendererCache();
    }

    void initIsIdempotentAndThreadSafe() {
        for (int i = 0; i < 4; ++i) {
            QString err;
            QVERIFY2(initMathRenderer(&err), qPrintable(err));
            QVERIFY(err.isEmpty());
        }

        std::atomic<int> failures{0};
        std::vector<QThread*> threads;
        for (int t = 0; t < 4; ++t) {
            auto* th = QThread::create([t, &failures]() {
                QString err;
                if (!initMathRenderer(&err)) {
                    ++failures;
                    return;
                }
                const QString formula = QStringLiteral(R"(\frac{x^{%1} + 1}{2})").arg(t + 2);
                if (!validateLatexFormula(formula, &err)) {
                    ++failures;
                    return;
                }
                const QSizeF sz = measureLatexFormula(formula, 26.0, true);
                if (sz.width() <= 0.0 || sz.height() <= 0.0) {
                    ++failures;
                    return;
                }
                QImage img(static_cast<int>(std::ceil(sz.width())) + 4,
                           static_cast<int>(std::ceil(sz.height())) + 4,
                           QImage::Format_ARGB32_Premultiplied);
                img.fill(Qt::transparent);
                QPainter p(&img);
                if (!drawLatexFormula(p, QPointF(2.0, 2.0), formula, 26.0, Qt::black, true, &err)) {
                    ++failures;
                }
            });
            threads.push_back(th);
            th->start();
        }
        for (QThread* th : threads) {
            QVERIFY(th->wait(10000));
            delete th;
        }
        QCOMPARE(failures.load(), 0);
    }

    void worksFromArbitraryWorkingDirectory() {
        const QString prevDir = QDir::currentPath();
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        QVERIFY(QDir::setCurrent(tempDir.path()));

        QString err;
        QVERIFY2(initMathRenderer(&err), qPrintable(err));
        const QSizeF sz = measureLatexFormula(QStringLiteral(R"(\sqrt{\alpha^2 + \beta^2})"), 28.0);
        QVERIFY(sz.width() > 10.0);
        QVERIFY(sz.height() > 10.0);

        QVERIFY(QDir::setCurrent(prevDir));
    }

    void measuresAndDrawsRequiredFormulas() {
        const QList<QString> formulas = {
            QStringLiteral(R"(\frac{-b \pm \sqrt{b^2 - 4ac}}{2a})"),
            QStringLiteral(R"(\int_{0}^{\infty} e^{-x^2}\,dx = \frac{\sqrt{\pi}}{2})"),
            QStringLiteral(R"(\sum_{k=1}^{n} k^2)"),
            QStringLiteral(R"(\begin{pmatrix} a & b \\ c & d \end{pmatrix})"),
            QStringLiteral(R"(\text{hola } x^2 + \alpha)"),
        };

        for (const QString& latex : formulas) {
            QString err;
            QVERIFY2(validateLatexFormula(latex, &err), qPrintable(latex + " -> " + err));
            QVERIFY(err.isEmpty());

            const QSizeF sz = measureLatexFormula(latex, 30.0, true);
            QVERIFY2(sz.width() > 15.0 && sz.height() > 15.0, qPrintable(latex));
            QVERIFY(sz.width() < 2000.0 && sz.height() < 500.0);

            const int imgW = static_cast<int>(std::ceil(sz.width()));
            const int imgH = static_cast<int>(std::ceil(sz.height()));
            QImage img(imgW, imgH, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);

            QPainter painter(&img);
            const QColor inkColor(30, 41, 59);
            QVERIFY2(drawLatexFormula(painter, QPointF(0.0, 0.0), latex, 30.0, inkColor, true, &err),
                     qPrintable(err));
            painter.end();

            const int matching = countMatchingPixels(img, inkColor);
            QVERIFY2(matching > 50, qPrintable(QStringLiteral("%1 matching=%2").arg(latex).arg(matching)));
        }

        // Display style puts limits above/below \sum, producing greater height than inline text style.
        const QSizeF displaySz = measureLatexFormula(QStringLiteral(R"(\sum_{k=1}^{n} k^2)"), 30.0, true);
        const QSizeF inlineSz = measureLatexFormula(QStringLiteral(R"(\sum_{k=1}^{n} k^2)"), 30.0, false);
        QVERIFY(displaySz.height() > inlineSz.height());
    }

    void respectsColorChangesOnCachedFormula() {
        const QString latex = QStringLiteral(R"(\int_{0}^{\infty} e^{-x^2}\,dx = \frac{\sqrt{\pi}}{2})");
        const QSizeF sz = measureLatexFormula(latex, 32.0, true);
        QVERIFY(sz.width() > 20.0 && sz.height() > 20.0);
        const std::size_t cacheBefore = mathRendererCacheSize();
        QCOMPARE(cacheBefore, std::size_t(1));

        const QList<QColor> colors = {
            QColor(15, 23, 42),   // dark ink
            QColor(248, 250, 252),// light ink (dark mode canvas)
            QColor(220, 38, 38),  // red
            QColor(37, 99, 235),  // blue
        };

        for (const QColor& c : colors) {
            QImage img(static_cast<int>(std::ceil(sz.width())) + 4,
                       static_cast<int>(std::ceil(sz.height())) + 4,
                       QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);

            QPainter painter(&img);
            QString err;
            QVERIFY2(drawLatexFormula(painter, QPointF(2.0, 2.0), latex, 32.0, c, true, &err),
                     qPrintable(err));
            painter.end();

            QVERIFY2(countMatchingPixels(img, c) > 80, qPrintable(c.name()));
            for (const QColor& other : colors) {
                if (other != c) {
                    QCOMPARE(countMatchingPixels(img, other, 12), 0);
                }
            }
            // Same formula + fontSize + displayStyle must keep hitting the same 1 cache entry.
            QCOMPARE(mathRendererCacheSize(), std::size_t(1));
        }

        // Fully transparent color should succeed without painting opaque black fallback pixels.
        QImage transparentImg(static_cast<int>(std::ceil(sz.width())) + 4,
                              static_cast<int>(std::ceil(sz.height())) + 4,
                              QImage::Format_ARGB32_Premultiplied);
        transparentImg.fill(Qt::transparent);
        QPainter tp(&transparentImg);
        QVERIFY(drawLatexFormula(tp, QPointF(2.0, 2.0), latex, 32.0, QColor(0, 0, 0, 0), true));
        tp.end();
        QCOMPARE(countAnyOpaquePixels(transparentImg), 0);
    }

    void preservesPainterStateAndTransforms() {
        QImage img(320, 140, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);

        QPainter painter(&img);
        const QPen initialPen(QColor(10, 200, 30), 3.0, Qt::DashLine);
        const QBrush initialBrush(QColor(255, 200, 0));
        QTransform initialTransform;
        initialTransform.translate(12.5, 8.25);
        initialTransform.scale(1.25, 1.25);

        painter.setPen(initialPen);
        painter.setBrush(initialBrush);
        painter.setTransform(initialTransform);

        QString err;
        QVERIFY2(drawLatexFormula(painter, QPointF(4.5, 6.75), QStringLiteral(R"(a^2 + b^2 = c^2)"),
                                  24.0, QColor(220, 38, 38), true, &err),
                 qPrintable(err));

        QCOMPARE(painter.pen(), initialPen);
        QCOMPARE(painter.brush(), initialBrush);
        QCOMPARE(painter.transform(), initialTransform);
        painter.end();

        QVERIFY(countMatchingPixels(img, QColor(220, 38, 38)) > 30);
    }

    void enforcesLruCacheBound() {
        clearMathRendererCache();
        QCOMPARE(mathRendererCacheSize(), std::size_t(0));

        for (int i = 0; i < 140; ++i) {
            const QString latex = QStringLiteral(R"(x_{%1} + y_{%1})").arg(i);
            const QSizeF sz = measureLatexFormula(latex, 24.0, true);
            QVERIFY(sz.width() > 0.0 && sz.height() > 0.0);
        }
        QCOMPARE(mathRendererCacheSize(), std::size_t(128));

        clearMathRendererCache();
        QCOMPARE(mathRendererCacheSize(), std::size_t(0));
    }

    void rejectsInvalidAndBrokenLatexSafely() {
        const QList<QString> badInputs = {
            QString(),
            QStringLiteral("   \t\n "),
            QStringLiteral(R"(\frac{1}{)"),
            QStringLiteral(R"(\frac{1})"),
            QStringLiteral(R"(\comandoinventado)"),
            QStringLiteral(R"(a + {b)"),
            QStringLiteral(R"(a + b})"),
            QStringLiteral(R"(\left( x)"),
            QStringLiteral(R"(\begin{pmatrix} a & b)"),
            QStringLiteral(R"(x^)"),
            QStringLiteral(R"(x + \)"),
        };

        QImage blank(160, 80, QImage::Format_ARGB32_Premultiplied);
        blank.fill(Qt::transparent);

        for (const QString& bad : badInputs) {
            QString err;
            QVERIFY2(!validateLatexFormula(bad, &err), qPrintable(bad));
            QVERIFY2(!err.isEmpty(), qPrintable(bad));

            const QSizeF sz = measureLatexFormula(bad, 24.0, true);
            QVERIFY2(!sz.isValid() || sz.isEmpty(), qPrintable(bad));

            QImage img = blank.copy();
            QPainter painter(&img);
            QString drawErr;
            QVERIFY2(!drawLatexFormula(painter, QPointF(4.0, 4.0), bad, 24.0, Qt::black, true, &drawErr),
                     qPrintable(bad));
            painter.end();
            QVERIFY2(!drawErr.isEmpty(), qPrintable(bad));
            QCOMPARE(img, blank);
        }

        // Invalid render parameters should also fail cleanly without throwing or painting.
        QImage img = blank.copy();
        {
            QPainter inactivePainter;
            QString err;
            QVERIFY(!drawLatexFormula(inactivePainter, QPointF(0, 0), QStringLiteral("x^2"), 24.0,
                                      Qt::black, true, &err));
            QVERIFY(!err.isEmpty());
        }
        {
            QPainter painter(&img);
            QString err;
            QVERIFY(!drawLatexFormula(painter, QPointF(qQNaN(), 0.0), QStringLiteral("x^2"), 24.0,
                                      Qt::black, true, &err));
            QVERIFY(!drawLatexFormula(painter, QPointF(0.0, 0.0), QStringLiteral("x^2"), 0.0,
                                      Qt::black, true, &err));
            QVERIFY(!drawLatexFormula(painter, QPointF(0.0, 0.0), QStringLiteral("x^2"), 24.0,
                                      QColor(), true, &err));
            QCOMPARE(img, blank);
        }
    }

    void everyCatalogFormulaRendersCleanly() {
        const auto& courses = allFormulaCourses();
        QCOMPARE(courses.size(), 12);
        const auto& entries = allFormulaEntries();
        QVERIFY(entries.size() >= 80);

        int countedAcrossCourses = 0;
        for (const auto& c : courses) {
            const int n = formulaCountForCourse(c.id);
            QVERIFY2(n > 0, qPrintable(c.id));
            countedAcrossCourses += n;
        }
        QCOMPARE(countedAcrossCourses, entries.size());

        int latexCount = 0;
        int templateCount = 0;
        for (const auto& e : entries) {
            QVERIFY2(!e.id.isEmpty() && !e.name.isEmpty() && !e.courseId.isEmpty() && !e.topic.isEmpty(),
                     qPrintable(e.id));
            if (!e.templateId.isEmpty()) {
                ++templateCount;
                const auto tpl = findStickerTemplate(e.templateId);
                QVERIFY2(tpl.has_value(), qPrintable(QStringLiteral("Missing template: ") + e.templateId));
                const QPixmap pm = renderStickerThumbnail(*tpl, QSize(180, 120),
                                                          getThemeConfig(ThemeId::PaperLight),
                                                          StickerStyle::CleanWithTitle);
                QVERIFY2(!pm.isNull() && !pm.size().isEmpty(), qPrintable(e.templateId));
            } else {
                ++latexCount;
                QString err;
                QVERIFY2(validateLatexFormula(e.latex, &err),
                         qPrintable(QStringLiteral("Invalid LaTeX [%1]: %2 -> %3").arg(e.id, e.latex, err)));
                const QSizeF sz = measureLatexFormula(e.latex, 24.0, true);
                QVERIFY2(sz.isValid() && sz.width() > 2.0 && sz.height() > 2.0,
                         qPrintable(QStringLiteral("Zero size [%1]: %2").arg(e.id, e.latex)));
                QImage img(std::max(16, int(std::ceil(sz.width())) + 8),
                           std::max(16, int(std::ceil(sz.height())) + 8),
                           QImage::Format_ARGB32_Premultiplied);
                img.fill(Qt::transparent);
                QPainter painter(&img);
                QString drawErr;
                QVERIFY2(drawLatexFormula(painter, QPointF(4.0, 4.0), e.latex, 24.0, Qt::black, true, &drawErr),
                         qPrintable(QStringLiteral("Draw failed [%1]: %2 -> %3").arg(e.id, e.latex, drawErr)));
                painter.end();
                QVERIFY2(countAnyOpaquePixels(img) > 10,
                         qPrintable(QStringLiteral("Empty pixels [%1]: %2").arg(e.id, e.latex)));
            }
        }
        QVERIFY(latexCount >= 55);
        QCOMPARE(templateCount, 6); // solo los dibujos de Física

        // Búsqueda sin tildes ni mayúsculas agrupada por curso.
        const auto pit = searchFormulaEntries(QStringLiteral("pitagorica"));
        QVERIFY(!pit.isEmpty());
        const auto pen = searchFormulaEntries(QStringLiteral("PENDULO"));
        QVERIFY(!pen.isEmpty());
        const auto none = searchFormulaEntries(QStringLiteral("zzzz_no_existe_123"));
        QVERIFY(none.isEmpty());
    }
};

QTEST_MAIN(TestMathRender)
#include "test_math_render.moc"
