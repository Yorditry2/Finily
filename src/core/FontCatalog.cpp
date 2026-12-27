#include "core/FontCatalog.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace finily {
namespace {

const QVector<BundledFontInfo>& fontTable() {
    static const QVector<BundledFontInfo> table{
        {0, "inter", "Inter", "Lectura limpia",
         ":/resources/fonts/InterVariable.ttf", "Inter Variable", 1.00},
        {1, "caveat", "Caveat", "Profe / Pizarra",
         ":/resources/fonts/Caveat.ttf", "Caveat", 1.12},
        {2, "jetbrains-mono", "JetBrains Mono", "Código / Tablas",
         ":/resources/fonts/JetBrainsMono.ttf", "JetBrains Mono", 0.96},
        {3, "montserrat", "Montserrat", "Impacto",
         ":/resources/fonts/Montserrat.ttf", "Montserrat", 1.00},
        {4, "bebas-neue", "Bebas Neue", "Cartel",
         ":/resources/fonts/BebasNeue.ttf", "Bebas Neue", 1.18},
        {5, "league-spartan", "League Spartan", "Geométrica",
         ":/resources/fonts/LeagueSpartan.ttf", "League Spartan", 1.04},
        {6, "playfair-display", "Playfair Display", "Editorial",
         ":/resources/fonts/PlayfairDisplay.ttf", "Playfair Display", 1.02},
        {7, "plus-jakarta-sans", "Plus Jakarta Sans", "Moderna",
         ":/resources/fonts/PlusJakartaSans.ttf", "Plus Jakarta Sans", 1.00},
        {8, "kalam", "Kalam", "Plumón de pizarra",
         ":/resources/fonts/Kalam.ttf", "Kalam", 1.08},
        {9, "stix-two-text", "STIX Two Text", "Matemática / Académica",
         ":/resources/fonts/STIXTwoText.ttf", "STIX Two Text", 1.00},
        {10, "patrick-hand", "Patrick Hand", "Manuscrita redonda",
         ":/resources/fonts/PatrickHand.ttf", "Patrick Hand", 1.06},
        {11, "dancing-script", "Dancing Script", "Caligráfica",
         ":/resources/fonts/DancingScript.ttf", "Dancing Script", 1.12},
    };
    return table;
}

// Familias del sistema usadas como segunda oportunidad cuando el TTF embebido
// no está disponible (por ejemplo en una suite de tests sin Qt resources).
QStringList fallbackFamilies(int index) {
    switch (index) {
    case 0: return {QStringLiteral("Inter Variable"), QStringLiteral("Inter"),
                    QStringLiteral("Segoe UI"), QStringLiteral("DejaVu Sans"),
                    QStringLiteral("Arial"), QStringLiteral("Sans Serif")};
    case 1: return {QStringLiteral("Caveat"), QStringLiteral("Segoe Print"),
                    QStringLiteral("Comic Sans MS"), QStringLiteral("cursive")};
    case 2: return {QStringLiteral("JetBrains Mono"), QStringLiteral("Fira Code"),
                    QStringLiteral("Consolas"), QStringLiteral("Courier New"),
                    QStringLiteral("monospace")};
    case 3: return {QStringLiteral("Montserrat"), QStringLiteral("Segoe UI"),
                    QStringLiteral("DejaVu Sans"), QStringLiteral("Arial"),
                    QStringLiteral("Sans Serif")};
    case 4: return {QStringLiteral("Bebas Neue"), QStringLiteral("Liberation Sans Narrow"),
                    QStringLiteral("Impact"), QStringLiteral("Segoe UI"),
                    QStringLiteral("Sans Serif")};
    case 5: return {QStringLiteral("League Spartan"), QStringLiteral("Montserrat"),
                    QStringLiteral("Segoe UI"), QStringLiteral("DejaVu Sans"),
                    QStringLiteral("Sans Serif")};
    case 6: return {QStringLiteral("Playfair Display"), QStringLiteral("Georgia"),
                    QStringLiteral("Times New Roman"), QStringLiteral("DejaVu Serif"),
                    QStringLiteral("Serif")};
    case 7: return {QStringLiteral("Plus Jakarta Sans"), QStringLiteral("Inter"),
                    QStringLiteral("Segoe UI"), QStringLiteral("DejaVu Sans"),
                    QStringLiteral("Sans Serif")};
    case 8: return {QStringLiteral("Kalam"), QStringLiteral("Segoe Print"),
                    QStringLiteral("Comic Sans MS"), QStringLiteral("cursive")};
    case 9: return {QStringLiteral("STIX Two Text"), QStringLiteral("STIX Two Math"),
                    QStringLiteral("Cambria Math"), QStringLiteral("Georgia"),
                    QStringLiteral("DejaVu Serif"), QStringLiteral("Serif")};
    case 10: return {QStringLiteral("Patrick Hand"), QStringLiteral("Kalam"),
                     QStringLiteral("Segoe Print"), QStringLiteral("cursive")};
    case 11: return {QStringLiteral("Dancing Script"), QStringLiteral("Caveat"),
                     QStringLiteral("Segoe Script"), QStringLiteral("cursive")};
    }
    return {QStringLiteral("Sans Serif")};
}

struct FontState {
    std::once_flag once;
    QVector<QString> resolved; // nombre real devuelto por QFontDatabase (vacío = fallback)
};

FontState& fontState() {
    static FontState state;
    return state;
}

} // namespace

const QVector<BundledFontInfo>& bundledFonts() {
    return fontTable();
}

const BundledFontInfo& bundledFontAt(int index) {
    const auto& table = fontTable();
    const int safe = std::clamp(index, 0, int(table.size()) - 1);
    return table.at(safe);
}

void registerBundledFonts() {
    if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance()))
        return;
    auto& state = fontState();
    std::call_once(state.once, [&state] {
        state.resolved.resize(fontTable().size());
        for (const auto& info : fontTable()) {
            const QString path = QString::fromLatin1(info.resourcePath);
            if (!QFile::exists(path))
                continue;
            const int id = QFontDatabase::addApplicationFont(path);
            if (id < 0)
                continue;
            const QStringList families = QFontDatabase::applicationFontFamilies(id);
            if (!families.isEmpty())
                state.resolved[info.index] = families.first();
        }
    });
}

QFont makeCatalogFont(int familyIndex, double pixelSize, bool bold, bool italic) {
    registerBundledFonts();
    const int index = std::clamp(familyIndex, 0, int(fontTable().size()) - 1);
    const auto& info = fontTable().at(index);

    QStringList families;
    const QString resolved = fontState().resolved.value(index);
    if (!resolved.isEmpty())
        families.append(resolved);
    families.append(QString::fromLatin1(info.primaryFamily));
    families.append(fallbackFamilies(index));
    families.removeDuplicates();

    const double safePx = std::isfinite(pixelSize) ? std::clamp(pixelSize, 1.0, 1000.0) : 22.0;
    QFont font;
    font.setFamilies(families);
    font.setPixelSize(std::max(1, qRound(safePx)));
    font.setBold(bold);
    font.setItalic(italic);
    return font;
}

} // namespace finily
