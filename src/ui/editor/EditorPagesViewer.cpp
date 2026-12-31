#include "ui/editor/EditorPagesViewer.h"

#include "core/Utils.h"
#include "ui/Motion.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorPageOps.h"
#include "ui/editor/EditorPageThumbs.h"
#include "ui/editor/EditorSheet.h"
#include "ui/home/HomeTheme.h"

#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointingDevice>
#include <QTabletEvent>
#include <QTimer>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {
constexpr int kHeaderH = 72;
constexpr int kNarrowHeaderH = 124; // en dos filas
constexpr int kPadX = 28;
constexpr int kGapX = 22;
constexpr int kGapY = 26;
constexpr int kPieH = 38;     // número, nombre y ⋯ bajo la hoja
constexpr int kTopicH = 41;   // nombre del tema en Índice
constexpr int kNavW = 262;
constexpr int kNavAir = 14;   // aire alrededor de la lista de temas al desplazarla
constexpr qreal kRadius = 10.0;
const QColor kRibbon("#FF3B30");

QPainterPath ribbonPath(const QPointF& at) {
    QPainterPath path;
    path.moveTo(at + QPointF(4.0, 0.0));
    path.lineTo(at + QPointF(22.0, 0.0));
    path.lineTo(at + QPointF(22.0, 27.0));
    path.lineTo(at + QPointF(13.0, 21.0));
    path.lineTo(at + QPointF(4.0, 27.0));
    path.closeSubpath();
    return path;
}

QString pagesText(int n, const QString& singular, const QString& plural) {
    return n == 1 ? singular : QStringLiteral("%1 %2").arg(n).arg(plural);
}

struct TopicEntry {
    QString title;
    int page = 0; // donde empieza
    int count = 0;
};
} // namespace

// ---------------- Lista de temas ----------------

class TopicsNav : public EditorScrollView {
public:
    explicit TopicsNav(QWidget* parent) : EditorScrollView(parent) { m_showBar = false; }

    std::function<void(int)> onPicked;

    void setTopics(const QVector<TopicEntry>& topics) {
        m_topics = topics;
        setContentHeight(2.0 * kNavAir + topics.size() * kRow - 1.0);
        update();
    }
    void setCurrent(int i) {
        if (i == m_current)
            return;
        m_current = i;
        const QRectF r = row(i);
        if (r.top() < offset() + kNavAir || r.bottom() > offset() + height() - kNavAir)
            scrollTo(r.center().y() - height() * 0.5, false);
        update();
    }

protected:
    static constexpr qreal kRow = 41.0;
    QRectF row(int i) const { return {qreal(kNavAir), kNavAir + i * kRow, qreal(kNavW), kRow - 1.0}; }

    void paintContent(QPainter& p, const QRectF& visible) override {
        for (int i = 0; i < m_topics.size(); ++i) {
            const TopicEntry& t = m_topics.at(i);
            const QRectF r = row(i);
            if (!r.adjusted(0.0, -kNavAir, 0.0, kNavAir).intersects(visible))
                continue;
            const bool on = i == m_current;
            p.setPen(Qt::NoPen);
            if (on || i == m_hover) {
                p.setBrush(on ? m_pal.fill2 : m_pal.fill1);
                p.drawRoundedRect(r, 12.0, 12.0);
            }
            const int weight = on ? QFont::DemiBold : QFont::Medium;
            const QString pages = t.count > 1 ? QStringLiteral("%1 a %2").arg(t.page + 1).arg(t.page + t.count)
                                              : QString::number(t.page + 1);
            p.setPen(on ? m_pal.text : m_pal.text2);
            p.setFont(editorTabularFont(13.0, weight));
            p.drawText(r.adjusted(0.0, 0.0, -13.0, 0.0), Qt::AlignRight | Qt::AlignVCenter, pages);
            const QRectF name = r.adjusted(13.0, 0.0, -23.0 - p.fontMetrics().horizontalAdvance(pages), 0.0);
            p.setFont(editorFont(15.0, weight));
            p.drawText(name, Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(t.title, Qt::ElideRight, int(name.width())));
        }
    }
    int itemAt(const QPointF& pos) const override {
        for (int i = 0; i < m_topics.size(); ++i)
            if (row(i).contains(pos))
                return i;
        return -1;
    }
    void itemTapped(int i) override { onPicked(i); }

private:
    QVector<TopicEntry> m_topics;
    int m_current = -1;
};

// ---------------- Cuadrícula ----------------

class PagesGrid : public EditorScrollView {
public:
    enum Filter { All = 0, Marked = 1, Index = 2 };

    PagesGrid(CanvasWidget* canvas, QWidget* parent)
        : EditorScrollView(parent),
          m_canvas(canvas),
          m_thumbs(this) {
        setAttribute(Qt::WA_OpaquePaintEvent); // lo de debajo (el lienzo) no se repinta con cada cuadro
        connect(&m_thumbs, &PageThumbs::ready, this, [this] { update(); });
        m_anim.setDuration(tokens::motion::Travel);
        m_anim.setEasingCurve(tokens::motion::glide());
        m_anim.setStartValue(0.0);
        m_anim.setEndValue(1.0);
        connect(&m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            m_t = v.toReal();
            update();
        });
        m_liftAnim.setDuration(tokens::motion::Slide);
        m_liftAnim.setEasingCurve(tokens::motion::easeOut());
        m_liftAnim.setStartValue(0.0);
        m_liftAnim.setEndValue(1.0);
        connect(&m_liftAnim, &QVariantAnimation::valueChanged, this, qOverload<>(&QWidget::update));
        m_edgeScroll.setInterval(16);
        connect(&m_edgeScroll, &QTimer::timeout, this, [this] {
            const qreal y = m_pointer.y();
            const qreal step = y < 50.0 ? (y - 50.0) * 0.25 : (y > height() - 70.0 ? (y - height() + 70.0) * 0.25 : 0.0);
            if (std::abs(step) < 0.5)
                return;
            scrollTo(offset() + std::clamp(step, -18.0, 18.0), false);
            updateDrag(m_pointer);
        });
        setProperty("longPressMenu", true);
        m_longPress.setSingleShot(true);
        m_longPress.setInterval(400);
        connect(&m_longPress, &QTimer::timeout, this, [this] {
            if (m_cand >= 0 && !m_dragging && !m_fingerScroll)
                beginDrag();
        });
    }

    std::function<void(int page)> onOpen;
    std::function<void(int page)> onMark;
    std::function<void(int page, const QRect& box)> onMenu;
    std::function<void(int page)> onName; // tocar el nombre de una página o de un tema
    std::function<void()> onSelection;
    std::function<void(const QVector<int>& pages, int destination)> onMove;

    int filter() const { return m_filter; }
    bool selecting() const { return m_selecting; }
    const QSet<int>& selection() const { return m_sel; }
    int memoryKb() const { return m_thumbs.usedKb(); }

    void setFilter(int filter) {
        if (filter == m_filter)
            return;
        m_filter = filter;
        scrollTo(0.0, false);
        reload(true);
    }
    void setQuery(const QString& query) {
        const QString key = editorSearchKey(query.trimmed());
        if (key == m_query)
            return;
        m_query = key;
        reload(true);
        scrollTo(0.0, false);
    }
    QVector<TopicEntry> topics() const {
        QVector<TopicEntry> out;
        for (const Section& s : m_sections)
            out.append({s.title, s.page, s.count});
        return out;
    }
    void showTopic(int i) { scrollTo(m_sections.at(i).box.top() - 4.0, true); }
    int topicInView() const {
        int on = 0;
        for (int i = 0; i < m_sections.size(); ++i)
            if (m_sections.at(i).box.top() <= offset() + 90.0)
                on = i;
        return on;
    }
    void setSelecting(bool on, const QSet<int>& pages = {}) {
        m_selecting = on;
        m_sel = pages;
        update();
    }
    void setSelection(const QSet<int>& pages) {
        m_sel = pages;
        update();
    }
    void release() {
        cancelDrag();
        m_thumbs.clear();
        m_items.clear();
    }

    // Relee las páginas. Cada una se busca por su contenido en la lista anterior para que viaje desde donde estaba.
    void reload(bool animate) {
        if (!m_canvas)
            return;
        cancelDrag();
        QHash<QByteArray, QVector<QRectF>> before;
        if (animate)
            for (const Item& it : std::as_const(m_items))
                before[it.key].append(current(it));
        m_look = pageLookOf(*m_canvas);
        m_items.clear();
        const int count = m_canvas->pageCount();
        m_titles.clear();
        for (int i = 0; i < count; ++i)
            m_titles.append(m_canvas->pageTitle(i));
        QVector<PageBookmark> pdf;
        const auto marks = m_canvas->pdfBookmarks();
        for (const auto& b : marks)
            pdf.append({b.page, b.level, b.title});
        m_topics = pageTopics(m_titles, pdf);
        const auto found = [this](const QString& name) { return editorSearchKey(name).contains(m_query); };
        bool topicFound = found(kNoTopic); // la búsqueda del Índice es por temas
        QHash<int, int> shapes; // proporción (en veinteavos) -> páginas
        for (int i = 0; i < count; ++i) {
            const double ar = pageAspect(*m_canvas, i);
            ++shapes[int(std::lround(ar * 20.0))];
            if (const auto topic = m_topics.topic.constFind(i); topic != m_topics.topic.cend())
                topicFound = found(*topic);
            if (m_filter == Index ? !topicFound
                                  : (m_filter == Marked && !m_canvas->pageMarked(i))
                                        || (!m_query.isEmpty() && !found(nameOf(i)) && m_query != QString::number(i + 1)))
                continue;
            Item it;
            it.page = i;
            it.key = pageContentKey(*m_canvas->pageDataAt(i));
            it.ar = ar;
            m_items.append(it);
        }
        int best = 0;
        for (auto it = shapes.cbegin(); it != shapes.cend(); ++it) {
            if (it.value() > best) {
                best = it.value();
                m_ar = std::clamp(it.key() / 20.0, 0.6, 2.0);
            }
        }
        m_sel.removeIf([count](int p) { return p >= count; });
        layoutItems(false);
        if (!animate)
            return;
        for (Item& it : m_items) {
            QVector<QRectF>& list = before[it.key];
            if (!list.isEmpty())
                it.from = list.takeFirst();
        }
        m_anim.stop();
        m_t = 0.0;
        m_anim.start();
    }

    void showPage(int page, bool animate) {
        for (const Item& it : std::as_const(m_items))
            if (it.page == page)
                scrollTo(it.to.center().y() - height() * 0.5, animate);
    }
    QRectF pageBox(int page) const {
        for (const Item& it : m_items)
            if (it.page == page)
                return it.to;
        return {};
    }
    QRectF labelBox(int page) const { return nameRect(pageBox(page), page); }
    int shownPages() const { return int(m_items.size()); }
    bool thumbsReady() const { return m_missing == 0; }
    QPointF viewPoint(int page) const { return pageBox(page).center() - QPointF(0.0, offset()); }

