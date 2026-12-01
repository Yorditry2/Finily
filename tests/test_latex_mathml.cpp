#include "engine/LatexToMathMl.h"

#include <QXmlStreamReader>
#include <QtTest/QtTest>

using namespace finily;

namespace {

bool isValidXmlFragment(const QString& xml) {
    QXmlStreamReader reader(xml);
    while (!reader.atEnd())
        reader.readNext();
    return !reader.hasError();
}

} // namespace

class TestLatexMathMl : public QObject {
    Q_OBJECT

private slots:
    void convertsFractionsNestedRootsAndDerivatives() {
        const QString frac = latexToMathMl(QStringLiteral(R"(\frac{dy}{dx} = f'(x))"));
        QVERIFY(isValidXmlFragment(frac));
        QVERIFY(frac.contains(QStringLiteral("<mfrac>")));
        QVERIFY(frac.contains(QStringLiteral("<msup><mi>f</mi><mo>&#x2032;</mo></msup>")));

        const QString root = latexToMathMl(QStringLiteral(R"(\sqrt[3]{x^2 + 1})"));
        QVERIFY(isValidXmlFragment(root));
        QVERIFY(root.contains(QStringLiteral("<mroot>")));
        QVERIFY(root.contains(QStringLiteral("<msup><mi>x</mi><mn>2</mn></msup>")));
    }

    void convertsIntegralsLimitsSumsAndGreekLetters() {
        const QString integral = latexToMathMl(
            QStringLiteral(R"(\int_{0}^{\infty} e^{-x^2}\,dx = \frac{\sqrt{\pi}}{2})"), true);
        QVERIFY(isValidXmlFragment(integral));
        QVERIFY(integral.contains(QStringLiteral("display=\"block\"")));
        QVERIFY(integral.contains(QStringLiteral("&#x222B;")));
        QVERIFY(integral.contains(QStringLiteral("&#x221E;")));
        QVERIFY(integral.contains(QStringLiteral("&#x03C0;")));
        QVERIFY(integral.contains(QStringLiteral("<msqrt>")));

        const QString lim = latexToMathMl(QStringLiteral(R"(\lim_{x \to 0} \frac{\sin x}{x} = 1)"));
        QVERIFY(isValidXmlFragment(lim));
        QVERIFY(lim.contains(QStringLiteral("<munder><mi>lim</mi>")));
        QVERIFY(lim.contains(QStringLiteral("&#x2192;")));

        const QString sum = latexToMathMl(QStringLiteral(R"(\sum_{k=1}^{n} k^2)"));
        QVERIFY(isValidXmlFragment(sum));
        QVERIFY(sum.contains(QStringLiteral("<munderover>")));
        QVERIFY(sum.contains(QStringLiteral("&#x2211;")));
    }

    void convertsMatricesAndCasesAndEscapesXml() {
        const QString mat = latexToMathMl(
            QStringLiteral(R"(\begin{pmatrix} a & b \\ c & d \end{pmatrix})"));
        QVERIFY(isValidXmlFragment(mat));
        QVERIFY(mat.contains(QStringLiteral("<mtable>")));
        QVERIFY(mat.contains(QStringLiteral("<mtr>")));
        QVERIFY(mat.contains(QStringLiteral("<mtd>")));

        const QString cases = latexToMathMl(
            QStringLiteral(R"(\begin{cases} x, & x \geq 0 \\ -x, & x < 0 \end{cases})"));
        QVERIFY(isValidXmlFragment(cases));
        QVERIFY(cases.contains(QStringLiteral("<mo>{</mo><mtable>")));
        QVERIFY(cases.contains(QStringLiteral("&lt;")));
        QVERIFY(cases.contains(QStringLiteral("&#x2265;")));

        const QString wrapped = wrapMathMlForWordHtml(cases);
        QVERIFY(wrapped.contains(QStringLiteral("<!--StartFragment-->")));
        QVERIFY(wrapped.contains(QStringLiteral("<math xmlns=\"http://www.w3.org/1998/Math/MathML\"")));
    }

    void handlesMalformedAndDeeplyNestedInputSafely() {
        const QString unclosed = latexToMathMl(QStringLiteral(R"(\frac{\sqrt{x}{y)"));
        QVERIFY(isValidXmlFragment(unclosed));

        QString deep;
        for (int i = 0; i < 120; ++i)
            deep += QLatin1Char('{');
        deep += QLatin1Char('x');
        for (int i = 0; i < 120; ++i)
            deep += QLatin1Char('}');
        const QString deepXml = latexToMathMl(deep);
        QVERIFY(!deepXml.isEmpty());
        QVERIFY(isValidXmlFragment(deepXml));
    }
};

QTEST_MAIN(TestLatexMathMl)
#include "test_latex_mathml.moc"
