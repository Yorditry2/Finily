#include "ui/editor/EditorPagesPopover.h"

#include "core/Utils.h"
#include "engine/PdfEngine.h"
#include "ui/UiIcons.h"

#include <QIntValidator>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {
void paintRibbon(QPainter& p, const QPointF& at, bool filled, const QColor& strokeColor) {
    QPainterPath path;
    path.moveTo(at);
    path.lineTo(at + QPointF(12.0, 0.0));
    path.lineTo(at + QPointF(12.0, 17.0));
    path.lineTo(at + QPointF(6.0, 13.0));
    path.lineTo(at + QPointF(0.0, 17.0));
    path.closeSubpath();
    if (filled) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(QStringLiteral("#FF3B30")));
    } else {
        p.setPen(QPen(strokeColor, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(QColor(255, 255, 255, 110));
    }
    p.drawPath(path);
}
} // namespace

class EditorPagesPopover::List : public EditorScrollView {
public:
    explicit List(QWidget* parent) : EditorScrollView(parent), m_thumbs(this) {
        m_thumbs.setBudgetKb(10 * 1024);
        // La pulsación larga aquí SOLO levanta la hoja para reordenar; el menú vive en el botón ⋯.
        setProperty("longPressMenu", false);
        connect(&m_thumbs, &PageThumbs::ready, this, qOverload<>(&QWidget::update));
        m_holdTimer.setSingleShot(true);
        m_holdTimer.setInterval(200);
        connect(&m_holdTimer, &QTimer::timeout, this, [this] {
            if (m_candPage < 0 || m_index || m_choosing || !m_src.canAdd)
                return;
            m_lifted = true;
            m_dragPage = m_candPage;
            m_dropBefore = m_candPage;
            m_dragPos = m_pressPos;
            cancelScrollDrag();
            setCursor(Qt::ClosedHandCursor);
            update();
        });
        m_edgeScroll.setInterval(16);
        connect(&m_edgeScroll, &QTimer::timeout, this, [this] {
            if (!m_reordering) {
                m_edgeScroll.stop();
                return;
            }
            const qreal y = m_dragPos.y();
            const qreal step = y < 56.0 ? (y - 56.0) * 0.25
                             : (y > height() - 56.0 ? (y - height() + 56.0) * 0.25 : 0.0);
            if (std::abs(step) < 0.5)
                return;
            scrollTo(offset() + std::clamp(step, -18.0, 18.0), false);
            m_dropBefore = dropSlotAt(m_dragPos + QPointF(0.0, offset()));
            update();
        });
    }

    std::function<void(int)> onPicked;
    std::function<void(int, const QPoint&)> onMenu;
    std::function<void(int fromPage, int insertBefore)> onMove;
    std::function<void(int)> onMark;
    std::function<void(int)> onTag;
    std::function<void()> onChosen; // cambió lo elegido para eliminar

    void load(Source source) {
        cancelDrag();
        m_src = std::move(source);
        m_aspect = 0.0;
        for (int i = 0; i < m_src.count && m_aspect <= 0.0; ++i)
            if (const PageData* page = m_src.page(i))
                m_aspect = std::clamp(aspectOf(*page), 0.45, 2.4);
        if (m_aspect <= 0.0)
            m_aspect = 1.4;
        buildRows();
    }

    qreal pagesHeight() const { return (m_src.count + cols() - 1) / cols() * lineH() + 12.0; }

    QString pageTitle(int page) const {
        if (!m_src.page || page < 0 || page >= m_src.count)
            return {};
        const PageData* pg = m_src.page(page);
        return pg ? pg->title : QString();
    }

    void showIndex(bool index, bool keep = false) {
        cancelDrag();
        m_index = index;
        m_hover = -1;
        const qreal rows = m_rows.isEmpty() ? 0.0 : m_rows.constLast().box.bottom();
        const qreal before = offset();
        setContentHeight(index ? rows : pagesHeight());
        if (keep) {
            const QRectF now = cell(m_src.current);
            const bool moved = m_shown != m_src.current; // hoja nueva o cambiada: que se vea
            m_shown = m_src.current;
            const bool away = now.top() < before || now.bottom() > before + height();
            scrollTo(tabletUi() && !index && moved && away ? now.center().y() - height() * 0.5 : before, false);
            update();
            return;
        }
        m_shown = m_src.current;
        QRectF at = index ? QRectF() : cell(m_src.current);
        for (const Row& row : std::as_const(m_rows))
            if (index && row.page <= m_src.current && row.page >= 0)
                at = row.box;
        scrollTo(at.center().y() - height() * 0.5, false);
        update();
    }

    // Eligiendo cuáles eliminar; empieza por `first` o por la página en la que estás.
    void setChoosing(bool on, int first = -1) {
        cancelDrag();
        m_choosing = on;
        m_chosen = on ? QSet<int>{first < 0 ? m_src.current : first} : QSet<int>{};
        update();
    }
    QVector<int> chosen() const {
        QVector<int> pages(m_chosen.cbegin(), m_chosen.cend());
        std::sort(pages.begin(), pages.end());
        return pages;
    }

