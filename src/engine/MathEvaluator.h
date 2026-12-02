#pragma once

#include <QString>

namespace finily {

struct MathEvalResult {
    bool ok = false;
    double value = 0.0;
    QString error;
};

// Evaluates LaTeX produced by the OCR (pix2text-mfr) as a plain arithmetic
// expression. Variables are not supported: an unknown letter makes it fail.
MathEvalResult evaluateLatex(const QString& latex);

// Human-readable representation of a numeric result for the smart calculator.
QString formatMathResult(double value);

// Como formatMathResult, pero expresa fracciones racionales exactas ("3/4"),
// radicales racionalizados ("√2/2", "√3/2", "3√10"), ángulos de 15°/75° y
// múltiplos exactos de π ("π/2") cuando es exacto; si no, decimal.
QString formatMathResultAsFraction(double value);

} // namespace finily