protected:
    void resizeEvent(QResizeEvent* e) override {
        EditorScrollView::resizeEvent(e);
        layoutItems(false);
    }

    void paintContent(QPainter& p, const QRectF& visible) override {
        p.fillRect(visible, m_pal.bg);
        const int cur = m_canvas ? m_canvas->currentPageIndex() : -1;
        // La hoja bajo el lápiz se levanta un poco.
        if (const int over = m_hover >= 0 && m_hover < kTopic && !m_dragging ? m_items.at(m_hover / kZones).page : -1;
            over != m_liftPage) {
            m_sinkPage = std::exchange(m_liftPage, over);
            m_liftAnim.stop();
            m_liftAnim.start();
        }
        for (int s = 0; s < m_sections.size(); ++s)
            paintTopic(p, s, visible);
        m_missing = 0;
        const QRectF near = visible.adjusted(-40.0, -40.0, 40.0, 40.0);
        for (int i = 0; i < m_items.size(); ++i) {
            const Item& it = m_items.at(i);
            if (m_dragging && it.page == m_dragPage)
                continue;
            if (near.intersects(current(it).adjusted(-4.0, -8.0, 4.0, kPieH)))
                paintPage(p, i, current(it), it.page == cur, false);
        }
        if (m_items.isEmpty())
            paintEmpty(p);
        if (m_dragging) {
            for (int i = 0; i < m_items.size(); ++i)
                if (m_items.at(i).page == m_dragPage)
                    paintPage(p, i, current(m_items.at(i)), m_dragPage == cur, true);
        }
        pump();
    }

    int itemAt(const QPointF& pos) const override {
        for (int i = 0; i < m_items.size(); ++i) {
            const QRectF r = m_items.at(i).to;
            const QRectF pie = pieRect(r);
            if (!(r | pie).adjusted(-6.0, -8.0, 6.0, 0.0).contains(pos))
                continue;
            if (m_selecting)
                return i * kZones;
            if (QRectF(r.right() - 42.0, r.top() - 8.0, 44.0, 48.0).contains(pos))
                return i * kZones + 1;
            if (moreRect(r).adjusted(-5.0, -5.0, 5.0, 5.0).contains(pos))
                return i * kZones + 2;
            if (nameRect(r, m_items.at(i).page).contains(pos))
                return i * kZones + 3;
            return i * kZones;
        }
        for (int s = 0; s < m_sections.size(); ++s)
            if (m_sections.at(s).named && m_sections.at(s).box.contains(pos))
                return kTopic + s;
        return -1;
    }

    void itemTapped(int code) override {
        if (code >= kTopic) {
            onName(m_sections.at(code - kTopic).page);
            return;
        }
        const int page = m_items.at(code / kZones).page;
        if (m_selecting) {
            if (!m_sel.remove(page))
                m_sel.insert(page);
            update();
            onSelection();
            return;
        }
        switch (code % kZones) {
        case 1: onMark(page); break;
        case 2: itemMenu(code); break;
        case 3: onName(page); break;
        default: onOpen(page); break;
        }
    }

    void itemMenu(int code) override {
        if (code < 0 || code >= kTopic || m_selecting)
            return;
        const Item& it = m_items.at(code / kZones);
        onMenu(it.page, moreRect(it.to).translated(0.0, -offset()).toRect());
    }

    void mousePressEvent(QMouseEvent* e) override {
        m_cand = -1;
        m_bar = false;
        m_down = true;
        if (e->button() == Qt::LeftButton && contentHeight() > height() && e->position().x() > width() - 20.0) {
            m_bar = true;
            dragBar(e->position().y());
            return;
        }
        const int code = itemAt(e->position() + QPointF(0.0, offset()));
        const bool onPage = code >= 0 && code < kTopic && code % kZones == 0;
        if (e->button() != Qt::LeftButton || !onPage) {
            EditorScrollView::mousePressEvent(e);
            return;
        }
        scrollTo(offset(), false); // detiene el desplazamiento en marcha
        m_cand = code;
        m_press = m_pointer = e->position();
        m_pressOffset = offset();
        m_finger = e->pointerType() == QPointingDevice::PointerType::Finger;
        m_fingerScroll = false;
        if (m_finger)
            m_longPress.start();
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (m_bar) {
            dragBar(e->position().y());
            return;
        }
        if (m_cand < 0) {
            EditorScrollView::mouseMoveEvent(e);
            return;
        }
        const QPointF pos = e->position();
        if (!m_dragging && !m_fingerScroll
            && std::hypot(pos.x() - m_press.x(), pos.y() - m_press.y()) > 7.0) {
            // El lápiz y el ratón mueven la hoja; el dedo desplaza la lista (y la levanta si espera).
            m_longPress.stop();
            if (m_finger || m_filter != All || !m_query.isEmpty())
                m_fingerScroll = true;
            else
                beginDrag();
        }
        if (m_fingerScroll) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            m_velocity = m_velocity * 0.6 + 0.4 * (m_pointer.y() - pos.y()) / std::max<qint64>(1, now - m_lastMs);
            m_lastMs = now;
            scrollTo(m_pressOffset + m_press.y() - pos.y(), false);
        }
        m_pointer = pos;
        if (m_dragging)
            updateDrag(pos);
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        // Sin haber apretado aquí (el toque cerró un menú) soltar no abre nada.
        if (!std::exchange(m_down, false) || std::exchange(m_bar, false))
            return;
        if (m_cand < 0) {
            EditorScrollView::mouseReleaseEvent(e);
            return;
        }
        m_longPress.stop();
        const int code = std::exchange(m_cand, -1);
        if (m_dragging) {
            drop();
            return;
        }
        if (std::exchange(m_fingerScroll, false)) {
            if (QDateTime::currentMSecsSinceEpoch() - m_lastMs < 80 && std::abs(m_velocity) > 0.15)
                scrollTo(offset() + std::clamp(m_velocity, -4.0, 4.0) * 220.0, true);
            m_velocity = 0.0;
            return;
        }
        const int at = itemAt(e->position() + QPointF(0.0, offset()));
        if (at >= 0 && at / kZones == code / kZones)
            itemTapped(code);
    }