    void release() {
        cancelDrag();
        m_thumbs.clear();
        m_rows.clear();
        m_src = {};
    }

protected:
    struct Row {
        QString title;
        int page = -1; // -1: título de grupo
        int last = -1; // hasta dónde llega el tema
        bool marked = false;
        QRectF box;
    };
    enum Zone { ZoneThumb = 0, ZoneRibbon = 1, ZoneMore = 2, ZoneLabel = 3, kZoneStride = 4 };
    static constexpr qreal kPadX = 4.0, kGap = 9.0, kBar = 6.0; // sitio para la barra de desplazamiento

    int cols() const { return tabletUi() ? 1 : m_aspect < 1.0 ? 4 : 3; }
    qreal cellW() const { return (width() - 2.0 * kPadX - kBar - (cols() - 1) * kGap) / cols(); }
    qreal lineH() const { return cellW() / m_aspect + (tabletUi() ? 42.0 : 34.0); }
    QRectF cell(int i) const {
        return {kPadX + (i % cols()) * (cellW() + kGap), 10.0 + (i / cols()) * lineH(), cellW(), cellW() / m_aspect};
    }
    static QRectF ribbonRect(const QRectF& c) { return QRectF(c.right() - 28.0, c.top(), 28.0, 28.0); }
    static QRectF moreRect(const QRectF& c) { return QRectF(c.right() - 30.0, c.bottom() + 2.0, 30.0, 28.0); }
    static QRectF labelRect(const QRectF& c) { return QRectF(c.left(), c.bottom() + 2.0, std::max(10.0, c.width() - 32.0), 26.0); }

    double aspectOf(const PageData& page) const {
        for (const ImageItem& image : page.images)
            if (image.isPdfPage && image.rect.height() > 1.0)
                return image.rect.width() / image.rect.height();
        const QRectF sheet = page.notesSheetRect.isEmpty() ? sheetRectForPageFormat(m_src.look.format) : page.notesSheetRect;
        return sheet.isEmpty() ? 1.4 : sheet.width() / sheet.height();
    }

    void cancelDrag() {
        m_holdTimer.stop();
        m_edgeScroll.stop();
        m_candPage = -1;
        m_lifted = false;
        m_reordering = false;
        m_dragPage = -1;
        m_dropBefore = -1;
        unsetCursor();
    }

    int dropSlotAt(const QPointF& contentPos) const {
        if (m_src.count <= 0)
            return 0;
        if (cols() == 1) {
            for (int i = 0; i < m_src.count; ++i)
                if (contentPos.y() < cell(i).center().y())
                    return i;
            return m_src.count;
        }
        const int c = cols();
        const int rows = (m_src.count + c - 1) / c;
        const int row = std::clamp(int(std::floor((contentPos.y() - 10.0) / lineH())), 0, rows - 1);
        const int start = row * c;
        const int end = std::min(m_src.count, start + c);
        for (int i = start; i < end; ++i)
            if (contentPos.x() < cell(i).center().x())
                return i;
        return end;
    }

    void buildRows() {
        m_rows.clear();
        qreal y = 0.0;
        const auto add = [&](const QString& title, int page, int last, bool marked = false) {
            const qreal h = page < 0 ? 34.0 : 48.0;
            m_rows.append({title, page, last, marked, QRectF(0.0, y, width(), h)});
            y += h;
        };
        QList<int> starts = m_src.topics.topic.keys();
        std::sort(starts.begin(), starts.end());
        for (int i = 0; i < starts.size(); ++i) {
            const int from = starts.at(i), to = (i + 1 < starts.size() ? starts.at(i + 1) : m_src.count) - 1;
            const QString title = m_src.topics.topic.value(from);
            if (title != kNotesTopic) {
                const PageData* pg = m_src.page(from);
                add(title, from, to, pg && pg->marked);
                continue;
            }
            add(title, -1, -1);
            for (int p = from; p <= to; ++p) {
                const PageData* pg = m_src.page(p);
                add(m_src.topics.sub.value(p, QStringLiteral("Página %1").arg(p + 1)), p, p, pg && pg->marked);
            }
        }
        QVector<int> markedPages;
        for (int i = 0; i < m_src.count; ++i) {
            if (const PageData* pg = m_src.page(i); pg && pg->marked)
                markedPages.append(i);
        }
        if (!markedPages.isEmpty()) {
            add(QStringLiteral("Marcadas"), -1, -1);
            for (int p : markedPages) {
                const PageData* pg = m_src.page(p);
                const QString title = (pg && !pg->title.trimmed().isEmpty())
                    ? pg->title.trimmed()
                    : QStringLiteral("Página %1").arg(p + 1);
                add(title, p, p, true);
            }
        }
    }

