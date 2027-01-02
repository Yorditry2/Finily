#include "ui/CanvasWidget.h"
#include "ui/CanvasWidgetInternal.h"
#include "core/Utils.h"
#include "ui/PointerLibrary.h"
#include "ui/WidthScale.h"
#include "ui/editor/EditorTheme.h"

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

using BankKey = CanvasWidget::BankKey;

QString bankSettingsPrefix(BankKey key) {
    switch (key) {
    case BankKey::Pen:
        return QStringLiteral("bank/pen");
    case BankKey::Highlighter:
        return QStringLiteral("bank/highlighter");
    case BankKey::Eraser:
        return QStringLiteral("bank/eraser");
    case BankKey::Laser:
        return QStringLiteral("bank/laser");
    }
    return QStringLiteral("bank/pen");
}

ToolStrokeBank defaultToolBank(BankKey key) {
    ToolStrokeBank bank;
    switch (key) {
    case BankKey::Pen:
        bank.widths = widthscale::factoryWidths(widthscale::Family::Pen);
        bank.activeSlot = 1;
        bank.palette = {
            QColor(QStringLiteral("#18181B")),
            QColor(QStringLiteral("#2563EB")),
            QColor(QStringLiteral("#DC2626")),
            QColor(QStringLiteral("#16A34A")),
            QColor(QStringLiteral("#D97706")),
            QColor(QStringLiteral("#7C3AED")),
            QColor(QStringLiteral("#0EA5E9")),
            QColor(QStringLiteral("#EC4899")),
            QColor(QStringLiteral("#14B8A6")),
            QColor(QStringLiteral("#78716C")),
        };
        break;
    case BankKey::Highlighter:
        bank.widths = widthscale::factoryWidths(widthscale::Family::Highlighter);
        bank.activeSlot = 1;
        bank.palette = {
            QColor(QStringLiteral("#FACC15")),
            QColor(QStringLiteral("#86EFAC")),
            QColor(QStringLiteral("#93C5FD")),
            QColor(QStringLiteral("#F9A8D4")),
            QColor(QStringLiteral("#FDBA74")),
            QColor(QStringLiteral("#C4B5FD")),
            QColor(QStringLiteral("#67E8F9")),
            QColor(QStringLiteral("#BEF264")),
            QColor(QStringLiteral("#FDA4AF")),
            QColor(QStringLiteral("#CBD5E1")),
        };
        break;
    case BankKey::Eraser:
        bank.widths = widthscale::factoryWidths(widthscale::Family::Eraser);
        bank.activeSlot = 1;
        break;
    case BankKey::Laser:
        bank.widths = widthscale::factoryWidths(widthscale::Family::Laser);
        bank.activeSlot = 1;
        bank.palette = {
            QColor(QStringLiteral("#EF4444")),
            QColor(QStringLiteral("#22C55E")),
            QColor(QStringLiteral("#3B82F6")),
            QColor(QStringLiteral("#F59E0B")),
            QColor(QStringLiteral("#EC4899")),
            QColor(QStringLiteral("#8B5CF6")),
            QColor(QStringLiteral("#06B6D4")),
            QColor(QStringLiteral("#F97316")),
        };
        break;
    }
    return bank;
}

ToolStrokeBank loadBankFromSettings(QSettings& settings, BankKey key) {
    ToolStrokeBank bank = defaultToolBank(key);
    const QString prefix = bankSettingsPrefix(key);
    const QVariantList rawWidths = settings.value(prefix + QStringLiteral("/widths")).toList();
    if (rawWidths.size() == 3) {
        for (int i = 0; i < 3; ++i) {
            bool ok = false;
            const double val = rawWidths.at(i).toDouble(&ok);
            if (ok && isFinite(val))
                bank.widths[size_t(i)] = std::clamp(val, 0.15, 200.0);
        }
    }
    bank.activeSlot = std::clamp(settings.value(prefix + QStringLiteral("/activeSlot"), bank.activeSlot).toInt(), 0, 2);
    const QStringList rawPalette = settings.value(prefix + QStringLiteral("/palette")).toStringList();
    if (!rawPalette.isEmpty()) {
        QVector<QColor> loaded;
        loaded.reserve(rawPalette.size());
        for (const QString& hex : rawPalette) {
            const QColor c(hex);
            if (c.isValid())
                loaded.append(c);
        }
        if (!loaded.isEmpty()) {
            for (const QColor& defCol : std::as_const(bank.palette)) {
                if (loaded.size() >= bank.palette.size())
                    break;
                if (!loaded.contains(defCol))
                    loaded.append(defCol);
            }
            bank.palette = std::move(loaded);
        }
    }
    if (!bank.palette.isEmpty()) {
        bank.activeColorIndex = std::clamp(
            settings.value(prefix + QStringLiteral("/activeColorIndex"), bank.activeColorIndex).toInt(),
            0, int(bank.palette.size()) - 1);
    } else {
        bank.activeColorIndex = 0;
    }
    keepActiveColorInBar(bank);
    return bank;
}

