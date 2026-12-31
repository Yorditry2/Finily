#include "engine/MathEvaluator.h"

#include <QtTest/QtTest>

#include <algorithm>
#include <cmath>

using namespace finily;

class TestMathEval : public QObject {
    Q_OBJECT

private slots:
    void basicArithmetic() {
        expectValue(QStringLiteral("3+4"), 7.0);
        expectValue(QStringLiteral("10-4"), 6.0);
        expectValue(QStringLiteral("2*3"), 6.0);
        expectValue(QStringLiteral("8/2"), 4.0);
        expectValue(QStringLiteral("7:2"), 3.5);
        expectValue(QStringLiteral("8\\div2"), 4.0);
        expectValue(QStringLiteral("3\\times4"), 12.0);
        expectValue(QStringLiteral("3\\cdot4"), 12.0);
        expectValue(QStringLiteral("3x4"), 12.0);
        expectValue(QStringLiteral("2,5+1,5"), 4.0);
        expectValue(QStringLiteral("2.5+1.5"), 4.0);
    }

    void unaryAndPrecedence() {
        expectValue(QStringLiteral("-3+5"), 2.0);
        expectValue(QStringLiteral("-(2+3)"), -5.0);
        expectValue(QStringLiteral("2+3*4"), 14.0);
        expectValue(QStringLiteral("(2+3)*4"), 20.0);
        expectValue(QStringLiteral("2-3-4"), -5.0);
        expectValue(QStringLiteral("8/2/2"), 2.0);
    }

    void implicitMultiplication() {
        expectValue(QStringLiteral("2(3+1)"), 8.0);
        expectValue(QStringLiteral("2\\pi"), 2.0 * 3.14159265358979323846);
        expectValue(QStringLiteral("(2)(3)"), 6.0);
        expectValue(QStringLiteral("3[2+1]"), 9.0);
        expectValue(QStringLiteral("2^{3}(4)"), 32.0);
        expectValue(QStringLiteral("2e"), 2.0 * 2.71828182845904523536);
    }

    void powers() {
        expectValue(QStringLiteral("2^3"), 8.0);
        expectValue(QStringLiteral("2^{10}"), 1024.0);
        expectValue(QStringLiteral("2^3^2"), 512.0);
        expectValue(QStringLiteral("-2^2"), -4.0);
        expectValue(QStringLiteral("(-2)^2"), 4.0);
        expectValue(QStringLiteral("4^{1/2}"), 2.0);
        expectValue(QStringLiteral("2^-1"), 0.5);
    }

    void fractionsAndRoots() {
        expectValue(QStringLiteral("\\frac{1}{2}"), 0.5);
        expectValue(QStringLiteral("\\dfrac{3}{4}"), 0.75);
        expectValue(QStringLiteral("\\tfrac{1}{4}"), 0.25);
        expectValue(QStringLiteral("\\frac{1+1}{4}"), 0.5);
        expectValue(QStringLiteral("\\sqrt{9}"), 3.0);
        expectValue(QStringLiteral("\\sqrt[3]{8}"), 2.0);
        expectValue(QStringLiteral("\\sqrt{2}^{2}"), 2.0);
    }

    void functionsAndConstants() {
        expectValue(QStringLiteral("\\sin{30}"), 0.5);
        expectValue(QStringLiteral("\\cos(60)"), 0.5);
        QCOMPARE(finily::formatMathResult(finily::evaluateLatex(QStringLiteral("\\cos(90)")).value),
                 QStringLiteral("0"));
        expectValue(QStringLiteral("\\tan(45)"), 1.0);
        expectValue(QStringLiteral("\\ln(e)"), 1.0);
        expectValue(QStringLiteral("\\log(100)"), 2.0);
        expectValue(QStringLiteral("\\log_{2}{8}"), 3.0);
        expectValue(QStringLiteral("\\pi"), 3.14159265358979323846);
        expectValue(QStringLiteral("e"), 2.71828182845904523536);
    }

