#include "engine/PageTemplates.h"

#include "core/Utils.h"
#include "engine/InkEngine.h"
#include "engine/UserTemplates.h"

#include <QBrush>
#include <QFont>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QPaintDevice>
#include <QPaintEngine>
#include <QPainter>
#include <QTransform>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

// Lápiz de la lámina: medidas en unidades de la hoja, con el origen en su esquina.
class Sheet {
public:
    Sheet(QPainter& p, const QSizeF& size, const QColor& ink)
        : w(size.width()), h(size.height()), m_p(p), m_ink(ink) {
        QColor line = ink;
        line.setAlphaF(0.38f);
        m_line = QPen(line, 1.3);
        m_ink.setAlphaF(0.72f);
        m_p.setBrush(Qt::NoBrush);
        m_p.setPen(m_line);
    }

    void line(qreal x1, qreal y1, qreal x2, qreal y2) const { m_p.drawLine(QPointF(x1, y1), QPointF(x2, y2)); }
    void box(qreal x, qreal y, qreal bw, qreal bh, qreal r) const { m_p.drawRoundedRect(QRectF(x, y, bw, bh), r, r); }
    void text(qreal x, qreal y, const QString& t, int px, bool centered = false) const {
        QFont f = QGuiApplication::font();
        f.setPixelSize(px);
        f.setWeight(QFont::DemiBold);
        m_p.setFont(f);
        m_p.setPen(m_ink);
        if (centered)
            x -= QFontMetricsF(f).horizontalAdvance(t) / 2.0;
        m_p.drawText(QPointF(x, y), t);
        m_p.setPen(m_line);
    }

    const qreal w, h;

private:
    QPainter& m_p;
    QColor m_ink;
    QPen m_line;
};

const QStringList& weekDays() {
    static const QStringList days = {QStringLiteral("Lunes"), QStringLiteral("Martes"), QStringLiteral("Miércoles"),
                                     QStringLiteral("Jueves"), QStringLiteral("Viernes"), QStringLiteral("Sábado"),
                                     QStringLiteral("Domingo")};
    return days;
}

void schedule(const Sheet& s) {
    const qreal x = s.w * 0.13, y = s.h * 0.12, cw = (s.w * 0.93 - x) / 6.0, rh = (s.h * 0.94 - y) / 12.0;
    s.text(s.w * 0.07, s.h * 0.075, QStringLiteral("Horario"), 30);
    for (int i = 0; i <= 6; ++i)
        s.line(x + i * cw, y, x + i * cw, y + 12.0 * rh);
    for (int i = 0; i <= 12; ++i) {
        s.line(s.w * 0.07, y + i * rh, x + 6.0 * cw, y + i * rh);
        if (i < 12)
            s.text(s.w * 0.075, y + i * rh + 20.0, QStringLiteral("%1:00").arg(7 + i), 13);
    }
    for (int i = 0; i < 6; ++i)
        s.text(x + (i + 0.5) * cw, y - 10.0, weekDays().at(i), 14, true);
}

void weekPlan(const Sheet& s) {
    const qreal m = s.w * 0.07, g = 16.0, cw = (s.w - 2.0 * m - g) / 2.0, rh = (s.h * 0.86 - 3.0 * g) / 4.0;
    s.text(m, s.h * 0.072, QStringLiteral("Mi semana"), 30);
    for (int i = 0; i < 8; ++i) {
        const qreal x = m + (i % 2) * (cw + g), y = s.h * 0.1 + (i / 2) * (rh + g);
        s.box(x, y, cw, rh, 14.0);
        s.text(x + 16.0, y + 28.0, i < 7 ? weekDays().at(i) : QStringLiteral("Pendientes"), 16);
    }
}

