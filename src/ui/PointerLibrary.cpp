#include "ui/PointerLibrary.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace finily {

namespace {

QColor outlineFor(bool darkSheet) { return darkSheet ? QColor("#0f172a") : QColor("#18181b"); }
QColor bodyFor(bool darkSheet) { return darkSheet ? QColor("#f8fafc") : QColor("#ffffff"); }
QColor rimFor(bool darkSheet) { return darkSheet ? QColor(15, 23, 42, 220) : QColor(255, 255, 255, 235); }

// Del color con que se escribe y con filo del tono de la hoja: se distingue también sobre lo ya escrito.
void strokeBoth(QPainter& p, const QPainterPath& path, const QColor& ink, bool darkSheet, qreal width) {
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(rimFor(darkSheet), width + 2.0, Qt::SolidLine, Qt::RoundCap));
    p.drawPath(path);
    p.setPen(QPen(ink, width, Qt::SolidLine, Qt::RoundCap));
    p.drawPath(path);
}

void paintDot(QPainter& p, const QColor& ink, bool darkSheet, qreal radius) {
    p.setPen(QPen(rimFor(darkSheet), 1.4));
    p.setBrush(ink);
    p.drawEllipse(QPointF(), radius, radius);
}

void paintPencil(QPainter& p, const QColor& ink, const QColor& outline, const QColor& bodyCol) {
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawEllipse(QPointF(0.5, 0.5), 2.0, 2.0);
    p.translate(0.5, 0.5);
    p.rotate(45.0);
    QPainterPath tip;
    tip.moveTo(0.0, 0.0);
    tip.lineTo(8.5, -3.8);
    tip.lineTo(8.5, 3.8);
    tip.closeSubpath();
    p.setPen(QPen(outline, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor("#e2e8f0"));
    p.drawPath(tip);
    QPainterPath nib;
    nib.moveTo(0.0, 0.0);
    nib.lineTo(3.8, -1.7);
    nib.lineTo(3.8, 1.7);
    nib.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawPath(nib);
    p.setPen(QPen(outline, 1.2));
    p.setBrush(ink);
    p.drawRect(QRectF(8.5, -3.8, 5.0, 7.6));
    p.setBrush(bodyCol);
    p.drawRoundedRect(QRectF(13.5, -3.8, 14.5, 7.6), 2.0, 2.0);
}

QCursor makeToolCursor(ToolType tool, PointerStyle style, const QColor& ink, bool darkSheet, int size) {
    const bool laser = tool == ToolType::Laser;
    const double scale = laser ? 1.0 : size / 100.0;
    const int kSz = laser ? std::max(32, 5 * size + 4) : int(std::ceil((style == PointerStyle::Drafting || style == PointerStyle::Rubber ? 44 : 32) * scale));
    QPixmap pm(kSz, kSz);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (tool == ToolType::Laser) {
        QColor glow = ink;
        glow.setAlpha(80);
        p.setPen(Qt::NoPen);
        const QPointF c(kSz / 2, kSz / 2);
        p.setBrush(glow);
        p.drawEllipse(c, size * 2.2, size * 2.2);
        p.setBrush(ink);
        p.drawEllipse(c, size, size);
        p.setBrush(Qt::white);
        p.drawEllipse(c, size * 0.4, size * 0.4);
        return QCursor(pm, kSz / 2, kSz / 2);
    }

    if (tool == ToolType::Fill) {
        p.scale(scale, scale);
        QPainterPath drop;
        drop.moveTo(6, 20);
        drop.cubicTo(2, 25, 2, 29, 6, 29);
        drop.cubicTo(10, 29, 10, 25, 6, 20);
        const QColor outline = outlineFor(darkSheet), bodyCol = bodyFor(darkSheet);
        p.setPen(QPen(outline, 1.1));
        p.setBrush(ink);
        p.drawPath(drop);

        p.save();
        p.translate(17, 15);
        p.rotate(-40.0);
        p.setPen(QPen(outline, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(bodyCol);
        p.drawRoundedRect(QRectF(-7, -7, 14, 14), 2.5, 2.5);
        p.setBrush(ink);
        p.drawRect(QRectF(-6.5, -1, 13, 7.5));
        p.restore();
        return QCursor(pm, int(std::lround(6 * scale)), int(std::lround(27 * scale)));
    }

    // Los que apuntan con una esquina nacen en ella; los demás, en el centro.
    const bool corner = style == PointerStyle::Pencil || style == PointerStyle::Arrow || style == PointerStyle::Nib
        || style == PointerStyle::Drafting;
    const bool up = style == PointerStyle::Marker; // el plumón sube desde la punta: no tapa el renglón
    const QPoint hot = up ? QPoint(int(std::lround(3 * scale)), kSz - int(std::lround(4 * scale)))
                     : corner ? QPoint(2, 2) : QPoint(kSz / 2, kSz / 2);
    p.translate(hot);
    p.scale(scale, scale);
    paintPointer(p, style, ink, darkSheet);
    return QCursor(pm, hot.x(), hot.y());
}

QCursor makeDrawingDotCursor(const QColor& ink, bool darkSheet) {
    constexpr int kSz = 16;
    QPixmap pm(kSz, kSz);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QPointF center(8.0, 8.0);
    const QColor ring = darkSheet ? QColor(255, 255, 255, 210) : QColor(15, 23, 42, 180);
    p.setPen(QPen(ring, 1.1));
    p.setBrush(Qt::NoBrush);
    p.drawEllipse(center, 2.6, 2.6);
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawEllipse(center, 1.8, 1.8);
    return QCursor(pm, 8, 8);
}

} // namespace

QString pointerName(PointerStyle style) {
    static constexpr const char* kNames[] = {"Lápiz", "Aro", "Cruz", "Punto", "Flecha", "Mira", "Halo", "Pluma",
                                             "Plumón", "Lápiz y regla", "Goma"};
    return QString::fromUtf8(kNames[std::clamp(int(style), 0, int(std::size(kNames)) - 1)]);
}

void paintPointer(QPainter& p, PointerStyle style, const QColor& ink, bool darkSheet) {
    p.save();
    const QColor outline = outlineFor(darkSheet), body = bodyFor(darkSheet);
    QPainterPath path;
    switch (style) {
    case PointerStyle::Pencil:
        paintPencil(p, ink, outline, body);
        break;
    case PointerStyle::Ring:
        path.addEllipse(QPointF(), 7.5, 7.5);
        strokeBoth(p, path, ink, darkSheet, 1.8);
        break;
    case PointerStyle::Cross:
    case PointerStyle::Target:
        for (const QPointF& d : {QPointF(1, 0), QPointF(-1, 0), QPointF(0, 1), QPointF(0, -1)}) {
            const bool target = style == PointerStyle::Target;
            path.moveTo(d * (target ? 6.5 : 3.5));
            path.lineTo(d * (target ? 12.0 : 11.0));
        }
        if (style == PointerStyle::Target)
            path.addEllipse(QPointF(), 6.5, 6.5);
        strokeBoth(p, path, ink, darkSheet, 1.6);
        if (style == PointerStyle::Target)
            paintDot(p, ink, darkSheet, 1.8);
        break;
    case PointerStyle::Dot:
        paintDot(p, ink, darkSheet, 4.0);
        break;
    case PointerStyle::Halo: {
        QColor glow = ink;
        glow.setAlpha(70);
        p.setPen(Qt::NoPen);
        p.setBrush(glow);
        p.drawEllipse(QPointF(), 12.0, 12.0);
        paintDot(p, ink, darkSheet, 3.0);
        break;
    }
    case PointerStyle::Arrow:
        path.moveTo(0, 0);
        path.lineTo(0.8, 19.0);
        path.lineTo(5.6, 14.2);
        path.lineTo(9.0, 21.5);
        path.lineTo(12.4, 19.8);
        path.lineTo(9.0, 12.8);
        path.lineTo(15.6, 12.2);
        path.closeSubpath();
        p.setPen(QPen(body, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(ink);
        p.drawPath(path);
        break;
    case PointerStyle::Nib:
        p.rotate(45.0);
        path.moveTo(0, 0);
        path.cubicTo(5.0, -1.6, 9.0, -5.6, 15.0, -4.8);
        path.lineTo(15.0, 4.8);
        path.cubicTo(9.0, 5.6, 5.0, 1.6, 0, 0);
        p.setPen(QPen(outline, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(body);
        p.drawPath(path);
        p.drawLine(QPointF(1.5, 0), QPointF(8.4, 0));
        p.setBrush(outline);
        p.drawEllipse(QPointF(9.6, 0), 1.1, 1.1);
        p.setBrush(ink);
        p.drawRoundedRect(QRectF(15.0, -4.0, 12.0, 8.0), 2.0, 2.0);
        break;
    case PointerStyle::Marker:
        p.rotate(-45.0);
        path.moveTo(0, 0);
        path.lineTo(7, -4.5);
        path.lineTo(7, 4.5);
        path.closeSubpath();
        p.setPen(QPen(outline, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(ink);
        p.drawPath(path);
        p.setBrush(body);
        p.drawRoundedRect(QRectF(7, -5.0, 18, 10.0), 2.2, 2.2);
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawRect(QRectF(10, -4.2, 4.5, 8.4));
        break;
    case PointerStyle::Drafting: {
        // Transportador detrás y lápiz delante: la punta queda libre para apuntar.
        const QPointF base(22.0, 37.0);
        constexpr double kOuter = 17.0, kInner = 8.0;
        path.moveTo(base + QPointF(kOuter, 0));
        path.arcTo(QRectF(base - QPointF(kOuter, kOuter), QSizeF(2 * kOuter, 2 * kOuter)), 0, 180);
        path.lineTo(base - QPointF(kInner, 0));
        path.arcTo(QRectF(base - QPointF(kInner, kInner), QSizeF(2 * kInner, 2 * kInner)), 180, -180);
        path.closeSubpath();
        QColor glass = body;
        glass.setAlpha(225);
        p.setPen(QPen(outline, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(glass);
        p.drawPath(path);
        for (int deg = 22; deg < 180; deg += 27) {
            const double a = deg * 3.14159265358979 / 180.0;
            const QPointF dir(std::cos(a), -std::sin(a));
            p.drawLine(base + dir * (kOuter - 4.0), base + dir * (kOuter - 1.0));
        }
        paintPencil(p, ink, outline, body);
        break;
    }
    case PointerStyle::Rubber:
        // Cuelga del centro del círculo que marca cuánto borra.
        p.translate(3.0, 3.0);
        p.rotate(45.0);
        p.setPen(QPen(outline, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor("#f4a6b5"));
        p.drawRoundedRect(QRectF(0, -5.0, 12.0, 10.0), 2.5, 2.5);
        p.setBrush(body);
        p.drawRoundedRect(QRectF(8.0, -5.0, 14.0, 10.0), 1.5, 1.5);
        break;
    }
    p.restore();
}

QCursor toolCursor(ToolType tool, PointerStyle style, const QColor& ink, bool darkSheet, int size) {
    struct Entry {
        ToolType tool;
        PointerStyle style;
        int size;
        QRgb rgba;
        bool dark;
        QCursor cursor;
    };
    static QVector<Entry> cache;
    const QRgb rgba = ink.rgba();
    for (const Entry& e : std::as_const(cache))
        if (e.tool == tool && e.style == style && e.size == size && e.rgba == rgba && e.dark == darkSheet)
            return e.cursor;
    if (cache.size() >= 32)
        cache.removeFirst();
    cache.append({tool, style, size, rgba, darkSheet, makeToolCursor(tool, style, ink, darkSheet, size)});
    return cache.constLast().cursor;
}

QCursor drawingDotCursor(const QColor& ink, bool darkSheet) {
    struct Entry {
        QRgb rgba;
        bool dark;
        QCursor cursor;
    };
    static QVector<Entry> cache;
    const QRgb rgba = ink.rgba();
    for (const Entry& e : std::as_const(cache))
        if (e.rgba == rgba && e.dark == darkSheet)
            return e.cursor;
    if (cache.size() >= 32)
        cache.removeFirst();
    cache.append({rgba, darkSheet, makeDrawingDotCursor(ink, darkSheet)});
    return cache.constLast().cursor;
}

} // namespace finily
