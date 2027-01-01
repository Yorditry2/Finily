#include "ui/home/LibraryViews.h"

#include "core/Utils.h"
#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QFile>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QSvgRenderer>
#include <QVariantAnimation>

#include <algorithm>

namespace finily {
namespace {

QFont pxFont(const QFont& base, qreal px, int weight) {
    QFont f = base;
    f.setPixelSize(int(px + 0.5));
    f.setWeight(QFont::Weight(weight));
    return f;
}

QFont uiPxFont(qreal px, int weight = QFont::Normal) {
    return pxFont(QApplication::font(), px, weight);
}

// .text-btn del mockup: píldora con borde fino e ícono/danger opcionales.
class PillButton : public QWidget {
public:
    PillButton(const QString& text, const QString& icon, bool danger,
               std::function<void()> run, QWidget* parent)
        : QWidget(parent)
        , m_text(text)
        , m_icon(icon)
        , m_danger(danger)
        , m_run(std::move(run)) {
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        const QFont f = uiPxFont(13, QFont::DemiBold);
        setFixedSize(QFontMetrics(f).horizontalAdvance(text) + 26 + (m_icon.isEmpty() ? 0 : 19), 30);
    }
    HomePalette pal = homePaletteFor(false);
    bool dark = false;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const tokens::Palette tk = homeTokens(dark);
        QColor borderCol = dark ? QColor(255, 255, 255, 26) : QColor(15, 23, 42, 26);
        QColor fillCol = underMouse() ? tk.hover : tk.surface;
        QColor fgCol = tk.icon;
        if (m_danger) {
            borderCol = tk.danger;
            borderCol.setAlpha(underMouse() ? 165 : 85);
            fillCol = underMouse() ? tk.dangerSoft : tk.surface;
            fgCol = tk.danger;
        }
        p.setPen(QPen(borderCol, 1));
        p.setBrush(fillCol);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 15, 15);

        qreal x = 13.0;
        if (!m_icon.isEmpty()) {
            paintUiIcon(&p, QRectF(x, 8.5, 13.0, 13.0), m_icon, fgCol);
            x += 19.0;
        }
        p.setFont(uiPxFont(13, QFont::DemiBold));
        p.setPen(fgCol);
        p.drawText(QRectF(x, 0, width() - x - 13.0, height()), Qt::AlignCenter, m_text);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->pos()) && m_run)
            m_run();
    }

private:
    QString m_text;
    QString m_icon;
    bool m_danger = false;
    std::function<void()> m_run;
};

QSize svgNaturalSize(const QString& pack, const QString& name) {
    QFile f(QStringLiteral(":/resources/icons/%1/%2.svg").arg(pack, name));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    QSvgRenderer r(f.readAll());
    return r.defaultSize();
}

const TagInfo* findTagById(const QVector<TagInfo>& tags, const QString& id) {
    for (const TagInfo& t : tags) {
        if (t.id == id)
            return &t;
    }
    return nullptr;
}

} // namespace

// ============================================================== LibraryFilter
bool LibraryFilter::acceptsDocument(const NotebookMeta& meta) const {
    switch (kind) {
    case Boards:
        if (meta.pageFormat != PageFormat::Infinite || meta.hasPdf) return false;
        break;
    case Notebooks:
        if (meta.pageFormat == PageFormat::Infinite || meta.hasPdf)
            return false;
        break;
    case Pdfs:
        if (!meta.hasPdf) return false;
        break;
    case Folders:
        return false;
    default:
        break;
    }
    for (const QString& tid : tagIds) {
        if (!meta.tagIds.contains(tid))
            return false;
    }
    constexpr qint64 kMb = 1024 * 1024;
    const int weight = meta.bytes <= kMb ? Light : meta.bytes <= 10 * kMb ? Medium : Heavy;
    const int length = meta.pages <= 1 ? OnePage : meta.pages <= 20 ? Few : Many;
    if ((size != AnySize && size != weight) || (pages != AnyPages && pages != length))
        return false;
    const QDate today = QDate::currentDate();
    const QDate d = meta.modified.toLocalTime().date();
    switch (date) {
    case Today: return d == today;
    case LastWeek: return d.daysTo(today) <= 7;
    case ThisMonth: return d.year() == today.year() && d.month() == today.month();
    case ThisYear: return d.year() == today.year();
    case Older: return d.year() < today.year();
    default: return true;
    }
}

