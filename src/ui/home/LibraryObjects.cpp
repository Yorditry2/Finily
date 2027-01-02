#include "ui/home/LibraryObjects.h"

#include "engine/StoreContent.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/HomeTheme.h"

#include <QApplication>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QTransform>

#include <algorithm>

namespace finily::libobj {
namespace {

constexpr qreal kFolderW = 206.0;
constexpr qreal kFolderScale = kFolderW / 222.0; // el dibujo de la maqueta mide 222×164
constexpr qreal kBoardW = 228.0, kBoardH = 160.0;
constexpr qreal kBookW = 152.0, kBookH = 200.0;
constexpr qreal kBookWideW = 228.0, kBookWideH = 160.0;
constexpr qreal kPresentationW = 216.0, kPresentationH = kPresentationW * 9.0 / 16.0;
constexpr qreal kSpineW = 13.0;
constexpr qreal kPdfW = 150.0, kPdfH = 196.0;

QRectF anchored(const QPointF& bc, qreal w, qreal h) {
    return QRectF(bc.x() - w / 2.0, bc.y() - h, w, h);
}

// Dibuja la imagen cubriendo `target` (recorta lo que sobra, sin deformar).
void drawImageCover(QPainter& p, const QRectF& target, const QImage& img) {
    if (img.isNull() || target.isEmpty())
        return;
    const QSizeF src = img.size();
    const qreal scale = std::max(target.width() / src.width(), target.height() / src.height());
    const QSizeF cut(target.width() / scale, target.height() / scale);
    const QRectF source((src.width() - cut.width()) / 2.0, 0.0, cut.width(), cut.height());
    p.save();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(target, img, source);
    p.restore();
}

bool isWideFormat(PageFormat fmt) {
    return fmt == PageFormat::A4Landscape || fmt == PageFormat::Slide16x9
        || fmt == PageFormat::A5Landscape || fmt == PageFormat::LetterLandscape
        || fmt == PageFormat::LegalLandscape || fmt == PageFormat::Tablet;
}

// Ícono de carpeta según el índice guardado: 0 = sin ícono, 1..13 = paquete «folder».
void folderIcon(int index, QString* name, QString* pack) {
    static const char* names[] = {"", "book", "shape", "sun", "star", "music", "flask",
                                  "code", "calc", "globe", "heart", "case", "pencil", "bolt"};
    const int i = std::clamp(index, 0, 13);
    *name = QString::fromLatin1(names[i]);
    *pack = QStringLiteral("folder");
}

} // namespace

// ---------------------------------------------------------------- carpeta
QRectF folderRect(const QPointF& bc) {
    return anchored(bc, kFolderW, 164.0 * kFolderScale);
}

void paintFolder(QPainter& p, const QPointF& bc, int colorIndex, int iconIndex, qreal open,
                 const QVector<QImage>& sheets, qreal tilt) {
    const QColor body = tokens::folderColor(colorIndex).body2;
    const QColor back(qRound(body.red() * 0.78), qRound(body.green() * 0.78), qRound(body.blue() * 0.78));
    const QRectF box = folderRect(bc);
    const QRectF front = sheets.isEmpty() ? QRectF(0, 40, 222, 124) : QRectF(0, 58, 222, 106);

    p.save();
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    p.translate(box.topLeft());
    p.scale(kFolderScale, kFolderScale);

    // Fondo con la pestaña a la izquierda.
    QPainterPath flap;
    flap.moveTo(6, 150);
    flap.lineTo(6, 24);
    flap.arcTo(6, 4, 40, 40, 180, -90);
    flap.lineTo(78, 4);
    flap.cubicTo(87, 4, 91, 8, 96, 15);
    flap.lineTo(103, 24);
    flap.lineTo(196, 24);
    flap.arcTo(176, 24, 40, 40, 90, -90);
    flap.lineTo(216, 150);
    flap.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(back);
    p.drawPath(flap);

    // Hojas: en reposo asoman un poco; al pasar el cursor se abren en abanico.
    struct Pose { qreal turn, dx, dy; };
    static constexpr Pose rest[] = {{-5, -10, -5}, {4, 11, -2}, {0, 0, 4}};
    static constexpr Pose fan[] = {{-9, -19, -26}, {8, 20, -24}, {0, 0, -20}};
    for (int i = 0; i < std::min(3, int(sheets.size())); ++i) {
        const auto mix = [&](qreal Pose::*m) { return rest[i].*m + (fan[i].*m - rest[i].*m) * open; };
        p.save();
        p.translate(111 + mix(&Pose::dx), 82 + mix(&Pose::dy));
        p.rotate(mix(&Pose::turn));
        const QRectF sheet(-64, -50, 128, 100);
        QPainterPath clip;
        clip.addRoundedRect(sheet, 10, 10);
        p.setBrush(QColor(0, 0, 0, 50));
        p.drawRoundedRect(sheet.translated(0, 3), 10, 10);
        p.setClipPath(clip);
        p.fillRect(sheet, Qt::white);
        drawImageCover(p, sheet, sheets.at(i));
        p.restore();
    }

    if (tilt > 0.01) { // el borde de arriba se acerca, girando por la base
        const qreal h = front.height(), up = h * (1.0 - 0.09 * tilt), wide = 14.0 * tilt;
        QTransform t;
        QTransform::quadToQuad(
            QPolygonF({front.topLeft(), front.topRight(), front.bottomRight(), front.bottomLeft()}),
            QPolygonF({QPointF(-wide, front.bottom() - up), QPointF(front.right() + wide, front.bottom() - up),
                       front.bottomRight(), front.bottomLeft()}), t);
        p.setTransform(t, true);
    }
    p.setBrush(body);
    p.drawRoundedRect(front, 22, 22);
    QLinearGradient light(0, front.top(), 0, front.top() + front.height() * 0.6);
    light.setColorAt(0.0, QColor(255, 255, 255, 71));
    light.setColorAt(1.0, QColor(255, 255, 255, 0));
    p.setBrush(light);
    p.drawRoundedRect(front, 22, 22);

    QString name, pack;
    folderIcon(iconIndex, &name, &pack);
    if (!name.isEmpty())
        paintUiIcon(&p, QRectF(front.center().x() - 26, front.center().y() - 26, 52, 52), name, QColor(0, 0, 0, 107), pack);
    p.restore();
}

QImage folderSheet(const NotebookMeta& meta) {
    QImage out(256, 200, QImage::Format_RGB32);
    out.fill(effectiveThemeConfig(meta.theme, meta.customBackground).background);
    QPainter p(&out);
    drawImageCover(p, QRectF(out.rect()), meta.preview);
    return out;
}

void paintFolderIn(QPainter& p, const QRectF& tile, const FolderMeta& meta, qreal open,
                   const QVector<QImage>& sheets, qreal tilt) {
    const QRectF native = folderRect({});
    const qreal scale = std::min(tile.width() * 0.62 / native.width(), tile.height() * 0.72 / native.height());
    p.save();
    p.translate(tile.center());
    p.scale(scale, scale);
    p.translate(-native.center());
    paintFolder(p, {}, meta.colorIndex, meta.iconIndex, open, sheets, tilt);
    p.restore();
}

// ---------------------------------------------------------------- pizarra
QRectF boardRect(const QPointF& bc) {
    return anchored(bc, kBoardW, kBoardH);
}

void paintBoard(QPainter& p, const QPointF& bc, const NotebookMeta& meta, bool dark) {
    const QRectF r = boardRect(bc);
    const ThemeConfig tc = effectiveThemeConfig(meta.theme, meta.customBackground);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath clip;
    clip.addRoundedRect(r, 18, 18);
    p.setClipPath(clip);
    p.fillRect(r, tc.background);
    if (!meta.preview.isNull())
        drawImageCover(p, r, meta.preview);
    else
        paintMiniTemplate(p, r, tc, meta.tpl, meta.templateScale * 0.78);
    p.setClipping(false);

    p.setPen(QPen(tc.isDark || dark ? QColor(255, 255, 255, 26) : QColor(15, 23, 42, 18), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 17.5, 17.5);
    p.restore();
}

// ---------------------------------------------------------------- diseños de portada
QVector<CoverDesignInfo> coverDesigns() {
    QVector<CoverDesignInfo> designs = {
        {QString(), QStringLiteral("Lisa")},
        {QStringLiteral("onda"), QStringLiteral("Ondas")},
        {QStringLiteral("geo"), QStringLiteral("Geometría")},
        {QStringLiteral("atomo"), QStringLiteral("Física")},
        {QStringLiteral("noche"), QStringLiteral("Noche")},
        {QStringLiteral("hojas"), QStringLiteral("Hojas")},
        {QStringLiteral("rayas"), QStringLiteral("Franjas")},
        {QStringLiteral("gato"), QStringLiteral("Gatito")},
        {QStringLiteral("etiq"), QStringLiteral("Clásica")},
    };
    for (const StoreCover& cover : storeCovers())
        designs.append({cover.id, cover.name});
    return designs;
}

QString coverDesignLabel(const QString& id) {
    for (const CoverDesignInfo& d : coverDesigns())
        if (id == d.id)
            return d.label;
    return isStoreCover(id) ? QStringLiteral("De la Tienda") : QStringLiteral("Lisa");
}

void paintCoverDesign(QPainter& p, const QRectF& box, const QColor& baseColor, const QString& designId) {
    if (designId.isEmpty() || box.isEmpty())
        return;
    if (isStoreCover(designId)) { // llena la tapa, recortada si no tiene su forma
        const QImage image = storeCoverImage(designId);
        if (image.isNull())
            return;
        const QSizeF part = box.size().scaled(image.size(), Qt::KeepAspectRatio);
        const QRectF source(QPointF(image.width() - part.width(), image.height() - part.height()) / 2.0, part);
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(box, image, source);
        p.restore();
        return;
    }
    // Misma geometría vectorial que v6/disenos.js (viewBox 0 0 210 297, slice).
    const qreal scale = std::max(box.width() / 210.0, box.height() / 297.0);
    const qreal ox = box.center().x() - 105.0 * scale;
    const qreal oy = box.center().y() - 148.5 * scale;
    p.save();
    p.translate(ox, oy);
    p.scale(scale, scale);

    if (designId == QLatin1String("onda")) {
        p.setPen(Qt::NoPen);
        const auto wave = [&](qreal y, qreal amp, int alpha) {
            QPainterPath path;
            path.moveTo(0, y);
            path.quadTo(52, y - amp, 105, y);
            path.quadTo(158, y + amp, 210, y);
            path.lineTo(210, 297);
            path.lineTo(0, 297);
            path.closeSubpath();
            p.setBrush(QColor(255, 255, 255, alpha));
            p.drawPath(path);
        };
        wave(190, 40, 56);
        wave(225, 40, 72);
        wave(258, 38, 102);
    } else if (designId == QLatin1String("geo")) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 255, 255, 217), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawEllipse(QPointF(112, 140), 62, 62);
        p.drawPolygon(QPolygonF({{112, 78}, {166, 171}, {58, 171}}));
        p.drawLine(QPointF(58, 171), QPointF(139, 124.5));
        p.drawLine(QPointF(166, 171), QPointF(85, 124.5));
        p.drawLine(QPointF(112, 78), QPointF(112, 171));
    } else if (designId == QLatin1String("atomo")) {
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor(255, 255, 255, 230), 2.5));
        for (qreal deg : {0.0, 60.0, 120.0}) {
            p.save();
            p.translate(112, 140);
            p.rotate(deg);
            p.drawEllipse(QPointF(0, 0), 68, 25);
            p.restore();
        }
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(112, 140), 9, 9);
    } else if (designId == QLatin1String("noche")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 235));
        p.drawEllipse(QPointF(142, 92), 30, 30);
        p.setBrush(baseColor);
        p.drawEllipse(QPointF(154, 83), 27, 27);
        QPainterPath mtn;
        mtn.moveTo(0, 232);
        mtn.lineTo(58, 168);
        mtn.lineTo(104, 218);
        mtn.lineTo(150, 160);
        mtn.lineTo(210, 226);
        mtn.lineTo(210, 297);
        mtn.lineTo(0, 297);
        mtn.closeSubpath();
        p.setBrush(QColor(0, 0, 0, 66));
        p.drawPath(mtn);
        p.setBrush(Qt::white);
        for (const QPointF& s : {QPointF(58, 66), QPointF(88, 112), QPointF(46, 128), QPointF(182, 146), QPointF(104, 44)})
            p.drawEllipse(s, 1.8, 1.8);
    } else if (designId == QLatin1String("hojas")) {
        QPainterPath leaf;
        leaf.moveTo(112, 262);
        leaf.cubicTo(40, 214, 62, 130, 112, 84);
        leaf.cubicTo(162, 130, 184, 214, 112, 262);
        leaf.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 87));
        p.drawPath(leaf);
        p.setPen(QPen(QColor(255, 255, 255, 230), 2.2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(112, 262), QPointF(112, 100));
        p.drawLine(QPointF(112, 140), QPointF(88, 122));
        p.drawLine(QPointF(112, 140), QPointF(136, 122));
        p.drawLine(QPointF(112, 172), QPointF(80, 150));
        p.drawLine(QPointF(112, 172), QPointF(144, 150));
        p.drawLine(QPointF(112, 206), QPointF(80, 184));
        p.drawLine(QPointF(112, 206), QPointF(144, 184));
    } else if (designId == QLatin1String("rayas")) {
        p.setPen(Qt::NoPen);
        p.fillRect(QRectF(0, 118, 210, 22), QColor(255, 255, 255, 217));
        p.fillRect(QRectF(0, 146, 210, 14), QColor(255, 255, 255, 128));
        p.fillRect(QRectF(0, 166, 210, 7), QColor(255, 255, 255, 72));
    } else if (designId == QLatin1String("gato")) {
        QPainterPath cat;
        cat.moveTo(66, 128);
        cat.lineTo(70, 88);
        cat.lineTo(98, 106);
        cat.lineTo(126, 106);
        cat.lineTo(154, 88);
        cat.lineTo(158, 128);
        cat.cubicTo(168, 176, 142, 200, 112, 200);
        cat.cubicTo(82, 200, 56, 176, 66, 128);
        cat.closeSubpath();
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 240));
        p.drawPath(cat);
        p.setBrush(baseColor);
        p.drawEllipse(QPointF(92, 144), 6, 6);
        p.drawEllipse(QPointF(132, 144), 6, 6);
        p.drawPolygon(QPolygonF({{106, 158}, {118, 158}, {112, 165}}));
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(baseColor, 2.5, Qt::SolidLine, Qt::RoundCap));
        QPainterPath m;
        m.moveTo(112, 165);
        m.quadTo(104, 176, 96, 169);
        m.moveTo(112, 165);
        m.quadTo(120, 176, 128, 169);
        p.drawPath(m);
    } else if (designId == QLatin1String("etiq")) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 240));
        p.drawRoundedRect(QRectF(46, 66, 132, 64), 7, 7);
        QColor line = baseColor;
        line.setAlpha(179);
        p.setPen(QPen(line, 2.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(60, 90), QPointF(164, 90));
        p.drawLine(QPointF(60, 108), QPointF(140, 108));
    }
    p.restore();
}

