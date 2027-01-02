#include "ui/home/StoreCards.h"

#include "core/Utils.h"

#include <QDir>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace finily {

namespace {

constexpr QSizeF kDrawn(100.0, 130.0);
constexpr QSizeF kWidePage(160.0, 100.0);
constexpr qreal kPi = std::numbers::pi;

// Lápiz de las miniaturas de la Tienda (medidas en hoja base de 100 × 130).
class StorePen {
public:
    StorePen(QPainter& p, const QTransform& place, const QColor& line, const QColor& ink, const QColor& tint)
        : m_p(p), m_place(place), m_round(std::sqrt(std::max(0.01, place.m11() * place.m22()))),
          m_line(line), m_ink(ink), m_tint(tint) {
        m_p.setBrush(Qt::NoBrush);
        thin();
    }

    void thin() { m_p.setPen(QPen(m_line, 0.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); }
    void strong() { m_p.setPen(QPen(m_ink, 1.35, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin)); }
    void line(qreal x1, qreal y1, qreal x2, qreal y2) { m_p.drawLine(at(x1, y1), at(x2, y2)); }
    void box(qreal x, qreal y, qreal w, qreal h, qreal r = 2) {
        m_p.drawRoundedRect(m_place.mapRect(QRectF(x, y, w, h)), r, r);
    }
    void circle(qreal x, qreal y, qreal r) { m_p.drawEllipse(at(x, y), r * m_round, r * m_round); }
    void path(const QPainterPath& path) { m_p.drawPath(m_place.map(path)); }
    void dot(qreal x, qreal y, qreal r) {
        filled([&] { circle(x, y, r); });
    }
    void tintBox(qreal x, qreal y, qreal w, qreal h, qreal r = 2) {
        filled([&] { box(x, y, w, h, r); });
    }
    void lines(qreal x, qreal y, qreal w, int n, qreal step) {
        for (int i = 0; i < n; ++i)
            line(x, y + i * step, x + w, y + i * step);
    }
    void arrow(qreal x1, qreal y1, qreal x2, qreal y2) {
        line(x1, y1, x2, y2);
        const QPointF d = at(x2, y2) - at(x1, y1);
        const qreal len = std::hypot(d.x(), d.y());
        if (len < 1e-3)
            return;
        const QPointF u = d / len, n(-u.y(), u.x()), tip = at(x2, y2);
        m_p.drawLine(tip, tip - u * 4.5 + n * 2.8);
        m_p.drawLine(tip, tip - u * 4.5 - n * 2.8);
    }

private:
    QPointF at(qreal x, qreal y) const { return m_place.map(QPointF(x, y)); }
    template <typename Fn> void filled(Fn&& fn) {
        m_p.save();
        m_p.setPen(Qt::NoPen);
        m_p.setBrush(m_tint);
        fn();
        m_p.restore();
    }

    QPainter& m_p;
    QTransform m_place;
    qreal m_round = 1.0;
    QColor m_line;
    QColor m_ink;
    QColor m_tint;
};

void paintAxes(StorePen& s) {
    for (int i = 0; i <= 10; ++i) {
        s.line(10 + i * 8, 25, 10 + i * 8, 105);
        s.line(10, 25 + i * 8, 90, 25 + i * 8);
    }
    s.strong();
    s.arrow(8, 65, 93, 65);
    s.arrow(50, 108, 50, 20);
}

void paintPolar(StorePen& s) {
    for (int i = 1; i <= 5; ++i)
        s.circle(50, 65, i * 8.4);
    for (int i = 0; i < 12; ++i)
        s.line(50, 65, 50 + 42 * std::cos(i * kPi / 6), 65 + 42 * std::sin(i * kPi / 6));
    s.strong();
    s.line(8, 65, 92, 65);
    s.line(50, 23, 50, 107);
}

void paintHexagons(StorePen& s) {
    constexpr qreal r = 8.2;
    const qreal dx = r * std::sqrt(3.0);
    for (int row = 0; row < 9; ++row) {
        for (int c = 0; c < 6 - row % 2; ++c) {
            QPolygonF hex;
            const qreal cx = 14 + c * dx + (row % 2) * dx / 2, cy = 16 + row * r * 1.5;
            for (int k = 0; k <= 6; ++k)
                hex << QPointF(cx + r * std::sin(k * kPi / 3), cy + r * std::cos(k * kPi / 3));
            QPainterPath p;
            p.addPolygon(hex);
            s.path(p);
        }
    }
}

void paintMusic(StorePen& s) {
    for (int i = 0; i < 6; ++i) {
        s.lines(10, 14 + i * 18.5, 80, 5, 2.8);
        s.line(10, 14 + i * 18.5, 10, 25.2 + i * 18.5);
    }
}

void paintGeometryPack(StorePen& s) {
    s.tintBox(12, 16, 76, 10, 4);
    QPainterPath tri(QPointF(18, 72));
    tri.lineTo(44, 34);
    tri.lineTo(74, 72);
    tri.closeSubpath();
    s.strong();
    s.path(tri);
    s.thin();
    s.line(44, 34, 44, 72);
    s.circle(68, 92, 16);
    s.line(52, 92, 84, 92);
    s.line(18, 100, 44, 100);
    s.line(18, 86, 44, 100);
}

void paintBiologyPack(StorePen& s) {
    s.tintBox(12, 16, 76, 10, 4);
    s.strong();
    s.box(16, 36, 68, 38, 18);
    s.dot(44, 55, 9);
    s.thin();
    s.circle(44, 55, 9);
    s.box(60, 46, 14, 7, 3.5);
    QPainterPath w1(QPointF(16, 98)), w2(QPointF(16, 98));
    for (int i = 1; i <= 16; ++i) {
        const qreal x = 16 + i * 4.25;
        const qreal d = 10.0 * std::sin(i * kPi / 4.0);
        w1.lineTo(x, 98 + d);
        w2.lineTo(x, 98 - d);
        if (i % 2 == 0)
            s.line(x, 98 - d, x, 98 + d);
    }
    s.strong();
    s.path(w1);
    s.path(w2);
}

void paintChemistryPack(StorePen& s) {
    s.tintBox(12, 16, 76, 10, 4);
    QPolygonF hex;
    for (int k = 0; k <= 6; ++k)
        hex << QPointF(34 + 17 * std::cos(k * kPi / 3), 56 + 17 * std::sin(k * kPi / 3));
    QPainterPath p;
    p.addPolygon(hex);
    s.strong();
    s.path(p);
    s.thin();
    s.circle(34, 56, 9.5);
    QPainterPath flask(QPointF(66, 38));
    flask.lineTo(66, 52);
    flask.lineTo(54, 76);
    flask.lineTo(86, 76);
    flask.lineTo(74, 52);
    flask.lineTo(74, 38);
    s.strong();
    s.path(flask);
    s.tintBox(58, 64, 24, 11, 2);
    s.thin();
    s.box(24, 88, 52, 22, 4);
    s.lines(32, 95, 36, 2, 7);
}

void paintGenericPack(StorePen& s) {
    s.tintBox(14, 18, 72, 12, 4);
    s.strong();
    s.box(14, 38, 32, 32, 6);
    s.box(54, 38, 32, 32, 6);
    s.box(14, 78, 72, 32, 6);
    s.thin();
    s.lines(24, 90, 52, 2, 8);
}

int tintForCategory(const QString& category) {
    if (category == QLatin1String("Organizar")) return 3;
    if (category == QLatin1String("Apuntes")) return 4;
    if (category == QLatin1String("Ciencias")) return 2;
    if (category == QLatin1String("Clase")) return 5;
    if (category == QLatin1String("Crear")) return 0;
    if (category == QLatin1String("Proyectos")) return 6;
    return 2;
}

QTransform placeOnWidePage(const QString& preview) {
    const bool whole = (preview == QLatin1String("axes") || preview == QLatin1String("polar"));
    const bool crop = (preview == QLatin1String("hexagons"));
    if (!whole && !crop)
        return QTransform::fromScale(kWidePage.width() / kDrawn.width(), kWidePage.height() / kDrawn.height());
    const qreal k = crop ? kWidePage.width() / kDrawn.width() : 0.95;
    return QTransform::fromTranslate((kWidePage.width() - k * kDrawn.width()) / 2.0,
                                     (kWidePage.height() - k * kDrawn.height()) / 2.0)
        .scale(k, k);
}

} // namespace

StoreCard::StoreCard(const StorePackInfo& pack, QWidget* parent)
    : ObjectCard(parent), m_pack(pack) {
    setShowMoreButton(false);
}

void StoreCard::setStatus(bool installed, bool downloading, int progress) {
    if (m_installed == installed && m_downloading == downloading && m_progress == progress)
        return;
    m_installed = installed;
    m_downloading = downloading;
    m_progress = progress;
    update();
}

QString StoreCard::detailText() const {
    if (m_downloading)
        return QStringLiteral("Descargando %1%…").arg(std::max(0, m_progress));
    if (m_installed)
        return m_pack.kind == StorePackKind::Drawings ? QStringLiteral("En Elementos") : QStringLiteral("Instalado");
    if (!m_pack.subtitle.isEmpty())
        return m_pack.subtitle;
    return QStringLiteral("Descargar · %1").arg(formatStoreSize(m_pack.sizeBytes));
}

void StoreCard::paintTile(QPainter& painter, const QRectF& tile) {
    if (!m_pack.thumb.isEmpty() && m_thumb.isNull())
        m_thumb.loadFromData(m_pack.thumb);
    if (!m_thumb.isNull()) {
        const QRectF box = tile.adjusted(14.0, 12.0, -14.0, -12.0).translated(0.0, -2.0 * hoverProgress());
        const QSizeF size = QSizeF(m_thumb.size()).scaled(box.size(), Qt::KeepAspectRatio);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(QRectF(box.center() - QPointF(size.width(), size.height()) / 2.0, size), m_thumb, QRectF(m_thumb.rect()));
        return;
    }
    if (m_pack.preview.startsWith(QLatin1Char(':')))
        return paintPieces(painter, tile);
    const bool lying = tabletUi();
    const QSizeF sheet = lying ? kWidePage : kDrawn;
    const qreal scale = std::min(tile.height() * 0.86 / sheet.height(), tile.width() * 0.84 / sheet.width());
    const qreal w = sheet.width() * scale, h = sheet.height() * scale;
    const QRectF page(tile.center().x() - w / 2, tile.center().y() - h / 2 - 2.0 * hoverProgress(), w, h);
    const QColor paper = m_dark ? QColor(0x1C, 0x1C, 0x1F) : QColor(Qt::white);
    painter.setPen(QPen(sheetColors(m_dark).edge, 1.0));
    painter.setBrush(paper);
    painter.drawRoundedRect(page, 5, 5);
    painter.save();
    const QColor hue = tokens::folderColor(tintForCategory(m_pack.category)).body2;
    const auto mix = [t = m_dark ? 0.42f : 0.5f](float over, float under) { return over * t + under * (1.0f - t); };
    const QColor tint = QColor::fromRgbF(mix(hue.redF(), paper.redF()),
                                         mix(hue.greenF(), paper.greenF()),
                                         mix(hue.blueF(), paper.blueF()));
    const QColor line = m_dark ? QColor(255, 255, 255, 84) : QColor(30, 34, 48, 84);
    const QColor ink = m_dark ? QColor(255, 255, 255, 190) : QColor(30, 34, 48, 190);
    painter.translate(page.topLeft());
    painter.scale(scale, scale);
    painter.setClipRect(QRectF(QPointF(), sheet), Qt::IntersectClip);
    StorePen pen(painter, lying ? placeOnWidePage(m_pack.preview) : QTransform(), line, ink, tint);
    const QString& key = m_pack.preview;
    if (key == QLatin1String("axes")) paintAxes(pen);
    else if (key == QLatin1String("polar")) paintPolar(pen);
    else if (key == QLatin1String("hexagons")) paintHexagons(pen);
    else if (key == QLatin1String("music")) paintMusic(pen);
    else if (key == QLatin1String("geometria")) paintGeometryPack(pen);
    else if (key == QLatin1String("biologia")) paintBiologyPack(pen);
    else if (key == QLatin1String("quimica")) paintChemistryPack(pen);
    else paintGenericPack(pen);
    painter.restore();
}

// Cuatro de sus láminas, tal como son.
void StoreCard::paintPieces(QPainter& painter, const QRectF& tile) {
    if (m_pieces.isEmpty()) {
        const QDir dir(m_pack.preview);
        for (const QString& name : dir.entryList(QDir::Files, QDir::Name).mid(0, 4)) {
            QImageReader reader(dir.filePath(name));
            reader.setScaledSize(reader.size().scaled(200, 200, Qt::KeepAspectRatio));
            m_pieces.append(QPixmap::fromImage(reader.read()));
        }
    }
    const qreal side = std::min(tile.width() * 0.42, tile.height() * 0.42), gap = 8.0;
    const QPointF corner = tile.center() - QPointF(side + gap / 2.0, side + gap / 2.0 + 2.0 * hoverProgress());
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    for (int i = 0; i < m_pieces.size(); ++i) {
        const QPixmap& piece = m_pieces.at(i);
        const QSizeF size = QSizeF(piece.size()).scaled(side, side, Qt::KeepAspectRatio);
        const QPointF cell = corner + QPointF((i % 2) * (side + gap), (i / 2) * (side + gap));
        painter.drawPixmap(QRectF(cell + QPointF(side - size.width(), side - size.height()) / 2.0, size), piece, QRectF(piece.rect()));
    }
}

} // namespace finily