void writeBankToSettings(QSettings& settings, BankKey key, const ToolStrokeBank& bank) {
    const QString prefix = bankSettingsPrefix(key);
    QVariantList widthList;
    widthList.reserve(3);
    for (double w : bank.widths)
        widthList.append(w);
    settings.setValue(prefix + QStringLiteral("/widths"), widthList);
    settings.setValue(prefix + QStringLiteral("/activeSlot"), std::clamp(bank.activeSlot, 0, 2));
    QStringList hexList;
    hexList.reserve(bank.palette.size());
    for (const QColor& c : bank.palette)
        hexList.append(c.name(QColor::HexRgb));
    settings.setValue(prefix + QStringLiteral("/palette"), hexList);
    settings.setValue(prefix + QStringLiteral("/activeColorIndex"), bank.activeColorIndex);
}

constexpr int kShapeInk = int(PenTip::Count), kFillInk = kShapeInk + 1;

QString inkOwnerKey(int owner) {
    return QStringLiteral("bank/ink%1").arg(owner);
}

// Una sola vez: los grosores guardados pasan a la escala del 1 al 10. Los que eran de fábrica, o no iban
// de menor a mayor, quedan en los nuevos de fábrica.
std::array<double, 3> widthsOnScale(const std::array<double, 3>& saved, widthscale::Family family, int tip) {
    constexpr std::array<std::array<double, 3>, 5> kOldFactory{{
        {1.2, 2.4, 4.5}, {6.0, 10.0, 16.0}, {8.0, 16.0, 28.0}, {4.0, 7.0, 13.0}, {3.0, 4.0, 6.0}}};
    std::array<int, 3> steps{};
    for (size_t i = 0; i < 3; ++i)
        steps[i] = widthscale::stepOf(family, saved[i]);
    const bool wasFactory = std::find(kOldFactory.begin(), kOldFactory.end(), saved) != kOldFactory.end();
    return wasFactory || steps[0] >= steps[1] || steps[1] >= steps[2] ? widthscale::factoryWidths(family, tip)
                                                                   : widthscale::widthsAt(family, steps);
}

void moveWidthsToScale(QSettings& settings) {
    const QString done = QStringLiteral("bank/widthScale");
    if (settings.value(done).toInt() == 1)
        return;
    const auto moveList = [&settings](const QString& key, widthscale::Family family, int tip) {
        QVariantList list = settings.value(key).toList();
        if (list.size() < 3)
            return;
        const auto moved = widthsOnScale({list.at(0).toDouble(), list.at(1).toDouble(), list.at(2).toDouble()}, family, tip);
        for (int i = 0; i < 3; ++i)
            list[i] = moved[size_t(i)];
        settings.setValue(key, list);
    };
    for (const BankKey key : {BankKey::Pen, BankKey::Highlighter, BankKey::Eraser, BankKey::Laser}) {
        const auto family = key == BankKey::Highlighter ? widthscale::Family::Highlighter
            : key == BankKey::Eraser                    ? widthscale::Family::Eraser
            : key == BankKey::Laser                     ? widthscale::Family::Laser
                                                        : widthscale::Family::Pen;
        moveList(bankSettingsPrefix(key) + QStringLiteral("/widths"), family, int(PenTip::Fountain));
    }
    for (int owner = 0; owner <= kFillInk; ++owner)
        moveList(inkOwnerKey(owner), widthscale::Family::Pen, owner);
    // Los lápices favoritos de antes (archivados, pero no se pierden): «punta|color|grosor|grosor|grosor|…» por lápiz.
    for (const auto& [key, family] : {std::pair{QStringLiteral("pen/case"), widthscale::Family::Pen},
                                      std::pair{QStringLiteral("pen/caseMarkers"), widthscale::Family::Highlighter}}) {
        QStringList pens = settings.value(key).toStringList();
        for (QString& pen : pens) {
            QStringList f = pen.split(QLatin1Char('|'));
            if (f.size() < 5)
                continue;
            const auto moved = widthsOnScale({f.at(2).toDouble(), f.at(3).toDouble(), f.at(4).toDouble()}, family, f.at(0).toInt());
            for (int i = 0; i < 3; ++i)
                f[2 + i] = QString::number(moved[size_t(i)]);
            pen = f.join(QLatin1Char('|'));
        }
        if (!pens.isEmpty())
            settings.setValue(key, pens);
    }
    settings.setValue(done, 1);
}