QString LibraryFilter::kindLabel(int k) {
    switch (k) {
    case Boards: return QStringLiteral("Pizarras");
    case Notebooks: return QStringLiteral("Cuadernos");
    case Pdfs: return QStringLiteral("PDF");
    case Folders: return QStringLiteral("Carpetas");
    default: return QStringLiteral("Todo");
    }
}

QString LibraryFilter::kindIcon(int k) {
    switch (k) {
    case Boards: return QStringLiteral("board");
    case Notebooks: return QStringLiteral("book");
    case Pdfs: return QStringLiteral("pdf");
    case Folders: return QStringLiteral("folder");
    default: return {};
    }
}

QString LibraryFilter::dateLabel(int d) {
    switch (d) {
    case Today: return QStringLiteral("Hoy");
    case LastWeek: return QStringLiteral("Últimos 7 días");
    case ThisMonth: return QStringLiteral("Este mes");
    case ThisYear: return QStringLiteral("Este año");
    case Older: return QStringLiteral("Años anteriores");
    default: return QStringLiteral("Cualquier fecha");
    }
}

QString LibraryFilter::sizeLabel(int s) {
    switch (s) {
    case Light: return QStringLiteral("Hasta 1 MB");
    case Medium: return QStringLiteral("1 a 10 MB");
    case Heavy: return QStringLiteral("Más de 10 MB");
    default: return QStringLiteral("Cualquiera");
    }
}

QString LibraryFilter::pagesLabel(int p) {
    switch (p) {
    case OnePage: return QStringLiteral("Una");
    case Few: return QStringLiteral("2 a 20");
    case Many: return QStringLiteral("Más de 20");
    default: return QStringLiteral("Cualquiera");
    }
}

QString LibraryFilter::sortLabel(int s) {
    switch (s) {
    case Name: return QStringLiteral("Nombre");
    case Created: return QStringLiteral("Creación");
    case Largest: return QStringLiteral("Tamaño");
    default: return QStringLiteral("Recientes");
    }
}

int LibraryFilter::loadSavedSort() {
    const int s = readAppSetting(QStringLiteral("home/librarySort"), int(Recent)).toInt();
    return std::clamp(s, int(Recent), int(Largest));
}

void LibraryFilter::saveSort(int sort) {
    writeAppSetting(QStringLiteral("home/librarySort"), std::clamp(sort, int(Recent), int(Largest)));
}

void sortDocuments(QVector<NotebookMeta>& docs, int sort) {
    if (sort == LibraryFilter::Name) {
        std::stable_sort(docs.begin(), docs.end(), [](const NotebookMeta& a, const NotebookMeta& b) {
            return QString::localeAwareCompare(a.title, b.title) < 0;
        });
    } else if (sort == LibraryFilter::Created) {
        std::stable_sort(docs.begin(), docs.end(),
                         [](const NotebookMeta& a, const NotebookMeta& b) { return a.created > b.created; });
    } else if (sort == LibraryFilter::Largest) {
        std::stable_sort(docs.begin(), docs.end(),
                         [](const NotebookMeta& a, const NotebookMeta& b) { return a.bytes > b.bytes; });
    } else {
        std::stable_sort(docs.begin(), docs.end(),
                         [](const NotebookMeta& a, const NotebookMeta& b) { return a.modified > b.modified; });
    }
}

// ============================================================== EmptyStateView
EmptyStateView::EmptyStateView(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_StyledBackground, false);
    m_title = new QLabel(this);
    m_title->setAlignment(Qt::AlignCenter);
    m_title->setFont(uiPxFont(21, QFont::DemiBold));
    m_bodyLabel = new QLabel(this);
    m_bodyLabel->setAlignment(Qt::AlignCenter);
    m_bodyLabel->setWordWrap(true);
    m_bodyLabel->setTextFormat(Qt::RichText);
    m_bodyLabel->setFont(uiPxFont(15, QFont::Normal));
    m_actionsBox = new QWidget(this);
    m_actionsRow = new QHBoxLayout(m_actionsBox);
    m_actionsRow->setContentsMargins(0, 0, 0, 0);
    m_actionsRow->setSpacing(8);
}

void EmptyStateView::applyTheme(const HomePalette& pal, bool dark) {
    m_pal = pal;
    m_dark = dark;
    m_title->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(pal.text.name()));
    m_bodyLabel->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(pal.muted.name()));
    m_bodyLabel->setText(bodyHtml());
    for (QWidget* w : m_actionsBox->findChildren<QWidget*>()) {
        auto* b = dynamic_cast<PillButton*>(w);
        if (!b) continue;
        b->pal = pal;
        b->dark = dark;
        b->update();
    }
    update();
}