    int hitCodeAt(const QPointF& pos) const {
        if (m_index) {
            for (int i = 0; i < m_rows.size(); ++i)
                if (m_rows.at(i).page >= 0 && m_rows.at(i).box.contains(pos))
                    return i * kZoneStride;
            return -1;
        }
        for (int i = 0; i < m_src.count; ++i) {
            const QRectF c = cell(i);
            if (!c.adjusted(-kGap / 2, 0.0, kGap / 2, 30.0).contains(pos))
                continue;
            if (m_choosing)
                return i * kZoneStride;
            if (m_src.canAdd && ribbonRect(c).contains(pos))
                return i * kZoneStride + ZoneRibbon;
            if (m_src.canAdd && moreRect(c).contains(pos))
                return i * kZoneStride + ZoneMore;
            if (m_src.canAdd && labelRect(c).contains(pos))
                return i * kZoneStride + ZoneLabel;
            return i * kZoneStride + ZoneThumb;
        }
        return -1;
    }

    int itemAt(const QPointF& pos) const override {
        return hitCodeAt(pos);
    }

    void itemTapped(int code) override {
        if (code < 0)
            return;
        const int i = code / kZoneStride;
        const int zone = code % kZoneStride;
        if (m_index) {
            onPicked(m_rows.at(i).page);
            return;
        }
        if (m_choosing) {
            if (!m_chosen.remove(i))
                m_chosen.insert(i);
            update();
            onChosen();
            return;
        }
        if (zone == ZoneRibbon) {
            if (onMark)
                onMark(i);
            return;
        }
        if (zone == ZoneMore) {
            if (onMenu)
                onMenu(i, mapToGlobal(moreRect(cell(i)).translated(0.0, -offset()).center().toPoint()));
            return;
        }
        if (zone == ZoneLabel) {
            if (onTag)
                onTag(i);
            return;
        }
        onPicked(i);
    }

    void itemMenu(int code) override {
        if (code < 0 || m_choosing || !m_src.canAdd)
            return;
        const int i = code / kZoneStride;
        onMenu(m_index ? m_rows.at(i).page : i, m_pressAt);
    }

    void wheelEvent(QWheelEvent* e) override {
        if (m_lifted) {
            e->ignore(); // Evita que TouchInput cambie de Mode::Mouse a Mode::Scroll al arrastrar una hoja levantada
            return;
        }
        EditorScrollView::wheelEvent(e);
    }

    void mousePressEvent(QMouseEvent* e) override {
        m_pressAt = e->globalPosition().toPoint();
        m_pressPos = e->position();
        m_candPage = -1;
        if (e->button() == Qt::LeftButton && !m_index && !m_choosing && m_src.canAdd) {
            const int code = hitCodeAt(m_pressPos + QPointF(0.0, offset()));
            if (code >= 0 && (code % kZoneStride) == ZoneThumb) {
                m_candPage = code / kZoneStride;
                m_holdTimer.start();
            }
        }
        EditorScrollView::mousePressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        const QPointF pos = e->position();
        if (m_lifted) {
            m_dragPos = pos;
            if (!m_reordering && m_src.count > 1
                && std::hypot(pos.x() - m_pressPos.x(), pos.y() - m_pressPos.y()) > 4.0) {
                m_reordering = true;
                m_edgeScroll.start();
            }
            if (m_reordering)
                m_dropBefore = dropSlotAt(pos + QPointF(0.0, offset()));
            e->accept();
            update();
            return;
        }
        if (m_holdTimer.isActive()
            && std::hypot(pos.x() - m_pressPos.x(), pos.y() - m_pressPos.y()) > 8.0) {
            m_holdTimer.stop();
            m_candPage = -1;
        }
        EditorScrollView::mouseMoveEvent(e);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (m_lifted) {
            const bool moved = m_reordering;
            const int page = m_dragPage;
            const int target = m_dropBefore;
            cancelDrag();
            update();
            e->accept();
            // Soltar sin arrastrar nunca abre el menú: el menú es exclusivo del botón ⋯ (o clic derecho).
            if (moved && onMove && page >= 0 && target >= 0 && target != page && target != page + 1)
                onMove(page, target);
            return;
        }
        m_holdTimer.stop();
        m_candPage = -1;
        EditorScrollView::mouseReleaseEvent(e);
    }