int bluestInBar(const QVector<QColor>& palette) {
    const auto toBlue = [](const QColor& c) { return std::hypot(c.red() - 0x25, c.green() - 0x63, c.blue() - 0xEB); };
    int best = 0;
    for (int i = 1; i < std::min<int>(5, int(palette.size())); ++i)
        if (toBlue(palette.at(i)) < toBlue(palette.at(best)))
            best = i;
    return best;
}

} // namespace

bool CanvasWidget::isCurrentSheetDark() const {
    if (const auto& b = m_doc.currentPage().backdrop; b && b->isValid())
        return (0.299 * b->solidColor.red() + 0.587 * b->solidColor.green() + 0.114 * b->solidColor.blue()) < 140.0;
    return effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()).isDark;
}

CanvasWidget::BankKey CanvasWidget::bankKeyForTool(ToolType tool) {
    switch (tool) {
    case ToolType::Highlighter:
        return BankKey::Highlighter;
    case ToolType::Eraser:
        return BankKey::Eraser;
    case ToolType::Laser:
        return BankKey::Laser;
    default:
        return BankKey::Pen;
    }
}

const ToolStrokeBank& CanvasWidget::bankForKey(BankKey key) const {
    switch (key) {
    case BankKey::Pen:
        return m_penBank;
    case BankKey::Highlighter:
        return m_highlighterBank;
    case BankKey::Eraser:
        return m_eraserBank;
    case BankKey::Laser:
        return m_laserBank;
    }
    return m_penBank;
}

ToolStrokeBank& CanvasWidget::bankForKey(BankKey key) {
    switch (key) {
    case BankKey::Pen:
        return m_penBank;
    case BankKey::Highlighter:
        return m_highlighterBank;
    case BankKey::Eraser:
        return m_eraserBank;
    case BankKey::Laser:
        return m_laserBank;
    }
    return m_penBank;
}

void CanvasWidget::saveToolBank(BankKey key) const {
    auto settings = appSettings();
    writeBankToSettings(*settings, key, bankForKey(key));
    if (key == BankKey::Pen && m_inkOwner >= 0) {
        const auto& w = m_penBank.widths;
        settings->setValue(inkOwnerKey(m_inkOwner),
                           QVariantList{w[0], w[1], w[2], m_penBank.activeSlot,
                                        m_penBank.palette.value(m_penBank.activeColorIndex, m_color).name()});
    }
}

// Cada lápiz, y también Figuras y Relleno, recuerda sus tamaños y su color.
// Los cinco colores de la barra sí son los mismos para todos.
int CanvasWidget::inkOwner() const {
    switch (m_tool) {
    case ToolType::Shape:
    case ToolType::Polyline: return kShapeInk;
    case ToolType::Fill: return kFillInk;
    default: return m_penTip;
    }
}

int CanvasWidget::colorInBank(ToolStrokeBank& bank, const QColor& color) {
    for (int i = 0; i < bank.palette.size(); ++i)
        if (bank.palette.at(i).rgb() == color.rgb())
            return i;
    bank.palette.append(color);
    return int(bank.palette.size()) - 1;
}