QString EmptyStateView::bodyHtml() const {
    const tokens::Palette tk = homeTokens(m_dark);
    QString html = m_body;
    html.replace(QStringLiteral("<b>"), QStringLiteral("<span style=\"color:%1; font-weight:600;\">").arg(m_pal.text.name()));
    html.replace(QStringLiteral("</b>"), QStringLiteral("</span>"));
    html.replace(QStringLiteral("<kbd>"),
                 QStringLiteral("<span style=\"background:%1; color:%2; font-weight:600; font-size:11px;\">&nbsp;")
                     .arg(tk.raised.name(), tk.icon.name()));
    html.replace(QStringLiteral("</kbd>"), QStringLiteral("&nbsp;</span>"));
    return QStringLiteral("<div style=\"line-height:150%;\">%1</div>").arg(html);
}

void EmptyStateView::setContent(const QString& art, const QString& title, const QString& body,
                                const QVector<Action>& actions) {
    m_art = art;
    m_artSize = svgNaturalSize(QStringLiteral("empty"), art);
    m_title->setText(title);
    m_body = body;
    m_bodyLabel->setText(bodyHtml());
    while (QLayoutItem* it = m_actionsRow->takeAt(0)) {
        if (it->widget()) it->widget()->deleteLater();
        delete it;
    }
    for (const Action& a : actions) {
        auto* b = new PillButton(a.label, a.icon, a.danger, a.run, m_actionsBox);
        b->pal = m_pal;
        b->dark = m_dark;
        m_actionsRow->addWidget(b);
        b->show();
    }
    m_actionsBox->setVisible(!actions.isEmpty());
    relayout();
    update();
}

int EmptyStateView::preferredHeight() const {
    return m_artSize.height() + 8 + 10 + 28 + 6 + m_bodyLabel->heightForWidth(380) +
           (m_actionsBox->isVisible() ? 16 + 30 : 0) + 8;
}

void EmptyStateView::relayout() {
    const int w = width();
    int y = m_artSize.height() + 8 + 10;
    m_title->setGeometry(0, y, w, 28);
    y += 28 + 6;
    const int bw = std::min(380, w);
    const int bh = m_bodyLabel->heightForWidth(bw);
    m_bodyLabel->setGeometry((w - bw) / 2, y, bw, bh);
    y += bh + 16;
    m_actionsBox->adjustSize();
    m_actionsBox->setGeometry((w - m_actionsBox->width()) / 2, y, m_actionsBox->width(), 30);
}

void EmptyStateView::resizeEvent(QResizeEvent*) { relayout(); }

void EmptyStateView::paintEvent(QPaintEvent*) {
    if (m_art.isEmpty())
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor line = m_dark ? QColor(0x5A, 0x5B, 0x66) : QColor(0xC4, 0xC4, 0xCB);
    paintUiIcon(&p, QRectF((width() - m_artSize.width()) / 2.0, 0, m_artSize.width(), m_artSize.height()), m_art,
                line, QStringLiteral("empty"));
}

// ============================================================== FirstRunHint
FirstRunHint::FirstRunHint(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setFixedSize(64, 46);
}

void FirstRunHint::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor c = m_pal.faint;
    paintUiIcon(&p, QRectF(rect()), QStringLiteral("arrow"), c, QStringLiteral("empty"));
}

// ============================================================== ResultGroupLabel
ResultGroupLabel::ResultGroupLabel(const QString& title, QWidget* parent)
    : QWidget(parent), m_title(title) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setFixedHeight(26);
}

void ResultGroupLabel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    QFont f = uiPxFont(21.0, QFont::DemiBold);
    f.setLetterSpacing(QFont::AbsoluteSpacing, -0.4);
    p.setFont(f);
    p.setPen(m_pal.text);
    p.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter, m_title);
}

// ============================================================== KindTabs
namespace {
constexpr int kKinds = LibraryFilter::Pdfs + 1;

QString kindTabName(int i) {
    return i == LibraryFilter::AllKinds ? QStringLiteral("Todo") : LibraryFilter::kindLabel(i);
}
} // namespace

KindTabs::KindTabs(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFixedHeight(34);
}

void KindTabs::setCurrent(int kind) {
    m_current = kind;
    update();
}