    void ocrSpacedTokensFormSingleNumbers() {
        // Casos reales del OCR pix2text: separa los dígitos con espacios.
        expectValue(QStringLiteral("7 + 1 0"), 17.0);
        expectValue(QStringLiteral("4 \\times \\sqrt { 1 6 }"), 16.0);
        expectValue(QStringLiteral("\\sqrt { 4 }"), 2.0);
        expectValue(QStringLiteral("3 \\times 4"), 12.0);
        expectValue(QStringLiteral("1 2 . 5"), 12.5);
        expectValue(QStringLiteral("1 0 0"), 100.0);
        expectValue(QStringLiteral("7 + 1 0 0"), 107.0);
        expectValue(QStringLiteral("1 \\, 0"), 10.0);
        expectValue(QStringLiteral("1 0 . 5"), 10.5);
        // La multiplicación implícita sigue valiendo contra paréntesis/funciones/constantes.
        expectValue(QStringLiteral("2 ( 3 + 1 )"), 8.0);
        expectValue(QStringLiteral("2 \\pi"), 2.0 * 3.14159265358979323846);
        expectValue(QStringLiteral("2 \\operatorname{sen} 3 0"), 1.0);
    }

    void spanishAndWrappedFunctionNames() {
        expectValue(QStringLiteral("sen 30"), 0.5);
        expectValue(QStringLiteral("sen30"), 0.5);
        expectValue(QStringLiteral("tg45"), 1.0);
        expectValue(QStringLiteral("cos 60"), 0.5);
        expectValue(QStringLiteral("\\operatorname{sen} 3 0"), 0.5);
        expectValue(QStringLiteral("\\operatorname{tg} 4 5"), 1.0);
        expectValue(QStringLiteral("\\operatorname{sin} 3 0"), 0.5);
        expectValue(QStringLiteral("\\mathrm{sen}{30}"), 0.5);
        expectValue(QStringLiteral("\\text{sen}(30)"), 0.5);
        // El OCR baja el argumento: "sen 30" con el 30 un poco más abajo.
        expectValue(QStringLiteral("sen_{30}"), 0.5);
        expectValue(QStringLiteral("\\mathrm{sen}_{30}"), 0.5);
        expectValue(QStringLiteral("\\operatorname{sen}_{3 0}"), 0.5);
        expectValue(QStringLiteral("tg_{45}"), 1.0);
        // Variantes de capitalización, sin espacio y confusiones OCR frecuentes
        expectValue(QStringLiteral("Sen 30"), 0.5);
        expectValue(QStringLiteral("Sen 45"), std::sin(45.0 * 3.14159265358979323846 / 180.0));
        expectValue(QStringLiteral("Tan 30"), std::tan(30.0 * 3.14159265358979323846 / 180.0));
        expectValue(QStringLiteral("Sen45"), std::sin(45.0 * 3.14159265358979323846 / 180.0));
        expectValue(QStringLiteral("tan30"), std::tan(30.0 * 3.14159265358979323846 / 180.0));
        expectValue(QStringLiteral("Sen 4S"), std::sin(45.0 * 3.14159265358979323846 / 180.0));
        expectValue(QStringLiteral("tan 3O"), std::tan(30.0 * 3.14159265358979323846 / 180.0));
        expectValue(QStringLiteral("Sen 30\u00B0"), 0.5);
        QCOMPARE(formatMathResultAsFraction(evaluateLatex(QStringLiteral("Sen 30")).value), QStringLiteral("1/2"));
        QCOMPARE(formatMathResultAsFraction(evaluateLatex(QStringLiteral("Sen 45")).value), QStringLiteral("\u221A2/2"));
        QCOMPARE(formatMathResultAsFraction(evaluateLatex(QStringLiteral("Tan 30")).value), QStringLiteral("\u221A3/3"));
    }

    void percentAndFactorial() {
        expectValue(QStringLiteral("50\\%"), 0.5);
        expectValue(QStringLiteral("200*50\\%"), 100.0);
        expectValue(QStringLiteral("5!"), 120.0);
        expectValue(QStringLiteral("0!"), 1.0);
        expectValue(QStringLiteral("3!+2"), 8.0);
        expectValue(QStringLiteral("20!"), 2.43290200817664e18);
    }

    void ignoredConstructs() {
        expectValue(QStringLiteral("\\mathrm{2}+\\text{3}"), 5.0);
        expectValue(QStringLiteral("3\\,+\\;4"), 7.0);
        expectValue(QStringLiteral("3\\!+\\ 4"), 7.0);
        expectValue(QStringLiteral("3+4="), 7.0);
        expectValue(QStringLiteral("3+4=?"), 7.0);
        expectValue(QStringLiteral("\\left(2+3\\right)*2"), 10.0);
        expectValue(QStringLiteral("\\left[2+3\\right]"), 5.0);
    }