// Escribe con ese color. Si no estaba en la barra, sale aparte mientras se use.
void CanvasWidget::setPenColor(const QColor& color) {
    setToolColorIndex(ToolType::Pen, colorInBank(m_penBank, color));
}

InkPreset CanvasWidget::inkPreset(ToolType tool) const {
    const bool marker = tool == ToolType::Highlighter;
    const ToolStrokeBank& bank = marker ? m_highlighterBank : m_penBank;
    InkPreset p;
    p.marker = marker;
    p.tip = m_penTip;
    p.color = bank.palette.value(bank.activeColorIndex, m_color);
    p.widths = bank.widths;
    p.slot = bank.activeSlot;
    p.opacity = marker ? m_highlighterOpacity : 1.0;
    p.straight = marker && m_highlighterSnapToText && m_hlStraightenOnRelease;
    return p;
}

QColor CanvasWidget::toolColor(ToolType tool) const {
    const QColor color = toolPalette(tool).value(activeColorIndex(tool), m_color);
    return tool == ToolType::Highlighter || tool == ToolType::Laser ? color : resolveAdaptableInkColor(color, isCurrentSheetDark());
}

void CanvasWidget::useInkPreset(const InkPreset& preset) {
    const bool wasBlocked = blockSignals(true); // un solo aviso, al final
    setTool(preset.marker ? ToolType::Highlighter : ToolType::Pen);
    if (preset.marker) {
        setHighlighterOpacity(preset.opacity);
        setHighlighterSnapToText(preset.straight);
        setHighlighterStraightenOnRelease(preset.straight);
    } else {
        setPenTip(preset.tip);
    }
    ToolStrokeBank& bank = preset.marker ? m_highlighterBank : m_penBank;
    bank.widths = preset.widths;
    bank.activeSlot = std::clamp(preset.slot, 0, 2);
    setToolColorIndex(m_tool, colorInBank(bank, preset.color)); // guarda y repinta
    blockSignals(wasBlocked);
    emit stateChanged();
}

void CanvasWidget::restoreInkOwner() {
    const int owner = inkOwner();
    if (owner == m_inkOwner)
        return;
    m_inkOwner = owner;
    const QVariantList saved = appSettings()->value(inkOwnerKey(owner)).toList();
    if (saved.size() < 5)
        return;
    for (int i = 0; i < 3; ++i)
        m_penBank.widths[size_t(i)] = std::clamp(saved.at(i).toDouble(), 0.15, 200.0);
    m_penBank.activeSlot = std::clamp(saved.at(3).toInt(), 0, 2);
    if (const QColor color(saved.at(4).toString()); color.isValid())
        setPenColor(color);
}

// La primera vez parten de los grosores de fábrica y del color que había; solo el bolígrafo empieza en azul, para distinguirse.
void CanvasWidget::seedInkOwners() {
    auto settings = appSettings();
    for (const int owner : {int(PenTip::Fountain), int(PenTip::Ballpoint), int(PenTip::Calligraphy), kShapeInk, kFillInk}) {
        QVariantList saved = settings->value(inkOwnerKey(owner)).toList();
        if (saved.size() >= 5) {
            bool index = false; // antes se guardaba el sitio en la barra, y cambiaba si otro lápiz tocaba ese color
            if (const int i = saved.at(4).toInt(&index); index) {
                saved[4] = m_penBank.palette.value(i, m_color).name();
                settings->setValue(inkOwnerKey(owner), saved);
            }
            continue;
        }
        const int color = owner == int(PenTip::Ballpoint) ? bluestInBar(m_penBank.palette) : m_penBank.activeColorIndex;
        const auto w = owner == m_penTip ? m_penBank.widths : widthscale::factoryWidths(widthscale::Family::Pen, owner);
        settings->setValue(inkOwnerKey(owner), QVariantList{w[0], w[1], w[2], m_penBank.activeSlot,
                                                              m_penBank.palette.value(color, m_color).name()});
    }
}