void KindTabs::setDark(bool dark) {
    m_dark = dark;
    update();
}

QRectF KindTabs::tab(int i) const {
    const QFontMetricsF fm(uiPxFont(15.0, QFont::DemiBold));
    qreal x = 0.0;
    for (int k = 0; k < i; ++k)
        x += fm.horizontalAdvance(kindTabName(k)) + 30.0;
    return {x, 0.0, fm.horizontalAdvance(kindTabName(i)) + 26.0, qreal(height())};
}

int KindTabs::tabAt(const QPointF& pos) const {
    for (int i = 0; i < kKinds; ++i)
        if (tab(i).contains(pos))
            return i;
    return -1;
}

void KindTabs::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const SheetColors c = sheetColors(m_dark);
    for (int i = 0; i < kKinds; ++i) {
        const bool on = i == m_current;
        const QRectF r = tab(i);
        if (on || i == m_hover) {
            p.setPen(Qt::NoPen);
            p.setBrush(on ? c.fill2 : c.fill);
            p.drawRoundedRect(r, r.height() * 0.5, r.height() * 0.5);
        }
        p.setFont(uiPxFont(15.0, on ? QFont::DemiBold : QFont::Medium));
        p.setPen(on ? c.text : c.text2);
        p.drawText(r, Qt::AlignCenter, kindTabName(i));
    }
}