// ---------------------------------------------------------------- cuaderno
QRectF bookRect(const QPointF& bc, PageFormat fmt) {
    if (fmt == PageFormat::Square)
        return anchored(bc, 164, 164);
    return isWideFormat(fmt) ? anchored(bc, kBookWideW, kBookWideH) : anchored(bc, kBookW, kBookH);
}

void paintBook(QPainter& p, const QPointF& bc, const NotebookMeta& meta, bool dark) {
    const QRectF r = bookRect(bc, meta.pageFormat);
    const QColor base = coverColors().at(std::clamp(meta.coverColorIndex, 0, int(coverColors().size()) - 1));
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    // Lomo con radio 5 a la izquierda y 12 a la derecha.
    QPainterPath shape;
    const qreal rl = 5.0, rr = 12.0;
    shape.moveTo(r.left() + rl, r.top());
    shape.lineTo(r.right() - rr, r.top());
    shape.quadTo(r.right(), r.top(), r.right(), r.top() + rr);
    shape.lineTo(r.right(), r.bottom() - rr);
    shape.quadTo(r.right(), r.bottom(), r.right() - rr, r.bottom());
    shape.lineTo(r.left() + rl, r.bottom());
    shape.quadTo(r.left(), r.bottom(), r.left(), r.bottom() - rl);
    shape.lineTo(r.left(), r.top() + rl);
    shape.quadTo(r.left(), r.top(), r.left() + rl, r.top());

    QLinearGradient fill(r.topLeft(), r.bottomRight());
    fill.setColorAt(0.0, base);
    fill.setColorAt(1.0, base.darker(108));
    p.setPen(Qt::NoPen);
    p.setBrush(fill);
    p.drawPath(shape);

    p.setClipPath(shape);
    p.fillRect(QRectF(r.left(), r.top(), 11, r.height()), QColor(0, 0, 0, 31));
    QLinearGradient sheen(r.topLeft(), QPointF(r.left() + r.width() * 0.55, r.top() + r.height() * 0.35));
    sheen.setColorAt(0.0, QColor(255, 255, 255, 56));
    sheen.setColorAt(1.0, QColor(255, 255, 255, 0));
    p.fillRect(r, sheen);
    p.setClipping(false);

    // Con algo escrito, el cuaderno muestra su primera hoja y el color queda en el lomo.
    // Si se eligió un diseño o un ícono de portada, se respeta la tapa.
    if (!meta.preview.isNull() && meta.coverIconIndex == 0 && meta.coverDesign.isEmpty()) {
        const ThemeConfig tc = effectiveThemeConfig(meta.theme, meta.customBackground);
        const QRectF page = r.adjusted(kSpineW, 0, 0, 0);
        p.setClipPath(shape);
        p.fillRect(page, tc.background);
        drawImageCover(p, page, meta.preview);
        QLinearGradient fold(page.topLeft(), QPointF(page.left() + 9.0, page.top()));
        fold.setColorAt(0.0, QColor(0, 0, 0, tc.isDark ? 90 : 38));
        fold.setColorAt(1.0, QColor(0, 0, 0, 0));
        p.fillRect(QRectF(page.left(), page.top(), 9.0, page.height()), fold);
        p.setClipping(false);
        p.setPen(QPen(tc.isDark || dark ? QColor(255, 255, 255, 28) : QColor(15, 23, 42, 22), 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
        p.restore();
        return;
    }

    if (!meta.coverDesign.isEmpty()) {
        p.save();
        p.setClipPath(shape);
        paintCoverDesign(p, r, base, meta.coverDesign);
        p.restore();
        // Lomo encima del diseño para mantener el volumen.
        p.save();
        p.setClipPath(shape);
        p.fillRect(QRectF(r.left(), r.top(), 11, r.height()), QColor(0, 0, 0, 36));
        p.fillRect(QRectF(r.left() + 11, r.top(), 1.5, r.height()), QColor(255, 255, 255, 34));
        p.restore();
    } else if (meta.coverIconIndex > 0) {
        const qreal d = std::min(r.width(), r.height()) * 0.34;
        paintUiIcon(&p, QRectF(r.center().x() - d / 2 + 5, r.center().y() - d / 2, d, d),
                    coverSymbol(meta.coverIconIndex), QColor(255, 255, 255, 240), QStringLiteral("folder"));
    }
    p.restore();
}

// ---------------------------------------------------------------- presentación
QRectF presentationRect(const QPointF& bc) {
    const QRectF front = anchored(bc, kPresentationW, kPresentationH);
    const QRectF back = front.translated(9.0, -7.0);
    QTransform rotation;
    rotation.translate(back.center().x(), back.center().y());
    rotation.rotate(2.0);
    rotation.translate(-back.center().x(), -back.center().y());
    return front.united(rotation.mapRect(back));
}

void paintPresentation(QPainter& p, const QPointF& bc, const NotebookMeta& meta) {
    const QRectF front = anchored(bc, kPresentationW, kPresentationH);
    const QRectF back = front.translated(9.0, -7.0);
    const ThemeConfig tc = effectiveThemeConfig(meta.theme, meta.customBackground);
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    p.save();
    p.translate(back.center());
    p.rotate(2.0);
    p.translate(-back.center());
    QColor backColor = tc.background;
    backColor = tc.isDark ? backColor.lighter(112) : backColor.darker(105);
    QLinearGradient backFill(back.topLeft(), back.bottomRight());
    backFill.setColorAt(0.0, backColor.lighter(tc.isDark ? 106 : 104));
    backFill.setColorAt(1.0, backColor);
    p.setPen(Qt::NoPen);
    p.setBrush(backFill);
    p.drawRoundedRect(back, 7, 7);
    p.restore();

    QPainterPath clip;
    clip.addRoundedRect(front, 7, 7);
    p.save();
    p.setClipPath(clip);
    p.fillRect(front, tc.background);
    if (!meta.preview.isNull())
        drawImageCover(p, front, meta.preview);
    p.restore();

    QColor edge = tc.defaultInk;
    edge.setAlpha(tc.isDark ? 34 : 24);
    p.setPen(QPen(edge, 0.8));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(front.adjusted(0.4, 0.4, -0.4, -0.4), 7, 7);

    const QRectF badge(front.right() - 40.0, front.bottom() - 22.0, 32.0, 15.0);
    QColor badgeBg = tc.defaultInk;
    badgeBg.setAlpha(tc.isDark ? 52 : 38);
    p.setPen(Qt::NoPen);
    p.setBrush(badgeBg);
    p.drawRoundedRect(badge, 7.5, 7.5);
    QFont f = QApplication::font();
    f.setPixelSize(9);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(tc.defaultInk);
    p.drawText(badge, Qt::AlignCenter, QStringLiteral("16:9"));
    p.restore();
}

// ---------------------------------------------------------------- PDF
QRectF pdfRect(const QPointF& bc, bool wide) {
    return wide ? anchored(bc, 228.0, 140.0) : anchored(bc, kPdfW, kPdfH);
}

void paintPdf(QPainter& p, const QPointF& bc, const NotebookMeta& meta, bool dark) {
    const QRectF r = pdfRect(bc, meta.preview.width() > meta.preview.height());
    p.save();
    p.setRenderHint(QPainter::Antialiasing, true);

    QPainterPath clip;
    clip.addRoundedRect(r, 8, 8);
    p.setClipPath(clip);
    p.fillRect(r, dark ? QColor(0xEC, 0xEC, 0xEF) : QColor(Qt::white));
    if (!meta.preview.isNull()) {
        drawImageCover(p, r, meta.preview);
    } else {
        // Renglones de texto con dos subrayados, como en el mockup.
        const qreal tops[] = {16, 24, 32, 40, 52, 60, 68};
        for (int i = 0; i < 7; ++i) {
            const qreal y = r.top() + tops[i] * r.height() / 104.0;
            const qreal right = (i % 3 == 2) ? 36.0 : 14.0;
            p.setPen(Qt::NoPen);
            p.setBrush((i == 2 || i == 5) ? QColor(250, 204, 21, 115) : QColor(0xE4, 0xE4, 0xE7));
            p.drawRoundedRect(QRectF(r.left() + 12, y, r.width() - 12 - right, 3.5), 2, 2);
        }
    }
    p.setClipping(false);
    p.setPen(QPen(QColor(0, 0, 0, 26), 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 7.5, 7.5);

    QFont f = QApplication::font();
    f.setPixelSize(11);
    f.setWeight(QFont::ExtraBold);
    p.setFont(f);
    const QRectF tag(r.left() + 11, r.top() + 11, 34, 18);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0xDC, 0x26, 0x26));
    p.drawRoundedRect(tag, 6, 6);
    p.setPen(Qt::white);
    p.drawText(tag, Qt::AlignCenter, QStringLiteral("PDF"));
    p.restore();
}

QRectF documentRect(const QPointF& bc, const NotebookMeta& meta) {
    if (meta.hasPdf)
        return pdfRect(bc, meta.preview.width() > meta.preview.height());
    if (meta.kind == DocumentKind::Presentation)
        return presentationRect(bc);
    if (meta.pageFormat == PageFormat::Infinite)
        return boardRect(bc);
    return bookRect(bc, meta.pageFormat);
}

void paintDocument(QPainter& p, const QPointF& bc, const NotebookMeta& meta, bool dark) {
    if (meta.hasPdf)
        paintPdf(p, bc, meta, dark);
    else if (meta.kind == DocumentKind::Presentation)
        paintPresentation(p, bc, meta);
    else if (meta.pageFormat == PageFormat::Infinite)
        paintBoard(p, bc, meta, dark);
    else
        paintBook(p, bc, meta, dark);
}

} // namespace finily::libobj
