#pragma once

#include <QtGlobal>

#include "core/Types.h"
#include "core/FontCatalog.h"
#include "engine/TextEngine.h"

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPointF>
#include <QRectF>
#include <QSettings>
#include <QSize>
#include <QSizeF>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <QVariant>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <memory>

namespace finily {

inline QString canonicalPathKey(const QString& path) {
    if (path.isEmpty())
        return {};
    const QFileInfo fi(path);
    QString p = fi.canonicalFilePath();
    if (p.isEmpty())
        p = QDir::cleanPath(fi.absoluteFilePath());
#ifdef Q_OS_WIN
    p = p.toCaseFolded();
#endif
    return p;
}

inline QString freshId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

inline bool isFinite(double value) {
    return std::isfinite(value);
}

inline double vecLength(const QPointF& p) {
    return std::hypot(p.x(), p.y());
}

inline double pointDistance(const QPointF& a, const QPointF& b) {
    return std::hypot(a.x() - b.x(), a.y() - b.y());
}

inline std::unique_ptr<QSettings> appSettings() {
    return std::make_unique<QSettings>(QSettings::defaultFormat(), QSettings::UserScope,
                                       QStringLiteral("Finily"), QStringLiteral("Finily"));
}

inline QVariant readAppSetting(const QString& key, const QVariant& defaultValue = {}) {
    return appSettings()->value(key, defaultValue);
}

inline void writeAppSetting(const QString& key, const QVariant& value) {
    appSettings()->setValue(key, value);
}

inline TabletAction tabletActionFrom(const QVariant& saved, TabletAction fallback) {
    bool ok = false;
    const int raw = saved.toInt(&ok);
    return ok && isTabletAction(raw) ? TabletAction(raw) : fallback;
}

// Lo que hace cada botón de la tableta (desde 0); a partir del quinto, nada hasta que se elija.
inline TabletAction padButtonAction(int button) {
    constexpr TabletAction kDefaults[] = {TabletAction::Undo, TabletAction::Redo, TabletAction::Lasso, TabletAction::LastWriteTool};
    return tabletActionFrom(readAppSetting(QStringLiteral("tablet/padButton%1").arg(button)),
                            button >= 0 && button < 4 ? kDefaults[button] : TabletAction::None);
}

// No hay forma de preguntar cuántos botones tiene un lápiz: se anotan al apretarlos (upper, lower, eraserTip).
inline bool penButtonSeen(const QString& button) {
    return readAppSetting(QStringLiteral("tablet/seen/") + button, false).toBool()
        || readAppSetting(QStringLiteral("tablet/%1Action").arg(button)).isValid();
}

inline void notePenButton(const QString& button) {
    if (!penButtonSeen(button))
        writeAppSetting(QStringLiteral("tablet/seen/") + button, true);
}

inline void removeAppSetting(const QString& key) {
    appSettings()->remove(key);
}

// Calibración de presión del usuario (ajustes): "ink/customPressure/{enabled,min,max,gamma}".
inline std::optional<PressureCurve> readCustomPressureCurve() {
    if (!readAppSetting(QStringLiteral("ink/customPressure/enabled"), false).toBool())
        return std::nullopt;
    const PressureCurve c{
        float(readAppSetting(QStringLiteral("ink/customPressure/min"), -1.0).toDouble()),
        float(readAppSetting(QStringLiteral("ink/customPressure/max"), -1.0).toDouble()),
        float(readAppSetting(QStringLiteral("ink/customPressure/gamma"), -1.0).toDouble())};
    if (!c.isValid())
        return std::nullopt;
    return c;
}

inline void writeCustomPressureCurve(const PressureCurve& curve) {
    const PressureCurve c = curve.sanitized();
    writeAppSetting(QStringLiteral("ink/customPressure/min"), double(c.minP));
    writeAppSetting(QStringLiteral("ink/customPressure/max"), double(c.maxP));
    writeAppSetting(QStringLiteral("ink/customPressure/gamma"), double(c.gamma));
    writeAppSetting(QStringLiteral("ink/customPressure/enabled"), true);
}

// Puentes de compatibilidad: todas las calles existentes (miniaturas, PDF,
// caché del lienzo) heredan automáticamente fuentes, listas y efectos nuevos.
inline QFont textFont(double size, int familyIndex = 0, bool bold = false, bool italic = false) {
    return makeCatalogFont(familyIndex, size, bold, italic);
}

inline QFont textFont(const TextItem& item) {
    return textFont(item.fontSize, item.fontFamilyIndex, item.bold, item.italic);
}

inline QRectF textBounds(const TextItem& item) {
    return computeTextWorldBounds(item);
}

inline void drawTextItem(QPainter& painter, const TextItem& item) {
    drawRichTextItem(painter, item);
}

inline bool isValidPageFormat(int value) {
    return value >= int(PageFormat::Infinite) && value <= int(PageFormat::TabletPortrait);
}

inline PageFormat pageFormatFromInt(int value, PageFormat fallback = PageFormat::Infinite) {
    return isValidPageFormat(value) ? static_cast<PageFormat>(value) : fallback;
}

inline double clampTemplateScale(double scale) {
    return isFinite(scale) ? std::clamp(scale, 0.5, 2.0) : 1.0;
}

// An empty rectangle denotes the unbounded canvas.
inline QRectF sheetRectForPageFormat(PageFormat format) {
    switch (format) {
    case PageFormat::A4:
        return QRectF(-397.0, -561.5, 794.0, 1123.0);
    case PageFormat::A4Landscape:
        return QRectF(-561.5, -397.0, 1123.0, 794.0);
    case PageFormat::Slide16x9:
        return QRectF(-640.0, -360.0, 1280.0, 720.0);
    case PageFormat::A5:
        return QRectF(-280.0, -397.0, 560.0, 794.0);
    case PageFormat::A5Landscape:
        return QRectF(-397.0, -280.0, 794.0, 560.0);
    case PageFormat::Letter:
        return QRectF(-408.0, -528.0, 816.0, 1056.0);
    case PageFormat::LetterLandscape:
        return QRectF(-528.0, -408.0, 1056.0, 816.0);
    case PageFormat::Legal:
        return QRectF(-408.0, -672.0, 816.0, 1344.0);
    case PageFormat::LegalLandscape:
        return QRectF(-672.0, -408.0, 1344.0, 816.0);
    case PageFormat::Square:
        return QRectF(-450.0, -450.0, 900.0, 900.0);
    case PageFormat::Tablet:
        return QRectF(-640.0, -400.0, 1280.0, 800.0);
    case PageFormat::TabletPortrait:
        return QRectF(-400.0, -640.0, 800.0, 1280.0);
    case PageFormat::Infinite:
        return {};
    }
    return {};
}

// La barra superior tapa la parte alta del lienzo: el centro útil queda un poco más abajo
// que el centro de la ventana ((108 - 72) / 2, igual que los márgenes de clampFiniteViewport).
constexpr double kEditorCenterShiftY = 18.0;

// Pensado para dedos y pantallas de 10 a 13 pulgadas: lo que cambia para la tableta va detrás de esto y el PC
// se queda como estaba. En el PC, FINILY_TABLET=1 lo muestra igual para probarlo.
inline bool tabletUi() {
#ifdef Q_OS_ANDROID
    return true;
#else
    return qEnvironmentVariableIsSet("FINILY_TABLET");
#endif
}

// En Windows la ventana no lleva la barra del sistema: minimizar, ampliar y cerrar los pone Finily.
// Fuera de ahí, FINILY_WINDOW_CONTROLS=1 los muestra igual para probarlos.
inline bool drawsWindowControls() {
#ifdef Q_OS_WIN
    return true;
#else
    return qEnvironmentVariableIsSet("FINILY_WINDOW_CONTROLS");
#endif
}

// Cuánto se puede separar la hoja de los bordes. En la tableta llega de lado a lado, bajo las barras.
struct SheetMargins {
    double side, top, bottom;
};
// En la tableta los dan las barras: cambian al esconderlas o llevarlas a otro borde.
inline SheetMargins& tabletSheetMargins() {
    static SheetMargins margins{0.0, 50.0, 52.0};
    return margins;
}
// En PC, las de siempre; crecen si dos barras fijas comparten un borde.
inline constexpr SheetMargins kPcSheetMargins{72.0, 108.0, 72.0};
inline SheetMargins& pcSheetMargins() {
    static SheetMargins margins = kPcSheetMargins;
    return margins;
}
inline SheetMargins sheetMargins() {
    return tabletUi() ? tabletSheetMargins() : pcSheetMargins();
}

inline Viewport fittedSheetViewport(PageFormat format, const QSize& size) {
    const auto sheet = sheetRectForPageFormat(format);
    if (sheet.isEmpty() || size.width() <= 0 || size.height() <= 0)
        return {};
    constexpr double topClearance = 104.0;
    if (tabletUi() && (sheet.width() > sheet.height() || size.height() > size.width())) {
        // De lado a lado; lo que no cabe de alto se desliza.
        const double zoom = std::clamp(size.width() / sheet.width(), 0.3, 2.0);
        return {size.width() / 2.0 - sheet.center().x() * zoom, sheetMargins().top - sheet.top() * zoom, zoom};
    }
    if (sheet.width() > sheet.height()) {
        // Formatos apaisados: centrados y dejando >= 94 px arriba para librar la barra (84 px)
        const double availW = std::max(320.0, size.width() - 156.0);
        const double availH = std::max(220.0, size.height() - 196.0);
        const double zoom = std::clamp(std::min(availW / sheet.width(), availH / sheet.height()), 0.3, 1.0);
        return {size.width() / 2.0 - sheet.center().x() * zoom,
                size.height() / 2.0 + kEditorCenterShiftY - sheet.center().y() * zoom,
                zoom};
    }
    // Hoja vertical (A4/Carta): centrada horizontalmente y con el borde superior libre bajo la barra (84 px)
    const double availW = std::max(320.0, size.width() - 180.0);
    const double availH = std::max(220.0, size.height() - 196.0);
    const double fitFullH = availH / sheet.height();
    const double comfortableZoom = std::min(availW / sheet.width(), fitFullH * 1.32);
    const double zoom = std::clamp(std::max(fitFullH, comfortableZoom), 0.3, 1.0);
    const double x = size.width() / 2.0 - sheet.center().x() * zoom;
    const double sheetScreenH = sheet.height() * zoom;
    const double y = (sheetScreenH <= availH)
        ? (size.height() / 2.0 + kEditorCenterShiftY - sheet.center().y() * zoom)
        : (topClearance - sheet.top() * zoom);
    return {x, y, zoom};
}

inline Viewport fittedPdfViewport(const QRectF& bounds, const QSize& size) {
    const double w = std::max(1.0, size.width() - 140.0);
    const double h = std::max(1.0, size.height() - 196.0);
    const double zoom = std::clamp(std::min(w / bounds.width(), h / bounds.height()), 0.2, 5.0);
    return {size.width() / 2.0 - bounds.center().x() * zoom,
            size.height() / 2.0 + kEditorCenterShiftY - bounds.center().y() * zoom,
            zoom};
}

inline QRectF contentBounds(const PageData& page, const QRectF& near = {}) {
    QRectF used;
    const auto add = [&](const QRectF& r) {
        if (near.isEmpty() || near.intersects(r))
            used |= r;
    };
    for (const auto& s : page.strokes) add(s.bounds);
    for (const auto& s : page.shapes) add(s.bounds);
    for (const auto& s : page.images) add(s.rect);
    for (const auto& s : page.texts) add(s.bounds);
    return used;
}

// Pizarra: todo lo dibujado a la vista, sin agrandarlo por encima del 100 %. Con `near`, solo lo que toca esa zona.
inline Viewport fittedContentViewport(const PageData& page, const QSize& size, const QRectF& near = {}) {
    const QRectF used = contentBounds(page, near);
    if (used.isEmpty())
        return {};
    const Viewport vp = fittedPdfViewport(used, size);
    if (vp.zoom <= 1.0)
        return vp;
    return {size.width() * 0.5 - used.center().x(), size.height() * 0.5 - used.center().y(), 1.0};
}

inline QVector<int> validPageIndices(QVector<int> indices, int count) {
    indices.removeIf([count](int index) { return index < 0 || index >= count; });
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    return indices;
}

} // namespace finily
