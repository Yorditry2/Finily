#include "engine/SealLibrary.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"

#include <QFontMetricsF>
#include <QPainter>
#include <algorithm>
#include <cmath>

namespace finily {

namespace {

QColor sealInk(const QColor& c, const ThemeConfig& theme) {
    if (!theme.isDark)
        return c;
    // Sobre fondos oscuros los tonos de marcador se aclaran para que se lean.
    return c.lighter(165);
}

} // namespace

QVector<SealPreset> sealPresets() {
    const QColor rojo(QStringLiteral("#c2452d")), verde(QStringLiteral("#1f7a4d")),
        azul(QStringLiteral("#1f5fa6")), morado(QStringLiteral("#6b3fa0")),
        ambar(QStringLiteral("#b45309"));
    const QString clase = QStringLiteral("Clase");
    const QString teoria = QStringLiteral("Teoría");
    const QString avisos = QStringLiteral("Avisos");
    const QString animo = QStringLiteral("Ánimo");
    const QString examen = QStringLiteral("Examen");
    return {
        {QStringLiteral("Ejercicio"), rojo, clase},
        {QStringLiteral("Problema"), rojo, clase},
        {QStringLiteral("Ejemplo"), azul, clase},
        {QStringLiteral("Solución"), verde, clase},
        {QStringLiteral("Resolución"), verde, clase},
        {QStringLiteral("Demostración"), azul, clase},
        {QStringLiteral("Teorema"), morado, teoria},
        {QStringLiteral("Definición"), morado, teoria},
        {QStringLiteral("Propiedad"), morado, teoria},
        {QStringLiteral("Corolario"), azul, teoria},
        {QStringLiteral("Observación"), ambar, avisos},
        {QStringLiteral("Importante"), rojo, avisos},
        {QStringLiteral("Pregunta"), ambar, avisos},
        {QStringLiteral("Tarea"), verde, avisos},
        {QStringLiteral("¡Muy bien!"), verde, animo},
        {QStringLiteral("Excelente"), verde, animo},
        {QStringLiteral("Sigue así"), azul, animo},
        {QStringLiteral("Tú puedes"), morado, animo},
        {QStringLiteral("Viene en el examen"), rojo, examen},
        {QStringLiteral("Tipo admisión"), azul, examen},
        {QStringLiteral("Clave"), ambar, examen},
        {QStringLiteral("Nivel difícil"), rojo, examen},
    };
}

QStringList sealStyleNames() {
    return {QStringLiteral("Marco"), QStringLiteral("A mano"), QStringLiteral("Subrayado"),
            QStringLiteral("Resaltado")};
}

InstantiatedSticker instantiateSeal(const QString& text, const QColor& color, SealStyle style,
                                    const QPointF& centerWorld, const ThemeConfig& theme,
                                    double scale) {
    InstantiatedSticker out;
    out.groupId = freshId();
    out.title = text;
    const double sc = std::clamp(scale, 0.2, 5.0);
    const QColor ink = sealInk(color, theme);

    TextItem tx;
    tx.id = freshId();
    tx.text = text;
    tx.color = ink;
    tx.fontSize = 26.0 * sc;
    tx.bold = style != SealStyle::Hand;
    tx.fontFamilyIndex = style == SealStyle::Hand ? 1 : 0;
    tx.groupId = out.groupId;
    tx.bounds = textBounds(tx);
    tx.pos = centerWorld - QPointF(tx.bounds.width() * 0.5, tx.bounds.height() * 0.5)
             - (tx.bounds.topLeft() - tx.pos);
    tx.bounds = textBounds(tx);
    out.texts.append(tx);

    const QRectF tb = tx.bounds;
    const double padX = 14.0 * sc, padY = 7.0 * sc;
    const QRectF box = tb.adjusted(-padX, -padY, padX, padY);

    ShapeItem sh;
    sh.id = freshId();
    sh.color = ink;
    sh.size = std::max(1.4, 2.4 * sc);
    sh.groupId = out.groupId;
    sh.fromShapeTool = true;
    switch (style) {
    case SealStyle::Outline:
        sh.kind = ShapeKind::Rectangle;
        sh.vertices = {box.topLeft(), box.bottomRight()};
        break;
    case SealStyle::Hand: {
        sh.kind = ShapeKind::Ellipse;
        const QRectF oval = box.adjusted(-padX * 0.5, -padY * 0.6, padX * 0.5, padY * 0.6);
        sh.vertices = {oval.topLeft(), oval.bottomRight()};
        break;
    }
    case SealStyle::Underline:
        sh.kind = ShapeKind::Line;
        sh.vertices = {QPointF(box.left(), tb.bottom() + 3.0 * sc),
                       QPointF(box.right(), tb.bottom() + 3.0 * sc)};
        sh.size = std::max(2.0, 3.4 * sc);
        break;
    case SealStyle::Highlight:
        sh.kind = ShapeKind::Rectangle;
        sh.vertices = {box.topLeft(), box.bottomRight()};
        sh.size = 0.8;
        sh.fillColor = ink;
        sh.fillOpacity = theme.isDark ? 0.30 : 0.22;
        sh.opacity = 0.0;
        break;
    }
    sh.bounds = computeShapeBounds(sh);
    // El marco va debajo del texto (la capa de formas se pinta antes que la de textos).
    out.shapes.append(sh);
    return out;
}

namespace {
QFont sealPreviewFont(SealStyle style) {
    QFont f = textFont(style == SealStyle::Hand ? 24.0 : 18.0);
    f.setBold(style != SealStyle::Hand);
    if (style == SealStyle::Hand)
        f.setFamily(QStringLiteral("Caveat"));
    return f;
}
} // namespace

QSize sealThumbnailSize(const QString& text, SealStyle style) {
    const QFontMetricsF fm(sealPreviewFont(style));
    const double padX = style == SealStyle::Hand ? 18.0 : 13.0;
    const double padY = style == SealStyle::Hand ? 9.0 : 6.0;
    return QSize(int(std::ceil(fm.horizontalAdvance(text) + 2 * padX)), int(std::ceil(fm.height() + 2 * padY)));
}

QPixmap renderSealThumbnail(const QString& text, const QColor& color, SealStyle style,
                            const QSize& requestedSize, const ThemeConfig& theme) {
    const QSize pixelSize = requestedSize.isEmpty() ? sealThumbnailSize(text, style) : requestedSize;
    constexpr qreal dpr = 2.0;
    QPixmap pm(pixelSize * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    const QColor ink = sealInk(color, theme);
    const QFont f = sealPreviewFont(style);
    p.setFont(f);
    const QRectF area(QPointF(0, 0), QSizeF(pixelSize));
    const QFontMetricsF fm(f);
    const QRectF tb = QRectF(0, 0, fm.horizontalAdvance(text), fm.height())
                          .translated(area.center() - QPointF(fm.horizontalAdvance(text) * 0.5, fm.height() * 0.5));
    const QRectF box = tb.adjusted(-10, -4, 10, 4);
    QPen pen(ink, 1.8);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    switch (style) {
    case SealStyle::Outline: p.drawRoundedRect(box, 2, 2); break;
    case SealStyle::Hand: p.drawEllipse(box.adjusted(-5, -3, 5, 3)); break;
    case SealStyle::Underline:
        pen.setWidthF(2.6);
        p.setPen(pen);
        p.drawLine(QPointF(box.left(), tb.bottom() + 1), QPointF(box.right(), tb.bottom() + 1));
        break;
    case SealStyle::Highlight: {
        QColor fill = ink;
        fill.setAlphaF(theme.isDark ? 0.30 : 0.22);
        p.setPen(Qt::NoPen);
        p.setBrush(fill);
        p.drawRoundedRect(box, 2, 2);
        break;
    }
    }
    p.setPen(ink);
    p.drawText(tb, Qt::AlignCenter, text);
    return pm;
}

} // namespace finily