void KindTabs::mouseMoveEvent(QMouseEvent* event) {
    if (const int i = tabAt(event->position()); i != std::exchange(m_hover, i)) {
        setCursor(i >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void KindTabs::mouseReleaseEvent(QMouseEvent* event) {
    const int i = event->button() == Qt::LeftButton ? tabAt(event->position()) : -1;
    if (i >= 0 && i != m_current)
        emit picked(i);
}

void KindTabs::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

// ============================================================== FilterChipsBar
FilterChipsBar::FilterChipsBar(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFixedHeight(26);
}

void FilterChipsBar::applyTheme(const HomePalette& pal, bool dark) {
    m_pal = pal;
    m_dark = dark;
    update();
}

void FilterChipsBar::setTags(const QVector<TagInfo>& tags) {
    m_tags = tags;
    rebuild();
}

void FilterChipsBar::setFilter(const LibraryFilter& filter, bool documentsView) {
    m_filter = filter;
    m_docsView = documentsView;
    rebuild();
}

void FilterChipsBar::rebuild() {
    m_chips.clear();
    if (m_filter.kind != LibraryFilter::AllKinds && (!m_docsView || m_filter.kind == LibraryFilter::Folders))
        m_chips.append({LibraryFilter::kindIcon(m_filter.kind), LibraryFilter::kindLabel(m_filter.kind), 0, {}, {}});
    if (m_filter.date != LibraryFilter::AnyDate)
        m_chips.append({QStringLiteral("clock"), LibraryFilter::dateLabel(m_filter.date), 1, {}, {}});
    if (m_filter.size != LibraryFilter::AnySize)
        m_chips.append({QStringLiteral("layers"), LibraryFilter::sizeLabel(m_filter.size), 5, {}, {}});
    if (m_filter.pages != LibraryFilter::AnyPages)
        m_chips.append({QStringLiteral("pages"), LibraryFilter::pagesLabel(m_filter.pages) + (m_filter.pages == LibraryFilter::OnePage ? QStringLiteral(" página") : QStringLiteral(" páginas")), 6, {}, {}});
    for (const QString& tid : m_filter.tagIds) {
        const TagInfo* tag = findTagById(m_tags, tid);
        const QString name = tag ? tag->name : tid;
        m_chips.append({QStringLiteral("hash"), name, 3, tid, {}});
    }
    if (m_filter.sort != LibraryFilter::Recent && !m_docsView) {
        const QString sortText = (m_filter.sort == LibraryFilter::Name)
            ? QStringLiteral("Por nombre")
            : m_filter.sort == LibraryFilter::Largest ? QStringLiteral("Por tamaño") : QStringLiteral("Por creación");
        m_chips.append({QStringLiteral("sort"), sortText, 2, {}, {}});
    }
    const QFontMetrics fm(uiPxFont(13.0, QFont::DemiBold));
    qreal x = 0;
    for (Chip& c : m_chips) {
        const qreal w = 10 + (c.icon.isEmpty() ? 0 : 17) + fm.horizontalAdvance(c.label) + 5 + 12 + 8;
        c.rect = QRectF(x, 0, w, 26);
        x += w + 6;
    }
    m_hover = -1;
    update();
}

void FilterChipsBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const tokens::Palette tk = homeTokens(m_dark);
    p.setFont(uiPxFont(13.0, QFont::DemiBold));
    for (int i = 0; i < m_chips.size(); ++i) {
        const Chip& c = m_chips.at(i);
        p.setPen(Qt::NoPen);
        p.setBrush(i == m_hover ? m_pal.accentHover : tk.accent);
        p.drawRoundedRect(c.rect, 13, 13);
        qreal x = c.rect.left() + 10;
        if (!c.icon.isEmpty()) {
            paintUiIcon(&p, QRectF(x, 7, 12, 12), c.icon, tk.accentFg);
            x += 17;
        }
        p.setPen(tk.accentFg);
        p.drawText(QRectF(x, 0, c.rect.right() - x, 26), Qt::AlignLeft | Qt::AlignVCenter, c.label);
        QColor xc = tk.accentFg;
        xc.setAlphaF(0.6);
        paintUiIcon(&p, QRectF(c.rect.right() - 20, 7, 12, 12), QStringLiteral("x"), xc);
    }
}

void FilterChipsBar::mouseMoveEvent(QMouseEvent* e) {
    int h = -1;
    for (int i = 0; i < m_chips.size(); ++i)
        if (m_chips.at(i).rect.contains(e->position())) h = i;
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void FilterChipsBar::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

void FilterChipsBar::mouseReleaseEvent(QMouseEvent* e) {
    for (const Chip& c : m_chips) {
        if (!c.rect.contains(e->position()))
            continue;
        LibraryFilter f = m_filter;
        if (c.field == 0) f.kind = LibraryFilter::AllKinds;
        else if (c.field == 1) f.date = LibraryFilter::AnyDate;
        else if (c.field == 3) f.tagIds.removeAll(c.tagId);
        else if (c.field == 5) f.size = LibraryFilter::AnySize;
        else if (c.field == 6) f.pages = LibraryFilter::AnyPages;
        else f.sort = LibraryFilter::Recent;
        emit filterChanged(f);
        return;
    }
}

// ============================================================== SelectionBar
SelectionBar::SelectionBar(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    hide();
}

void SelectionBar::setDark(bool dark) {
    m_dark = dark;
    update();
}

void SelectionBar::showFor(int count, bool trash, const QRect& area) {
    m_count = count;
    m_items.clear();
    if (trash) {
        m_items.append({Restore, QStringLiteral("restore"), QStringLiteral("Restaurar"), {}});
        m_items.append({Erase, QStringLiteral("trash"), QStringLiteral("Borrar"), {}});
    } else {
        m_items.append({Move, QStringLiteral("folder"), QStringLiteral("Mover a carpeta"), {}});
        m_items.append({Tag, QStringLiteral("tag"), QStringLiteral("Etiquetar"), {}});
        m_items.append({Trash, QStringLiteral("trash"), QStringLiteral("Eliminar"), {}});
    }
    const QFontMetrics fm(uiPxFont(15, QFont::Medium));
    const int countW = 28 + QFontMetrics(uiPxFont(16.0, QFont::DemiBold)).horizontalAdvance(QStringLiteral("000 elegidos"));
    bool words = true;
    int width = 0;
    for (int pass = 0; pass < 2; ++pass) { // si no cabe con palabras, solo iconos
        int x = 18 + 7 + countW;
        for (Item& it : m_items) {
            const int w = 28 + 19 + (words && !it.label.isEmpty() ? 8 + fm.horizontalAdvance(it.label) : 0);
            it.rect = QRect(x, 40 + 7, w, 44);
            x += w + 4;
        }
        width = x - 4 + 7 + 18;
        if (width - 36 <= area.width() - 24)
            break;
        words = false;
    }
    if (!words)
        for (Item& it : m_items)
            it.label.clear();
    setGeometry(area.center().x() - width / 2, area.bottom() - 20 - 58 - 40, width, 40 + 58 + 20);
    show();
    raise();
    update();
}

QPoint SelectionBar::anchorFor(Action action) const {
    for (const Item& it : m_items)
        if (it.action == action)
            return mapToParent(it.rect.topLeft());
    return pos();
}

void SelectionBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const SheetColors c = sheetColors(m_dark);
    paintSheetPanel(p, QRectF(pill()), 26.0, c.menu, m_dark);
    p.setFont(uiPxFont(16.0, QFont::DemiBold));
    p.setPen(c.text);
    p.drawText(QRect(pill().left() + 21, pill().top(), 200, pill().height()), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("%1 %2").arg(m_count).arg(m_count == 1 ? QStringLiteral("elegido") : QStringLiteral("elegidos")));
    const qreal base = p.opacity();
    for (int i = 0; i < m_items.size(); ++i) {
        const Item& it = m_items.at(i);
        const bool enabled = m_count > 0;
        p.setOpacity(base * (enabled ? 1.0 : 0.35));
        p.setFont(uiPxFont(15, QFont::Medium));
        const QColor ink = it.action == Trash || it.action == Erase ? c.danger : c.text;
        if (i == m_hover && enabled) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.fill);
            p.drawRoundedRect(QRectF(it.rect), 19, 19);
        }
        paintUiIcon(&p, QRectF(it.rect.left() + 14, it.rect.top() + 12.5, 19, 19), it.icon, ink);
        p.setPen(ink);
        p.drawText(it.rect.adjusted(41, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, it.label);
    }
}

void SelectionBar::mouseMoveEvent(QMouseEvent* event) {
    int h = -1;
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items.at(i).rect.contains(event->pos()))
            h = i;
    const bool enabled = h >= 0 && m_count > 0;
    setCursor(enabled ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (h != m_hover) {
        m_hover = h;
        update();
    }
}

void SelectionBar::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    for (const Item& it : std::as_const(m_items)) {
        if (it.rect.contains(event->pos()) && m_count > 0) {
            emit picked(it.action);
            return;
        }
    }
}

