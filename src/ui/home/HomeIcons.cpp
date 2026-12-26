#include "ui/home/HomeTheme.h"
#include "ui/UiIcons.h"

#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {

QIcon homeGlyph(const QString& kind, const QColor& color) {
    QPixmap pixmap(40, 40);
    pixmap.setDevicePixelRatio(2.0);
    pixmap.fill(Qt::transparent);
    QPainter p(&pixmap);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(color, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);

    if (kind == QLatin1String("all")) {
        p.drawRoundedRect(QRectF(3.5, 3.5, 5.5, 5.5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(11.0, 3.5, 5.5, 5.5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(3.5, 11.0, 5.5, 5.5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(11.0, 11.0, 5.5, 5.5), 1.5, 1.5);
    } else if (kind == QLatin1String("recent")) {
        p.drawEllipse(QPointF(10, 10), 6.8, 6.8);
        p.drawLine(QPointF(10, 6.2), QPointF(10, 10.2));
        p.drawLine(QPointF(10, 10.2), QPointF(13.0, 11.8));
    } else if (kind == QLatin1String("search")) {
        p.drawEllipse(QPointF(8.8, 8.8), 5.2, 5.2);
        p.drawLine(QPointF(12.8, 12.8), QPointF(16.6, 16.6));
    } else if (kind == QLatin1String("bolt")) {
        QPainterPath z;
        z.moveTo(11.2, 2.8); z.lineTo(5.2, 11.0); z.lineTo(9.8, 11.0);
        z.lineTo(8.8, 17.2); z.lineTo(14.8, 9.0); z.lineTo(10.2, 9.0);
        z.closeSubpath();
        p.drawPath(z);
    } else if (kind == QLatin1String("plus")) {
        p.drawLine(QPointF(10, 4.5), QPointF(10, 15.5));
        p.drawLine(QPointF(4.5, 10), QPointF(15.5, 10));
    } else if (kind == QLatin1String("board")) {
        p.drawRoundedRect(QRectF(2.8, 4.2, 14.4, 11.6), 2.4, 2.4);
        QPainterPath wave;
        wave.moveTo(5.4, 12.2);
        wave.cubicTo(7.8, 7.2, 11.4, 13.0, 14.6, 8.0);
        p.drawPath(wave);
    } else if (kind == QLatin1String("notebook")) {
        p.drawRoundedRect(QRectF(4.0, 2.8, 12.0, 14.4), 2.0, 2.0);
        p.drawLine(QPointF(7.2, 3.0), QPointF(7.2, 17.0));
        p.drawLine(QPointF(9.5, 7.5), QPointF(13.5, 7.5));
        p.drawLine(QPointF(9.5, 10.5), QPointF(13.5, 10.5));
    } else if (kind == QLatin1String("pdf")) {
        QPainterPath doc;
        doc.moveTo(4.8, 2.6); doc.lineTo(11.8, 2.6); doc.lineTo(15.6, 6.4);
        doc.lineTo(15.6, 17.4); doc.lineTo(4.8, 17.4); doc.closeSubpath();
        p.drawPath(doc);
        p.drawLine(QPointF(10.2, 8.2), QPointF(10.2, 13.8));
        p.drawLine(QPointF(7.8, 11.5), QPointF(10.2, 13.8));
        p.drawLine(QPointF(12.6, 11.5), QPointF(10.2, 13.8));
    } else if (kind == QLatin1String("folder")) {
        QPainterPath f;
        f.moveTo(2.8, 5.2); f.lineTo(7.8, 5.2); f.lineTo(9.6, 7.2);
        f.lineTo(17.2, 7.2); f.lineTo(17.2, 15.8); f.lineTo(2.8, 15.8); f.closeSubpath();
        p.drawPath(f);
    } else if (kind == QLatin1String("restore")) {
        p.drawArc(QRectF(3.5, 3.5, 13, 13), 100 * 16, 290 * 16);
        p.drawLine(QPointF(8.2, 3.6), QPointF(5.4, 2.0));
        p.drawLine(QPointF(8.2, 3.6), QPointF(6.4, 6.4));
        p.drawLine(QPointF(10, 7.0), QPointF(10, 10.5));
        p.drawLine(QPointF(10, 10.5), QPointF(12.5, 12.0));
    } else if (kind == QLatin1String("moon")) {
        QPainterPath moon, bite;
        moon.addEllipse(QPointF(10, 10), 6.8, 6.8);
        bite.addEllipse(QPointF(13.8, 6.5), 5.8, 5.8);
        p.drawPath(moon.subtracted(bite));
    } else if (kind == QLatin1String("sun")) {
        p.drawEllipse(QPointF(10, 10), 3.4, 3.4);
        for (int i = 0; i < 8; ++i) {
            const qreal a = i * std::numbers::pi / 4.0;
            p.drawLine(QPointF(10 + std::cos(a) * 6.0, 10 + std::sin(a) * 6.0),
                       QPointF(10 + std::cos(a) * 8.0, 10 + std::sin(a) * 8.0));
        }
    } else if (kind == QLatin1String("more")) {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        for (int i = 0; i < 3; ++i)
            p.drawEllipse(QPointF(5.0 + i * 5.0, 10.0), 1.5, 1.5);
    }
    return QIcon(pixmap);
}

QString coverSymbol(int index) {
    static const char* const kIcons[] = {"", "book", "calc", "flask", "shape", "pencil", "star", "sun"};
    return QString::fromLatin1(kIcons[std::clamp(index, 0, 7)]);
}

QIcon symbolGlyph(int index, const QColor& color) {
    return index > 0 ? uiIcon(coverSymbol(index), color, 22, QStringLiteral("folder")) : QIcon();
}

} // namespace finily