private:
    struct Item {
        int page = 0;
        QByteArray key;
        double ar = 1.0;
        QRectF to;   // hoja, sin el número
        QRectF from;
    };
    struct Section {
        QString title;
        bool named = true; // falso: páginas que aún no tienen tema
        int page = 0;  // donde empieza
        int count = 0;
        QRectF box;
    };
    static constexpr int kZones = 4; // hoja, cinta, ⋯ y nombre
    static constexpr int kTopic = 1 << 24;
    inline static const QString kNoTopic = QStringLiteral("Inicio");

    QString nameOf(int page) const {
        const QString title = m_titles.value(page);
        return title.isEmpty() ? m_topics.topic.value(page, m_topics.sub.value(page)) : title;
    }
    // Línea de debajo de la hoja, siempre del ancho de la columna.
    QRectF pieRect(const QRectF& page) const {
        return QRectF(page.center().x() - m_cellW * 0.5, page.bottom() + 8.0, m_cellW, 30.0);
    }
    QRectF moreRect(const QRectF& page) const {
        const QRectF pie = pieRect(page);
        return QRectF(pie.right() - 26.0, pie.top() + 2.0, 26.0, 26.0);
    }
    QRectF nameRect(const QRectF& box, int page) const {
        const qreal number = QFontMetricsF(editorTabularFont(14.0, QFont::DemiBold)).horizontalAdvance(QString::number(page + 1));
        return pieRect(box).adjusted(std::ceil(number) + 8.0, 0.0, -34.0, 0.0);
    }

    QRectF current(const Item& it) const {
        if (m_dragging && it.page == m_dragPage)
            return QRectF(m_pointer + QPointF(0.0, offset()) - m_grab, it.to.size());
        if (m_t >= 1.0 || it.from == it.to)
            return it.to;
        const auto mix = [this](qreal a, qreal b) { return a + (b - a) * m_t; };
        return QRectF(mix(it.from.x(), it.to.x()), mix(it.from.y(), it.to.y()),
                      mix(it.from.width(), it.to.width()), mix(it.from.height(), it.to.height()));
    }

    void layoutItems(bool animate) {
        if (animate) {
            for (Item& it : m_items)
                it.from = current(it);
        }
        const int inner = std::max(80, width() - 2 * kPadX);
        // Hojas anchas o altas, y algo más pequeñas en el Índice.
        const int wanted = m_ar > 1.0 ? (m_filter == Index ? 190 : 230) : (m_filter == Index ? 130 : 165);
        const int cols = std::max(1, (inner + kGapX) / (wanted + kGapX));
        m_cellW = (inner - (cols - 1) * kGapX) / cols;
        const int artH = int(std::lround(m_cellW / m_ar));
        const int row = artH + kPieH + kGapY;
        qreal y = 10.0;
        int col = 0;
        const auto place = [&](double ar) {
            QSizeF size(m_cellW, artH);
            if (std::abs(ar - m_ar) > 0.05)
                size = QSizeF(ar, 1.0).scaled(size, Qt::KeepAspectRatio);
            const QRectF cell(kPadX + col * (m_cellW + kGapX), y, m_cellW, artH);
            const QRectF r(std::round(cell.center().x() - size.width() * 0.5),
                           std::round(cell.bottom() - size.height()), std::round(size.width()),
                           std::round(size.height()));
            if (++col == cols) {
                col = 0;
                y += row;
            }
            return r;
        };
        m_sections.clear();
        for (int i = 0; i < m_items.size(); ++i) {
            Item& it = m_items[i];
            if (m_filter == Index && (i == 0 || m_topics.topic.contains(it.page))) {
                if (col > 0) {
                    col = 0;
                    y += row;
                }
                if (i > 0)
                    y += 8.0;
                const bool named = m_topics.topic.contains(it.page);
                m_sections.append({named ? m_topics.topic.value(it.page) : kNoTopic, named, it.page, 0,
                                   QRectF(kPadX, y, inner, 28.0)});
                y += kTopicH;
            }
            if (!m_sections.isEmpty())
                ++m_sections.last().count;
            it.to = place(it.ar);
        }
        if (!animate) {
            m_anim.stop();
            m_t = 1.0;
        } else {
            m_anim.stop();
            m_t = 0.0;
            m_anim.start();
        }
        // Memoria: lo que cabe en dos pantallas, con un mínimo para no redibujar al desplazar un poco.
        const qreal dpr = devicePixelRatioF();
        m_thumbs.setBudgetKb(std::max(16 * 1024, int(2.5 * width() * height() * dpr * dpr * 4.0 / 1024.0)));
        setContentHeight(y + (col > 0 ? row : 0) - kGapY + 110.0);
        update();
    }

    QSize wantedPx(const Item& it) const {
        const qreal dpr = devicePixelRatioF();
        return QSize(std::max(16, int(std::lround(it.to.width() * dpr))),
                     std::max(16, int(std::lround(it.to.height() * dpr))));
    }

    void pump() {
        if (!m_canvas)
            return;
        // Primero lo que se ve; después, media pantalla por arriba y por abajo.
        const QRectF shown(0.0, offset(), width(), height());
        for (const QRectF& zone : {shown, shown.adjusted(0.0, -height() * 0.5, 0.0, height() * 0.5)})
            renderMissing(zone);
    }

    void renderMissing(const QRectF& zone) {
        for (const Item& it : std::as_const(m_items)) {
            if (!m_thumbs.idle())
                return;
            if (!it.to.intersects(zone))
                continue;
            const QSize px = wantedPx(it);
            const QPixmap* have = m_thumbs.get(it.key);
            if ((have && std::abs(have->width() - px.width()) <= 2) || m_thumbs.pending(it.key))
                continue;
            if (const PageData* data = m_canvas->pageDataAt(it.page))
                m_thumbs.render(it.key, *data, m_look, px, kRadius * devicePixelRatioF());
        }
    }

    void paintPage(QPainter& p, int i, QRectF r, bool active, bool lifted) {
        const Item& it = m_items.at(i);
        const bool chosen = m_selecting && m_sel.contains(it.page);
        const QRectF base = r;
        const bool follows = m_dragging && !lifted && m_group.contains(it.page);
        r.moveTo(std::round(r.x()), std::round(r.y()));
        p.save();
        const qreal t = m_liftAnim.state() == QAbstractAnimation::Running ? m_liftAnim.currentValue().toReal() : 1.0;
        if (!lifted)
            p.translate(0.0, -3.0 * (it.page == m_liftPage ? t : (it.page == m_sinkPage ? 1.0 - t : 0.0)));
        if (chosen) {
            p.translate(r.center());
            p.scale(0.94, 0.94);
            p.translate(-r.center());
        }
        if (lifted) {
            p.translate(r.center());
            p.scale(1.07, 1.07);
            p.translate(-r.center());
        }
        if (follows)
            p.setOpacity(0.45);
        const QPixmap* pm = m_thumbs.get(it.key);
        if (pm) {
            p.drawPixmap(r, *pm, QRectF(pm->rect()));
        } else {
            // Mientras llega: la vista previa del PDF si la hay, o un hueco discreto.
            ++m_missing;
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.subtle);
            p.drawRoundedRect(r, kRadius, kRadius);
            const PageData* data = m_canvas ? m_canvas->pageDataAt(it.page) : nullptr;
            if (data && !data->images.isEmpty() && data->images.constFirst().isPdfPage
                && !data->images.constFirst().image.isNull())
                p.drawImage(r.adjusted(2, 2, -2, -2), data->images.constFirst().image);
        }
        p.setBrush(Qt::NoBrush);
        if (chosen || (active && !m_selecting)) {
            p.setPen(QPen(m_pal.selectionBlue, 3.0));
            p.drawRoundedRect(r.adjusted(-1.5, -1.5, 1.5, 1.5), kRadius + 1.5, kRadius + 1.5);
        } else {
            p.setPen(QPen(m_pal.sep, 1.0));
            p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), kRadius, kRadius);
        }

        const int zone = !m_dragging && m_hover >= 0 && m_hover < kTopic && m_hover / kZones == i ? m_hover % kZones : -1;
        const QPointF ribbon(r.right() - 36.0, r.top());
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 40));
        p.drawPath(ribbonPath(ribbon + QPointF(0.0, 1.0)));
        p.setBrush(zone == 1 ? QColor("#FF6961") : (m_canvas && m_canvas->pageMarked(it.page) ? kRibbon : QColor(120, 120, 128, 115)));
        p.drawPath(ribbonPath(ribbon));
        if (lifted && m_group.size() > 1) {
            const QRectF badge(r.right() - 17.0, r.top() - 13.0, 30.0, 30.0);
            p.setPen(Qt::NoPen);
            p.setBrush(kRibbon);
            p.drawEllipse(badge);
            p.setFont(editorFont(14.0, QFont::Bold));
            p.setPen(Qt::white);
            p.drawText(badge, Qt::AlignCenter, QString::number(m_group.size()));
        }
        p.restore();
        if (!lifted)
            paintPie(p, it, base, zone, i);
    }

    void paintPie(QPainter& p, const Item& it, const QRectF& r, int zone, int i) {
        const QRectF pie = pieRect(r);
        p.setFont(editorTabularFont(14.0, QFont::DemiBold));
        p.setPen(m_pal.text2);
        // Mientras se mueve una hoja, la numeración refleja el orden que se está viendo.
        p.drawText(pie, Qt::AlignLeft | Qt::AlignVCenter, QString::number((m_dragging ? i : it.page) + 1));
        const QRectF name = nameRect(r, it.page).adjusted(4.0, 0.0, -4.0, 0.0);
        const QString text = nameOf(it.page);
        if (!text.isEmpty() || zone >= 0) {
            p.setFont(editorFont(14.0, text.isEmpty() ? QFont::Medium : QFont::DemiBold));
            p.setPen(text.isEmpty() ? m_pal.text2 : m_pal.text);
            p.drawText(name, Qt::AlignLeft | Qt::AlignVCenter,
                       p.fontMetrics().elidedText(text.isEmpty() ? QStringLiteral("Ponerle nombre") : text,
                                                  Qt::ElideRight, int(name.width())));
        }
        const QRectF more = moreRect(r);
        if (zone == 2) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.fill2);
            p.drawEllipse(more);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(zone == 2 ? m_pal.text : m_pal.text2);
        for (int d = -1; d <= 1; ++d)
            p.drawEllipse(more.center() + QPointF(d * 4.1, 0.0), 1.2, 1.2);
    }

    void paintTopic(QPainter& p, int s, const QRectF& visible) {
        const Section& sec = m_sections.at(s);
        if (!sec.box.intersects(visible))
            return;
        QFont f = editorFont(21.0, QFont::DemiBold);
        f.setLetterSpacing(QFont::AbsoluteSpacing, -0.42);
        const QFontMetricsF fm(f);
        const QString title = fm.elidedText(sec.title, Qt::ElideRight, sec.box.width() - 120.0);
        const qreal w = fm.horizontalAdvance(title);
        if (m_hover == kTopic + s) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.fill1);
            p.drawRoundedRect(QRectF(sec.box.left() - 6.0, sec.box.top(), w + 12.0, 28.0), 8.0, 8.0);
        }
        const qreal line = sec.box.center().y() + fm.capHeight() * 0.5;
        p.setFont(f);
        p.setPen(m_pal.text);
        p.drawText(QPointF(sec.box.left(), line), title);
        p.setFont(editorFont(14.0, QFont::Medium));
        p.setPen(m_pal.text2);
        p.drawText(QPointF(sec.box.left() + w + 12.0, line),
                   pagesText(sec.count, QStringLiteral("1 página"), QStringLiteral("páginas")));
    }

    void paintEmpty(QPainter& p) {
        const bool marking = m_filter == Marked && m_query.isEmpty();
        const qreal y = offset() + height() * 0.3;
        paintUiIcon(&p, QRectF(width() * 0.5 - 18.0, y, 36.0, 36.0),
                    marking ? QStringLiteral("cover") : QStringLiteral("search"), m_pal.text2, QStringLiteral("ui"));
        p.setFont(editorFont(16.0, QFont::DemiBold));
        p.setPen(m_pal.text);
        p.drawText(QRectF(0.0, y + 50.0, width(), 24.0), Qt::AlignCenter,
                   marking ? QStringLiteral("Aún no hay páginas marcadas")
                           : m_filter == Index ? QStringLiteral("Ningún tema se llama así") : QStringLiteral("No hay páginas así"));
        p.setFont(editorFont(14.0));
        p.setPen(m_pal.text2);
        p.drawText(QRectF(0.0, y + 76.0, width(), 22.0), Qt::AlignCenter,
                   marking ? QStringLiteral("Toca la cinta de una página para tenerla aquí.")
                           : QStringLiteral("Prueba con otra palabra."));
    }

    void dragBar(qreal y) {
        const qreal h = std::max(28.0, height() * height() / contentHeight());
        scrollTo((y - h * 0.5) / std::max(1.0, height() - h) * (contentHeight() - height()), false);
    }

    // ---- Cambiar de lugar ----

    void beginDrag() {
        const Item& it = m_items.at(m_cand / kZones);
        m_dragPage = it.page;
        m_group = m_selecting && m_sel.contains(it.page) ? QVector<int>(m_sel.cbegin(), m_sel.cend())
                                                         : QVector<int>{it.page};
        std::sort(m_group.begin(), m_group.end());
        m_grab = m_press + QPointF(0.0, m_pressOffset) - it.to.topLeft();
        m_hover = -1;
        m_dragging = true;
        setCursor(Qt::ClosedHandCursor);
        m_edgeScroll.start();
        if (m_group.size() > 1)
            regroup(m_cand / kZones);
        update();
    }

    // Junta el grupo que se mueve alrededor del hueco `at` de la lista actual.
    void regroup(int at) {
        QVector<Item> rest;
        QVector<Item> group;
        int before = 0;
        for (int i = 0; i < m_items.size(); ++i) {
            if (m_group.contains(m_items.at(i).page)) {
                group.append(m_items.at(i));
            } else {
                rest.append(m_items.at(i));
                before += i < at;
            }
        }
        std::sort(group.begin(), group.end(), [](const Item& a, const Item& b) { return a.page < b.page; });
        for (Item& it : rest)
            it.from = current(it);
        m_items = rest.mid(0, before) + group + rest.mid(before);
        layoutItems(true);
    }

    void updateDrag(const QPointF& view) {
        m_pointer = view;
        const QPointF pos = view + QPointF(0.0, offset());
        int at = -1;
        int mine = -1;
        for (int i = 0; i < m_items.size(); ++i) {
            const Item& it = m_items.at(i);
            if (it.page == m_dragPage)
                mine = i;
            if (it.to.adjusted(-kGapX * 0.5, -4.0, kGapX * 0.5, kPieH).contains(pos))
                at = i;
        }
        // Más abajo de la última hoja: al final.
        if (at < 0 && !m_items.isEmpty() && pos.y() > m_items.constLast().to.top()
            && (pos.x() > m_items.constLast().to.right() || pos.y() > m_items.constLast().to.bottom() + kPieH))
            at = int(m_items.size()) - 1;
        if (at >= 0 && !m_group.contains(m_items.at(at).page))
            regroup(at > mine ? at + 1 : at);
        update();
    }

    void drop() {
        m_edgeScroll.stop();
        setCursor(Qt::ArrowCursor);
        for (Item& it : m_items)
            it.from = current(it);
        m_dragging = false;
        m_anim.stop();
        m_t = 0.0;
        m_anim.start();
        bool moved = false;
        int destination = int(m_items.size());
        bool after = false;
        for (int i = 0; i < m_items.size(); ++i) {
            const int page = m_items.at(i).page;
            moved = moved || page != i;
            if (m_group.contains(page))
                after = true;
            else if (std::exchange(after, false))
                destination = page;
        }
        if (moved)
            onMove(m_group, destination);
    }

    void cancelDrag() {
        m_edgeScroll.stop();
        m_longPress.stop();
        m_cand = -1;
        m_dragging = m_fingerScroll = m_bar = false;
    }

    QPointer<CanvasWidget> m_canvas;
    PageThumbs m_thumbs;
    PageLook m_look;
    QVector<Item> m_items;
    QVector<Section> m_sections;
    QStringList m_titles;
    PageTopics m_topics;
    int m_filter = All;
    QString m_query;
    int m_cellW = 210;
    double m_ar = 1.4;
    int m_missing = 0;
    bool m_selecting = false;
    QSet<int> m_sel;

    QVariantAnimation m_anim;
    qreal m_t = 1.0;
    QVariantAnimation m_liftAnim;
    int m_liftPage = -1, m_sinkPage = -1;

    int m_cand = -1;
    bool m_bar = false;
    bool m_down = false;
    bool m_finger = false;
    bool m_fingerScroll = false;
    bool m_dragging = false;
    int m_dragPage = -1;
    QVector<int> m_group;
    QPointF m_press;
    QPointF m_pointer;
    QPointF m_grab;
    qreal m_pressOffset = 0.0;
    qreal m_velocity = 0.0;
    qint64 m_lastMs = 0;
    QTimer m_edgeScroll;
    QTimer m_longPress;
};

