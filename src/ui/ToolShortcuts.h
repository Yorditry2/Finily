#pragma once

#include "core/Utils.h"

#include <QString>

#include <iterator>

// Teclas de las herramientas del editor. Se cambian en Ajustes > Atajos.
namespace finily::shortcuts {

// En la tableta no hay teclado: allí no se anuncia ninguna tecla.
#ifdef Q_OS_ANDROID
inline constexpr bool kKeyboard = false;
#else
inline constexpr bool kKeyboard = true;
#endif
inline QString withKey(const QString& text, const QString& key) {
    return kKeyboard ? QStringLiteral("%1 · %2").arg(text, key) : text;
}

struct Tool {
    const char* id;
    const char* name;
    const char* key; // la de fábrica
};

inline constexpr Tool kTools[] = {
    {"select", "Seleccionar", "V"},          {"hand", "Mover la hoja", "H"},
    {"pen", "Lápiz", "P"},                   {"highlighter", "Resaltador", "R"},
    {"eraser", "Borrador", "E"},             {"fill", "Rellenar", "B"},
    {"lasso", "Lazo", "L"},                  {"shape", "Figuras", "F"},
    {"text", "Texto", "T"},                  {"stickers", "Stickers", "S"},
    {"formulas", "Fórmulas", "M"},           {"laser", "Puntero láser", "X"},
};
inline constexpr int kToolCount = int(std::size(kTools));

inline QString settingKey(int tool) {
    return QStringLiteral("shortcuts/%1").arg(QLatin1String(kTools[tool].id));
}
inline QString toolKey(int tool) {
    return readAppSetting(settingKey(tool), QString::fromLatin1(kTools[tool].key)).toString();
}
inline void setToolKey(int tool, const QString& key) {
    writeAppSetting(settingKey(tool), key);
}
inline bool allDefault() {
    for (int i = 0; i < kToolCount; ++i)
        if (toolKey(i) != QLatin1String(kTools[i].key))
            return false;
    return true;
}

} // namespace finily::shortcuts
