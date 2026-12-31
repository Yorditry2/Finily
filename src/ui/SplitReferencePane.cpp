#include "ui/SplitReferencePane.h"

#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/PageBackdrop.h"
#include "engine/PageLayers.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/TextEngine.h"
#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QDesktopServices>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTabletEvent>
#include <QTimer>
#include <QVariantAnimation>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace finily {

// ---------------- SplitDividerHandle ----------------

SplitDividerHandle::SplitDividerHandle(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    setCursor(Qt::SplitHCursor);
    m_pal = editorPaletteFor(false);
}

void SplitDividerHandle::applyEditorTheme(bool dark) {
    m_pal = editorPaletteFor(dark);
    update();
}

void SplitDividerHandle::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor line(128, 128, 132, 110); // se ve sobre hoja clara u oscura sin cortar la pantalla
    const qreal mid = width() * 0.5;
    p.fillRect(QRectF(mid - kLine * 0.5, 0.0, kLine, height()), line);
    const bool live = m_hovered || m_dragging;
    const qreal h = live ? 64.0 : 46.0;
    const QRectF grip(mid - 3.0, (height() - h) * 0.5, 6.0, h);
    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.surfaceSolid);
    p.drawRoundedRect(grip.adjusted(-3.0, -3.0, 3.0, 3.0), 6.0, 6.0);
    p.setBrush(live ? m_pal.text : m_pal.text2);
    p.drawRoundedRect(grip, 3.0, 3.0);

    const QRectF button = swapRect();
    p.setPen(QPen(m_pal.borderSoft, 1.0));
    p.setBrush(m_pal.surfaceSolid);
    p.drawEllipse(button.adjusted(0.5, 0.5, -0.5, -0.5));
    if (m_overSwap) { // encima del fondo entero: si no, la raya se ve a través
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.fill2);
        p.drawEllipse(button.adjusted(1.0, 1.0, -1.0, -1.0));
    }
    // Dos flechas cruzadas: cambiar de lado.
    const QPointF c = button.center();
    p.setPen(QPen(m_pal.text, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(c + QPointF(-7, -4), c + QPointF(7, -4));
    p.drawPolyline(QPolygonF{c + QPointF(3, -8), c + QPointF(7, -4), c + QPointF(3, 0)});
    p.drawLine(c + QPointF(7, 4), c + QPointF(-7, 4));
    p.drawPolyline(QPolygonF{c + QPointF(-3, 0), c + QPointF(-7, 4), c + QPointF(-3, 8)});
}

QRectF SplitDividerHandle::swapRect() const {
    return QRectF((width() - 36) * 0.5, height() * 0.5 - 84.0, 36.0, 36.0);
}

// Fuera de la raya y del botón, los toques siguen llegando a las hojas.
void SplitDividerHandle::resizeEvent(QResizeEvent*) {
    setMask(QRegion((width() - kGrab) / 2, 0, kGrab, height())
            + QRegion(swapRect().toAlignedRect(), QRegion::Ellipse));
}

void SplitDividerHandle::enterEvent(QEnterEvent*) {
    m_hovered = true;
    update();
}

void SplitDividerHandle::leaveEvent(QEvent*) {
    m_hovered = false;
    m_overSwap = false;
    update();
}

void SplitDividerHandle::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    if (swapRect().contains(event->position())) {
        emit swapRequested();
        return;
    }
    m_dragging = true;
    m_grabX = event->position().x();
    update();
}

void SplitDividerHandle::mouseMoveEvent(QMouseEvent* event) {
    if (!m_dragging) {
        const bool over = swapRect().contains(event->position());
        if (over != m_overSwap) {
            m_overSwap = over;
            setCursor(over ? Qt::PointingHandCursor : Qt::SplitHCursor);
            setToolTip(over ? tr("Intercambiar los lados") : QString());
            update();
        }
        return;
    }
    if (!(event->buttons() & Qt::LeftButton)) {
        endDrag();
        return;
    }
    if (parentWidget())
        emit draggedToParentX(int(std::lround(mapToParent(event->position()).x() - m_grabX)));
}

void SplitDividerHandle::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_dragging)
        endDrag();
}

void SplitDividerHandle::endDrag() {
    m_dragging = false;
    update();
    emit released();
}

void SplitDividerHandle::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !swapRect().contains(event->position())) {
        m_dragging = false;
        emit resetRatioRequested();
    }
}

// ---------------- SplitSideHeader ----------------

SplitSideHeader::SplitSideHeader(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
}

void SplitSideHeader::applyEditorTheme(bool dark) {
    m_pal = editorPaletteFor(dark);
    update();
}

void SplitSideHeader::setInfo(const QString& title, int page, int count, bool writing, bool board) {
    if (m_title == title && m_page == page && m_count == count && m_writing == writing && m_board == board)
        return;
    m_title = title;
    m_page = page;
    m_count = count;
    m_writing = writing;
    m_board = board;
    update();
}

QString SplitSideHeader::pagesText() const {
    return QStringLiteral("%1 de %2").arg(m_page + 1).arg(m_count);
}

qreal SplitSideHeader::pagesWidth() const {
    if (m_count < 2)
        return 0.0;
    return std::ceil(QFontMetricsF(editorTabularFont(14.0, QFont::DemiBold))
                         .horizontalAdvance(QStringLiteral("%1 de %1").arg(m_count))) + 16.0;
}

int SplitSideHeader::fitWidth(int maxWidth) const {
    const qreal name = std::min(230.0, std::ceil(QFontMetricsF(editorFont(14.0, QFont::DemiBold)).horizontalAdvance(m_title)) + 46.0);
    const qreal pages = pagesWidth();
    return std::min(maxWidth, int(5.0 + name + (pages > 0.0 ? pages + 64.0 : 0.0) + (m_board ? 38.0 : 0.0) + 4.0 + 32.0 + 6.0));
}

QRectF SplitSideHeader::zoneRect(int zone) const {
    const qreal h = 36.0, y = (height() - h) * 0.5;
    const QRectF close(width() - 38.0, y + 2.0, 32.0, 32.0);
    if (zone == Close)
        return close;
    const QRectF map(close.left() - 4.0 - (m_board ? 38.0 : 0.0), y, m_board ? 38.0 : 0.0, h);
    if (zone == Map)
        return map;
    const qreal pages = pagesWidth(), step = pages > 0.0 ? 30.0 : 0.0;
    const QRectF next(map.left() - step, y, step, h);
    if (zone == Next)
        return next;
    const QRectF count(next.left() - pages, y, pages, h);
    if (zone == Pages)
        return count;
    const QRectF prev(count.left() - step, y, step, h);
    if (zone == Prev)
        return prev;
    return QRectF(5.0, y, std::max(40.0, prev.left() - 5.0), h);
}