// ---------------- EditorPagesViewer ----------------

EditorPagesViewer::EditorPagesViewer(CanvasWidget* canvas, QWidget* parent)
    : QWidget(parent),
      m_canvas(canvas) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMouseTracking(true);
    m_pal = editorPaletteFor(false);

    m_filterSeg = new EditorSegControl(this);
    m_filterSeg->setFixedHeight(42);
    m_filterSeg->setStrong(true);
    connect(m_filterSeg, &EditorSegControl::currentIndexChanged, this, &EditorPagesViewer::setFilter);

    m_grid = new PagesGrid(canvas, this);
    m_nav = new TopicsNav(this);
    m_nav->onPicked = [this](int i) { m_grid->showTopic(i); };

    m_search = new EditorSearchField(QStringLiteral("Buscar"), this);
    m_search->setFixedHeight(44);
    m_search->setFont(editorFont(14.0, QFont::Medium));
    m_search->setLook(18.0, 18.0, 22);
    m_search->setSolid(true);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString& text) {
        m_grid->setQuery(text);
        layoutChildren();
    });
    connect(m_search, &EditorSearchField::escapePressed, this, [this] { m_grid->setFocus(); });

    m_menuAnchor = new QWidget(m_grid);
    m_menuAnchor->hide();

    m_nameEdit = new EditorLineEdit(m_grid);
    m_nameEdit->setMaxLength(120);
    m_nameEdit->hide();
    m_nameEdit->installEventFilter(this);
    connect(m_nameEdit, &QLineEdit::editingFinished, this, [this] { commitNaming(true); });

    m_grid->onOpen = [this](int page) {
        if (m_canvas)
            m_canvas->goToPage(page);
        emit closeRequested();
    };
    m_grid->onMark = [this](int page) { setMarks({page}, !m_canvas->pageMarked(page)); };
    m_grid->onMenu = [this](int page, const QRect& box) { openPageMenu(page, box); };
    m_grid->onName = [this](int page) { startNaming(page); };
    m_grid->onSelection = [this] { layoutChildren(); };
    m_grid->onMove = [this](const QVector<int>& pages, int destination) { movePages(pages, destination); };
    connect(m_grid, &EditorScrollView::scrolled, this, [this] {
        commitNaming(true);
        m_nav->setCurrent(m_grid->topicInView());
        emit transientDismissRequested();
    });
    hide();
}