void cornellNotes(const Sheet& s) {
    const qreal a = s.h * 0.13, b = s.h * 0.8;
    s.line(0, a, s.w, a);
    s.line(s.w * 0.3, a, s.w * 0.3, b);
    s.line(0, b, s.w, b);
    s.text(s.w * 0.05, s.h * 0.06, QStringLiteral("Tema"), 16);
    s.text(s.w * 0.72, s.h * 0.06, QStringLiteral("Fecha"), 16);
    s.text(s.w * 0.05, a + 28.0, QStringLiteral("Ideas"), 16);
    s.text(s.w * 0.33, a + 28.0, QStringLiteral("Apuntes"), 16);
    s.text(s.w * 0.05, b + 28.0, QStringLiteral("Resumen"), 16);
}

void classBoard(const Sheet& s) {
    s.line(s.w * 0.07, s.h * 0.1, s.w * 0.93, s.h * 0.1);
    s.text(s.w * 0.07, s.h * 0.07, QStringLiteral("Clase de"), 18);
    s.text(s.w * 0.72, s.h * 0.07, QStringLiteral("Fecha"), 18);
    s.box(s.w * 0.07, s.h * 0.125, s.w * 0.86, s.h * 0.48, 16.0);
    s.text(s.w * 0.1, s.h * 0.155, QStringLiteral("Lo que escribió el profe"), 14);
    s.text(s.w * 0.07, s.h * 0.65, QStringLiteral("Lo que entendí"), 16);
    s.text(s.w * 0.07, s.h * 0.85, QStringLiteral("Preguntar"), 16);
}

void todoList(const Sheet& s) {
    s.text(s.w * 0.09, s.h * 0.075, QStringLiteral("Pendientes"), 30);
    for (int i = 0; i < 16; ++i) {
        const qreal y = s.h * 0.12 + i * s.h * 0.052;
        s.box(s.w * 0.09, y, 24.0, 24.0, 8.0);
        s.line(s.w * 0.09 + 42.0, y + 26.0, s.w * 0.91, y + 26.0);
    }
}

void flashcards(const Sheet& s) {
    const qreal m = s.w * 0.07, g = 18.0, cw = (s.w - 2.0 * m - g) / 2.0, rh = (s.h - 2.0 * m - 3.0 * g) / 4.0;
    for (int i = 0; i < 8; ++i) {
        const qreal x = m + (i % 2) * (cw + g), y = m + (i / 2) * (rh + g);
        s.box(x, y, cw, rh, 16.0);
        s.line(x + 18.0, y + 46.0, x + cw - 18.0, y + 46.0);
    }
}

} // namespace

bool isPageTemplate(BackgroundTemplate tpl) {
    return (tpl >= BackgroundTemplate::Schedule && tpl <= kLastBackgroundTemplate) || isUserTemplate(tpl);
}

void paintPageTemplate(QPainter& painter, BackgroundTemplate tpl, const QRectF& sheet, bool darkPaper) {
    if (sheet.isEmpty() || !isPageTemplate(tpl))
        return;
    painter.save();
    painter.setClipRect(sheet, Qt::IntersectClip);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    if (isUserTemplate(tpl)) {
        // Entera y sin deformar, centrada en la hoja.
        if (const QImage image = userTemplateImage(tpl); !image.isNull()) {
            QRectF target(QPointF(), QSizeF(image.size()).scaled(sheet.size(), Qt::KeepAspectRatio));
            target.moveCenter(sheet.center());
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            painter.drawImage(target, image);
        }
        painter.restore();
        return;
    }
    painter.translate(sheet.topLeft());
    const Sheet s(painter, sheet.size(), QColor(darkPaper ? "#F4F4F5" : "#3F3F46"));
    switch (tpl) {
    case BackgroundTemplate::Schedule: schedule(s); break;
    case BackgroundTemplate::WeekPlan: weekPlan(s); break;
    case BackgroundTemplate::CornellNotes: cornellNotes(s); break;
    case BackgroundTemplate::ClassBoard: classBoard(s); break;
    case BackgroundTemplate::TodoList: todoList(s); break;
    case BackgroundTemplate::Flashcards: flashcards(s); break;
    default: break;
    }
    painter.restore();
}