    // La hoja llena el hueco, recortada si no tiene su forma.
    void paintThumb(QPainter& p, const QRectF& box, int i, qreal radius) {
        const PageData* page = m_src.page(i);
        if (!page)
            return;
        QPainterPath shape;
        shape.addRoundedRect(box, radius, radius);
        p.fillPath(shape, m_pal.fill1);
        const double ar = std::clamp(aspectOf(*page), 0.45, 2.4);
        const QSize px = (QSizeF(ar, 1.0).scaled(cell(0).size(), Qt::KeepAspectRatioByExpanding) * devicePixelRatioF()).toSize();
        const QByteArray key = pageContentKey(*page);
        if (const QPixmap* thumb = m_thumbs.get(key)) {
            const QSizeF part = box.size().scaled(thumb->size(), Qt::KeepAspectRatio);
            p.save();
            p.setClipPath(shape);
            p.drawPixmap(box, *thumb, QRectF(QPointF(thumb->width() - part.width(), thumb->height() - part.height()) * 0.5, part));
            p.restore();
        } else if (m_thumbs.idle() && !m_thumbs.pending(key)) {
            m_thumbs.render(key, *page, m_src.look, px, 0.0);
        }
        p.setPen(QPen(m_pal.sep, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(shape);
    }

    void paintDropIndicator(QPainter& p) {
        if (!m_reordering || m_dropBefore < 0 || m_dropBefore == m_dragPage || m_dropBefore == m_dragPage + 1)
            return;
        p.setRenderHint(QPainter::Antialiasing, true);
        if (cols() == 1) {
            const qreal y = m_dropBefore <= 0 ? cell(0).top() - 6.0
                          : m_dropBefore >= m_src.count ? cell(m_src.count - 1).bottom() + 34.0
                          : 0.5 * (cell(m_dropBefore - 1).bottom() + 30.0 + cell(m_dropBefore).top());
            const qreal x0 = kPadX + 4.0;
            const qreal x1 = x0 + cellW() - 8.0;
            p.setPen(QPen(m_pal.selectionBlue, 3.0, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(x0, y), QPointF(x1, y));
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.selectionBlue);
            p.drawEllipse(QPointF(x0, y), 4.5, 4.5);
            p.drawEllipse(QPointF(x1, y), 4.5, 4.5);
            return;
        }
        const int c = cols();
        const bool endOfRow = m_dropBefore == m_src.count || (m_dropBefore > 0 && m_dropBefore % c == 0);
        const QRectF ref = endOfRow ? cell(m_dropBefore - 1) : cell(m_dropBefore);
        const qreal x = endOfRow ? ref.right() + kGap * 0.5 : ref.left() - kGap * 0.5;
        p.setPen(QPen(m_pal.selectionBlue, 3.0, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x, ref.top()), QPointF(x, ref.bottom()));
    }

    void paintContent(QPainter& p, const QRectF& visible) override {
        if (m_index) {
            paintIndex(p, visible);
            return;
        }
        const int hoverItem = m_hover >= 0 ? m_hover / kZoneStride : -1;
        const int hoverZone = m_hover >= 0 ? m_hover % kZoneStride : -1;
        for (int i = 0; i < m_src.count; ++i) {
            QRectF c = cell(i);
            if (!c.adjusted(0.0, -8.0, 0.0, 36.0).intersects(visible))
                continue;
            const bool isDragged = m_lifted && i == m_dragPage;
            p.save();
            if (isDragged && m_reordering)
                p.setOpacity(0.26);
            else if (isDragged)
                c.translate(0.0, -3.0);
            paintThumb(p, c, i, 7.0);
            const PageData* page = m_src.page(i);
            const bool marked = page && page->marked;
            if (!m_choosing && m_src.canAdd && (marked || tabletUi() || hoverItem == i)) {
                paintRibbon(p, QPointF(c.right() - 20.0, c.top() - 1.0), marked,
                            m_dark ? QColor(255, 255, 255, 130) : QColor(15, 23, 42, 110));
            }
            const bool on = m_choosing ? m_chosen.contains(i) : (i == m_src.current || isDragged);
            if (on || hoverItem == i) {
                const qreal w = on ? 2.5 : 2.0;
                p.setPen(QPen(on ? m_pal.selectionBlue : m_pal.fill2, w));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(c.adjusted(-w / 2, -w / 2, w / 2, w / 2), 7.0 + w / 2, 7.0 + w / 2);
            }
            if (m_choosing && on) {
                const QRectF mark(c.right() - 25.0, c.bottom() - 25.0, 20.0, 20.0);
                p.setPen(QPen(Qt::white, 1.5));
                p.setBrush(m_pal.selectionBlue);
                p.drawEllipse(mark);
                paintUiIcon(&p, mark.adjusted(4.0, 4.0, -4.0, -4.0), QStringLiteral("check"), Qt::white);
                p.setBrush(Qt::NoBrush);
            }

            if (!m_choosing && m_src.canAdd) {
                const QRectF lRect = labelRect(c);
                const QRectF mRect = moreRect(c);
                const QString title = page ? page->title.trimmed() : QString();
                p.setFont(editorTabularFont(13.0, on ? QFont::DemiBold : QFont::Medium));
                p.setPen(on ? m_pal.selectionBlue : m_pal.text2);
                const QString num = QString::number(i + 1);
                const qreal numW = p.fontMetrics().horizontalAdvance(num);
                p.drawText(lRect, Qt::AlignLeft | Qt::AlignVCenter, num);
                if (!title.isEmpty()) {
                    const QRectF tRect = lRect.adjusted(numW + 4.0, 0.0, -2.0, 0.0);
                    p.setFont(editorFont(12.5, on ? QFont::DemiBold : QFont::Medium));
                    p.setPen(on ? m_pal.text : m_pal.text2);
                    p.drawText(tRect, Qt::AlignLeft | Qt::AlignVCenter,
                               p.fontMetrics().elidedText(QStringLiteral("· %1").arg(title), Qt::ElideRight, int(tRect.width())));
                } else if (tabletUi() && i == m_src.current) {
                    const QRectF tRect = lRect.adjusted(numW + 5.0, 0.0, -2.0, 0.0);
                    p.setFont(editorFont(12.0, QFont::Medium));
                    p.setPen(m_pal.text2);
                    p.drawText(tRect, Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("· + Etiqueta"));
                }
                if (hoverItem == i && hoverZone == ZoneMore) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(m_pal.fill2);
                    p.drawRoundedRect(mRect.adjusted(2.0, 2.0, -2.0, -2.0), 8.0, 8.0);
                }
                paintUiIcon(&p, QRectF(mRect.center() - QPointF(8.0, 8.0), QSizeF(16.0, 16.0)),
                            QStringLiteral("more"), m_pal.text2);
            } else {
                p.setFont(editorTabularFont(13.0, on ? QFont::DemiBold : QFont::Medium));
                p.setPen(on ? m_pal.selectionBlue : m_pal.text2);
                p.drawText(QRectF(c.left(), c.bottom() + 4.0, c.width(), 18.0), Qt::AlignCenter, QString::number(i + 1));
            }
            p.restore();
        }
        if (m_reordering && m_dragPage >= 0 && m_dragPage < m_src.count) {
            paintDropIndicator(p);
            const QRectF srcRect = cell(m_dragPage);
            QRectF ghost(QPointF(), srcRect.size());
            ghost.moveCenter(QPointF(srcRect.center().x(), m_dragPos.y() + offset()));
            if (cols() > 1)
                ghost.moveCenter(m_dragPos + QPointF(0.0, offset()));
            p.save();
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, m_dark ? 90 : 42));
            p.drawRoundedRect(ghost.translated(0.0, 5.0), 8.0, 8.0);
            p.setOpacity(0.92);
            paintThumb(p, ghost, m_dragPage, 7.0);
            p.setPen(QPen(m_pal.selectionBlue, 2.5));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(ghost.adjusted(-1.25, -1.25, 1.25, 1.25), 8.25, 8.25);
            p.restore();
        }
    }

    void paintIndex(QPainter& p, const QRectF& visible) {
        if (m_rows.isEmpty()) {
            p.setFont(editorFont(14.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(QRectF(14.0, 36.0, width() - 28.0, 96.0), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                       QStringLiteral("Toca ⋯ o «+ Etiqueta» en una página para añadir un tema o marcador y aparecerá aquí."));
            return;
        }
        const bool strip = tabletUi();
        const qreal thumbW = strip ? 48.0 : 58.0;
        const qreal thumbH = strip ? 32.0 : 34.0;
        const qreal textX = strip ? 62.0 : 76.0;
        const int hoverRow = m_hover >= 0 ? m_hover / kZoneStride : -1;
        for (int i = 0; i < m_rows.size(); ++i) {
            const Row& row = m_rows.at(i);
            const QRectF& r = row.box;
            if (!r.intersects(visible))
                continue;
            if (row.page < 0) {
                p.setFont(editorFont(13.0, QFont::DemiBold));
                p.setPen(m_pal.text2);
                p.drawText(r.adjusted(10.0, 12.0, 0.0, -4.0), Qt::AlignLeft | Qt::AlignVCenter, row.title);
                continue;
            }
            const bool on = m_src.current >= row.page && m_src.current <= row.last;
            if (on || i == hoverRow) {
                p.setPen(Qt::NoPen);
                p.setBrush(on ? m_pal.fill2 : m_pal.fill1);
                p.drawRoundedRect(r, 14.0, 14.0);
            }
            const QRectF thumbBox(6.0, r.center().y() - thumbH * 0.5, thumbW, thumbH);
            paintThumb(p, thumbBox, row.page, 6.0);
            if (row.marked)
                paintRibbon(p, QPointF(thumbBox.right() - 13.0, thumbBox.top() - 1.0), true, Qt::transparent);
            p.setFont(editorTabularFont(13.0, on ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text2);
            const QString number = QString::number(row.page + 1);
            p.drawText(r.adjusted(0.0, 0.0, -12.0, 0.0), Qt::AlignRight | Qt::AlignVCenter, number);
            const QRectF t = r.adjusted(textX, 0.0, -24.0 - p.fontMetrics().horizontalAdvance(number), 0.0);
            p.setFont(editorFont(14.0, on ? QFont::DemiBold : QFont::Medium));
            p.setPen(m_pal.text);
            p.drawText(t, Qt::AlignLeft | Qt::AlignVCenter, p.fontMetrics().elidedText(row.title, Qt::ElideRight, int(t.width())));
        }
    }

private:
    PageThumbs m_thumbs;
    Source m_src;
    QVector<Row> m_rows;
    double m_aspect = 1.4;
    int m_shown = -1; // la última que se dejó a la vista
    bool m_index = false;
    bool m_choosing = false;
    QSet<int> m_chosen;
    QPoint m_pressAt; // donde sale el menú
    QPointF m_pressPos;
    QPointF m_dragPos;
    QTimer m_holdTimer;
    QTimer m_edgeScroll;
    int m_candPage = -1;
    int m_dragPage = -1;
    int m_dropBefore = -1;
    bool m_lifted = false;
    bool m_reordering = false;
};

EditorPagesPopover::EditorPagesPopover(QWidget* parent)
    : EditorGlassCard(parent), m_strip(tabletUi()) {
    if (m_strip) {
        setProperty("edgeStrip", true);
        setCornerRadius(0.0);
    }
    m_list = new List(this);
    m_list->onPicked = [this](int page) { emit picked(page); };
    m_list->onMenu = [this](int page, const QPoint& at) { emit menuRequested(page, at); };
    m_list->onMove = [this](int from, int before) { emit moveRequested(from, before); };
    m_list->onMark = [this](int page) { emit markToggled(page); };
    m_list->onTag = [this](int page) { editTag(page); };
    m_list->onChosen = [this] { showChosen(); };
    m_seg = new EditorSegControl(this);
    m_seg->setFixedHeight(m_strip ? 38 : 40);
    m_seg->setOptions({QStringLiteral("Páginas"), QStringLiteral("Índice")});
    connect(m_seg, &EditorSegControl::currentIndexChanged, this, [this](int i) {
        if (i == 1 && m_cancel->isVisible())
            showFoot(Foot::Go); // se elige sobre las miniaturas
        m_list->showIndex(i == 1);
    });
    const auto round = [this](const QString& icon, const QString& tip, auto fn) {
        auto* button = new EditorIconButton(icon, QStringLiteral("ui"), this);
        button->setFixedSize(40, 40);
        button->setIconSizePx(19.0);
        button->setRound(true);
        button->setToolTip(tip);
        connect(button, &EditorIconButton::clicked, this, fn);
        return button;
    };
    m_expandBtn = round(QStringLiteral("expand"), {}, [this] {
        if (m_canExpand)
            emit expandRequested();
        else
            emit otherDocumentRequested();
    });
    m_edit = new EditorSearchField(QStringLiteral("Ir a la página"), this);
    m_edit->setFixedHeight(40);
    m_edit->setLook(16.0, 0.0, 20);
    m_edit->setValidator(new QIntValidator(1, 99999, m_edit));
    connect(m_edit, &QLineEdit::returnPressed, this, &EditorPagesPopover::jump);
    m_trash = round(QStringLiteral("trash"), tr("Eliminar páginas"), [this] { choosePages(-1); });
    m_add = round(QStringLiteral("plus"), tr("Agregar páginas"), [this] { showFoot(Foot::Add); });

    m_back = round(QStringLiteral("x"), tr("Cancelar"), [this] { showFoot(Foot::Go); });
    m_number = new EditorLineEdit(this);
    m_number->setFixedHeight(40);
    m_number->setAlignment(Qt::AlignCenter);
    m_number->setFont(editorTabularFont(16.0, QFont::DemiBold));
    m_number->setValidator(new QIntValidator(1, 100, m_number)); // el tope de insertBlankPages
    connect(m_number, &QLineEdit::textChanged, this, &EditorPagesPopover::showCount);
    // Sobre los extremos del campo.
    m_less = round(QStringLiteral("minus"), {}, [this] { stepCount(-1); });
    m_more = round(QStringLiteral("plus"), {}, [this] { stepCount(1); });
    m_addBtn = new EditorPillButton(tr("Agregar"), true, this);
    const auto add = [this] {
        if (!m_number->hasAcceptableInput())
            return;
        emit addRequested(m_number->text().toInt());
        if (m_strip)
            showFoot(Foot::Go);
    };
    connect(m_number, &QLineEdit::returnPressed, this, add);
    connect(m_addBtn, &EditorPillButton::clicked, this, add);

    m_tagEdit = new EditorLineEdit(this);
    m_tagEdit->setFixedHeight(40);
    m_tagEdit->setPlaceholderText(tr("Etiqueta o tema"));
    m_tagEdit->setFont(editorFont(14.5, QFont::Medium));
    m_tagSave = new EditorPillButton(tr("Guardar"), true, this);
    const auto saveTag = [this] {
        if (m_taggingPage >= 0)
            emit renameRequested(m_taggingPage, m_tagEdit->text().trimmed());
        m_taggingPage = -1;
        showFoot(Foot::Go);
    };
    connect(m_tagEdit, &QLineEdit::returnPressed, this, saveTag);
    connect(m_tagSave, &EditorPillButton::clicked, this, saveTag);

    m_cancel = new EditorPillButton(tr("Cancelar"), false, this);
    connect(m_cancel, &EditorPillButton::clicked, this, [this] { showFoot(Foot::Go); });
    m_delete = new EditorPillButton({}, false, this);
    m_delete->setDanger(true);
    connect(m_delete, &EditorPillButton::clicked, this, [this] { emit deleteRequested(m_list->chosen()); });
    hide();
}

void EditorPagesPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_list->applyEditorTheme(dark);
    m_seg->applyEditorTheme(dark);
    m_edit->applySearchTheme(dark);
    m_number->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 20px;"
                                           " padding: 0 40px; selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }")
                                .arg(m_pal.fill1.name(QColor::HexArgb), m_pal.text.name()));
    m_tagEdit->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 20px;"
                                            " padding: 0 14px; selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }")
                                 .arg(m_pal.fill1.name(QColor::HexArgb), m_pal.text.name()));
    for (EditorIconButton* button : {m_expandBtn, m_trash, m_add, m_back, m_less, m_more})
        button->applyEditorTheme(dark);
    for (EditorPillButton* button : {m_addBtn, m_tagSave, m_cancel, m_delete})
        button->applyEditorTheme(dark);
}