EditorPagesViewer::~EditorPagesViewer() = default;

void EditorPagesViewer::setDropdownOpener(DropdownRequestFn fn) {
    m_dropdownOpener = std::move(fn);
}

void EditorPagesViewer::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    m_filterSeg->applyEditorTheme(dark);
    m_search->applySearchTheme(dark);
    m_nav->applyEditorTheme(dark);
    m_grid->release();
    m_grid->applyEditorTheme(dark);
    m_nameEdit->setFont(editorFont(14.0, QFont::Medium));
    m_nameEdit->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: 2px solid %3; border-radius: 9px;"
                                             " padding: 0 7px; selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }")
                                  .arg(m_pal.surfaceSolid.name(), m_pal.text.name(), m_pal.selectionBlue.name()));
    if (isVisible())
        m_grid->reload(false);
    update();
}

void EditorPagesViewer::openViewer() {
    if (!m_canvas)
        return;
    m_undo = nullptr;
    m_document = m_canvas->documentSessionEpoch();
    m_search->clear();
    m_grid->setSelecting(false);
    layoutChildren();
    show();
    raise();
    m_grid->reload(false);
    layoutChildren();
    m_grid->showPage(m_canvas->currentPageIndex(), false);
    // Al ser opaca, Qt no repinta la cuadrícula con la ventana: sin esto, en un equipo lento se queda lo de detrás.
    playEntry(this, [this](qreal t) {
        if (t >= 1.0)
            m_grid->update();
    });
}

void EditorPagesViewer::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    m_nameEdit->hide();
    m_namingPage = -1;
    offerUndo({}, nullptr);
    m_grid->release(); // las miniaturas no se quedan ocupando memoria
}

void EditorPagesViewer::syncFromCanvas() {
    if (!isVisible())
        return;
    m_namingPage = -1;
    m_nameEdit->hide();
    // Cambió la lista (aquí, con Ctrl+Z o al pasar a otra pestaña): los números elegidos y el Deshacer
    // ofrecido ya no valen. Quien hizo el cambio los pone de nuevo al terminar.
    offerUndo({}, nullptr);
    m_grid->setSelection({});
    const bool same = std::exchange(m_document, m_canvas->documentSessionEpoch()) == m_canvas->documentSessionEpoch();
    if (!same && m_grid->selecting())
        setSelecting(false);
    m_grid->reload(same);
    if (!same)
        m_grid->showPage(m_canvas->currentPageIndex(), false);
    layoutChildren();
}

void EditorPagesViewer::syncActivePageOnly() {
    if (isVisible())
        m_grid->update();
}

void EditorPagesViewer::setFilter(int filter) {
    commitNaming(true);
    m_filterSeg->setCurrentIndex(filter);
    m_grid->setFilter(filter);
    layoutChildren();
}

void EditorPagesViewer::setSelecting(bool on) {
    commitNaming(true);
    if (on)
        offerUndo({}, nullptr);
    m_grid->setSelecting(on);
    layoutChildren();
}

bool EditorPagesViewer::handleEscape() {
    if (m_namingPage >= 0) {
        commitNaming(false);
        return true;
    }
    if (m_grid->selecting()) {
        setSelecting(false);
        return true;
    }
    return false;
}

// ---- Acciones ----

// Aviso con «Deshacer»; sin texto, retira el que hubiera.
void EditorPagesViewer::offerUndo(const QString& message, std::function<void()> undo) {
    const bool had = bool(m_undo);
    m_undoText = message;
    m_undo = std::move(undo);
    if (had || m_undo)
        emit undoOffered(message);
}

void EditorPagesViewer::undoLast() {
    if (const auto undo = std::exchange(m_undo, nullptr))
        undo();
}

// Mueve y deja abierta la misma página que se estaba leyendo.
void EditorPagesViewer::movePages(QVector<int> pages, int destination) {
    if (!m_canvas)
        return;
    const int count = m_canvas->pageCount();
    pages = validPageIndices(std::move(pages), count);
    QVector<int> order;
    for (int i = 0; i < count; ++i)
        if (!pages.contains(i))
            order.append(i);
    const int at = destination - int(std::lower_bound(pages.cbegin(), pages.cend(), destination) - pages.cbegin());
    order = order.mid(0, at) + pages + order.mid(at);
    const int reading = int(order.indexOf(m_canvas->currentPageIndex()));
    if (!m_canvas->movePages(pages, destination)) {
        m_grid->reload(true);
        return;
    }
    m_canvas->goToPage(reading);
    if (m_grid->selecting()) {
        QSet<int> sel;
        for (int i = 0; i < pages.size(); ++i)
            sel.insert(at + i);
        m_grid->setSelection(sel);
    }
    offerUndo(pagesText(int(pages.size()), QStringLiteral("Página movida"), QStringLiteral("páginas movidas")),
              [this] { m_canvas->undo(); });
}

void EditorPagesViewer::duplicatePages(const QVector<int>& pages) {
    if (!m_canvas || pages.isEmpty())
        return;
    QVector<PageData> originals;
    for (int i : pages)
        originals.append(*m_canvas->pageDataAt(i));
    const int reading = m_canvas->currentPageIndex();
    const int at = pages.last() + 1;
    m_canvas->insertPages(at, independentPageCopies(originals));
    m_canvas->goToPage(reading >= at ? reading + int(pages.size()) : reading);
    m_grid->showPage(at, true);
    offerUndo(pagesText(int(pages.size()), QStringLiteral("Página duplicada"), QStringLiteral("páginas duplicadas")),
              [this] { m_canvas->undo(); });
}