    void emptyAndUnknownInputFails() {
        expectError(QStringLiteral(""));
        expectError(QStringLiteral("   "));
        expectError(QStringLiteral("a+2"));
        expectError(QStringLiteral("hello"));
        expectError(QStringLiteral("\\foo{2}"));
        expectError(QStringLiteral("2+@"));
    }

    void arithmeticErrors() {
        expectError(QStringLiteral("1/0"));
        expectError(QStringLiteral("1:0"));
        expectError(QStringLiteral("\\frac{1}{0}"));
        expectError(QStringLiteral("2+"));
        expectError(QStringLiteral("3=4"));
        expectError(QStringLiteral("9^{9999}"));
    }

    void functionAndGroupErrors() {
        expectError(QStringLiteral("\\sqrt{-1}"));
        expectError(QStringLiteral("\\ln(0)"));
        expectError(QStringLiteral("\\ln(-2)"));
        expectError(QStringLiteral("\\log(-2)"));
        expectError(QStringLiteral("\\log_{1}(8)"));
        expectError(QStringLiteral("\\sqrt[-2]{8}"));
        expectError(QStringLiteral("(2+3"));
        expectError(QStringLiteral("[2+3"));
        expectError(QStringLiteral("\\left(2+3"));
        expectError(QStringLiteral("21!"));
        expectError(QStringLiteral("2.5!"));
    }

    void digitLookalikes() {
        QCOMPARE(evaluateLatex(QStringLiteral("\\iota+ 2")).value, 3.0);
        QCOMPARE(evaluateLatex(QStringLiteral("7 + l 0")).value, 17.0);
        QCOMPARE(evaluateLatex(QStringLiteral("1O+1")).value, 11.0);
        QCOMPARE(evaluateLatex(QStringLiteral("\\log 100")).value, 2.0);
        QVERIFY(!evaluateLatex(QStringLiteral("x+1")).ok);
        QVERIFY(!evaluateLatex(QStringLiteral("S+2")).ok);
    }

    void ocrRealHandwritingNormalizations() {
        const double kRad = 3.14159265358979323846 / 180.0;
        expectValue(QStringLiteral("\\cos 4 S"), std::cos(45.0 * kRad));
        expectValue(QStringLiteral("S 0 \\%"), 0.5);
        expectValue(QStringLiteral("\\zeta_{\\mathrm{e n 3 0}}"), 0.5);
        expectValue(QStringLiteral("\\zeta e n 3 0"), 0.5);
        expectValue(QStringLiteral("\\varrho e n 3 0"), 0.5);
        expectValue(QStringLiteral("\\mathrm{S e n 3 0}"), 0.5);
        expectValue(QStringLiteral("\\operatorname* {s e n} 3 0"), 0.5);
        expectValue(QStringLiteral("S_{\\mathrm{e n}} 4 S"), std::sin(45.0 * kRad));
        expectValue(QStringLiteral("3 \\mathrm{e n}^{4} 5"), std::sin(45.0 * kRad));
        expectValue(QStringLiteral("3 \\mathrm{e n}^{4 5}"), std::sin(45.0 * kRad));
        expectError(QStringLiteral("3 \\mathrm{e n}^{2} . 5")); // punto roto tras superíndice
        expectValue(QStringLiteral("c o s 6 0"), 0.5);
        expectValue(QStringLiteral("4 \\bar{\\mathrm{O \\%}} \\times 2 \\bar{\\mathrm{O \\%}}"), 0.08);
        // Grados y potencias trigonométricas
        expectValue(QStringLiteral("\\sin 30^{\\circ}"), 0.5);
        expectValue(QStringLiteral("\\cos 60^\\circ"), 0.5);
        expectValue(QStringLiteral("sen 30\u00B0"), 0.5);
        expectValue(QStringLiteral("\\sin^{2}(30)"), 0.25);
        expectValue(QStringLiteral("\\sin^{2} 30 + \\cos^{2} 30"), 1.0);
        expectValue(QStringLiteral("\\sin^{45}"), std::sin(45.0 * kRad));
        // Recíprocas y operadores Unicode
        expectValue(QStringLiteral("sec 60"), 2.0);
        expectValue(QStringLiteral("csc 30"), 2.0);
        expectValue(QStringLiteral("ctg 45"), 1.0);
        expectValue(QStringLiteral("12 \u00F7 3 \u00D7 2 \u2212 1"), 7.0);
        // Ceros exactos en trigonométricas (sin 6.12e-17) y \sqrt{q_{0}} -> \sqrt{90}
        QCOMPARE(formatMathResult(evaluateLatex(QStringLiteral("\\cos 90")).value), QStringLiteral("0"));
        QCOMPARE(formatMathResult(evaluateLatex(QStringLiteral("\\sin 180")).value), QStringLiteral("0"));
        QCOMPARE(formatMathResultAsFraction(evaluateLatex(QStringLiteral("\\sqrt{q_{0}}")).value),
                 QStringLiteral("3\u221A10"));
        // No fusionar \zeta e n^{2} 1 S en \sin 215
        expectError(QStringLiteral("\\zeta e n^{2} 1 S"));
    }