void EditorPagesPopover::load(Source source, int maxHeight, bool keep) {
    m_count = source.count;
    m_canExpand = source.canExpand;
    m_canAdd = source.canAdd;
    if (m_strip) {
        loadStrip(std::move(source), maxHeight, keep);
        return;
    }
    const bool button = m_canExpand || source.canChangeDocument;
    m_expandBtn->setIcon(m_canExpand ? QStringLiteral("expand") : QStringLiteral("docs"));
    m_expandBtn->setToolTip(m_canExpand ? tr("Ver en grande") : tr("Ver otro documento"));
    constexpr int w = 344 - 20, x = 10;
    m_list->resize(w, m_list->height());
    m_list->load(std::move(source));
    const int most = std::min({400, (parentWidget() ? parentWidget()->height() : 900) / 2, maxHeight - 116});
    const int listH = std::max(132, std::min(most, int(std::ceil(m_list->pagesHeight())))); // con pocas hojas, ni un hueco de más
    setFixedSize(w + 2 * x, listH + 116);
    m_seg->setGeometry(x, x, button ? w - 48 : w, 40);
    m_expandBtn->setVisible(button);
    m_expandBtn->move(x + w - 40, x);
    m_list->setGeometry(x, x + 46, w, listH);

    const int y = height() - x - 40;
    m_edit->setGeometry(x, y, m_canAdd ? w - (m_count > 1 ? 96 : 48) : w, 40);
    m_trash->move(x + w - 88, y);
    m_add->move(x + w - 40, y);
    m_back->move(x, y);
    m_number->setGeometry(x + 48, y, 148, 40);
    m_less->move(m_number->x(), y);
    m_more->move(m_number->x() + 108, y);
    m_addBtn->setGeometry(x + 204, y, w - 204, 40);
    m_tagEdit->setGeometry(x + 48, y, w - 156, 40);
    m_tagSave->setGeometry(x + w - 100, y, 100, 40);
    m_cancel->setGeometry(x, y, 112, 40);
    m_edit->clear();
    showFoot(Foot::Go);
    m_list->showIndex(m_seg->currentIndex() == 1, keep);
}