QColor CanvasWidget::resolvedColorForBank(BankKey key) const {
    const auto& bank = bankForKey(key);
    if (bank.palette.isEmpty())
        return m_color;
    const int idx = std::clamp(bank.activeColorIndex, 0, int(bank.palette.size()) - 1);
    const QColor& stored = bank.palette.at(idx);
    if (key == BankKey::Pen)
        return resolveAdaptableInkColor(stored, isCurrentSheetDark());
    return stored;
}

void CanvasWidget::refreshActiveColorFromTheme() {
    m_laserColor = resolvedColorForBank(BankKey::Laser);
    const BankKey key = bankKeyForTool(m_tool);
    if (key == BankKey::Eraser)
        m_color = resolvedColorForBank(BankKey::Pen);
    else
        m_color = resolvedColorForBank(key);
}

void CanvasWidget::syncActiveToolFromBank() {
    const BankKey key = bankKeyForTool(m_tool);
    const auto& bank = bankForKey(key);
    const int slot = std::clamp(bank.activeSlot, 0, 2);
    if (key == BankKey::Eraser) {
        m_eraserSize = bank.widths[size_t(slot)];
    } else if (key == BankKey::Laser) {
        m_laserColor = resolvedColorForBank(BankKey::Laser);
        m_color = m_laserColor;
    } else {
        m_size = bank.widths[size_t(slot)];
        m_color = resolvedColorForBank(key);
    }
}