    void formatFractions() {
        constexpr double kRad = 3.14159265358979323846 / 180.0;
        QCOMPARE(formatMathResultAsFraction(0.75), QStringLiteral("3/4"));
        QCOMPARE(formatMathResultAsFraction(1.0 / 3.0), QStringLiteral("1/3"));
        QCOMPARE(formatMathResultAsFraction(-2.5), QStringLiteral("-5/2"));
        QCOMPARE(formatMathResultAsFraction(17.0), QStringLiteral("17"));
        QCOMPARE(formatMathResultAsFraction(0.5 + 0.25), QStringLiteral("3/4"));
        // Radicales racionalizados y razones trigonométricas notables
        QCOMPARE(formatMathResultAsFraction(std::sqrt(2.0)), QStringLiteral("\u221A2"));
        QCOMPARE(formatMathResultAsFraction(std::sin(45.0 * kRad)), QStringLiteral("\u221A2/2"));
        QCOMPARE(formatMathResultAsFraction(-std::sin(45.0 * kRad)), QStringLiteral("-\u221A2/2"));
        QCOMPARE(formatMathResultAsFraction(std::cos(30.0 * kRad)), QStringLiteral("\u221A3/2"));
        QCOMPARE(formatMathResultAsFraction(std::tan(30.0 * kRad)), QStringLiteral("\u221A3/3"));
        QCOMPARE(formatMathResultAsFraction(std::tan(60.0 * kRad)), QStringLiteral("\u221A3"));
        QCOMPARE(formatMathResultAsFraction(1.0 / std::cos(30.0 * kRad)), QStringLiteral("2\u221A3/3"));
        QCOMPARE(formatMathResultAsFraction(std::sqrt(90.0)), QStringLiteral("3\u221A10"));
        QCOMPARE(formatMathResultAsFraction(std::sin(15.0 * kRad)), QStringLiteral("(\u221A6-\u221A2)/4"));
        QCOMPARE(formatMathResultAsFraction(std::cos(15.0 * kRad)), QStringLiteral("(\u221A6+\u221A2)/4"));
        QCOMPARE(formatMathResultAsFraction(std::tan(15.0 * kRad)), QStringLiteral("2-\u221A3"));
        // Múltiplos exactos de π
        QCOMPARE(formatMathResultAsFraction(3.14159265358979323846), QStringLiteral("\u03C0"));
        QCOMPARE(formatMathResultAsFraction(3.14159265358979323846 * 0.5), QStringLiteral("\u03C0/2"));
        QCOMPARE(formatMathResultAsFraction(3.14159265358979323846 * 1.5), QStringLiteral("3\u03C0/2"));
        // Irracionales no expresables en forma exacta siguen en decimal
        QCOMPARE(formatMathResultAsFraction(std::log(2.0)), formatMathResult(std::log(2.0)));
        QCOMPARE(formatMathResultAsFraction(std::sin(20.0 * kRad)), formatMathResult(std::sin(20.0 * kRad)));
    }

    void formatResults() {
        QCOMPARE(formatMathResult(12.0), QStringLiteral("12"));
        QCOMPARE(formatMathResult(-12.0), QStringLiteral("-12"));
        QCOMPARE(formatMathResult(0.0), QStringLiteral("0"));
        QCOMPARE(formatMathResult(-0.0), QStringLiteral("0"));
        QCOMPARE(formatMathResult(1.0 / 3.0), QStringLiteral("0.333333"));
        QCOMPARE(formatMathResult(2.5), QStringLiteral("2.5"));
        QCOMPARE(formatMathResult(-2.5), QStringLiteral("-2.5"));
        QCOMPARE(formatMathResult(1.23456789), QStringLiteral("1.234568"));
        QCOMPARE(formatMathResult(1e12), QStringLiteral("1e+12"));
        QCOMPARE(formatMathResult(1e13), QStringLiteral("1e+13"));
        QCOMPARE(formatMathResult(1e-7), QStringLiteral("1e-07"));
        QCOMPARE(formatMathResult(1e-6), QStringLiteral("0.000001"));
        QCOMPARE(formatMathResult(1000000.5), QStringLiteral("1000000.5"));
    }