void SelectionBar::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

// ============================================================== FilterPanel
namespace {
constexpr int kPanelW = 340;
constexpr int kChipH = 34;
constexpr int kTagRowH = 36;
} // namespace

FilterPanel::FilterPanel(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (m_closing) {
            m_closing = false;
            hide();
        }
    });
    hide();
}

void FilterPanel::applyTheme(const HomePalette& pal, bool dark) {
    m_pal = pal;
    m_dark = dark;
    update();
}

void FilterPanel::setTags(const QVector<TagInfo>& tags) {
    m_tags = tags;
    if (isVisible()) {
        layoutPanel();
        update();
    }
}

void FilterPanel::setProgress(qreal p) {
    m_progress = p;
    update();
}

void FilterPanel::popup(const QRect& anchor, const LibraryFilter& filter, bool documentsView) {
    if (!parentWidget())
        return;
    m_anim->stop();
    m_closing = false;
    if (isVisible())
        hide();

    m_anchor = anchor;
    m_filter = filter;
    m_docsView = documentsView;
    setGeometry(parentWidget()->rect());
    layoutPanel();

    m_progress = 0.0;
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
    tokens::motion::run(m_anim, 0.0, true);
}

void FilterPanel::closePanel() {
    if (!isVisible() || m_closing)
        return;
    m_closing = true;
    tokens::motion::run(m_anim, m_progress, false);
}

void FilterPanel::layoutPanel() {
    m_hits.clear();
    const QFontMetrics fm(uiPxFont(14, QFont::DemiBold));
    const qreal left = std::max(12, std::min(m_anchor.right() - kPanelW + 34, width() - kPanelW - 12));
    const qreal top = m_anchor.bottom() + 8;
    const qreal innerL = left + 18;
    const qreal innerR = left + kPanelW - 18;
    qreal y = top + 12;

    auto chipRow = [&](int field, const QVector<int>& values, auto labelFn, auto iconFn) {
        y += 16 + 6; // rótulo
        qreal x = innerL;
        for (int v : values) {
            const QString icon = iconFn(v);
            const qreal w = 28 + (icon.isEmpty() ? 0 : 17) + fm.horizontalAdvance(labelFn(v));
            if (x + w > innerR) {
                x = innerL;
                y += kChipH + 5;
            }
            m_hits.append({QRectF(x, y, w, kChipH), field, v, {}});
            x += w + 5;
        }
        y += kChipH + 12;
    };
    // Los cuatro tipos ya están a la vista en Documentos; «Carpetas» no.
    chipRow(0, m_docsView ? QVector<int>{LibraryFilter::Folders} : QVector<int>{0, 1, 2, 3, 4},
            LibraryFilter::kindLabel, LibraryFilter::kindIcon);
    const auto noIcon = [](int) { return QString(); };
    chipRow(1, {0, 1, 2, 3, 4, 5}, LibraryFilter::dateLabel, noIcon);
    chipRow(5, {0, 1, 2, 3}, LibraryFilter::sizeLabel, noIcon);
    chipRow(6, {0, 1, 2, 3}, LibraryFilter::pagesLabel, noIcon);

    if (!m_tags.isEmpty()) {
        y += 16 + 6; // rótulo Etiquetas
        for (const TagInfo& tag : m_tags) {
            m_hits.append({QRectF(innerL, y, innerR - innerL, kTagRowH), 4, 0, tag.id});
            y += kTagRowH;
        }
        y += 12;
    }

    // Pie: línea, «Restablecer» y cuenta.
    y += 10;
    m_hits.append({QRectF(innerL - 4, y - 4, fm.horizontalAdvance(QStringLiteral("Restablecer")) + 8, 22), 3, 0, {}});
    y += 14 + 14;

    const qreal panelH = y - top;
    const qreal clampedTop = std::clamp(top, 12.0, std::max(12.0, height() - panelH - 12.0));
    if (clampedTop != top) {
        const qreal dy = clampedTop - top;
        for (Hit& h : m_hits)
            h.rect.translate(0.0, dy);
    }
    m_panel = QRectF(left, clampedTop, kPanelW, panelH);
}