void EditorPagesViewer::deletePages(const QVector<int>& pages) {
    if (!m_canvas || pages.isEmpty() || pages.size() >= m_canvas->pageCount())
        return;
    QVector<PageData> all;
    for (int i = 0; i < m_canvas->pageCount(); ++i)
        all.append(*m_canvas->pageDataAt(i));
    const bool broken = leavesBrokenNoteLinks(all, pages);
    all.clear();
    m_canvas->deletePages(pages);
    QString text = pagesText(int(pages.size()), QStringLiteral("Página eliminada"), QStringLiteral("páginas eliminadas"));
    if (broken)
        text += QStringLiteral(". Tenía apuntes enlazados");
    offerUndo(text, [this] { m_canvas->undo(); });
}

void EditorPagesViewer::setMarks(const QVector<int>& pages, bool marked) {
    for (int page : pages)
        m_canvas->setPageMarked(page, marked);
    m_grid->reload(true);
    layoutChildren();
}

void EditorPagesViewer::setPageName(int page, const QString& name) {
    m_canvas->setPageTitle(page, name);
    m_grid->reload(true);
    layoutChildren();
}

void EditorPagesViewer::addPage(int index) {
    if (!m_canvas)
        return;
    m_canvas->insertBlankPages(index, 1);
    offerUndo(QStringLiteral("Página agregada"), [this] { m_canvas->undo(); });
}

void EditorPagesViewer::runAction(const QString& id) {
    if (!m_canvas)
        return;
    commitNaming(true);
    if (id == QLatin1String("back")) {
        emit closeRequested();
    } else if (id == QLatin1String("select")) {
        setSelecting(!m_grid->selecting());
    } else if (id == QLatin1String("add")) {
        addPage(m_canvas->pageCount());
        m_grid->scrollTo(m_grid->contentHeight(), true);
    }
    QVector<int> pages(m_grid->selection().cbegin(), m_grid->selection().cend());
    std::sort(pages.begin(), pages.end());
    if (pages.isEmpty())
        return;
    if (id == QLatin1String("mark")) {
        const bool all = std::all_of(pages.cbegin(), pages.cend(), [this](int p) { return m_canvas->pageMarked(p); });
        setMarks(pages, !all);
    } else if (id == QLatin1String("dup")) {
        setSelecting(false);
        duplicatePages(pages);
    } else if (id == QLatin1String("del") && pages.size() < m_canvas->pageCount()) {
        setSelecting(false);
        deletePages(pages);
    }
}

// ---- Nombres y menú ----

void EditorPagesViewer::startNaming(int page) {
    commitNaming(true);
    if (!m_canvas)
        return;
    m_namingPage = page;
    m_nameEdit->setText(m_canvas->pageTitle(page));
    m_nameEdit->setPlaceholderText(QStringLiteral("Nombre"));
    m_nameEdit->setGeometry(m_grid->labelBox(page).translated(0.0, -m_grid->offset()).toRect());
    m_nameEdit->show();
    m_nameEdit->raise();
    m_nameEdit->setFocus();
    m_nameEdit->selectAll();
}

void EditorPagesViewer::commitNaming(bool accept) {
    if (m_namingPage < 0)
        return;
    const int page = std::exchange(m_namingPage, -1);
    const QString name = m_nameEdit->text().trimmed();
    const bool typing = m_nameEdit->hasFocus();
    m_nameEdit->hide();
    if (typing && m_canvas)
        m_canvas->setFocus(); // los atajos vuelven a funcionar
    if (!accept || !m_canvas || page >= m_canvas->pageCount())
        return;
    const QString before = m_canvas->pageTitle(page);
    if (name == before)
        return;
    setPageName(page, name);
    if (name.isEmpty())
        offerUndo(QStringLiteral("«%1» ya no está en el índice").arg(before),
                  [this, page, before] { setPageName(page, before); });
}

void EditorPagesViewer::openPageMenu(int page, const QRect& box) {
    if (!m_dropdownOpener || !m_canvas)
        return;
    commitNaming(true);
    const int count = m_canvas->pageCount();
    m_menuAnchor->setGeometry(box);
    const QVector<EditorDropdownItem> items = {
        {1, QStringLiteral("Abrir al lado"), {}, QStringLiteral("pages")},
        {2, QStringLiteral("Ponerle nombre"), {}, QStringLiteral("pen")},
        {3, QStringLiteral("Nueva página debajo"), {}, QStringLiteral("plus")},
        {4, QStringLiteral("Duplicar"), {}, QStringLiteral("copy")},
        {5, QStringLiteral("Eliminar"), {}, QStringLiteral("trash"), QStringLiteral("ui"), false, true, false, count > 1}};
    m_dropdownOpener(m_menuAnchor, items, [this, page](int act) {
        if (!m_canvas || page >= m_canvas->pageCount())
            return;
        switch (act) {
        case 1: emit openPageInSplitRequested(page); break;
        case 2: startNaming(page); break;
        case 3: addPage(page + 1); break;
        case 4: duplicatePages({page}); break;
        case 5: deletePages({page}); break;
        default: break;
        }
    });
}

// ---- Cabecera ----

void EditorPagesViewer::layoutChildren() {
    if (!m_canvas)
        return;
    const bool narrow = width() < 860;
    const int pad = narrow ? 14 : 24, top = narrow ? 12 : 16;
    const bool selecting = m_grid->selecting();
    const int chosen = int(m_grid->selection().size());

    m_head.clear();
    const QFontMetricsF fm(editorFont(14.0, QFont::DemiBold));
    const auto measure = [&](const HeadButton& b) {
        return std::ceil(fm.horizontalAdvance(b.label)) + 36.0 + (b.icon.isEmpty() ? 0.0 : 26.0);
    };
    HeadButton back{QStringLiteral("back"), QStringLiteral("chevL"), QStringLiteral("Volver"), HeadButton::Plain, true, {}};
    back.box = QRectF(pad, top, measure(back), 44.0);
    m_head.append(back);

    // Los de la derecha se colocan de fuera hacia dentro.
    qreal right = width() - pad;
    QVector<HeadButton> tail;
    if (selecting)
        tail = {{QStringLiteral("select"), {}, QStringLiteral("Listo"), HeadButton::Dark, true, {}},
                {QStringLiteral("del"), {}, QStringLiteral("Eliminar"), HeadButton::Danger,
                 chosen > 0 && chosen < m_canvas->pageCount(), {}},
                {QStringLiteral("dup"), {}, QStringLiteral("Duplicar"), HeadButton::Plain, chosen > 0, {}},
                {QStringLiteral("mark"), {}, QStringLiteral("Marcar"), HeadButton::Plain, chosen > 0, {}}};
    else
        tail = {{QStringLiteral("add"), QStringLiteral("plus"), QStringLiteral("Página"), HeadButton::Dark, true, {}},
                {QStringLiteral("select"), {}, QStringLiteral("Seleccionar"), HeadButton::Plain, true, {}}};
    for (HeadButton& b : tail) {
        const qreal w = measure(b);
        b.box = QRectF(right - w, top, w, 44.0);
        right -= w + 10.0;
        m_head.append(b);
    }
    m_search->setVisible(!selecting);
    if (!selecting) {
        const int w = narrow ? std::clamp(int(right - back.box.right() - 20.0), 90, 190) : 190;
        m_search->setGeometry(int(right) - w, top, w, 44);
        right -= w + 10.0;
    }

    int marks = 0;
    for (int i = 0; i < m_canvas->pageCount(); ++i)
        marks += m_canvas->pageMarked(i);
    m_filterSeg->setLabels({QStringLiteral("Todas"),
                            marks > 0 ? QStringLiteral("Marcadas %1").arg(marks) : QStringLiteral("Marcadas"),
                            QStringLiteral("Índice")});
    if (narrow) {
        m_filterSeg->setGeometry(pad, top + 58, width() - 2 * pad, 42);
        m_titleBox = {};
    } else {
        const int w = std::clamp(int(right - back.box.right()) - 120, 260, 360);
        const int x = std::min((width() - w) / 2, int(right) - 4 - w);
        m_filterSeg->setGeometry(x, top + 1, w, 42);
        m_titleBox = QRectF(back.box.right() + 10.0, top, x - 14.0 - back.box.right() - 10.0, 44.0);
    }

    const int head = narrow ? kNarrowHeaderH : kHeaderH;
    const bool nav = m_grid->filter() == PagesGrid::Index && !narrow && m_grid->shownPages() > 0;
    const int left = nav ? kNavW + 34 : 0;
    m_grid->setGeometry(left, head, width() - left, std::max(60, height() - head));
    m_nav->setVisible(nav);
    if (nav) {
        m_nav->setTopics(m_grid->topics());
        m_nav->setGeometry(kPadX - kNavAir, head + 10 - kNavAir, kNavW + 2 * kNavAir,
                           std::min(int(std::ceil(m_nav->contentHeight())), height() - 170 + 2 * kNavAir));
        m_nav->setCurrent(m_grid->topicInView());
    }
    update();
}