void CanvasWidget::loadToolBanksAndSettings() {
    auto settings = appSettings();
    moveWidthsToScale(*settings);
    m_penBank = loadBankFromSettings(*settings, BankKey::Pen);
    m_highlighterBank = loadBankFromSettings(*settings, BankKey::Highlighter);
    m_eraserBank = loadBankFromSettings(*settings, BankKey::Eraser);
    m_laserBank = loadBankFromSettings(*settings, BankKey::Laser);

    m_showAutoMeasurements = settings->value(QStringLiteral("ink/showAutoMeasurements"), false).toBool();
    m_cursorStyle = settings->value(QStringLiteral("ink/cursorStyle"), 0).toInt();
    if (!isWritingPointer(m_cursorStyle)) // uno retirado (aro, cruz, mira o halo) o una imagen que ya no está
        m_cursorStyle = m_cursorStyle < kOwnPointerFirst ? int(PointerStyle::Dot) : 0;
    for (size_t i = 0; i < kOwnToolPointer.size(); ++i) {
        const int style = settings->value(QLatin1String(kToolPointerKeys[i]), kOwnToolPointer[i]).toInt();
        m_toolPointers[i] = style == kPointerAsWriting || style == kPointerPlain || ownPointer(style) ? style : kOwnToolPointer[i];
    }
    m_cursorSize = std::clamp(settings->value(QStringLiteral("ink/cursorPercent"),
        std::array{75, 100, 150}[size_t(std::clamp(settings->value(QStringLiteral("ink/cursorSize"), 1).toInt(), 0, 2))]).toInt(),
        kCursorMinPercent, kCursorMaxPercent);
    m_penTip = sanitizeUiPenTip(settings->value(QStringLiteral("ink/penTip"), 1).toInt());
    m_shadeOpacity = std::clamp(settings->value(QStringLiteral("fill/opacity"), 0.70).toDouble(), 0.05, 1.0);
    m_lastTextFontSize = std::clamp(settings->value(QStringLiteral("text/fontSize"), 22.0).toDouble(), 10.0, 180.0);
    m_tipPredictionEnabled = settings->value(QStringLiteral("ink/tipPrediction"), tabletUi()).toBool();
    m_fountainFlickEnabled = settings->value(QStringLiteral("ink/fountainFlick"), false).toBool();
    m_smartCalcEnabled = settings->value(QStringLiteral("ink/smartCalc"), false).toBool();
    m_formulaAutoEnabled = settings->value(QStringLiteral("ink/formulaAuto"), false).toBool();
    m_hwConfig.autoEnabled = settings->value(QStringLiteral("handwriting/autoEnabled"), false).toBool();
    if (m_hwConfig.autoEnabled && m_formulaAutoEnabled) {
        m_formulaAutoEnabled = false;
        settings->setValue(QStringLiteral("ink/formulaAuto"), false);
    }
    m_hwConfig.mode = settings->value(QStringLiteral("handwriting/mode"), 0).toInt() == 1
        ? HandwritingMode::PolishStrokes
        : HandwritingMode::Font;
    m_hwConfig.fontIndex = std::clamp(settings->value(QStringLiteral("handwriting/fontIndex"), 10).toInt(), 0, 11);
    m_hwConfig.followWriting = settings->value(QStringLiteral("handwriting/followWriting"), true).toBool();
    m_hwConfig.uniformFontSize = std::clamp(settings->value(QStringLiteral("handwriting/uniformFontSize"), 24.0).toDouble(), 12.0, 72.0);
    m_hwConfig.uniformLineHeight = std::clamp(settings->value(QStringLiteral("handwriting/uniformLineHeight"), 1.22).toDouble(), 0.95, 2.0);
    m_hwConfig.snapToPaperLines = settings->value(QStringLiteral("handwriting/snapToPaperLines"), true).toBool();
    m_highlighterTip = 1;
    m_highlighterSnapToText = settings->value(QStringLiteral("ink/highlighterSnapToText"), true).toBool();
    m_hlDrawBehindInk = true;
    m_hlStraightenOnRelease = settings->value(QStringLiteral("highlighter/straightenOnRelease"), false).toBool();
    m_hlRoundTip = false;
    m_stabilizer =
        std::clamp(settings->value(QStringLiteral("ink/stabilizer"), kStabilizerPresetValues[1]).toDouble(), 0.0, 1.0);
    m_refineStrokeOnRelease = settings->value(QStringLiteral("ink/refineStrokeOnRelease"), true).toBool();
    m_downstrokeContrast = settings->value(QStringLiteral("ink/downstrokeContrast"), true).toBool();
    m_stabilizerFilter->setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);
    if (const auto custom = readCustomPressureCurve()) {
        m_pressureProfile = PressureProfile::Custom;
        m_pressureCurve = *custom;
    }
    m_highlighterOpacity =
        std::clamp(settings->value(QStringLiteral("ink/highlighterOpacity"), 0.35).toDouble(), 0.15, 0.90);

    m_eraserPreserveShapes = settings->value(QStringLiteral("ink/eraserPreserveShapes"), false).toBool();
    m_eraserOnlyHighlight = settings->value(QStringLiteral("ink/eraserOnlyHighlight"), false).toBool();
    const int savedEraserMode = settings->value(QStringLiteral("eraser/mode"), int(EraserMode::Stroke)).toInt();
    m_eraserMode = EraserMode(std::clamp(savedEraserMode, 0, int(EraserMode::Area)));
    m_eraserTargets.images = settings->value(QStringLiteral("eraser/targetImages"), false).toBool();
    if (settings->contains(QStringLiteral("eraser/targetInk"))
        || settings->contains(QStringLiteral("eraser/targetHighlighter"))
        || settings->contains(QStringLiteral("eraser/targetShapes"))) {
        m_eraserTargets.ink = settings->value(QStringLiteral("eraser/targetInk"), true).toBool();
        m_eraserTargets.highlighter = settings->value(QStringLiteral("eraser/targetHighlighter"), true).toBool();
        m_eraserTargets.shapes = settings->value(QStringLiteral("eraser/targetShapes"), true).toBool();
        m_eraserOnlyHighlight = !m_eraserTargets.ink && m_eraserTargets.highlighter && !m_eraserTargets.shapes;
        m_eraserPreserveShapes = !m_eraserTargets.shapes;
    } else {
        m_eraserTargets.ink = !m_eraserOnlyHighlight;
        m_eraserTargets.highlighter = true;
        m_eraserTargets.shapes = !m_eraserOnlyHighlight && !m_eraserPreserveShapes;
    }

    m_lassoFilter.ink = settings->value(QStringLiteral("lasso/grabInk"), true).toBool();
    m_lassoFilter.shapes = settings->value(QStringLiteral("lasso/grabShapes"), true).toBool();
    m_lassoFilter.highlighter = settings->value(QStringLiteral("lasso/grabHighlighter"), true).toBool();
    m_lassoFilter.images = settings->value(QStringLiteral("lasso/grabImages"), true).toBool();
    m_lassoRectMode = false;

    m_laserMode = settings->value(QStringLiteral("laser/mode"), 1).toInt() == 0 ? LaserMode::Dot : LaserMode::Trail;
    m_laserDurationMs = sanitizeLaserDuration(settings->value(QStringLiteral("laser/durationMs"), 1000).toInt());

    m_autoShapeOptions.line = settings->value(QStringLiteral("autoShape/line"), true).toBool();
    m_autoShapeOptions.curve = settings->value(QStringLiteral("autoShape/curve"), true).toBool();
    m_autoShapeOptions.circle = settings->value(QStringLiteral("autoShape/circle"), true).toBool();
    m_autoShapeOptions.triangle = settings->value(QStringLiteral("autoShape/triangle"), true).toBool();
    m_autoShapeOptions.rectangle = settings->value(QStringLiteral("autoShape/rectangle"), true).toBool();
    m_autoShapeOptions.quadrilateral = settings->value(QStringLiteral("autoShape/quadrilateral"), true).toBool();
    m_autoShapeOptions.radical = settings->value(QStringLiteral("autoShape/radical"), true).toBool();
    m_autoShapeOptions.rightAngleL = settings->value(QStringLiteral("autoShape/rightAngleL"), true).toBool();
    m_holdToShapeEnabled = settings->value(QStringLiteral("autoShape/holdToShape"), true).toBool();
    m_holdToShapeDelayMs = std::clamp(settings->value(QStringLiteral("autoShape/holdDelayMs"), 380).toInt(), 150, 1000);

    m_gestureOptions.angleArc = settings->value(QStringLiteral("gesture/angleArc"), true).toBool();
    m_gestureOptions.rightAngle = settings->value(QStringLiteral("gesture/rightAngle"), true).toBool();
    m_gestureOptions.freehandArrow = false;
    m_gestureOptions.attachArrowhead = false;
    m_gestureOptions.dividerDot = false;
    m_gestureOptions.edgeMarks = false;
    m_gestureOptions.holdEdgeMenu = false;

    m_smartGuideOptions.enabled = settings->value(QStringLiteral("smartGuide/enabled"), true).toBool();
    m_smartGuideOptions.snapKeyPoints = settings->value(QStringLiteral("smartGuide/snapKeyPoints"), true).toBool();
    m_smartGuideOptions.orthoPerpGuides = settings->value(QStringLiteral("smartGuide/orthoPerpGuides"), true).toBool();
    m_smartGuideOptions.parallelGuides = settings->value(QStringLiteral("smartGuide/parallelGuides"),
                                                         m_smartGuideOptions.orthoPerpGuides).toBool();
    m_smartGuideOptions.alignXY = settings->value(QStringLiteral("smartGuide/alignXY"), true).toBool();
    m_smartGuideOptions.restOnShapes = settings->value(QStringLiteral("smartGuide/restOnShapes"), false).toBool();
    m_smartGuideOptions.restStrength = std::clamp(settings->value(QStringLiteral("smartGuide/restStrength"), 1).toInt(), 0, 2);
    m_smartGuidesEnabled = m_smartGuideOptions.enabled;

    auto readTabletAction = [&](const QString& key, TabletAction def) {
        return tabletActionFrom(settings->value(key), def);
    };
    // El lápiz de las tabletas Android tiene un solo botón: apretado borra y al soltarlo sigue escribiendo.
