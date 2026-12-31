#include "engine/SealLibrary.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QPainter>
#include <QStandardPaths>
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

QString savedSealsDir() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/sellos");
}

QString savedSealData(const QString& preview) {
    return preview.chopped(4) + QStringLiteral(".json");
}

QStringList savedSeals() {
    QStringList out;
    const QDir dir(savedSealsDir());
    for (const QString& name : dir.entryList({QStringLiteral("*.png")}, QDir::Files, QDir::Name | QDir::Reversed))
        if (const QString file = dir.filePath(name); QFileInfo::exists(savedSealData(file)))
            out.append(file);
    return out;
}

void removeSavedSeal(const QString& preview) {
    if (QFileInfo(preview).absolutePath() != QDir(savedSealsDir()).absolutePath())
        return;
    QFile::remove(savedSealData(preview));
    QFile::remove(preview);
}

InstantiatedSticker instantiateSeal(const QString& text, const QColor& color,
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
    tx.bold = true;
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
    sh.kind = ShapeKind::Rectangle;
    sh.vertices = {box.topLeft(), box.bottomRight()};
    sh.bounds = computeShapeBounds(sh);
    // El marco va debajo del texto (la capa de formas se pinta antes que la de textos).
    out.shapes.append(sh);
    return out;
}

namespace {
QFont sealPreviewFont() {
    QFont f = textFont(18.0);
    f.setBold(true);
    return f;
}
} // namespace

QSize sealThumbnailSize(const QString& text) {
    const QFontMetricsF fm(sealPreviewFont());
    return QSize(int(std::ceil(fm.horizontalAdvance(text) + 26.0)), int(std::ceil(fm.height() + 12.0)));
}

QPixmap renderSealThumbnail(const QString& text, const QColor& color,
                            const QSize& requestedSize, const ThemeConfig& theme) {
    const QSize pixelSize = requestedSize.isEmpty() ? sealThumbnailSize(text) : requestedSize;
    constexpr qreal dpr = 2.0;
    QPixmap pm(pixelSize * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::TextAntialiasing);
    const QColor ink = sealInk(color, theme);
    const QFont f = sealPreviewFont();
    p.setFont(f);
    const QRectF area(QPointF(0, 0), QSizeF(pixelSize));
    const QFontMetricsF fm(f);
    const QRectF tb = QRectF(0, 0, fm.horizontalAdvance(text), fm.height())
                          .translated(area.center() - QPointF(fm.horizontalAdvance(text) * 0.5, fm.height() * 0.5));
    const QRectF box = tb.adjusted(-10, -4, 10, 4);
    p.setPen(QPen(ink, 1.8));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(box, 2, 2);
    p.setPen(ink);
    p.drawText(tb, Qt::AlignCenter, text);
    return pm;
}

} // namespace finily
