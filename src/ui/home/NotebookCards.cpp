#include "ui/home/NotebookCards.h"

#include "engine/DocumentSerializer.h"
#include "ui/DesignTokens.h"
#include "ui/home/LibraryObjects.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QFontMetrics>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>

namespace finily {

NotebookCard::NotebookCard(const NotebookMeta& meta, QWidget* parent)
    : ObjectCard(parent)
    , m_meta(meta) {
    setObjectName(QStringLiteral("finilyCard"));
}

void NotebookCard::setMeta(const NotebookMeta& meta) {
    m_meta = meta;
    update();
}

bool NotebookCard::matchesSearch(const QString& needle) const {
    return needle.isEmpty() || m_meta.title.contains(needle, Qt::CaseInsensitive);
}

bool NotebookCard::matchesFilter(int filter) const {
    if (filter == 1)
        return m_meta.modified.daysTo(QDateTime::currentDateTime()) <= 7;
    return true;
}

QColor NotebookCard::tileColor() const {
    return isBoardDocument(m_meta) ? effectiveThemeConfig(m_meta.theme, m_meta.customBackground).background
                                   : ObjectCard::tileColor();
}

void NotebookCard::paintTile(QPainter& painter, const QRectF& tile) {
    paintDocumentTile(painter, tile, m_meta, m_dark);
}

bool isBoardDocument(const NotebookMeta& meta) {
    return meta.pageFormat == PageFormat::Infinite && !meta.hasPdf;
}

void paintDocumentTile(QPainter& painter, const QRectF& tile, const NotebookMeta& meta, bool dark) {
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    if (isBoardDocument(meta)) {
        paintMiniTemplate(painter, tile, effectiveThemeConfig(meta.theme, meta.customBackground), meta.tpl,
                          meta.templateScale * 0.78);
        if (meta.preview.isNull())
            return;
        const QSizeF src = meta.preview.size();
        const qreal scale = std::max(tile.width() / src.width(), tile.height() / src.height());
        const QSizeF cut(tile.width() / scale, tile.height() / scale);
        painter.drawImage(tile, meta.preview, QRectF(QPointF((src.width() - cut.width()) / 2.0,
                                                             (src.height() - cut.height()) / 2.0), cut));
    } else if (!meta.preview.isNull() && (meta.hasPdf || (meta.coverIconIndex == 0 && meta.coverDesign.isEmpty()))) {
        const QSizeF picture = QSizeF(meta.preview.size()).scaled(QSizeF(tile.width() * 0.88, tile.height() * 0.82),
                                                                  Qt::KeepAspectRatio);
        const QRectF target(tile.center() - QPointF(picture.width() / 2.0, picture.height() / 2.0), picture);
        QPainterPath page;
        page.addRoundedRect(target, 3.0, 3.0);
        painter.save();
        painter.setClipPath(page, Qt::IntersectClip);
        painter.drawImage(target, meta.preview);
        painter.restore();
        painter.setPen(QPen(sheetColors(dark).sep, 0.75));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(page);
    } else {
        const QRectF native = libobj::documentRect(QPointF(), meta);
        const qreal scale = std::min(tile.width() * 0.88 / native.width(), tile.height() * 0.82 / native.height());
        painter.translate(tile.center());
        painter.scale(scale, scale);
        painter.translate(-native.center());
        libobj::paintDocument(painter, QPointF(), meta, dark);
    }
}

// El tipo ya se ve en el objeto; debajo solo va la fecha (y páginas si hay varias).
QString NotebookCard::detailText() const {
    const QString when = relativeDateLabel(m_meta.modified);
    const bool titleHasDate = !when.isEmpty() && m_meta.title.contains(when, Qt::CaseInsensitive);
    if (m_meta.pages > 1) {
        const QString unit = isBoardDocument(m_meta)
            ? QStringLiteral("lienzos")
            : (m_meta.kind == DocumentKind::Presentation && !m_meta.hasPdf
                   ? QStringLiteral("diapos") : QStringLiteral("páginas"));
        if (titleHasDate)
            return QStringLiteral("%1 %2").arg(m_meta.pages).arg(unit);
        return QStringLiteral("%1 · %2 %3").arg(when).arg(m_meta.pages).arg(unit);
    }
    if (titleHasDate)
        return isBoardDocument(m_meta)
            ? QStringLiteral("Pizarra")
            : QString();
    return when;
}

ImportingCard::ImportingCard(const QString& title, QWidget* parent)
    : QWidget(parent)
    , m_title(title) {
    setAttribute(Qt::WA_StyledBackground, false);
}

void ImportingCard::setDark(bool dark) {
    m_dark = dark;
    update();
}

void ImportingCard::setStatus(const QString& text) {
    m_status = text;
    update();
}

void ImportingCard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const tokens::Palette tk = tokens::paletteFor(m_dark);
    const SheetColors c = sheetColors(m_dark);
    const QRectF tile(0, 0, width(), height() - 51);
    p.setPen(QPen(c.sep, 0.75));
    p.setBrush(m_dark ? QColor(0x2A, 0x2A, 0x2E) : QColor(0xE4, 0xE4, 0xEA));
    p.drawRoundedRect(tile.adjusted(0.5, 0.5, -0.5, -0.5), 16.0, 16.0);
    const qreal h = tile.height() * 0.72, w = h * 0.76;
    p.setBrush(m_dark ? QColor(0x3A, 0x3A, 0x3F) : QColor(Qt::white));
    p.drawRoundedRect(QRectF(tile.center() - QPointF(w / 2.0, h / 2.0), QSizeF(w, h)), 3.0, 3.0);