void paintPageTemplatePreview(QPainter& painter, BackgroundTemplate tpl, const QRectF& area, bool darkPaper) {
    if (area.isEmpty())
        return;
    const qreal k = std::min(area.width(), area.height()) / 794.0; // el lado corto de un A4
    painter.save();
    painter.translate(area.topLeft());
    painter.scale(k, k);
    paintPageTemplate(painter, tpl, QRectF(QPointF(), area.size() / k), darkPaper);
    painter.restore();
}

namespace {

QBrush cachedDotTileBrush(int tilePx, QColor color, double dotRadiusPx) {
    static QMutex cacheMutex;
    static QHash<quint64, QBrush> cache;
    QMutexLocker locker(&cacheMutex);
    const int radiusTenths = std::clamp(int(std::lround(dotRadiusPx * 10.0)), 4, 40);
    const quint64 key = (quint64(tilePx) << 40)
        | (quint64(radiusTenths) << 32)
        | quint64(color.rgba());
    if (auto it = cache.constFind(key); it != cache.constEnd())
        return *it;
    if (cache.size() >= 32)
        cache.clear();

    QImage tile(tilePx, tilePx, QImage::Format_ARGB32_Premultiplied);
    tile.fill(Qt::transparent);
    QPainter tp(&tile);
    tp.setRenderHint(QPainter::Antialiasing, true);
    tp.setPen(Qt::NoPen);
    tp.setBrush(color);
    const double r = radiusTenths / 10.0;
    const double center = tilePx * 0.5;
    tp.drawEllipse(QPointF(center, center), r, r);
    tp.end();

    QBrush brush(tile);
    cache.insert(key, brush);
    return brush;
}

} // namespace

