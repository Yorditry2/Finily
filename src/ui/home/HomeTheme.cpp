#include "ui/home/HomeTheme.h"

#include "engine/PageTemplates.h"

#include "core/Utils.h"

#include <QGuiApplication>
#include <QLocale>
#include <QStyleHints>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QStyleHints>

#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {

static bool systemPrefersDark() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
    const QPalette pal = QGuiApplication::palette();
    return pal.color(QPalette::Window).lightness() < pal.color(QPalette::WindowText).lightness();
#endif
}

int savedThemeMode() {
    const QVariant v = readAppSetting(QStringLiteral("home/themeMode"), QVariant());
    if (!v.isValid())
        return readAppSetting(QStringLiteral("home/darkMode"), false).toBool() ? ThemeDark : ThemeLight;
    // Antes existía «Sistema» (2): se queda con el modo que tenía el escritorio y no vuelve a salir.
    if (v.toInt() == 2) {
        const int mode = systemPrefersDark() ? ThemeDark : ThemeLight;
        saveThemeMode(mode);
        return mode;
    }
    return std::clamp(v.toInt(), 0, 1);
}

void saveThemeMode(int mode) {
    writeAppSetting(QStringLiteral("home/themeMode"), mode);
}

HomePalette homePaletteFor(bool dark) {
    const tokens::Palette t = tokens::paletteFor(dark);
    const QColor accentHover = t.accent.lighter(112); // la letra encima sigue siendo blanca
    return {
        t.bg,      t.surface, t.border, t.surface,  t.surface,
        t.borderPop, t.text,  t.muted,  t.accent,   accentHover,
        t.hover,   t.danger,  t.accentFg,
        t.icon,    t.faint,
    };
}

SheetColors sheetColors(bool dark) {
    const tokens::Palette t = tokens::paletteFor(dark);
    return {t.raised, t.surface, t.hover, t.soft, t.knob, t.border, t.borderPop, t.text, t.muted, t.faint,
            t.accent, t.accentFg, t.danger, t.dangerFg, t.scrim};
}

QString homeScreenStylesheet(const HomePalette& pal, bool dark) {
    const QString selBg = dark ? QStringLiteral("rgba(255,255,255,60)")
                               : QStringLiteral("rgba(24,24,27,36)");
    return QStringLiteral(R"(
QLabel { color: %1; background: transparent; }
QLabel#finilyBrandTitle { color: %2; font-size: 19px; font-weight: 600; }
QLineEdit#finilySearch {
    background: transparent; border: none;
    color: %2; padding: 0px; font-size: 16px; font-weight: 500; placeholder-text-color: %1;
    selection-background-color: %6; selection-color: %2;
}
QToolButton { background: transparent; border: none; color: %2; font-size: 14px; }
QToolButton#finilyCrumbBtn { color: %3; font-size: 16px; font-weight: 500; padding: 4px 2px; }
QToolButton#finilyCrumbBtn:hover { color: %5; }
QScrollArea, QWidget#finilyHomeGrid, QWidget#finilySidebarTree { background: transparent; border: none; }
QScrollBar:vertical { background: transparent; width: 9px; margin: 4px 2px 4px 0px; }
QScrollBar::handle:vertical { background: %4; border-radius: 4px; min-height: 28px; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0px; }
QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
)")
        .arg(pal.muted.name(QColor::HexArgb), pal.text.name(QColor::HexArgb), pal.accent.name(QColor::HexArgb),
             pal.border.name(QColor::HexArgb), pal.accentHover.name(QColor::HexArgb), selBg);
}

const QVector<QColor>& coverColors() {
    // Tapas de cuaderno (mockup 00); mismo orden que tokens::folderColor().
    static const QVector<QColor> colors = {
        QColor("#E58FA6"), QColor("#D9B38C"), QColor("#7FB79B"), QColor("#7FA8D9"),
        QColor("#A592D4"), QColor("#EA9A6C"), QColor("#D9C15C"), QColor("#4B4D59"),
    };
    return colors;
}

const QStringList& coverColorNames() {
    static const QStringList names = {
        QStringLiteral("Rosa"), QStringLiteral("Arena"), QStringLiteral("Salvia"),
        QStringLiteral("Cielo"), QStringLiteral("Lavanda"), QStringLiteral("Durazno"),
        QStringLiteral("Limón"), QStringLiteral("Grafito"),
    };
    return names;
}