#ifdef Q_OS_ANDROID
    constexpr TabletAction kLowerDefault = TabletAction::HoldEraser;
#else
    constexpr TabletAction kLowerDefault = TabletAction::LastWriteTool;
#endif
    m_stylusLowerAction = readTabletAction(QStringLiteral("tablet/lowerAction"), kLowerDefault);
    m_stylusUpperAction = readTabletAction(QStringLiteral("tablet/upperAction"), TabletAction::Eraser);
    m_stylusEraserTipEnabled = settings->value(QStringLiteral("tablet/eraserTipEnabled"), true).toBool();
    m_swapPenButtons = settings->value(QStringLiteral("tablet/swapPenButtons"), false).toBool();
    m_stylusOnlyNavigation = false;
    const bool palmDef = settings->contains(QStringLiteral("tablet/palmRejection"))
        ? settings->value(QStringLiteral("tablet/palmRejection"), true).toBool()
        : settings->value(QStringLiteral("ink/palmRejection"), true).toBool();
    m_palmRejectionEnabled = palmDef;
    m_tabletPointerVisible = settings->value(QStringLiteral("tablet/showPointer"), false).toBool();
    m_streamMode = settings->value(QStringLiteral("render/streamMode"), false).toBool();
    if (qgetenv("FINILY_INK_PACING").isEmpty())
        m_inkFramePacing = tabletUi();
    if (m_laserTimer)
        m_laserTimer->setInterval(m_streamMode ? 33 : 16);
    m_contactFilterLevel = 1;
    setCachedContactFilterLevel(m_contactFilterLevel);

    seedInkOwners();
    m_inkOwner = -1;
    restoreInkOwner();
    m_holdTimer->setInterval(m_holdToShapeDelayMs);
    m_eraserSize = m_eraserBank.widths[std::clamp(m_eraserBank.activeSlot, 0, 2)];
    syncActiveToolFromBank();
    refreshActiveColorFromTheme();
}