int SplitSideHeader::zoneAt(const QPointF& pos) const {
    for (int z = 0; z < ZoneCount; ++z)
        if (zoneRect(z).contains(pos) && !(z == Prev && m_page <= 0) && !(z == Next && m_page + 1 >= m_count))
            return z;
    return -1;
}

void SplitSideHeader::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(m_pal.border, 1.0));
    p.setBrush(m_pal.surfaceSolid);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), height() * 0.5 - 0.5, height() * 0.5 - 0.5);
    if (m_hover >= 0) {
        const QRectF on = zoneRect(m_hover);
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.hover);
        p.drawRoundedRect(on, on.height() * 0.5, on.height() * 0.5);
    }
    // El lado donde se escribe se lee más fuerte que el otro.
    const QColor ink = m_writing ? m_pal.text : m_pal.text2;
    const auto icon = [&p](const QRectF& in, qreal px, const char* name, QColor color, bool can = true) {
        color.setAlphaF(can ? color.alphaF() : 0.3);
        paintUiIcon(&p, QRectF(in.center() - QPointF(px, px) * 0.5, QSizeF(px, px)), QString::fromLatin1(name), color,
                    QStringLiteral("ui"));
    };
    const QRectF doc = zoneRect(Doc);
    p.setFont(editorFont(14.0, m_writing ? QFont::DemiBold : QFont::Medium));
    p.setPen(ink);
    const QRectF name = doc.adjusted(12.0, 0.0, -30.0, 0.0);
    p.drawText(name, Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetricsF(p.font()).elidedText(m_title, Qt::ElideRight, name.width() + 1.0));
    paintMenuChevron(p, QPointF(doc.right() - 19.0, doc.center().y()), 13.0, m_pal.text2);
    if (m_count > 1) {
        icon(zoneRect(Prev), 14.0, "chevL", ink, m_page > 0);
        icon(zoneRect(Next), 14.0, "chevR", ink, m_page + 1 < m_count);
        p.setFont(editorTabularFont(14.0, QFont::DemiBold));
        p.setPen(ink);
        p.drawText(zoneRect(Pages), Qt::AlignCenter, pagesText());
    }
    if (m_board)
        icon(zoneRect(Map), 20.0, "view-part", ink);
    icon(zoneRect(Close), 13.0, "x", ink);
}

void SplitSideHeader::contextMenuEvent(QContextMenuEvent* event) {
    emit moreRequested(geometry());
    event->accept();
}

void SplitSideHeader::mouseMoveEvent(QMouseEvent* event) {
    const int zone = zoneAt(event->position());
    if (zone == m_hover)
        return;
    m_hover = zone;
    setCursor(zone >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void SplitSideHeader::leaveEvent(QEvent*) {
    m_hover = -1;
    update();
}

void SplitSideHeader::mousePressEvent(QMouseEvent* event) {
    m_pressed = event->button() == Qt::LeftButton ? zoneAt(event->position()) : -1;
}

void SplitSideHeader::mouseReleaseEvent(QMouseEvent* event) {
    const int zone = std::exchange(m_pressed, -1);
    if (zone < 0 || zone != zoneAt(event->position()))
        return;
    const QRect anchor = zoneRect(zone).toRect().translated(pos());
    switch (zone) {
    case Doc: emit documentRequested(anchor); break;
    case Pages: emit pagesRequested(anchor); break;
    case Map: emit mapRequested(anchor); break;
    case Close: emit closeRequested(); break;
    case Prev: emit stepRequested(-1); break;
    case Next: emit stepRequested(1); break;
    default: break;
    }
}

void SplitSideHeader::wheelEvent(QWheelEvent* event) {
    if (const int dy = event->angleDelta().y())
        emit stepRequested(dy < 0 ? 1 : -1);
    event->accept();
}

// ---------------- SplitMapPopover ----------------

SplitMapPopover::SplitMapPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setCursor(Qt::OpenHandCursor);
    connect(&m_thumbs, &PageThumbs::ready, this, qOverload<>(&QWidget::update));
    hide();
}

void SplitMapPopover::load(const PageData& page, const PageLook& look, const Viewport& view, const QSize& side,
                           int maxHeight) {
    m_view = view;
    m_side = side;
    m_world = contentBounds(page);
    if (m_world.isEmpty())
        m_world = QRectF(-view.x / view.zoom, -view.y / view.zoom, side.width() / view.zoom, side.height() / view.zoom);
    const double air = std::max(m_world.width(), m_world.height()) * 0.09;
    m_world.adjust(-air, -air, air, air);
    constexpr double kWidth = 314.0;
    const double height = std::clamp(kWidth * m_world.height() / m_world.width(), 90.0, std::max(90.0, maxHeight - 16.0));
    // Si no tiene esa forma, se ve más hoja alrededor en vez de deformarla.
    const QSizeF shape = QSizeF(kWidth, height).scaled(m_world.size(), Qt::KeepAspectRatioByExpanding);
    m_world = QRectF(m_world.center() - QPointF(shape.width(), shape.height()) * 0.5, shape);
    setFixedSize(int(kWidth) + 16, int(std::lround(height)) + 16);

    PageData map = page;
    map.notesSheetRect = m_world; // se dibuja justo ese trozo
    m_key = pageContentKey(map);
    const qreal dpr = devicePixelRatioF();
    m_thumbs.render(m_key, map, look, (mapRect().size() * dpr).toSize(), 14.0 * dpr);
}

void SplitMapPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const QRectF map = mapRect();
    QPainterPath shape;
    shape.addRoundedRect(map, 14.0, 14.0);
    p.fillPath(shape, m_pal.fill1);
    if (const QPixmap* image = m_thumbs.get(m_key))
        p.drawPixmap(map, *image, QRectF(image->rect()));
    p.setClipPath(shape);
    const double k = scale();
    const QRectF seen(map.topLeft() + (QPointF(-m_view.x, -m_view.y) / m_view.zoom - m_world.topLeft()) * k,
                      m_side / m_view.zoom * k);
    QPainterPath hole;
    hole.addRoundedRect(seen, 7.0, 7.0);
    p.fillPath(shape.subtracted(hole), QColor(0, 0, 0, 71));
    p.setPen(QPen(m_pal.selectionBlue, 2.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(seen.adjusted(-1.0, -1.0, 1.0, 1.0), 8.0, 8.0);
    p.setClipping(false);
    p.setPen(QPen(m_pal.sep, 1.0));
    p.drawPath(shape);
}

void SplitMapPopover::centerOn(const QPointF& pos) {
    const QPointF world = m_world.topLeft() + (pos - mapRect().topLeft()) / scale();
    m_view.x = m_side.width() * 0.5 - world.x() * m_view.zoom;
    m_view.y = m_side.height() * 0.5 - world.y() * m_view.zoom;
    update();
    emit moved(m_view);
}

void SplitMapPopover::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    // Si ya se ve casi todo, se acerca para que elegir un trozo sirva de algo.
    const double k = scale(), w = mapRect().width();
    if (m_side.width() / m_view.zoom * k > w * 0.7)
        m_view.zoom = m_side.width() * k / (w * 0.45);
    centerOn(event->position());
}

void SplitMapPopover::mouseMoveEvent(QMouseEvent* event) {
    if (event->buttons() & Qt::LeftButton)
        centerOn(event->position());
}

void SplitMapPopover::hideEvent(QHideEvent* event) {
    EditorGlassCard::hideEvent(event);
    m_thumbs.clear();
}

// ---------------- SplitOverlay ----------------

SplitOverlay::SplitOverlay(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
    hide();
}

void SplitOverlay::applyEditorTheme(bool dark) {
    m_pal = editorPaletteFor(dark);
}

QRectF SplitOverlay::tabRect() const {
    const qreal w = std::clamp(QFontMetricsF(editorFont(13.0, QFont::DemiBold)).horizontalAdvance(m_tab) + 32.0, 90.0, 240.0);
    return {m_tabAt.x() - w * 0.4, m_tabAt.y() - 17.0, w, 34.0};
}

void SplitOverlay::showTab(const QString& title, const QPointF& at, const QRectF& target) {
    QRectF dirty = m_tab.isEmpty() ? QRectF() : tabRect();
    if (target != m_target)
        dirty |= m_target | target;
    m_tab = title;
    m_tabAt = at;
    m_target = target;
    show();
    raise();
    update((dirty | tabRect()).adjusted(-8, -8, 8, 8).toAlignedRect());
}

void SplitOverlay::showClosing(const QRectF& side) {
    if (side == m_closing)
        return;
    m_closing = side;
    setVisible(!side.isEmpty());
    raise();
    update();
}

void SplitOverlay::fly(const QImage& crop, const QRectF& from, const QRectF& to, std::function<void()> done) {
    clear();
    m_crop = crop;
    m_from = from;
    m_to = to;
    m_t = 0.0;
    m_anim = new QVariantAnimation(this);
    m_anim->setStartValue(0.0);
    m_anim->setEndValue(1.0);
    m_anim->setDuration(tokens::motion::Slide);
    m_anim->setEasingCurve(tokens::motion::easeOut());
    connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        m_t = v.toReal();
        update((m_from | m_to).adjusted(-40, -60, 40, 40).toAlignedRect());
    });
    connect(m_anim, &QVariantAnimation::finished, this, [this, done = std::move(done)] {
        clear();
        if (done)
            done();
    });
    show();
    raise();
    m_anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void SplitOverlay::clear() {
    if (auto* anim = std::exchange(m_anim, nullptr)) {
        disconnect(anim, nullptr, this, nullptr);
        anim->stop();
    }
    m_tab.clear();
    m_target = m_closing = {};
    m_crop = {};
    hide();
}

void SplitOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (!m_target.isEmpty()) {
        QColor glow = m_pal.accent;
        glow.setAlphaF(0.18);
        p.setPen(QPen(m_pal.accent, 2.5));
        p.setBrush(glow);
        p.drawRoundedRect(m_target.adjusted(8, 8, -8, -8), 16.0, 16.0);
    }
    if (!m_closing.isEmpty()) {
        QColor veil(m_pal.bg);
        veil.setAlphaF(0.72);
        p.fillRect(m_closing, veil);
        p.setPen(m_pal.text);
        p.setFont(editorFont(14.0, QFont::DemiBold));
        p.drawText(m_closing.adjusted(16, 0, -16, 0), Qt::AlignCenter | Qt::TextWordWrap, QStringLiteral("Suelta para cerrar este lado"));
    }
    if (!m_tab.isEmpty()) {
        const QRectF r = tabRect();
        p.setPen(QPen(m_pal.border, 1.0));
        p.setBrush(m_pal.surfaceSolid);
        p.drawRoundedRect(r, 12.0, 12.0);
        p.setPen(m_pal.text);
        p.setFont(editorFont(13.0, QFont::DemiBold));
        p.drawText(r.adjusted(16, 0, -16, 0), Qt::AlignCenter,
                   QFontMetricsF(p.font()).elidedText(m_tab, Qt::ElideRight, r.width() - 31.0));
    }
    if (!m_crop.isNull()) {
        const QPointF lift(0.0, -46.0 * std::sin(m_t * 3.14159265));
        const QSizeF s = m_from.size() * (1.0 - m_t) + m_to.size() * m_t;
        const QPointF c = m_from.center() * (1.0 - m_t) + m_to.center() * m_t + lift;
        const QRectF r(c - QPointF(s.width(), s.height()) * 0.5, s);
        p.setPen(QPen(QColor(0, 0, 0, 40), 4.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(-1, 0, 1, 3), 4.0, 4.0);
        p.drawImage(r, m_crop);
    }
}

// ---------------- SplitReferencePane ----------------

SplitReferencePane::SplitReferencePane(CanvasWidget* canvas, QWidget* parent)
    : QWidget(parent),
      m_canvas(canvas) {
    setMouseTracking(true);
    setFocusPolicy(Qt::NoFocus);

    m_zoomSettle = new QTimer(this);
    m_zoomSettle->setSingleShot(true);
    m_zoomSettle->setInterval(75);
    connect(m_zoomSettle, &QTimer::timeout, this, [this] {
        // Si el PDF aún no tiene el render exacto, se sigue mostrando la caché reescalada
        // (mucho mejor que el borrador de baja resolución) hasta que llegue.
        m_sharpPending = !pdfTilesExact();
        if (!m_sharpPending)
            m_cacheDirty = true;
        update();
    });

    connect(&PdfPageCache::instance(), &PdfPageCache::pageRendered, this,
            [this](const QString& path, int page) {
                if (!isVisible())
                    return;
                const PageData* pg = activePage();
                if (!pg)
                    return;
                for (const auto& img : pg->images) {
                    if (img.isPdfPage && img.pdfSourcePath == path && img.pdfPageIndex == page) {
                        // En pleno zoom el repintado nítido ya está programado: no repetirlo por cada tile.
                        if (m_zoomSettle->isActive())
                            return;
                        if (m_sharpPending) {
                            if (!pdfTilesExact())
                                return;
                            m_sharpPending = false;
                        }
                        m_cacheDirty = true;
                        update();
                        return;
                    }
                }
            });
}