// Tableta: barra lateral derecha estilo iPadOS con Páginas / Índice, expandir, agregar varias, etiquetas y arrastre puro.
void EditorPagesPopover::loadStrip(Source source, int height, bool keep) {
    constexpr int w = 260, x = 10, foot = 56;
    const bool showExpand = m_canExpand || source.canChangeDocument;
    setFixedSize(w, height);
    m_expandBtn->setIcon(m_canExpand ? QStringLiteral("expand") : QStringLiteral("docs"));
    m_expandBtn->setToolTip(m_canExpand ? tr("Ver en grande") : tr("Ver otro documento"));
    m_seg->setGeometry(x, 8, showExpand ? w - 2 * x - 46 : w - 2 * x, 38);
    m_seg->show();
    m_expandBtn->setVisible(showExpand);
    m_expandBtn->move(w - x - 40, 7);
    m_list->setGeometry(x, 54, w - 2 * x, std::max(80, height - 54 - foot));
    m_list->load(std::move(source));
    showFoot(Foot::Go);
    m_list->showIndex(m_seg->currentIndex() == 1, keep);
}

void EditorPagesPopover::choosePages(int first) {
    if (m_seg->currentIndex() != 0) { // se elige sobre las miniaturas
        m_seg->setCurrentIndex(0);
        m_list->showIndex(false);
    }
    showFoot(Foot::Delete);
    m_list->setChoosing(true, first);
    showChosen();
}