void drawBackgroundTemplate(QPainter& painter, BackgroundTemplate tpl, const ThemeConfig& theme,
                            const Viewport& vp, const QRectF& rect, double templateScale,
                            const QRectF& sheetRect) {
    if (tpl == BackgroundTemplate::Blank || !isFinite(vp.zoom) || !(vp.zoom > 0.0) || rect.isEmpty()
        || !isFinite(rect.left()) || !isFinite(rect.top())
        || !isFinite(rect.width()) || !isFinite(rect.height())) {
        return;
    }
    if (isPageTemplate(tpl)) {
        painter.save();
        painter.setClipRect(rect, Qt::IntersectClip);
        paintPageTemplate(painter, tpl, sheetRect.isEmpty() ? sheetRectForPageFormat(PageFormat::A4) : sheetRect,
                          theme.isDark);
        painter.restore();
        return;
    }
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    const double clampedScale = isFinite(templateScale) ? templateScale : 1.0;
    double step = std::clamp(32.0 * clampedScale, 12.0, 96.0);
    while (step * vp.zoom < 16.0)
        step *= 2.0;

    const double w = rect.width();
    const double h = rect.height();
    auto estimatePrimitives = [&](double candidateStep) -> double {
        const double cols = w / candidateStep + 1.0;
        const double rows = h / candidateStep + 1.0;
        switch (tpl) {
        case BackgroundTemplate::Dots:
            return cols * rows;
        case BackgroundTemplate::Engineering: {
            const double minor = candidateStep * 0.5;
            double count = (w / (minor * 5.0) + 1.0) + (h / (minor * 5.0) + 1.0);
            if (minor * vp.zoom >= 8.0)
                count += (w / minor + 1.0) + (h / minor + 1.0);
            return count;
        }
        case BackgroundTemplate::Isometric: {
            const double dx = candidateStep * 0.86602540378;
            const double slope = 0.57735026919;
            const double diagSpan = h + slope * w;
            return (w / dx + 2.0) + 2.0 * (diagSpan / candidateStep + 2.0);
        }
        case BackgroundTemplate::Grid:
        case BackgroundTemplate::TwoColumn:
            return cols + rows;
        case BackgroundTemplate::Ruled:
        case BackgroundTemplate::Cornell:
        case BackgroundTemplate::School:
            return rows;
        default: // lisa, o de hoja entera (ya dibujada)
            return 0.0;
        }
        return cols + rows;
    };
    constexpr double kMaxTemplatePrimitives = 60000.0;
    while (estimatePrimitives(step) > kMaxTemplatePrimitives && isFinite(step * 2.0))
        step *= 2.0;

    QColor color = theme.patternColor;
    if ((tpl == BackgroundTemplate::Ruled || tpl == BackgroundTemplate::School)
        && theme.id == ThemeId::PaperLight) {
        color = QColor(137, 181, 231, 150);
    }
    QPen pen(color);
    pen.setCosmetic(true);
    pen.setWidthF(1.0);
    painter.setPen(pen);
    const double left = std::floor(rect.left() / step) * step;
    const double top = std::floor(rect.top() / step) * step;
    const QColor marginColor = theme.isDark ? QColor(248, 113, 113, 95) : QColor(220, 38, 38, 105);

    if (tpl == BackgroundTemplate::Dots) {
        const auto* engine = painter.paintEngine();
        if (engine && engine->type() == QPaintEngine::Raster) {
            const double dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
            const int tilePx = std::clamp(int(std::lround(step * vp.zoom * dpr)), 16, 256);
            const double dotRadiusPx = std::max(0.8, 1.0 * (double(tilePx) / std::max(1e-6, step * vp.zoom)));
            QBrush brush = cachedDotTileBrush(tilePx, color, dotRadiusPx);
            QTransform bt;
            bt.scale(step / double(tilePx), step / double(tilePx));
            bt.translate(-tilePx * 0.5, -tilePx * 0.5);
            brush.setTransform(bt);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.fillRect(rect, brush);
        } else {
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setPen(Qt::NoPen);
            painter.setBrush(color);
            const double radius = 1.0 / vp.zoom;
            for (double x = left; x <= rect.right(); x += step) {
                for (double y = top; y <= rect.bottom(); y += step)
                    painter.drawEllipse(QPointF(x, y), radius, radius);
            }
        }
    } else if (tpl == BackgroundTemplate::Engineering) {
        const double minor = step * 0.5;
        if (minor * vp.zoom >= 8.0) {
            QColor minorCol = color;
            minorCol.setAlpha(std::max(10, int(color.alpha() * 0.5)));
            QPen minorPen(minorCol);
            minorPen.setCosmetic(true);
            minorPen.setWidthF(1.0);
            painter.setPen(minorPen);
            const double mLeft = std::floor(rect.left() / minor) * minor;
            const double mTop = std::floor(rect.top() / minor) * minor;
            for (double y = mTop; y <= rect.bottom(); y += minor)
                painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
            for (double x = mLeft; x <= rect.right(); x += minor)
                painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        }
        const double major = minor * 5.0;
        QColor majorCol = color;
        majorCol.setAlpha(std::min(255, int(color.alpha() * 2.1 + 18)));
        QPen majorPen(majorCol);
        majorPen.setCosmetic(true);
        majorPen.setWidthF(1.3);
        painter.setPen(majorPen);
        const double jLeft = std::floor(rect.left() / major) * major;
        const double jTop = std::floor(rect.top() / major) * major;
        for (double y = jTop; y <= rect.bottom(); y += major)
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        for (double x = jLeft; x <= rect.right(); x += major)
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
    } else if (tpl == BackgroundTemplate::Isometric) {
        painter.setClipRect(rect, Qt::IntersectClip);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const double dx = step * 0.86602540378;
        const double slope = 0.57735026919; // tan(30°)
        const double vLeft = std::floor(rect.left() / dx) * dx;
        for (double x = vLeft; x <= rect.right() + 1.0; x += dx)
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        const double cMin1 = std::floor((rect.top() - slope * rect.right()) / step) * step;
        const double cMax1 = std::ceil((rect.bottom() - slope * rect.left()) / step) * step;
        for (double c = cMin1; c <= cMax1; c += step)
            painter.drawLine(QPointF(rect.left(), slope * rect.left() + c),
                             QPointF(rect.right(), slope * rect.right() + c));
        const double cMin2 = std::floor((rect.top() + slope * rect.left()) / step) * step;
        const double cMax2 = std::ceil((rect.bottom() + slope * rect.right()) / step) * step;
        for (double c = cMin2; c <= cMax2; c += step)
            painter.drawLine(QPointF(rect.left(), -slope * rect.left() + c),
                             QPointF(rect.right(), -slope * rect.right() + c));
    } else if (tpl == BackgroundTemplate::Cornell) {
        const bool hasSheet = !sheetRect.isEmpty();
        const double cueX = hasSheet ? (sheetRect.left() + sheetRect.width() * 0.27) : 240.0;
        const double topY = hasSheet ? (sheetRect.top() + sheetRect.height() * 0.11) : 88.0;
        const double botY = hasSheet ? (sheetRect.bottom() - sheetRect.height() * 0.14) : 680.0;
        for (double y = top; y <= rect.bottom(); y += step) {
            if (y > topY && y < botY)
                painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        }
        QPen divPen(marginColor);
        divPen.setCosmetic(true);
        divPen.setWidthF(1.3);
        painter.setPen(divPen);
        if (cueX >= rect.left() && cueX <= rect.right()) {
            const double yA = std::max(rect.top(), topY);
            const double yB = std::min(rect.bottom(), botY);
            if (yB > yA)
                painter.drawLine(QPointF(cueX, yA), QPointF(cueX, yB));
        }
        if (topY >= rect.top() && topY <= rect.bottom())
            painter.drawLine(QPointF(rect.left(), topY), QPointF(rect.right(), topY));
        if (botY >= rect.top() && botY <= rect.bottom())
            painter.drawLine(QPointF(rect.left(), botY), QPointF(rect.right(), botY));
    } else if (tpl == BackgroundTemplate::TwoColumn) {
        QColor gridCol = color;
        gridCol.setAlpha(std::max(8, int(color.alpha() * 0.65)));
        QPen gridPen(gridCol);
        gridPen.setCosmetic(true);
        gridPen.setWidthF(1.0);
        painter.setPen(gridPen);
        for (double y = top; y <= rect.bottom(); y += step)
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        for (double x = left; x <= rect.right(); x += step)
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        const double midX = !sheetRect.isEmpty() ? sheetRect.center().x() : 640.0;
        if (midX >= rect.left() && midX <= rect.right()) {
            QColor divCol = kMarkBlue;
            divCol.setAlpha(theme.isDark ? 120 : 110);
            QPen divPen(divCol);
            divPen.setCosmetic(true);
            divPen.setWidthF(1.5);
            divPen.setStyle(Qt::DashLine);
            painter.setPen(divPen);
            painter.drawLine(QPointF(midX, rect.top()), QPointF(midX, rect.bottom()));
        }
    } else if (tpl == BackgroundTemplate::School) {
        const bool hasSheet = !sheetRect.isEmpty();
        const double marginX = hasSheet ? (sheetRect.left() + sheetRect.width() * 0.13) : 140.0;
        const double headerY = hasSheet ? (sheetRect.top() + sheetRect.height() * 0.10) : 88.0;
        for (double y = top; y <= rect.bottom(); y += step) {
            if (y > headerY + 6.0)
                painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        }
        QPen marginPen(marginColor);
        marginPen.setCosmetic(true);
        marginPen.setWidthF(1.3);
        painter.setPen(marginPen);
        if (marginX >= rect.left() && marginX <= rect.right())
            painter.drawLine(QPointF(marginX, rect.top()), QPointF(marginX, rect.bottom()));
        if (headerY >= rect.top() && headerY <= rect.bottom()) {
            painter.drawLine(QPointF(rect.left(), headerY), QPointF(rect.right(), headerY));
            const double secondY = headerY + 4.0 / std::max(0.4, vp.zoom);
            painter.drawLine(QPointF(rect.left(), secondY), QPointF(rect.right(), secondY));
        }
    } else {
        for (double y = top; y <= rect.bottom(); y += step)
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        if (tpl == BackgroundTemplate::Grid) {
            for (double x = left; x <= rect.right(); x += step)
                painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        }
    }
    painter.restore();
}

} // namespace finily