SplitReferencePane::~SplitReferencePane() = default;

void SplitReferencePane::cancelActivePointer() {
    m_panning = false;
    m_tabletDown = false;
    m_contact.clear();
}

int SplitReferencePane::pageCount() const {
    if (m_source == SourceKind::OtherDocument)
        return std::max(1, int(m_externalPages.size()));
    return m_canvas ? std::max(1, m_canvas->pageCount()) : 1;
}

const PageData* SplitReferencePane::pageAt(int index) const {
    if (index < 0 || index >= pageCount())
        return nullptr;
    if (m_source == SourceKind::OtherDocument)
        return index < m_externalPages.size() ? &m_externalPages.at(index) : nullptr;
    return m_canvas ? m_canvas->pageDataAt(index) : nullptr;
}

const PageData* SplitReferencePane::activePage() const {
    return pageAt(std::clamp(m_pageIndex, 0, pageCount() - 1));
}

PageLook SplitReferencePane::look() const {
    if (m_source == SourceKind::OtherDocument)
        return {m_externalStyle.theme, m_externalStyle.customBackground, m_externalStyle.background,
                m_externalStyle.pageFormat, m_externalStyle.templateScale};
    return m_canvas ? pageLookOf(*m_canvas) : PageLook{};
}

bool SplitReferencePane::isDeskDark() const {
    return m_canvas && m_canvas->isUiDarkMode();
}

// Un solo fondo para los dos lados (el del modo de la app), así nada cambia de color al pasar de uno a otro.
QColor SplitReferencePane::deskColor() const {
    return isDeskDark() ? QColor("#0b0b0d") : QColor("#e6e6eb");
}

QRectF SplitReferencePane::activeSheetRect(const PageData& page) const {
    for (const auto& img : page.images) {
        if (img.isPdfPage && !img.rect.isEmpty())
            return img.rect;
    }
    if (!page.notesSheetRect.isEmpty())
        return page.notesSheetRect;
    return sheetRectForPageFormat(look().format);
}

void SplitReferencePane::showSameDocumentPage(int index) {
    cancelActivePointer();
    m_source = SourceKind::SameDocument;
    m_externalPages.clear();
    m_externalStyle = {};
    m_pageIndex = std::clamp(index, 0, pageCount() - 1);
    fitPageToView();
}

void SplitReferencePane::setExternalPages(QVector<PageData> pages, int initialPage, const ExternalDocStyle& style) {
    cancelActivePointer();
    m_source = SourceKind::OtherDocument;
    m_externalPages = std::move(pages);
    m_externalStyle = style;
    if (m_externalPages.isEmpty())
        m_externalPages.append(PageData{});
    m_pageIndex = std::clamp(initialPage, 0, int(m_externalPages.size()) - 1);
    fitPageToView();
}

void SplitReferencePane::setViewport(const Viewport& vp) {
    m_vp = vp;
    invalidateCache();
    update();
}

void SplitReferencePane::enterEvent(QEnterEvent* event) {
    QWidget::enterEvent(event);
    // Aquí se escribe igual que en el otro lado: mismo cursor (el del borrador lo pinta el lienzo).
    const QCursor c = m_canvas ? m_canvas->cursor() : QCursor(Qt::ArrowCursor);
    setCursor(c.shape() == Qt::BlankCursor ? QCursor(Qt::CrossCursor) : c);
}

void SplitReferencePane::syncFromCanvas() {
    if (!isVisible())
        return;
    if (m_source != SourceKind::SameDocument || !m_canvas)
        return;
    const int curCount = m_canvas->pageCount();
    m_pageIndex = std::clamp(m_pageIndex, 0, std::max(0, curCount - 1));
    if (m_pageIndex == m_canvas->currentPageIndex() || curCount != m_lastSyncedPageCount) {
        invalidateCache();
        update();
    }
    m_lastSyncedPageCount = curCount;
}

void SplitReferencePane::goToPage(int index) {
    const int clamped = std::clamp(index, 0, pageCount() - 1);
    const int delta = clamped - m_pageIndex;
    if (delta == 0)
        return;
    const PageData* before = activePage();
    const QRectF from = before ? activeSheetRect(*before) : QRectF();
    const Viewport fit = fittedViewport(size());
    const bool zoomed = std::abs(m_vp.zoom - fit.zoom) > 0.005 || std::abs(m_vp.x - fit.x) > 1.0;
    m_pageIndex = clamped;
    const PageData* now = activePage();
    if (zoomed && now && !from.isEmpty() && activeSheetRect(*now).size() == from.size()) {
        // Con zoom puesto a mano se conserva, y la hoja nueva empieza por arriba.
        m_vp.y = 108.0 - activeSheetRect(*now).top() * m_vp.zoom;
        clampView();
        invalidateCache();
        update();
    } else {
        fitPageToView();
    }
    emit pageChanged(delta);
}

// El mismo encuadre que usa el lienzo, para que al pasar de un lado a otro nada se mueva.
Viewport SplitReferencePane::fittedViewport(const QSize& size) const {
    const PageData* pg = activePage();
    if (!pg || size.width() <= 16 || size.height() <= 16)
        return m_vp;
    for (const auto& img : pg->images)
        if (img.isPdfPage && !img.rect.isEmpty())
            return fittedPdfViewport(img.rect, size);
    if (!pg->notesSheetRect.isEmpty())
        return fittedPdfViewport(pg->notesSheetRect, size);
    const PageFormat format = look().format;
    if (format != PageFormat::Infinite)
        return fittedSheetViewport(format, size);
    return fittedContentViewport(*pg, size);
}

void SplitReferencePane::fitPageToView() {
    m_vp = fittedViewport(size());
    invalidateCache();
    update();
}