    void trigDegreesFractionsUnicodeAndOcrGlitches() {
        constexpr double kRad = 3.14159265358979323846 / 180.0;
        expectValue(QStringLiteral("\\frac 1 2"), 0.5);
        expectValue(QStringLiteral("\\frac{1}2"), 0.5);
        expectValue(QStringLiteral("\\frac 1{2}"), 0.5);
        expectValue(QStringLiteral("\\frac \\pi 2"), 3.14159265358979323846 * 0.5);
        expectValue(QStringLiteral("\\sin(30^o)"), 0.5);
        expectValue(QStringLiteral("\\sin(30^{o})"), 0.5);
        expectValue(QStringLiteral("\\tan(30^{\\circ})"), std::tan(30.0 * kRad));
        expectValue(QStringLiteral("5 i n ( 3 0 )"), 0.5);
        expectValue(QStringLiteral("\\zeta i n 4 5"), std::sin(45.0 * kRad));
        expectValue(QStringLiteral("\\tau a n ( 3 0 )"), std::tan(30.0 * kRad));
        expectValue(QStringLiteral("\\sin -30"), -0.5);
        expectValue(QStringLiteral("\u221A16"), 4.0);
        expectValue(QStringLiteral("3\u00B2 + 4\u00B2"), 25.0);
        expectValue(QStringLiteral("\\sin\\left(30\\right."), 0.5);
        expectValue(QStringLiteral("\\bigl(2+3\\bigr)*2"), 10.0);
        expectValue(QStringLiteral("2 \\ast 3"), 6.0);
        expectValue(QStringLiteral("\\arcsin(0.5)"), 30.0);

        QCOMPARE(formatMathResultAsFraction(evaluateLatex(QStringLiteral("\\sin(30)")).value),
                 QStringLiteral("1/2"));
        QCOMPARE(formatMathResultAsFraction(evaluateLatex(QStringLiteral("\\sin(45)")).value),
                 QStringLiteral("\u221A2/2"));
        QCOMPARE(formatMathResultAsFraction(evaluateLatex(QStringLiteral("\\tan(30)")).value),
                 QStringLiteral("\u221A3/3"));

        expectError(QStringLiteral("\\alpha + \\beta"));
    }

    void phase3SmartCalcFixes() {
        expectError(QStringLiteral("2x + 3 ="));
        expectError(QStringLiteral("2x - 3 ="));
        expectValue(QStringLiteral("2 x 3"), 6.0);
        expectValue(QStringLiteral("\\sin(\\pi/2)"), 1.0);
        expectValue(QStringLiteral("\\cos(\\pi)"), -1.0);
        expectValue(QStringLiteral("\\sin(30)"), 0.5);
        expectValue(QStringLiteral("\\sin^{-1}(0.5)"), 30.0);
        expectValue(QStringLiteral("\\log_2 8"), 3.0);
        expectValue(QStringLiteral("|-5|"), 5.0);
        expectValue(QStringLiteral("\\exp(0)"), 1.0);
    }

private:
    void expectValue(const QString& expression, double expected) {
        const MathEvalResult result = evaluateLatex(expression);
        QVERIFY2(result.ok, qPrintable(QStringLiteral("'%1' failed: %2").arg(expression, result.error)));
        const double tolerance = 1e-9 * std::max(1.0, std::fabs(expected));
        QVERIFY2(std::fabs(result.value - expected) <= tolerance,
                 qPrintable(QStringLiteral("'%1': got %2, expected %3")
                                .arg(expression)
                                .arg(result.value, 0, 'g', 17)
                                .arg(expected, 0, 'g', 17)));
    }

    void expectError(const QString& expression) {
        const MathEvalResult result = evaluateLatex(expression);
        QVERIFY2(!result.ok, qPrintable(QStringLiteral("'%1' unexpectedly evaluated to %2")
                                           .arg(expression)
                                           .arg(result.value, 0, 'g', 17)));
        QVERIFY2(!result.error.isEmpty(),
                 qPrintable(QStringLiteral("'%1' failed without an error message").arg(expression)));
    }
};

QTEST_MAIN(TestMathEval)
#include "test_math_eval.moc"