void EditorPagesViewer::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    layoutChildren();
}

void EditorPagesViewer::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(event->rect(), m_pal.bg);
    if (!m_titleBox.isEmpty() && m_canvas) {
        p.setFont(editorFont(18.0, QFont::DemiBold));
        p.setPen(m_pal.text);
        const QString name = QFileInfo(m_canvas->currentFilePath()).completeBaseName();
        p.drawText(m_titleBox, Qt::AlignLeft | Qt::AlignVCenter,
                   p.fontMetrics().elidedText(name.isEmpty() ? QStringLiteral("Páginas") : name, Qt::ElideRight,
                                              int(m_titleBox.width())));
    }
    for (int i = 0; i < m_head.size(); ++i) {
        const HeadButton& b = m_head.at(i);
        const bool dark = b.look == HeadButton::Dark;
        p.save();
        if (i == m_headPressed) {
            p.translate(b.box.center());
            p.scale(0.96, 0.96);
            p.translate(-b.box.center());
        }
        p.setPen(Qt::NoPen);
        p.setBrush(dark ? m_pal.text : m_pal.surfaceSolid);
        p.drawRoundedRect(b.box, 22.0, 22.0);
        const QColor ink = dark ? m_pal.surfaceSolid : (b.look == HeadButton::Danger ? m_pal.danger : m_pal.text);
        QRectF text = b.box;
        p.setOpacity(b.enabled ? 1.0 : 0.35);
        if (!b.icon.isEmpty()) {
            paintUiIcon(&p, QRectF(b.box.left() + 18.0, b.box.center().y() - 9.0, 18.0, 18.0), b.icon, ink);
            text.setLeft(b.box.left() + 26.0);
        }
        p.setFont(editorFont(14.0, dark ? QFont::DemiBold : QFont::Medium));
        p.setPen(ink);
        p.drawText(text, Qt::AlignCenter, b.label);
        p.restore();
    }
}

int EditorPagesViewer::headButtonAt(const QPointF& pos) const {
    for (int i = 0; i < m_head.size(); ++i)
        if (m_head.at(i).enabled && m_head.at(i).box.contains(pos))
            return i;
    return -1;
}