void EditorPagesPopover::editTag(int page) {
    if (page < 0 || page >= m_count)
        return;
    m_taggingPage = page;
    m_tagEdit->setText(m_list->pageTitle(page));
    showFoot(Foot::Tag);
    m_tagEdit->setFocus();
    m_tagEdit->selectAll();
}

void EditorPagesPopover::showFoot(Foot foot) {
    const bool go = foot == Foot::Go, add = foot == Foot::Add, remove = foot == Foot::Delete, tag = foot == Foot::Tag;
    m_list->setChoosing(false);
    m_edit->setVisible(go && !m_strip);
    if (m_strip) {
        const int x = 10;
        const int footH = (add || remove || tag) ? 104 : 56;
        m_list->setGeometry(x, 54, width() - 2 * x, std::max(80, height() - 54 - footH));
        if (m_count > 1) {
            m_trash->move(width() / 2 - 50, height() - 48);
            m_add->move(width() / 2 + 10, height() - 48);
        } else {
            m_add->move((width() - 40) / 2, height() - 48);
        }
        const int row1Y = height() - 96;
        const int row2Y = height() - 48;
        m_back->move(x, row1Y);
        m_number->setGeometry(x + 48, row1Y, width() - 2 * x - 48, 40);
        m_less->move(m_number->x(), row1Y);
        m_more->move(m_number->geometry().right() - 39, row1Y);
        m_addBtn->setGeometry(x, row2Y, width() - 2 * x, 40);
        m_tagEdit->setGeometry(x + 48, row1Y, width() - 2 * x - 48, 40);
        m_tagSave->setGeometry(x, row2Y, width() - 2 * x, 40);
        m_delete->setGeometry(x, row1Y, width() - 2 * x, 40);
        m_cancel->setGeometry(x, row2Y, width() - 2 * x, 40);
    }
    m_trash->setVisible(go && m_canAdd && m_count > 1); // la única página no se elimina
    m_add->setVisible(go && m_canAdd);
    m_back->setVisible(add || tag);
    for (QWidget* w : {static_cast<QWidget*>(m_number), static_cast<QWidget*>(m_less),
                       static_cast<QWidget*>(m_more), static_cast<QWidget*>(m_addBtn)})
        w->setVisible(add);
    m_tagEdit->setVisible(tag);
    m_tagSave->setVisible(tag);
    m_cancel->setVisible(remove);
    m_delete->setVisible(remove);
    if (add) {
        m_number->setText(QStringLiteral("1"));
        m_less->raise();
        m_more->raise();
        if (!tabletUi()) // en la tableta taparía todo con el teclado: sale al tocar el número
            m_number->setFocus();
        m_number->selectAll(); // escribir otro número lo cambia
        showCount();
    }
}