// Los mismos topes que CanvasWidget::clampFiniteViewport: la hoja no se pierde de vista y, al pasar
// el lienzo a este lado, no da un salto.
void SplitReferencePane::clampView() {
    const PageData* pg = activePage();
    if (!pg || width() <= 0 || height() <= 0)
        return;
    QRectF sheet = sheetRectForPageFormat(look().format);
    for (const auto& img : pg->images) {
        if (img.isPdfPage && !img.rect.isEmpty()) {
            sheet = img.rect;
            break;
        }
    }
    if (sheet.isEmpty())
        return;
    const auto [side, top, bottom] = sheetMargins();
    const double z = m_vp.zoom;
    if (sheet.width() * z <= width() - side * 2.0 + 0.5) {
        m_vp.x = width() / 2.0 - sheet.center().x() * z;
    } else {
        const double a = side - sheet.left() * z, b = width() - side - sheet.right() * z;
        m_vp.x = std::clamp(m_vp.x, std::min(a, b), std::max(a, b));
    }
    if (sheet.height() * z <= height() - (top + bottom)) {
        m_vp.y = height() / 2.0 + kEditorCenterShiftY - sheet.center().y() * z;
    } else {
        const double a = top - sheet.top() * z, b = height() - bottom - sheet.bottom() * z;
        m_vp.y = std::clamp(m_vp.y, std::min(a, b), std::max(a, b));
    }
}

void SplitReferencePane::moveBy(double dy) {
    m_vp.y += dy;
    clampView();
    panCacheTo(m_vp);
    update();
}

QPointF SplitReferencePane::screenToWorld(const QPointF& screen) const {
    const double z = std::max(0.05, m_vp.zoom);
    return {(screen.x() - m_vp.x) / z, (screen.y() - m_vp.y) / z};
}

// ¿Ya hay render exacto (escala y zona visible) de todas las páginas PDF visibles?
// Pide el que falte, con los mismos parámetros que usa drawPdfPage.
bool SplitReferencePane::pdfTilesExact() {
    const PageData* pg = activePage();
    if (!pg)
        return true;
    const double dpr = devicePixelRatioF();
    const double k = m_vp.zoom * dpr;
    const QRectF visible(screenToWorld(QPointF(0, 0)), screenToWorld(QPointF(width(), height())));
    bool exact = true;
    for (const auto& img : pg->images) {
        if (!img.isPdfPage || img.pdfPageIndex < 0 || img.pdfSourcePath.isEmpty()
            || img.rect.width() <= 0.0 || img.rect.height() <= 0.0)
            continue;
        const QRectF vis = visible.intersected(img.rect);
        if (vis.isEmpty())
            continue;
        const QSize scaled(std::max(1, int(std::lround(img.rect.width() * k))),
                           std::max(1, int(std::lround(img.rect.height() * k))));
        const double sx = scaled.width() / img.rect.width();
        const double sy = scaled.height() / img.rect.height();
        const QRect clip = QRectF((vis.left() - img.rect.left()) * sx, (vis.top() - img.rect.top()) * sy,
                                  vis.width() * sx, vis.height() * sy)
                               .toAlignedRect()
                               .intersected(QRect(QPoint(0, 0), scaled));
        const PdfPageCache::Tile t =
            PdfPageCache::instance().requestTile(img.pdfSourcePath, img.pdfPageIndex, scaled, clip);
        if (t.image.isNull() || t.scaled != scaled || !t.clip.contains(clip))
            exact = false;
    }
    return exact;
}

void SplitReferencePane::invalidateCache() {
    m_cacheDirty = true;
    m_sharpPending = false;
    m_zoomSettle->stop();
}

// Desplaza la caché en píxeles de dispositivo enteros y renderiza solo las franjas
// descubiertas (en vez de repintar todo el panel por cada evento de ratón/lápiz).
void SplitReferencePane::panCacheTo(const Viewport& target) {
    const double dpr = devicePixelRatioF();
    const bool usable = !m_cacheDirty && !m_cache.isNull() && !zoomSettling()
        && m_cache.devicePixelRatio() == dpr
        && std::abs(m_cacheVp.zoom - target.zoom) < 1e-9
        && m_cache.width() == int(std::ceil(width() * dpr))
        && m_cache.height() == int(std::ceil(height() * dpr));
    if (!usable) {
        invalidateCache();
        return;
    }
    const int dx = int(std::lround((target.x - m_cacheVp.x) * dpr));
    const int dy = int(std::lround((target.y - m_cacheVp.y) * dpr));
    if (dx == 0 && dy == 0)
        return;
    const int W = m_cache.width();
    const int H = m_cache.height();
    if (std::abs(dx) >= W || std::abs(dy) >= H) {
        invalidateCache();
        return;
    }

    // contenido nuevo(x, y) = contenido viejo(x - dx, y - dy)
    const int bpl = m_cache.bytesPerLine();
    uchar* bits = m_cache.bits();
    const int copyBytes = (W - std::abs(dx)) * 4;
    const int dstOff = std::max(dx, 0) * 4;
    const int srcOff = std::max(-dx, 0) * 4;
    auto moveRow = [&](int dstY, int srcY) {
        std::memmove(bits + qsizetype(dstY) * bpl + dstOff, bits + qsizetype(srcY) * bpl + srcOff, size_t(copyBytes));
    };
    if (dy > 0) {
        for (int y = H - 1; y >= dy; --y) moveRow(y, y - dy);
    } else {
        for (int y = 0; y < H + dy; ++y) moveRow(y, y - dy);
    }

    m_cacheVp.x += dx / dpr;
    m_cacheVp.y += dy / dpr;

    // Franjas descubiertas (+1 px de solape para evitar costuras de redondeo).
    const double pad = 1.0 / dpr;
    const double w = width();
    const double h = height();
    QVector<QRectF> strips;
    if (dx > 0) strips.push_back(QRectF(0, 0, dx / dpr + pad, h));
    else if (dx < 0) strips.push_back(QRectF(w + dx / dpr - pad, 0, -dx / dpr + pad, h));
    if (dy > 0) strips.push_back(QRectF(0, 0, w, dy / dpr + pad));
    else if (dy < 0) strips.push_back(QRectF(0, h + dy / dpr - pad, w, -dy / dpr + pad));
    rebuildCache(strips);
}

void SplitReferencePane::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const QSize was = event->oldSize();
    const Viewport old = fittedViewport(was);
    if (!was.isValid() || was.isEmpty()
        || (std::abs(old.zoom - m_vp.zoom) < 0.005 && std::abs(old.x - m_vp.x) < 1.0 && std::abs(old.y - m_vp.y) < 1.0)) {
        fitPageToView();
        return;
    }
    // Con zoom puesto a mano se conserva el punto que estaba en el centro.
    m_vp.x += (width() - was.width()) * 0.5;
    m_vp.y += (height() - was.height()) * 0.5;
    clampView();
    invalidateCache();
}