bool EditorPagesViewer::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_nameEdit && event->type() == QEvent::KeyPress
        && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape) {
        commitNaming(false);
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

void EditorPagesViewer::mouseMoveEvent(QMouseEvent* event) {
    setCursor(headButtonAt(event->position()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

void EditorPagesViewer::mousePressEvent(QMouseEvent* event) {
    commitNaming(true);
    m_headPressed = event->button() == Qt::LeftButton ? headButtonAt(event->position()) : -1;
    update();
    event->accept();
}

void EditorPagesViewer::mouseReleaseEvent(QMouseEvent* event) {
    const int pressed = std::exchange(m_headPressed, -1);
    update();
    event->accept();
    if (pressed >= 0 && pressed == headButtonAt(event->position()))
        runAction(QString(m_head.at(pressed).id));
}

void EditorPagesViewer::tabletEvent(QTabletEvent* event) {
    event->ignore(); // Qt lo convierte en ratón y así llega a la cuadrícula
}

#ifdef FINILY_DEV_SNAPSHOTS
namespace {
void sendMouse(QWidget* w, QEvent::Type type, const QPointF& pos, Qt::MouseButton button = Qt::LeftButton) {
    const bool down = type != QEvent::MouseButtonRelease;
    QMouseEvent ev(type, pos, w->mapToGlobal(pos), type == QEvent::MouseMove ? Qt::NoButton : button,
                   down ? Qt::MouseButtons(button) : Qt::MouseButtons(Qt::NoButton), Qt::NoModifier);
    QApplication::sendEvent(w, &ev);
}
void tapAt(QWidget* w, const QPointF& pos) {
    sendMouse(w, QEvent::MouseButtonPress, pos);
    sendMouse(w, QEvent::MouseButtonRelease, pos);
}
void waitMs(int ms) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}
} // namespace

void EditorPagesViewer::selectForSnapshot(const QVector<int>& pages) {
    setSelecting(true);
    m_grid->setSelection(QSet<int>(pages.cbegin(), pages.cend()));
    layoutChildren();
}

// Lleva una página hasta `over` y la deja en el aire, o la suelta.
void EditorPagesViewer::dragForSnapshot(int from, int over, bool drop) {
    const QPointF a = m_grid->viewPoint(from);
    const QPointF b = m_grid->viewPoint(over) + QPointF(30.0, 24.0);
    sendMouse(m_grid, QEvent::MouseButtonPress, a);
    constexpr int kSteps = 24;
    for (int i = 1; i <= kSteps; ++i)
        QTimer::singleShot(i * 16, this, [this, a, b, i] {
            sendMouse(m_grid, QEvent::MouseMove, a + (b - a) * (qreal(i) / kSteps));
        });
    if (drop)
        QTimer::singleShot((kSteps + 1) * 16, this, [this, b] { sendMouse(m_grid, QEvent::MouseButtonRelease, b); });
}

// Recorre todo el visor cuadro a cuadro y anota tiempos y memoria.
void EditorPagesViewer::measure(QStringList& log) {
    const auto frame = [this](const std::function<void()>& change) {
        QElapsedTimer t;
        t.start();
        change();
        QApplication::processEvents();
        return t.nsecsElapsed() / 1e6;
    };
    const auto report = [&log](const QString& what, QVector<double> ms) {
        std::sort(ms.begin(), ms.end());
        double total = 0.0;
        for (double v : ms)
            total += v;
        log.append(QStringLiteral("%1: %2 cuadros, media %3 ms, p95 %4 ms, peor %5 ms")
                       .arg(what).arg(ms.size()).arg(total / ms.size(), 0, 'f', 2)
                       .arg(ms.at(int(ms.size() * 0.95)), 0, 'f', 2).arg(ms.last(), 0, 'f', 2));
    };
    log.append(QStringLiteral("%1 páginas; releer la lista: %2 ms").arg(m_canvas->pageCount())
                   .arg(frame([this] { m_grid->reload(false); }), 0, 'f', 2));
    QElapsedTimer fill;
    fill.start();
    m_grid->scrollTo(0.0, false);
    do
        waitMs(5);
    while (!m_grid->thumbsReady() && fill.elapsed() < 8000);
    log.append(QStringLiteral("primera pantalla completa en %1 ms").arg(fill.elapsed()));
    QVector<double> ms;
    for (qreal y = 0.0; y < m_grid->contentHeight() - m_grid->height(); y += 40.0)
        ms.append(frame([&] { m_grid->scrollTo(y, false); }));
    if (!ms.isEmpty())
        report(QStringLiteral("desplazar"), ms);
    log.append(QStringLiteral("miniaturas en memoria: %1 KB").arg(m_grid->memoryKb()));
    m_grid->scrollTo(0.0, false);
    waitMs(600);
    ms.clear();
    const QPointF a = m_grid->viewPoint(0);
    sendMouse(m_grid, QEvent::MouseButtonPress, a);
    for (int i = 0; i < 160; ++i)
        ms.append(frame([&] {
            sendMouse(m_grid, QEvent::MouseMove, a + QPointF((i * 9) % std::max(200, m_grid->width() - 200), i * 2.4));
        }));
    sendMouse(m_grid, QEvent::MouseButtonRelease, a);
    report(QStringLiteral("arrastrar"), ms);
}

// Usa el visor con toques de verdad y comprueba que el documento queda como debe.
void EditorPagesViewer::probe(QStringList& log) {
    const auto check = [&log](const QString& what, bool ok) {
        log.append((ok ? QStringLiteral("bien  ") : QStringLiteral("MAL   ")) + what);
    };
    const auto state = [this] { // qué hoja hay en cada sitio
        QStringList out;
        for (int i = 0; i < m_canvas->pageCount(); ++i) {
            const auto ref = m_canvas->pdfPageRef(i);
            out.append(ref.valid() ? QStringLiteral("pdf%1").arg(ref.pdfPageIndex)
                                   : QString::fromLatin1(pageContentKey(*m_canvas->pageDataAt(i))));
        }
        return out;
    };
    const auto links = [this, &state] { // cada enlace de apuntes: de qué hoja a qué hoja va
        const QStringList pages = state();
        QStringList out;
        for (int i = 0; i < m_canvas->pageCount(); ++i)
            for (const NoteAnchor& a : m_canvas->pageDataAt(i)->noteAnchors)
                for (int k = 0; k < m_canvas->pageCount(); ++k)
                    if (m_canvas->pageDataAt(k)->id == a.targetPageId) {
                        out.append(pages.at(i) + QStringLiteral("->") + pages.at(k));
                        break;
                    }
        out.sort();
        return out;
    };
    const auto drag = [this](int from, const QPointF& to) {
        const QPointF a = m_grid->viewPoint(from);
        sendMouse(m_grid, QEvent::MouseButtonPress, a);
        for (int i = 1; i <= 10; ++i)
            sendMouse(m_grid, QEvent::MouseMove, a + (to - a) * (i / 10.0));
        sendMouse(m_grid, QEvent::MouseButtonRelease, to);
        waitMs(380);
    };
    const QStringList original = state();
    const QStringList originalLinks = links();
    const int count = m_canvas->pageCount();
    m_grid->scrollTo(0.0, false);
    check(QStringLiteral("se ven todas (%1), con %2 enlaces de apuntes").arg(count).arg(originalLinks.size()),
          m_grid->shownPages() == count);

    const int reading = m_canvas->currentPageIndex();
    const QString readingPage = original.at(reading);
    drag(0, m_grid->viewPoint(3) + QPointF(8.0, 0.0));
    QStringList expected = original;
    expected.move(0, 3);
    check(QStringLiteral("arrastrar la 1 sobre la 4 la deja en su lugar"), state() == expected);
    check(QStringLiteral("   sigue abierta la misma página"), state().at(m_canvas->currentPageIndex()) == readingPage);
    check(QStringLiteral("   los apuntes enlazados siguen unidos"), links() == originalLinks);
    undoLast();
    check(QStringLiteral("   Deshacer la devuelve"), state() == original && links() == originalLinks);
    drag(3, m_grid->viewPoint(1) - QPointF(8.0, 0.0));
    expected = original;
    expected.move(3, 1);
    check(QStringLiteral("arrastrar la 4 hacia atrás, sobre la 2"), state() == expected);
    undoLast();

    waitMs(380);
    drag(0, m_grid->viewPoint(2) + QPointF(8.0, 0.0));
    m_canvas->undo(); // como Ctrl+Z
    check(QStringLiteral("Ctrl+Z también deshace y retira el aviso"), state() == original && !m_undo);
    waitMs(380);
    const bool wasMarked = m_canvas->pageMarked(1);
    const auto ribbon = [this](int page) {
        const QRectF r = m_grid->pageBox(page).translated(0.0, -m_grid->offset());
        tapAt(m_grid, QPointF(r.right() - 22.0, r.top() + 14.0));
    };
    ribbon(1);
    check(QStringLiteral("la cinta marca"), !wasMarked && m_canvas->pageMarked(1) && isVisible());
    setFilter(1);
    int marked = 0;
    for (int i = 0; i < count; ++i)
        marked += m_canvas->pageMarked(i);
    check(QStringLiteral("Marcadas enseña solo las marcadas (%1)").arg(marked), m_grid->shownPages() == marked);
    setFilter(0);
    ribbon(1);
    check(QStringLiteral("otro toque la quita"), !m_canvas->pageMarked(1));

    const auto tapHead = [this](const QString& id) {
        for (const HeadButton& b : QVector<HeadButton>(m_head))
            if (b.id == id)
                tapAt(this, b.box.center());
    };
    m_search->setText(QStringLiteral("3"));
    check(QStringLiteral("buscar por número"), m_grid->shownPages() >= 1 && m_grid->shownPages() < count);
    m_search->clear();
    check(QStringLiteral("   al vaciar vuelven todas"), m_grid->shownPages() == count);
    tapHead(QStringLiteral("select"));
    waitMs(50);
    tapAt(m_grid, m_grid->viewPoint(2));
    tapAt(m_grid, m_grid->viewPoint(4));
    check(QStringLiteral("elegir dos"), m_grid->selection() == QSet<int>({2, 4}));
    setSelecting(false);
    selectForSnapshot({2, 4});
    m_grid->scrollTo(0.0, false);
    waitMs(380);
    drag(4, m_grid->viewPoint(0) - QPointF(8.0, 0.0));
    expected = original;
    expected.move(2, 0);
    expected.move(4, 1);
    check(QStringLiteral("arrastrar una elegida lleva a las dos"), state() == expected);
    setSelecting(false);
    m_canvas->undo();

    // Copiar una página con apuntes y su hoja de apuntes.
    int source = -1;
    int notes = -1;
    for (int i = 0; i < count && notes < 0; ++i) {
        notes = m_canvas->notesPageIndexForPage(i);
        source = i;
    }
    if (notes >= 0) {
        selectForSnapshot({source, notes});
        runAction(QStringLiteral("dup"));
        QSet<QString> ids;
        bool unique = true;
        for (int i = 0; i < m_canvas->pageCount(); ++i) {
            const QString id = m_canvas->pageDataAt(i)->id;
            unique = unique && (id.isEmpty() || !ids.contains(id));
            ids.insert(id);
        }
        check(QStringLiteral("duplicar no repite identidades"), m_canvas->pageCount() == count + 2 && unique);
        check(QStringLiteral("   las copias se enlazan entre ellas"), links().size() == 2 * originalLinks.size()
              || links().size() > originalLinks.size());
        undoLast();
        check(QStringLiteral("   Deshacer"), state() == original && links() == originalLinks);
        selectForSnapshot({notes});
        runAction(QStringLiteral("del"));
        check(QStringLiteral("eliminar una hoja de apuntes avisa del enlace"),
              m_canvas->pageCount() == count - 1 && m_undoText.contains(QStringLiteral("apuntes")));
        undoLast();
        check(QStringLiteral("   Deshacer recupera la hoja y sus enlaces"), state() == original && links() == originalLinks);
    }

    selectForSnapshot({1, 3});
    runAction(QStringLiteral("mark"));
    check(QStringLiteral("marcar varias"), m_canvas->pageMarked(1) && m_canvas->pageMarked(3));
    runAction(QStringLiteral("mark"));
    check(QStringLiteral("   otra vez las quita"), !m_canvas->pageMarked(1) && !m_canvas->pageMarked(3));
    QVector<int> everything;
    for (int i = 0; i < count; ++i)
        everything.append(i);
    selectForSnapshot(everything);
    runAction(QStringLiteral("del"));
    check(QStringLiteral("no se pueden eliminar todas"), m_canvas->pageCount() == count);
    setSelecting(false);

    setFilter(2);
    check(QStringLiteral("Índice enseña todas"), m_grid->shownPages() == count);
    startNaming(1);
    m_nameEdit->setText(QStringLiteral("Tema de prueba"));
    commitNaming(true);
    check(QStringLiteral("nombrar un tema"), m_canvas->pageTitle(1) == QLatin1String("Tema de prueba"));
    startNaming(1);
    m_nameEdit->clear();
    commitNaming(true);
    check(QStringLiteral("dejarlo vacío lo quita"), m_canvas->pageTitle(1).isEmpty());
    undoLast();
    check(QStringLiteral("   Deshacer lo recupera"), m_canvas->pageTitle(1) == QLatin1String("Tema de prueba"));
    m_canvas->setPageTitle(1, {});
    setFilter(0);

    tapHead(QStringLiteral("add"));
    check(QStringLiteral("agregar pone una hoja al final"), m_canvas->pageCount() == count + 1);
    undoLast();
    check(QStringLiteral("   Deshacer"), state() == original);

    m_grid->scrollTo(0.0, false);
    waitMs(380);
    tapAt(m_grid, m_grid->viewPoint(1));
    check(QStringLiteral("tocar una página la abre y cierra el visor"), m_canvas->currentPageIndex() == 1 && !isVisible());
    m_canvas->goToPage(reading);
}
#endif

} // namespace finily
