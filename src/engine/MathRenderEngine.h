#pragma once

#include <QColor>
#include <QPointF>
#include <QSizeF>
#include <QString>

#include <cstddef>

class QPainter;

namespace finily {

// Inicializa MicroTeX con los recursos embebidos de fuentes matemáticas (idempotente, thread-safe).
bool initMathRenderer(QString* errorOut = nullptr);

// Valida la sintaxis LaTeX de forma estricta (llaves balanceadas, comandos y entornos válidos).
bool validateLatexFormula(const QString& latex, QString* errorOut = nullptr);

// Mide el tamaño vectorial en píxeles lógicos de la fórmula LaTeX; QSizeF() si es inválida.
QSizeF measureLatexFormula(const QString& latex, double fontSizePx, bool displayStyle = true);

// Renderiza la fórmula LaTeX sobre `painter` en `topLeft` con `color`, usando caché LRU.
bool drawLatexFormula(QPainter& painter, const QPointF& topLeft, const QString& latex,
                      double fontSizePx, const QColor& color, bool displayStyle = true,
                      QString* errorOut = nullptr);

// Inspección y limpieza de la caché LRU de fórmulas renderizables.
std::size_t mathRendererCacheSize();
void clearMathRendererCache();

} // namespace finily