const QStringList& symbolNames() {
    static const QStringList names = {
        QStringLiteral("Sin ícono"), QStringLiteral("Libro"), QStringLiteral("Matemática"),
        QStringLiteral("Ciencias"), QStringLiteral("Geometría"), QStringLiteral("Apuntes"),
        QStringLiteral("Destacado"), QStringLiteral("Ideas"),
    };
    return names;
}

QString relativeDateLabel(const QDateTime& when) {
    if (!when.isValid())
        return {};
    const QDate date = when.date();
    const QDate today = QDate::currentDate();
    if (date == today)
        return QStringLiteral("Hoy, ") + when.time().toString(QStringLiteral("HH:mm"));
    if (date == today.addDays(-1))
        return QStringLiteral("Ayer, ") + when.time().toString(QStringLiteral("HH:mm"));
    const QLocale spanish(QLocale::Spanish);
    const QString month = spanish.standaloneMonthName(date.month(), QLocale::LongFormat).toLower();
    if (date.year() == today.year())
        return QStringLiteral("%1 de %2").arg(date.day()).arg(month);
    return QStringLiteral("%1 de %2 de %3").arg(date.day()).arg(month).arg(date.year());
}

void paintSheetPanel(QPainter& painter, const QRectF& rect, qreal radius, const QColor& fill, bool dark) {
    painter.setPen(QPen(sheetColors(dark).edge, 1.0));
    painter.setBrush(fill);
    painter.drawRoundedRect(rect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
}

void paintMiniTemplate(QPainter& painter, const QRectF& area, const ThemeConfig& theme,
                       BackgroundTemplate tpl, double scale) {
    if (tpl == BackgroundTemplate::Blank || area.isEmpty())
        return;
    if (isPageTemplate(tpl)) {
        paintPageTemplatePreview(painter, tpl, area, theme.isDark);
        return;
    }
    painter.save();
    painter.setClipRect(area, Qt::IntersectClip);

    QColor lineColor = theme.patternColor;
    const bool ruled = (tpl == BackgroundTemplate::Ruled || tpl == BackgroundTemplate::Cornell
                        || tpl == BackgroundTemplate::School);
    if (ruled && theme.id == ThemeId::PaperLight)
        lineColor = QColor(137, 181, 231, 140);

    const qreal step = std::clamp(15.0 * clampTemplateScale(scale), 7.0, 28.0);
    if (tpl == BackgroundTemplate::Dots) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(lineColor);
        for (qreal y = area.top() + step * 0.65; y < area.bottom() - 2.0; y += step) {
            for (qreal x = area.left() + step * 0.65; x < area.right() - 2.0; x += step)
                painter.drawEllipse(QPointF(x, y), 1.0, 1.0);
        }
    } else if (ruled) {
        painter.setPen(QPen(lineColor, 0.85));
        for (qreal y = area.top() + step; y < area.bottom() - 2.0; y += step)
            painter.drawLine(QPointF(area.left() + 3.0, y), QPointF(area.right() - 3.0, y));
    } else {
        painter.setPen(QPen(lineColor, 0.8));
        for (qreal x = area.left() + step; x < area.right() - 1.0; x += step)
            painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
        for (qreal y = area.top() + step; y < area.bottom() - 1.0; y += step)
            painter.drawLine(QPointF(area.left(), y), QPointF(area.right(), y));
    }
    painter.restore();
}

QPointF wheelScroll(const QWheelEvent& event) {
    return QPointF(event.pixelDelta().isNull() ? event.angleDelta() : event.pixelDelta()) * 1.5;
}

FinilyBadge::FinilyBadge(QWidget* parent)
    : QWidget(parent) {
    setFixedSize(32, 32);
    setFocusPolicy(Qt::NoFocus);
}

void FinilyBadge::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const QRectF frame = QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0);
    // Marcador neutro «Tinta» hasta elegir el logo definitivo (DESIGN.md).
    const tokens::Palette t = tokens::paletteFor(m_dark);
    painter.setPen(Qt::NoPen);
    painter.setBrush(t.accent);
    painter.drawRoundedRect(frame, 9.0, 9.0);

    QPainterPath f;
    f.moveTo(20.2, 9.0);
    f.cubicTo(17.4, 7.2, 14.2, 8.2, 14.2, 12.4);
    f.lineTo(14.2, 23.8);
    painter.setPen(QPen(t.accentFg, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(f);
    painter.drawLine(QPointF(10.8, 14.8), QPointF(18.8, 14.8));
}

void FinilyBadge::setDark(bool dark) {
    if (m_dark == dark)
        return;
    m_dark = dark;
    update();
}

} // namespace finily
