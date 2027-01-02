#include "ui/UiIcons.h"

#include <QCache>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QPainter>
#include <QPixmap>
#include <QPolygonF>
#include <QStandardPaths>
#include <QSvgRenderer>
#include <QWidget>

namespace finily {

namespace {

QByteArray loadSvgSource(const QString& pack, const QString& name) {
    static QHash<QString, QByteArray> cache;
    const QString key = pack + QLatin1Char('/') + name;
    auto it = cache.constFind(key);
    if (it != cache.constEnd())
        return *it;

    const QString relative = QStringLiteral("icons/%1/%2.svg").arg(pack, name);
    QByteArray data;
    const QString userFile =
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(relative);
    for (const QString& path : {userFile, QStringLiteral(":/resources/") + relative}) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            data = file.readAll();
            break;
        }
    }
    cache.insert(key, data);
    return data;
}

} // namespace

namespace {

// Cada cuadro repinta barras y tarjetas: analizar el SVG cada vez costaba más que dibujar la hoja.
QSvgRenderer* svgRendererFor(const QString& pack, const QString& name, const QColor& solid) {
    static QCache<QString, QSvgRenderer> ready(400);
    const QString key = pack + QLatin1Char('/') + name + QLatin1Char('@') + solid.name(QColor::HexRgb);
    if (QSvgRenderer* hit = ready.object(key))
        return hit;
    QByteArray svg = loadSvgSource(pack, name);
    if (svg.isEmpty())
        return nullptr;
    svg.replace("currentColor", solid.name(QColor::HexRgb).toLatin1());
    auto* renderer = new QSvgRenderer(svg);
    ready.insert(key, renderer, 1);
    return ready.object(key);
}

} // namespace

void paintUiIcon(QPainter* painter, const QRectF& rect, const QString& name, const QColor& color,
                 const QString& pack) {
    if (!painter)
        return;
    QColor solid = color;
    const qreal alpha = solid.alphaF();
    solid.setAlpha(255);
    QSvgRenderer* renderer = svgRendererFor(pack, name, solid);
    if (!renderer)
        return;
    painter->save();
    painter->setOpacity(painter->opacity() * alpha);
    renderer->render(painter, rect);
    painter->restore();
}

QIcon uiIcon(const QString& name, const QColor& color, int logicalSize, const QString& pack) {
    constexpr qreal kScale = 2.0;
    QPixmap pixmap(int(logicalSize * kScale), int(logicalSize * kScale));
    pixmap.setDevicePixelRatio(kScale);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    paintUiIcon(&painter, QRectF(0, 0, logicalSize, logicalSize), name, color, pack);
    painter.end();
    return QIcon(pixmap);
}

void paintWindowControl(QPainter& p, const QRectF& rect, WindowControl control, bool hovered, bool maximized,
                        const QColor& ink, const QColor& hover) {
    const bool close = control == WindowControl::Close;
    if (hovered) {
        p.setPen(Qt::NoPen);
        p.setBrush(close ? QColor(0xDC, 0x26, 0x26) : hover);
        p.drawEllipse(rect);
    }
    p.setPen(QPen(hovered && close ? QColor(Qt::white) : ink, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(Qt::NoBrush);
    const QPointF c = rect.center();
    if (control == WindowControl::Minimize) {
        p.drawLine(c + QPointF(-4.5, 0.0), c + QPointF(4.5, 0.0));
    } else if (close) {
        p.drawLine(c + QPointF(-4.0, -4.0), c + QPointF(4.0, 4.0));
        p.drawLine(c + QPointF(4.0, -4.0), c + QPointF(-4.0, 4.0));
    } else if (maximized) {
        p.drawRoundedRect(QRectF(c.x() - 4.5, c.y() - 2.0, 6.5, 6.5), 1.0, 1.0);
        p.drawPolyline(QPolygonF{c + QPointF(-2.0, -4.5), c + QPointF(4.5, -4.5), c + QPointF(4.5, 2.0)});
    } else {
        p.drawRoundedRect(QRectF(c.x() - 4.25, c.y() - 4.25, 8.5, 8.5), 1.0, 1.0);
    }
}

void runWindowControl(QWidget* window, WindowControl control) {
    if (control == WindowControl::Minimize)
        window->showMinimized();
    else if (control == WindowControl::Close)
        window->close();
    else if (window->isMaximized())
        window->showNormal();
    else
        window->showMaximized();
}

} // namespace finily