std::array<double, 3> CanvasWidget::toolWidths(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).widths;
}

int CanvasWidget::activeWidthSlot(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).activeSlot;
}

void CanvasWidget::setToolWidthSlot(ToolType tool, int slot) {
    slot = std::clamp(slot, 0, 2);
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    bank.activeSlot = slot;
    saveToolBank(key);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

void CanvasWidget::setToolFineWidth(ToolType tool, double mm, bool live) {
    if (!isFinite(mm))
        return;
    const double clamped = std::clamp(mm, 0.15, 200.0);
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    const int slot = std::clamp(bank.activeSlot, 0, 2);
    bank.widths[size_t(slot)] = clamped;
    if (!live)
        saveToolBank(key);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    announceStyle(live);
}

// A medio arrastrar basta con repintar la barra del deslizador; al soltar se pone al día todo.
void CanvasWidget::announceStyle(bool live) {
    if (live)
        emit styleSliding();
    else
        emit stateChanged();
}

QVector<QColor> CanvasWidget::toolPalette(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).palette;
}

int CanvasWidget::activeColorIndex(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).activeColorIndex;
}

void CanvasWidget::setToolColorIndex(ToolType tool, int idx) {
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    if (bank.palette.isEmpty())
        return;
    idx = std::clamp(idx, 0, int(bank.palette.size()) - 1);
    bank.activeColorIndex = idx;
    keepActiveColorInBar(bank);
    saveToolBank(key);
    if (key == BankKey::Laser)
        m_laserColor = resolvedColorForBank(BankKey::Laser);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

void CanvasWidget::setCustomSwatchColor(ToolType tool, const QColor& color, bool live) {
    if (!color.isValid())
        return;
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    if (bank.palette.isEmpty()) {
        bank.palette.append(color);
        bank.activeColorIndex = 0;
    } else {
        const int idx = std::clamp(bank.activeColorIndex, 0, int(bank.palette.size()) - 1);
        bank.palette[idx] = color;
        bank.activeColorIndex = idx;
    }
    if (!live)
        saveToolBank(key);
    if (key == BankKey::Laser)
        m_laserColor = resolvedColorForBank(BankKey::Laser);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    announceStyle(live);
}

void CanvasWidget::setToolPalette(ToolType tool, const QVector<QColor>& palette) {
    QVector<QColor> cleaned;
    cleaned.reserve(palette.size());
    for (const QColor& c : palette) {
        if (c.isValid())
            cleaned.append(c);
    }
    if (cleaned.isEmpty())
        return;
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    bank.palette = cleaned.mid(0, 5);
    bank.activeColorIndex = std::clamp(bank.activeColorIndex, 0, int(bank.palette.size()) - 1);
    saveToolBank(key);
    if (key == BankKey::Laser)
        m_laserColor = resolvedColorForBank(BankKey::Laser);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    emit stateChanged();
}

} // namespace finily
