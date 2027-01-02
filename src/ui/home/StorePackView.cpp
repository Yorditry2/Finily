#include "ui/home/StorePackView.h"

#include "engine/StoreCatalog.h"
#include "ui/UiIcons.h"
#include "ui/editor/ElementsThumbs.h"

#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {
constexpr qreal kPad = 14.0, kGap = 6.0, kTitleH = 38.0;
}

StorePackView::StorePackView(QWidget* parent)
    : QWidget(parent)
    , m_thumbs(std::make_unique<ElementsThumbs>(32 * 1024)) {
    setMouseTracking(true);
    hide();
    m_thumbs->ready = [this] { update(); };
    m_thumbs->make = [this](const QString& key) -> QPixmap {
        const auto* pieces = StoreCatalog::instance().contents(m_packId);
        const int i = key.toInt();
        if (!pieces || i >= pieces->size())
            return {};
        const elements::Offered& piece = pieces->at(i);
        const qreal dpr = devicePixelRatioF();
        if (!piece.image.isEmpty())
            return ElementsThumbs::fromFile(piece.image, int(std::ceil(104.0 * dpr)));
        PageData items = piece.drawing;
        elements::adaptInks(items, sheetColors(m_dark).menu);
        return QPixmap::fromImage(elements::renderDrawing(items, int(std::ceil(150.0 * dpr)), !m_dark));
    };
}

StorePackView::~StorePackView() = default;

void StorePackView::setPack(const QString& packId) {
    if (packId != m_packId) {
        m_packId = packId;
        m_picked.clear();
        m_cells.clear();
        m_titles.clear();
        m_hover = m_pressed = -1;
        m_thumbs->clear();
    }
    sync();
}

void StorePackView::sync() {
    const auto* pieces = m_packId.isEmpty() ? nullptr : StoreCatalog::instance().contents(m_packId);
    m_cells.resize(pieces ? pieces->size() : 0);
    for (int i = 0; i < m_cells.size(); ++i) {
        m_cells[i].owned = elements::has(pieces->at(i));
        if (m_cells[i].owned)
            m_picked.remove(i);
    }
    update();
}

bool StorePackView::hasAll() const {
    return isLoaded() && std::all_of(m_cells.cbegin(), m_cells.cend(), [](const Cell& c) { return c.owned; });
}

QVector<int> StorePackView::picked() const {
    QVector<int> out(m_picked.cbegin(), m_picked.cend());
    std::sort(out.begin(), out.end());
    return out;
}

int StorePackView::layoutFor(int width) {
    m_titles.clear();
    const auto* pieces = StoreCatalog::instance().contents(m_packId);
    if (!pieces || pieces->size() != m_cells.size())
        return 0;
    qreal y = kPad;
    QVector<QString> topics;
    for (const elements::Offered& piece : *pieces)
        if (!topics.contains(piece.topic))
            topics.append(piece.topic);
    for (const QString& topic : std::as_const(topics)) {
        if (!topic.isEmpty()) {
            m_titles.append({QRectF(kPad + 6.0, y, width - 2.0 * kPad, kTitleH), topic});
            y += kTitleH;
        }
        int column = 0;
        qreal rowH = 0.0;
        for (int i = 0; i < pieces->size(); ++i) {
            if (pieces->at(i).topic != topic)
                continue;
            const bool drawing = pieces->at(i).image.isEmpty();
            const qreal inner = width - 2.0 * kPad;
            const int columns = std::max(1, int((inner + kGap) / (drawing ? 160.0 : 112.0)));
            const qreal w = (inner - (columns - 1) * kGap) / columns;
            if (column == columns) {
                column = 0;
                y += rowH + kGap;
            }
            rowH = drawing ? 122.0 : 108.0;
            m_cells[i].rect = QRectF(kPad + column * (w + kGap), y, w, rowH);
            ++column;
        }
        y += rowH + kPad;
    }
    update();
    return int(std::ceil(y));
}

void StorePackView::applyTheme(bool dark) {
    m_dark = dark;
    m_thumbs->clear(); // la tinta de los dibujos cambia con el fondo
    update();
}

int StorePackView::cellAt(const QPointF& pos) const {
    for (int i = 0; i < m_cells.size(); ++i)
        if (m_cells.at(i).rect.contains(pos))
            return m_cells.at(i).owned ? -1 : i;
    return -1;
}

void StorePackView::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const SheetColors c = sheetColors(m_dark);
    p.setPen(QPen(c.edge, 1.0));
    p.setBrush(c.menu);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 20, 20);

    QFont f = font();
    f.setPixelSize(15);
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(c.text);
    for (const Title& t : std::as_const(m_titles))
        p.drawText(t.rect, Qt::AlignLeft | Qt::AlignVCenter, t.text);

    const bool all = hasAll(); // lo dice la cabecera: no hace falta marcarlas
    for (int i = 0; i < m_cells.size(); ++i) {
        const Cell& cell = m_cells.at(i);
        if (!cell.rect.intersects(QRectF(event->rect())))
            continue;
        const bool on = m_picked.contains(i);
        if (on || i == m_hover) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.fill);
            p.drawRoundedRect(cell.rect, 12, 12);
        }
        if (const QPixmap* pm = m_thumbs->get(QString::number(i)); pm && !pm->isNull()) {
            const QRectF box = cell.rect.adjusted(8, 8, -8, -8);
            const QSizeF size = QSizeF(pm->size()).scaled(box.size(), Qt::KeepAspectRatio);
            p.setOpacity(cell.owned && !all ? 0.38 : 1.0);
            p.drawPixmap(QRectF(box.center() - QPointF(size.width(), size.height()) / 2.0, size), *pm, QRectF(pm->rect()));
            p.setOpacity(1.0);
        }
        if (!on && (!cell.owned || all))
            continue;
        const QPointF mark = cell.rect.topRight() + QPointF(-15.0, 15.0);
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(c.accent);
            p.drawEllipse(mark, 10.0, 10.0);
        }
        paintUiIcon(&p, QRectF(mark - QPointF(7.0, 7.0), QSizeF(14.0, 14.0)), QStringLiteral("check"), on ? c.accentFg : c.text2);
    }
}

void StorePackView::mousePressEvent(QMouseEvent* event) {
    m_pressed = event->button() == Qt::LeftButton ? cellAt(event->position()) : -1;
    event->accept(); // no empieza a elegir documentos
}

void StorePackView::mouseMoveEvent(QMouseEvent* event) {
    const int now = cellAt(event->position());
    if (now == m_hover)
        return;
    m_hover = now;
    setCursor(now >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void StorePackView::mouseReleaseEvent(QMouseEvent* event) {
    const int i = std::exchange(m_pressed, -1);
    if (i < 0 || cellAt(event->position()) != i)
        return;
    if (!m_picked.remove(i))
        m_picked.insert(i);
    update();
    emit pickedChanged();
}

void StorePackView::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

void StorePackView::hideEvent(QHideEvent* event) {
    m_thumbs->clear();
    QWidget::hideEvent(event);
}

} // namespace finily