void EditorPagesPopover::stepCount(int by) {
    m_number->setText(QString::number(std::clamp(m_number->text().toInt() + by, 1, 100)));
}

void EditorPagesPopover::showCount() {
    const bool valid = m_number->hasAcceptableInput();
    m_addBtn->setActive(valid);
    if (m_strip) {
        const int n = valid ? m_number->text().toInt() : 0;
        m_addBtn->setText(n <= 0 ? tr("Agregar") : n == 1 ? tr("Agregar 1 página") : tr("Agregar %1 páginas").arg(n));
        m_addBtn->setGeometry(10, height() - 48, width() - 20, 40);
    }
}

void EditorPagesPopover::showChosen() {
    const int n = int(m_list->chosen().size());
    m_delete->setActive(n > 0 && n < m_count);
    m_delete->setText(n == 0 ? tr("Elige páginas") : n >= m_count ? tr("Deja al menos una")
                      : n == 1 ? tr("Eliminar página") : tr("Eliminar %1 páginas").arg(n));
    if (m_strip) {
        m_delete->setText(n == 0 || n >= m_count ? tr("Eliminar") : tr("Eliminar %1").arg(n));
        m_delete->setGeometry(10, height() - 96, width() - 20, 40);
        return;
    }
    m_delete->setGeometry(m_cancel->geometry().right() + 9, m_cancel->y(), width() - m_cancel->geometry().right() - 19, 40);
}

void EditorPagesPopover::jump() {
    const int page = m_edit->text().toInt();
    if (page >= 1 && page <= m_count)
        emit picked(page - 1);
    else
        m_edit->selectAll();
}

void EditorPagesPopover::hideEvent(QHideEvent* event) {
    EditorGlassCard::hideEvent(event);
    m_list->release();
}

} // namespace finily
