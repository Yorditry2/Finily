#pragma once

#include "core/Types.h"
#include "core/FontCatalog.h"
#include "engine/TextEngine.h"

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
    return std::make_unique<QSettings>(QStringLiteral("Finily"), QStringLiteral("Finily"));
}

inline QVariant readAppSetting(const QString& key, const QVariant& defaultValue = {}) {
    QSettings settings(QStringLiteral("Finily"), QStringLiteral("Finily"));
    return settings.value(key, defaultValue);
}

inline void writeAppSetting(const QString& key, const QVariant& value) {
    QSettings settings(QStringLiteral("Finily"), QStringLiteral("Finily"));
    settings.setValue(key, value);
}

inline void removeAppSetting(const QString& key) {
    QSettings settings(QStringLiteral("Finily"), QStringLiteral("Finily"));
    settings.remove(key);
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
    return value >= int(PageFormat::Infinite) && value <= int(PageFormat::Square);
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
    case PageFormat::Infinite:
        return {};
    }
    return {};
}

// La barra superior tapa la parte alta del lienzo: el centro útil queda un poco más abajo
// que el centro de la ventana ((108 - 72) / 2, igual que los márgenes de clampFiniteViewport).
constexpr double kEditorCenterShiftY = 18.0;

inline Viewport fittedSheetViewport(PageFormat format, const QSize& size) {
    const auto sheet = sheetRectForPageFormat(format);
    if (sheet.isEmpty() || size.width() <= 0 || size.height() <= 0)
        return {};
#ifdef Q_OS_ANDROID
    constexpr double topClearance = 64.0; // barra única de 56 px + 8 px aire
    constexpr double bottomClearance = 14.0;
    constexpr double shiftY = (topClearance - bottomClearance) * 0.5;
    const double availW = std::max(240.0, size.width() - 24.0);
    const double availH = std::max(200.0, size.height() - (topClearance + bottomClearance));
    if (sheet.width() > sheet.height()) {
        const double zoom = std::clamp(std::min(availW / sheet.width(), availH / sheet.height()), 0.25, 2.5);
        return {size.width() / 2.0 - sheet.center().x() * zoom,
                size.height() / 2.0 + shiftY - sheet.center().y() * zoom,
                zoom};
    }
    const double fitFull = std::min(availW / sheet.width(), availH / sheet.height());
    const bool landscapeView = size.width() > size.height();
    const double targetZoom = landscapeView
        ? std::max(fitFull, (availW / sheet.width()) * 0.88)
        : fitFull;
    const double zoom = std::clamp(targetZoom, 0.25, 2.5);
    const double x = size.width() / 2.0 - sheet.center().x() * zoom;
    const double sheetScreenH = sheet.height() * zoom;
    const double y = (sheetScreenH <= availH)
        ? (size.height() / 2.0 + shiftY - sheet.center().y() * zoom)
        : (topClearance - sheet.top() * zoom);
    return {x, y, zoom};
#else
    constexpr double topClearance = 104.0;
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
#endif
}

inline Viewport fittedPdfViewport(const QRectF& bounds, const QSize& size) {
#ifdef Q_OS_ANDROID
    const double w = std::max(1.0, size.width() - 24.0);
    const double h = std::max(1.0, size.height() - 78.0);
    const double zoom = std::clamp(std::min(w / bounds.width(), h / bounds.height()), 0.2, 5.0);
    return {size.width() / 2.0 - bounds.center().x() * zoom,
            size.height() / 2.0 + 25.0 - bounds.center().y() * zoom,
            zoom};
#else
    const double w = std::max(1.0, size.width() - 140.0);
    const double h = std::max(1.0, size.height() - 196.0);
    const double zoom = std::clamp(std::min(w / bounds.width(), h / bounds.height()), 0.2, 5.0);
    return {size.width() / 2.0 - bounds.center().x() * zoom,
            size.height() / 2.0 + kEditorCenterShiftY - bounds.center().y() * zoom,
            zoom};
#endif
}

inline QVector<int> validPageIndices(QVector<int> indices, int count) {
    indices.removeIf([count](int index) { return index < 0 || index >= count; });
    std::sort(indices.begin(), indices.end());
    indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
    return indices;
}

} // namespace finily