void SplitReferencePane::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    cancelActivePointer();
    m_forwarding = false;
    m_cache = QImage();
    m_cacheDirty = true;
}

void SplitReferencePane::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    if (!m_tabletDown && m_panning)
        cancelActivePointer();
}

void SplitReferencePane::rebuildCache(const QVector<QRectF>& strips) {
    const double dpr = devicePixelRatioF();
    const QSize pixels(std::max(1, int(std::ceil(width() * dpr))),
                       std::max(1, int(std::ceil(height() * dpr))));
    QVector<QRectF> work = strips;
    if (m_cache.size() != pixels || m_cache.devicePixelRatio() != dpr) {
        m_cache = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        m_cache.setDevicePixelRatio(dpr);
        work.clear(); // tamaño nuevo: render completo
    }
    // Render parcial: la caché ya fue desplazada y m_cacheVp ya describe su contenido.
    const bool partial = !work.isEmpty();
    const Viewport vp = partial ? m_cacheVp : m_vp;
    if (!partial)
        work = {QRectF(0, 0, width(), height())};

    const PageLook lk = look();
    const ThemeConfig theme = effectiveThemeConfig(lk.theme, lk.customBackground);
    const QColor deskColor = this->deskColor();

    const PageData* pg = activePage();
    if (!pg) {
        m_cache.fill(deskColor);
        m_cacheVp = vp;
        m_cacheDirty = false;
        return;
    }

    QPainter p(&m_cache);
    for (const QRectF& strip : work) {
        p.save();
        p.setClipRect(strip);
        p.fillRect(strip, deskColor);
        p.translate(vp.x, vp.y);
        p.scale(vp.zoom, vp.zoom);
        const double invZ = 1.0 / std::max(0.05, vp.zoom);
        const QRectF visible((strip.left() - vp.x) * invZ, (strip.top() - vp.y) * invZ,
                             strip.width() * invZ, strip.height() * invZ);

        bool hasPdf = false;
        for (const auto& img : pg->images) {
            if (img.isPdfPage && !img.rect.isEmpty()) {
                hasPdf = true;
                break;
            }
        }
        const QRectF sheet = hasPdf ? QRectF() : activeSheetRect(*pg);
        const BackgroundTemplate tpl = pg->background.value_or(lk.tpl);
        const double tplScale = lk.templateScale;

        const bool hasBackdrop = pg->backdrop && pg->backdrop->isValid();
        const ThemeConfig pageTheme = hasBackdrop ? effectiveThemeConfig(theme.id, pg->backdrop->solidColor) : theme;

        if (!hasPdf && !sheet.isEmpty()) {
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.fillRect(sheet, theme.background);
            if (hasBackdrop)
                drawPageBackdrop(p, sheet, *pg->backdrop);
            p.save();
            p.setClipRect(sheet, Qt::IntersectClip);
            drawBackgroundTemplate(p, tpl, pageTheme, vp, sheet.intersected(visible), tplScale, sheet);
            p.restore();
            p.setPen(QPen(theme.isDark ? QColor(255, 255, 255, 38) : QColor(15, 23, 42, 36), 1.2 / vp.zoom));
            p.setBrush(Qt::NoBrush);
            p.drawRect(sheet);
            p.restore();
            p.setClipRect(sheet, Qt::IntersectClip);
        } else if (!hasPdf) {
            p.fillRect(visible, theme.background);
            if (hasBackdrop)
                drawPageBackdrop(p, visible, *pg->backdrop);
            drawBackgroundTemplate(p, tpl, pageTheme, vp, visible, tplScale);
        }

        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        for (const auto& img : pg->images) {
            if (img.isPdfPage && img.rect.intersects(visible)) {
                p.fillRect(img.rect, Qt::white);
                drawPdfPage(p, img, vp, dpr, visible);
            }
        }

        const bool lightBackdrop = pg->backdrop && pg->backdrop->isValid()
            && pg->backdrop->solidColor.lightness() > 140;
        const bool lightHlBg = !theme.isDark || hasPdf || lightBackdrop;
        const bool hlBehindInk = m_canvas ? m_canvas->highlighterDrawBehindInk() : true;

        for (const LayerSlice& slice : pageSlices(*pg)) {
            p.save();
            p.setOpacity(p.opacity() * slice.opacity);
            for (const auto& img : slice.images) {
                if (!img.image.isNull() && img.rect.intersects(visible))
                    drawImageItem(p, img, img.image);
            }
            for (const auto& sh : slice.shapes) {
                if (sh.kind == ShapeKind::ShadedRegion && sh.bounds.intersects(visible))
                    drawShape(p, sh);
            }
            auto drawHl = [&] {
                for (const auto& st : slice.strokes) {
                    if (st.tool == ToolType::Highlighter && st.bounds.intersects(visible))
                        drawStroke(p, st, lightHlBg);
                }
            };
            auto drawShapesFg = [&] {
                for (const auto& sh : slice.shapes) {
                    if (sh.kind != ShapeKind::ShadedRegion && sh.bounds.intersects(visible))
                        drawShape(p, sh);
                }
            };
            auto drawInk = [&] {
                for (const auto& st : slice.strokes) {
                    if (st.tool != ToolType::Highlighter && st.bounds.intersects(visible))
                        drawStroke(p, st, lightHlBg);
                }
            };
            if (hlBehindInk) {
                drawHl();
                drawShapesFg();
                drawInk();
            } else {
                drawShapesFg();
                drawInk();
                drawHl();
            }
            for (const auto& tx : slice.texts) {
                if (tx.bounds.isEmpty() || tx.bounds.intersects(visible))
                    drawRichTextItem(p, tx, pageTheme.isDark);
            }
            p.restore();
        }
        for (const auto& na : pg->noteAnchors) {
            drawNoteAnchor(p, na, false);
        }

        p.restore();
    }

    m_cacheVp = vp;
    m_cacheDirty = false;
}

void SplitReferencePane::paintEvent(QPaintEvent*) {
    const double dpr = devicePixelRatioF();
    const QSize pixels(std::max(1, int(std::ceil(width() * dpr))),
                       std::max(1, int(std::ceil(height() * dpr))));
    const bool zoomInFlight = zoomSettling() && !m_cache.isNull()
        && m_cache.size() == pixels && m_cache.devicePixelRatio() == dpr;
    if (!zoomInFlight && (m_cacheDirty || m_cache.size() != pixels || m_cache.devicePixelRatio() != dpr))
        rebuildCache();

    QPainter p(this);
    if (zoomSettling() && m_cacheVp.zoom > 0.0
        && std::abs(m_cacheVp.zoom - m_vp.zoom) > 1e-9) {
        // Zoom en curso: se reescala la caché vieja al instante y se repinta nítido al asentarse.
        p.fillRect(rect(), deskColor());
        const double k = m_vp.zoom / m_cacheVp.zoom;
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        p.translate(m_vp.x - m_cacheVp.x * k, m_vp.y - m_cacheVp.y * k);
        p.scale(k, k);
    }
    p.drawImage(QPointF(0, 0), m_cache);
}