void FilterPanel::paintEvent(QPaintEvent*) {
    if (m_panel.isEmpty())
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const tokens::Palette tk = homeTokens(m_dark);

    tokens::motion::applyEntry(p, m_progress, QPointF(m_panel.center().x(), m_panel.top()));

    paintSheetPanel(p, m_panel, tokens::radius::Panel, sheetColors(m_dark).menu, m_dark);

    const qreal innerL = m_panel.left() + 18;
    const QFont head = uiPxFont(14.0, QFont::Medium);
    auto drawHead = [&](const QString& t, qreal yTop) {
        p.setFont(head);
        p.setPen(tk.muted);
        p.drawText(QRectF(innerL, yTop, 200, 16), Qt::AlignLeft | Qt::AlignVCenter, t);
    };

    const QFont chipFont = uiPxFont(14, QFont::DemiBold);
    // Rótulos: justo encima del primer elemento de cada sección.
    struct HeadSpec { int field; QString title; qreal offset; };
    const HeadSpec heads[] = {
        {0, QStringLiteral("Tipo"), 20.0},
        {1, QStringLiteral("Modificado"), 22.0},
        {5, QStringLiteral("Tamaño"), 22.0},
        {6, QStringLiteral("Páginas"), 22.0},
        {4, QStringLiteral("Etiquetas"), 22.0},
    };
    for (const HeadSpec& hs : heads) {
        for (const Hit& h : m_hits) {
            if (h.field == hs.field) {
                drawHead(hs.title, h.rect.top() - hs.offset);
                break;
            }
        }
    }

    const QFont tagFont = uiPxFont(15, QFont::Medium);
    p.setFont(chipFont);
    for (int i = 0; i < m_hits.size(); ++i) {
        const Hit& h = m_hits.at(i);
        if (h.field == 3) {
            p.setPen(QPen(tk.border, 1));
            p.drawLine(QPointF(innerL, h.rect.top() - 6), QPointF(m_panel.right() - 14, h.rect.top() - 6));
            p.setFont(uiPxFont(14, QFont::DemiBold));
            p.setPen(i == m_hover ? tk.text : tk.muted);
            p.drawText(h.rect, Qt::AlignCenter, QStringLiteral("Restablecer"));
            const int n = m_filter.activeCount() - int(m_filter.sort != LibraryFilter::Recent);
            p.setFont(uiPxFont(13, QFont::Normal));
            p.setPen(tk.faint);
            p.drawText(QRectF(m_panel.right() - 114, h.rect.top(), 100, h.rect.height()),
                       Qt::AlignRight | Qt::AlignVCenter,
                       n == 0 ? QStringLiteral("Sin filtros") : n == 1 ? QStringLiteral("1 activo")
                                                                     : QStringLiteral("%1 activos").arg(n));
            p.setFont(chipFont);
            continue;
        }
        if (h.field == 4) {
            const TagInfo* tag = findTagById(m_tags, h.tagId);
            if (!tag)
                continue;
            const bool on = m_filter.tagIds.contains(h.tagId);
            if (i == m_hover) {
                p.setPen(Qt::NoPen);
                p.setBrush(tk.hover);
                p.drawRoundedRect(h.rect.adjusted(-4, 0, 4, 0), 6, 6);
            }
            const QRectF box(h.rect.left(), h.rect.center().y() - 7.5, 15.0, 15.0);
            if (on) {
                p.setPen(Qt::NoPen);
                p.setBrush(tk.accent);
                p.drawRoundedRect(box, 4.0, 4.0);
                paintUiIcon(&p, box.adjusted(2.0, 2.0, -2.0, -2.0), QStringLiteral("check"), tk.accentFg);
            } else {
                const QColor boxBorder = m_dark ? QColor(255, 255, 255, 72) : QColor(0xC4, 0xC4, 0xCB);
                p.setPen(QPen(boxBorder, 1.5));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(box.adjusted(0.75, 0.75, -0.75, -0.75), 4.0, 4.0);
            }
            const QRectF dot(box.right() + 8.0, h.rect.center().y() - 3.5, 7.0, 7.0);
            p.setPen(Qt::NoPen);
            p.setBrush(tokens::folderColor(tag->colorIndex).body2);
            p.drawEllipse(dot);

            p.setFont(tagFont);
            p.setPen(on ? tk.text : tk.icon);
            const qreal tx = dot.right() + 8.0;
            const qreal tw = std::max(0.0, h.rect.right() - tx);
            p.drawText(QRectF(tx, h.rect.top(), tw, h.rect.height()), Qt::AlignLeft | Qt::AlignVCenter,
                       QFontMetrics(tagFont).elidedText(tag->name, Qt::ElideRight, int(tw)));
            p.setFont(chipFont);
            continue;
        }

        const int current = h.field == 0 ? m_filter.kind : h.field == 1 ? m_filter.date
                          : h.field == 5 ? m_filter.size : m_filter.pages;
        const bool on = current == h.value;
        const QString label = h.field == 0 ? LibraryFilter::kindLabel(h.value)
                              : h.field == 1 ? LibraryFilter::dateLabel(h.value)
                              : h.field == 5 ? LibraryFilter::sizeLabel(h.value)
                                             : LibraryFilter::pagesLabel(h.value);
        p.setPen(Qt::NoPen);
        p.setBrush(on ? tk.accent : (i == m_hover ? tk.hover : tk.raised));
        p.drawRoundedRect(h.rect, h.rect.height() / 2, h.rect.height() / 2);
        const QColor fg = on ? tk.accentFg : tk.icon;
        qreal x = h.rect.left() + 14;
        const QString icon = h.field == 0 ? LibraryFilter::kindIcon(h.value) : QString();
        if (!icon.isEmpty()) {
            paintUiIcon(&p, QRectF(x, h.rect.center().y() - 6, 12, 12), icon, fg);
            x += 17;
        }
        p.setPen(fg);
        p.drawText(QRectF(x, h.rect.top(), h.rect.right() - x, h.rect.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   label);
    }
}

void FilterPanel::mouseMoveEvent(QMouseEvent* e) {
    if (m_closing)
        return;
    int h = -1;
    for (int i = 0; i < m_hits.size(); ++i)
        if (m_hits.at(i).rect.contains(e->position())) h = i;
    if (h != m_hover) {
        m_hover = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void FilterPanel::mousePressEvent(QMouseEvent* e) {
    if (m_closing)
        return;
    if (!m_panel.contains(e->position())) {
        closePanel();
        return;
    }
    for (const Hit& h : m_hits) {
        if (!h.rect.contains(e->position()))
            continue;
        if (h.field == 0) {
            const bool off = m_docsView && m_filter.kind == h.value; // otro toque lo quita
            m_filter.kind = off ? int(LibraryFilter::AllKinds) : h.value;
        } else if (h.field == 1) {
            m_filter.date = h.value;
        } else if (h.field == 5) {
            m_filter.size = h.value;
        } else if (h.field == 6) {
            m_filter.pages = h.value;
        } else if (h.field == 4) {
            if (m_filter.tagIds.contains(h.tagId))
                m_filter.tagIds.removeAll(h.tagId);
            else
                m_filter.tagIds.append(h.tagId);
        } else {
            const int sort = m_filter.sort; // el orden no es un filtro
            m_filter = LibraryFilter{};
            m_filter.sort = sort;
        }
        update();
        emit filterChanged(m_filter);
        return;
    }
}

void FilterPanel::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        closePanel();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace finily
