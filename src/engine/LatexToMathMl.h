#pragma once

#include <QString>

namespace finily {

// Convierte una expresión LaTeX matemática (fracciones, raíces, potencias, subíndices,
// derivadas, integrales, límites, matrices y texto) en MathML estándar listo para
// pegar como ecuación nativa editable en Microsoft Word y LibreOffice Writer.
QString latexToMathMl(const QString& latex, bool displayBlock = false);

// Envuelve MathML dentro del fragmento HTML reconocido por el portapapeles de Word.
QString wrapMathMlForWordHtml(const QString& mathMl);

} // namespace finily