bool SplitReferencePane::tryActivateLinkAt(const QPointF& world) {
    const PageData* pg = activePage();
    if (!pg)
        return false;

    const double pad = 4.0 / std::max(0.2, m_vp.zoom);
    for (const auto& na : pg->noteAnchors) {
        if (noteAnchorBadgeRect(na).adjusted(-pad, -pad, pad, pad).contains(world)) {
            for (int i = 0; i < pageCount(); ++i) {
                const PageData* p = pageAt(i);
                if (p && p->id == na.targetPageId) {
                    // Con el mismo documento en los dos lados, el otro enseña el destino y este se queda.
                    if (m_source == SourceKind::SameDocument)
                        emit noteTapped(i, na.targetAnchorId);
                    else
                        goToPage(i);
                    return true;
                }
            }
        }
    }

    for (const auto& img : pg->images) {
        if (!img.isPdfPage || img.pdfPageIndex < 0 || img.pdfSourcePath.isEmpty()
            || !img.rect.contains(world))
            continue;
        const QPointF norm((world.x() - img.rect.left()) / img.rect.width(),
                           (world.y() - img.rect.top()) / img.rect.height());
        const auto links = PdfPageCache::linksForPage(img.pdfSourcePath, img.pdfPageIndex);
        for (const auto& lnk : links) {
            if (!lnk.rectNorm.contains(norm))
                continue;
            if (lnk.targetPage >= 0) {
                if (m_source == SourceKind::OtherDocument) {
                    // La página del PDF no siempre cae en el mismo número de este documento.
                    for (int i = 0; i < pageCount(); ++i) {
                        const auto& images = pageAt(i)->images;
                        if (std::any_of(images.cbegin(), images.cend(), [&](const ImageItem& other) {
                                return other.isPdfPage && other.pdfSourcePath == img.pdfSourcePath
                                    && other.pdfPageIndex == lnk.targetPage;
                            })) {
                            goToPage(i);
                            break;
                        }
                    }
                } else if (m_canvas) {
                    const int nbIdx = m_canvas->notebookPageIndexForPdfPage(img.pdfSourcePath, lnk.targetPage);
                    if (nbIdx >= 0)
                        goToPage(nbIdx);
                }
                return true;
            }
            const QString scheme = lnk.url.scheme().toLower();
            if (lnk.url.isValid() && (scheme == QLatin1String("http") || scheme == QLatin1String("https"))) {
                QDesktopServices::openUrl(lnk.url);
                return true;
            }
        }
    }
    return false;
}

bool SplitReferencePane::overNoteBadge(const QPointF& world) const {
    const PageData* pg = activePage();
    const double pad = 4.0 / std::max(0.2, m_vp.zoom);
    return pg && std::any_of(pg->noteAnchors.cbegin(), pg->noteAnchors.cend(), [&](const NoteAnchor& na) {
        return noteAnchorBadgeRect(na).adjusted(-pad, -pad, pad, pad).contains(world);
    });
}

// La mano, la barra espaciadora, Ctrl (seguir enlaces) y los números de apunte no escriben: mueven o navegan.
bool SplitReferencePane::writesHere(const QPointF& pos, Qt::KeyboardModifiers mods) const {
    return m_canvas && m_activate && m_canvas->tool() != ToolType::Hand
        && m_canvas->cursor().shape() != Qt::OpenHandCursor && !mods.testFlag(Qt::ControlModifier)
        && !overNoteBadge(screenToWorld(pos));
}

void SplitReferencePane::sendTablet(const QTabletEvent& e, QEvent::Type type) const {
    QTabletEvent copy(type, e.pointingDevice(), m_canvas->mapFromGlobal(e.globalPosition()), e.globalPosition(),
                      e.pressure(), e.xTilt(), e.yTilt(), e.tangentialPressure(), e.rotation(), e.z(),
                      e.modifiers(), type == QEvent::TabletMove ? Qt::NoButton : Qt::LeftButton, e.buttons());
    copy.setTimestamp(e.timestamp());
    QCoreApplication::sendEvent(m_canvas, &copy);
}

void SplitReferencePane::sendMouse(const QMouseEvent& e) const {
    QMouseEvent copy(e.type(), m_canvas->mapFromGlobal(e.globalPosition()), e.globalPosition(), e.button(),
                     e.buttons(), e.modifiers(), e.pointingDevice());
    copy.setTimestamp(e.timestamp());
    QCoreApplication::sendEvent(m_canvas, &copy);
}

// Trae el lienzo a este lado y le entrega el apoyo completo. Qt sigue mandando aquí los eventos hasta
// soltar (este widget recibió el primero), así que se le reenvían en coordenadas de la ventana.
void SplitReferencePane::startWriting() {
    const auto contact = std::exchange(m_contact, {});
    const bool tablet = m_tabletDown; // al cambiar de documento se suelta el gesto; este sigue
    m_forwarding = m_activate();
    m_tabletDown = tablet;
    for (size_t i = 0; m_forwarding && i < contact.size(); ++i)
        sendTablet(*contact[i], i == 0 ? QEvent::TabletPress : QEvent::TabletMove);
}

void SplitReferencePane::beginPan(const QPointF& screenPos) {
    m_panning = true;
    m_panStartScreen = screenPos;
    m_panStartVp = QPointF(m_vp.x, m_vp.y);
}

void SplitReferencePane::movePan(const QPointF& screenPos) {
    if (!m_panning)
        return;
    const QPointF delta = screenPos - m_panStartScreen;
    const double was = m_vp.y;
    m_vp.x = m_panStartVp.x() + delta.x();
    m_vp.y = m_panStartVp.y() + delta.y();
    clampView();
    panCacheTo(m_vp);
    update();
    emit movedByUser(m_vp.y - was);
}

void SplitReferencePane::endPan(const QPointF& screenPos) {
    if (!m_panning)
        return;
    m_panning = false;
    if (pointDistance(screenPos, m_panStartScreen) < 6.0)
        tryActivateLinkAt(screenToWorld(screenPos));
}