    QFont nf = QApplication::font();
    nf.setPixelSize(15);
    nf.setWeight(QFont::DemiBold);
    p.setFont(nf);
    p.setPen(tk.text);
    p.drawText(QRectF(2, tile.bottom() + 11.0, width() - 4, 20), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetrics(nf).elidedText(m_title, Qt::ElideRight, width() - 4));
    QFont df = QApplication::font();
    df.setPixelSize(13);
    df.setWeight(QFont::Medium);
    p.setFont(df);
    p.setPen(tk.muted);
    p.drawText(QRectF(2, tile.bottom() + 33.0, width() - 4, 18), Qt::AlignLeft | Qt::AlignVCenter, m_status);
}

NewNoteCard::NewNoteCard(QWidget* parent) : QWidget(parent) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_Hover, true);
}

void NewNoteCard::setDark(bool dark) {
    m_dark = dark;
    update();
}

void NewNoteCard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const tokens::Palette tk = tokens::paletteFor(m_dark);
    const QRectF tile(0, 0, width(), height() - 51);
    p.setPen(QPen(sheetColors(m_dark).sep, 0.75));
    p.setBrush(tk.surface);
    p.drawRoundedRect(tile.adjusted(0.5, 0.5, -0.5, -0.5), 16.0, 16.0);
    if (underMouse()) {
        p.setPen(Qt::NoPen);
        p.setBrush(tk.hover);
        p.drawRoundedRect(tile, 16.0, 16.0);
    }
    QFont font = QApplication::font();
    font.setPixelSize(15);
    font.setWeight(QFont::DemiBold);
    p.setFont(font);
    p.setPen(tk.accentText);
    paintUiIcon(&p, QRectF(tile.center().x() - 14.0, tile.center().y() - 32.0, 28.0, 28.0), QStringLiteral("pen"), tk.accentText);
    p.drawText(QRectF(8.0, tile.center().y() + 6.0, tile.width() - 16.0, 22.0), Qt::AlignCenter, tr("Escribe algo nuevo"));
    p.setPen(tk.text);
    p.drawText(QRectF(2, tile.bottom() + 11.0, width() - 4, 20), Qt::AlignLeft | Qt::AlignVCenter, tr("Pizarra nueva"));
    font.setPixelSize(13);
    font.setWeight(QFont::Medium);
    p.setFont(font);
    p.setPen(tk.muted);
    p.drawText(QRectF(2, tile.bottom() + 33.0, width() - 4, 18), Qt::AlignLeft | Qt::AlignVCenter, tr("Se abre al tocarla"));
}

void NewNoteCard::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()))
        emit clicked();
}

} // namespace finily
