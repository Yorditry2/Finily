#pragma once

#include <QFont>
#include <QString>
#include <QVector>

namespace finily {

// Entrada de la tabla declarativa de fuentes embebidas (resources/fonts/).
struct BundledFontInfo {
    int index;
    const char* id;
    const char* displayName;
    const char* categoryName;
    const char* resourcePath;
    const char* primaryFamily;
    double previewScale;
};

// Exactamente 10 entradas, índices 0..9. Se conservan 0=Inter, 1=Caveat,
// 2=JetBrains Mono por retrocompatibilidad con archivos .finily antiguos.
const QVector<BundledFontInfo>& bundledFonts();
const BundledFontInfo& bundledFontAt(int index);

// Registra los TTF de :/resources/fonts/ una sola vez (idempotente). Guarda el
// nombre de familia real devuelto por QFontDatabase; si el recurso no existe
// (p. ej. en una compilación de tests sin resources) deja el fallback del sistema.
void registerBundledFonts();

// Fuente de catálogo con el nombre de familia resuelto y fallbacks del sistema.
QFont makeCatalogFont(int familyIndex, double pixelSize, bool bold = false, bool italic = false);

} // namespace finily