void SplitReferencePane::wheelEvent(QWheelEvent* event) {
    event->accept();
    // Igual que el lienzo: la rueda desplaza y con Ctrl acerca o aleja.
    if (!event->modifiers().testFlag(Qt::ControlModifier)) {
        QPointF d(event->pixelDelta());
        if (d.isNull()) {
            d = QPointF(event->angleDelta()) * 1.2;
            if (event->modifiers().testFlag(Qt::ShiftModifier) && d.x() == 0.0)
                d = QPointF(d.y(), 0.0);
        }
        const double was = m_vp.y;
        m_vp.x += d.x();
        m_vp.y += d.y();
        clampView();
        panCacheTo(m_vp);
        update();
        emit movedByUser(m_vp.y - was);
        return;
    }
    const double delta = event->pixelDelta().isNull() ? event->angleDelta().y() : event->pixelDelta().y() * 2.0;
    if (std::abs(delta) < 1e-3)
        return;
    const QPointF pos = event->position();
    const double nextZoom = std::clamp(m_vp.zoom * std::exp(delta * 0.0015), 0.2, 8.0);
    const QPointF worldBefore = screenToWorld(pos);
    m_vp.zoom = nextZoom;
    m_vp.x = pos.x() - worldBefore.x() * nextZoom;
    m_vp.y = pos.y() - worldBefore.y() * nextZoom;
    clampView();
    // Al alejar, la caché reescalada deja huecos en los bordes: se repinta directo
    // (la vista general del PDF ya está en memoria). Al acercar, reescalar sí cubre todo.
    if (!m_cache.isNull() && delta > 0) {
        m_sharpPending = false;
        m_zoomSettle->start(); // reescala la caché al vuelo y repinta nítido a los ~75 ms
    } else {
        invalidateCache();
    }
    update();
}

void SplitReferencePane::mousePressEvent(QMouseEvent* event) {
    if (m_tabletDown)
        return;
    m_forwarding = false;
    emit pressed();
    // El dedo llega como ratón simulado: sigue moviendo la hoja, nunca escribe.
    if (event->button() == Qt::LeftButton && event->source() == Qt::MouseEventNotSynthesized
        && writesHere(event->position(), event->modifiers())) {
        startWriting();
        if (m_forwarding) {
            sendMouse(*event);
            return;
        }
    }
    beginPan(event->position());
}

void SplitReferencePane::mouseMoveEvent(QMouseEvent* event) {
    if (m_tabletDown)
        return;
    if (m_forwarding) {
        sendMouse(*event);
        m_forwarding = event->buttons() != Qt::NoButton;
        return;
    }
    if (m_panning && event->buttons() == Qt::NoButton) {
        endPan(event->position());
        return;
    }
    movePan(event->position());
}

void SplitReferencePane::mouseReleaseEvent(QMouseEvent* event) {
    if (m_tabletDown)
        return;
    if (m_forwarding) {
        sendMouse(*event);
        m_forwarding = event->buttons() != Qt::NoButton;
        return;
    }
    endPan(event->position());
}

void SplitReferencePane::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !writesHere(event->position(), event->modifiers()))
        fitPageToView();
}

void SplitReferencePane::tabletEvent(QTabletEvent* event) {
    event->accept();
    const bool release = event->type() == QEvent::TabletRelease;
    if (event->type() == QEvent::TabletPress && !m_tabletDown) {
        m_tabletDown = true;
        m_forwarding = false;
        emit pressed();
        if ((event->button() == Qt::LeftButton || event->button() == Qt::NoButton)
            && writesHere(event->position(), event->modifiers()))
            m_contact.emplace_back(event->clone());
        else
            beginPan(event->position());
        m_penLift.press(event->position(), event->pressure(), event->timestamp());
    } else if (!m_tabletDown) {
        return;
    } else if (m_forwarding) {
        sendTablet(*event, event->type());
        if (release)
            m_tabletDown = m_forwarding = false;
        return;
    } else if (!m_contact.empty() && !release) {
        // La tableta a veces avisa de un apoyo que no existe (el lápiz pasa por el aire). Mientras no
        // haya presión de tinta no se traslada nada; lo que tarda en llegar se guarda y se entrega.
        const QTabletEvent& first = *m_contact.front();
        if (pointDistance(first.globalPosition(), event->globalPosition()) > 14.0 || m_contact.size() >= 8
            || event->timestamp() > first.timestamp() + 65)
            m_contact.clear();
        m_contact.emplace_back(event->clone());
    }

    auto resolveContactFilterLevel = []() -> size_t {
        int lvl = cachedContactFilterLevel();
        if (lvl < 0) {
            lvl = std::clamp(readAppSetting(QStringLiteral("tablet/contactFilter"), 1).toInt(), 0, 2);
            setCachedContactFilterLevel(lvl);
        }
        return size_t(lvl);
    };
    if (!m_contact.empty()) {
        // Los mismos umbrales que CanvasWidget::tabletEvent (Ajustes → Filtro de toques fantasma).
        const auto level = resolveContactFilterLevel();
        const ToolType tool = m_canvas->tool();
        const bool ink = event->pointerType() == QPointingDevice::PointerType::Eraser || tool == ToolType::Pen
            || tool == ToolType::Ballpoint || tool == ToolType::Highlighter || tool == ToolType::Shape
            || tool == ToolType::Eraser;
        const bool measures = event->pointingDevice()
            && event->pointingDevice()->capabilities().testFlag(QInputDevice::Capability::Pressure);
        if (!release && (!ink || !measures || event->pressure() >= kPenTouch[level])) {
            startWriting();
            if (!m_forwarding)
                beginPan(event->position()); // no se pudo trasladar: que al menos no parezca muerto
        } else if (release) {
            // Un punto muy suave sin moverse también cuenta.
            double most = 0.0, travel = pointDistance(m_contact.front()->globalPosition(), event->globalPosition());
            for (const auto& e : m_contact)
                most = std::max(most, e->pressure());
            if (travel <= 6.0 && most >= kPenLift[level]) {
                startWriting();
                if (m_forwarding)
                    sendTablet(*event, QEvent::TabletRelease);
            }
            m_contact.clear();
            m_forwarding = false;
        }
    } else if (event->type() == QEvent::TabletMove) {
        const auto level = resolveContactFilterLevel();
        if (!m_penLift.holds(event->position(), event->pressure(), event->timestamp(), kPenLift[level]))
            movePan(event->position());
    } else if (release) {
        endPan(event->position());
    }
    if (release)
        m_tabletDown = false;
}

} // namespace finily
