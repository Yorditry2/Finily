// Tableta: pasar de página arrastrando la hoja de lado. La página de al lado asoma pegada al dedo y el
// documento solo cambia cuando llega a su sitio.
#include "core/Utils.h"
#include "ui/CanvasWidget.h"
#include "ui/CanvasWidgetInternal.h"
#include "ui/editor/EditorPageThumbs.h"

#include <QPainter>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

constexpr double kGap = 24.0;         // mesa entre las dos páginas
constexpr double kTurnShare = 0.22;   // arrastrada esta parte del ancho, al soltar pasa
constexpr double kTurnSpeed = 0.35;   // px/ms; más rápido pasa aunque el arrastre sea corto

} // namespace

class PageSwipe : public QWidget {
public:
    struct Side {
        int page = -1; // -1: por ahí no hay más páginas
        QRectF sheet;  // dónde queda en pantalla
        QColor paper;
        QByteArray key;
    };

    explicit PageSwipe(QWidget* parent)
        : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_OpaquePaintEvent);
        hide();
        connect(&m_thumbs, &PageThumbs::ready, this, qOverload<>(&QWidget::update));
        m_slide.setEasingCurve(QEasingCurve::OutCubic);
        connect(&m_slide, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            m_dx = v.toDouble();
            update();
        });
    }

    bool active() const { return !m_frame.isNull(); }
    const Side& towards(double dx) const { return dx < 0 ? m_next : m_prev; }

    void open(const QPixmap& frame, const QColor& desk, Side prev, Side next, bool canPrev, bool canNext) {
        m_frame = frame;
        m_desk = desk;
        m_prev = std::move(prev);
        m_next = std::move(next);
        m_canPrev = canPrev;
        m_canNext = canNext;
        m_dx = 0.0;
        setGeometry(parentWidget()->rect());
        show();
        raise();
    }
    void drag(double dx) {
        const double w = width();
        if ((dx < 0 && !m_canNext) || (dx > 0 && !m_canPrev))
            dx = 0.0;
        else if (towards(dx).page < 0) // primera o última: cede y vuelve
            dx = std::copysign((1.0 - 1.0 / (std::abs(dx) * 0.4 / w + 1.0)) * w, dx);
        m_dx = std::clamp(dx, -w - kGap, w + kGap);
        update();
    }
    void drop() {
        m_slide.stop();
        m_frame = {};
        m_thumbs.clear();
        hide();
    }

    double m_dx = 0.0;
    PageThumbs m_thumbs;
    QVariantAnimation m_slide;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), m_desk);
        const double dpr = devicePixelRatioF();
        const auto snap = [dpr](double x) { return std::round(x * dpr) / dpr; }; // sin emborronar la letra
        p.drawPixmap(QPointF(snap(m_dx), 0.0), m_frame);
        const Side& side = towards(m_dx);
        if (m_dx == 0.0 || side.page < 0)
            return;
        const double step = width() + kGap;
        const double x = snap(m_dx + (m_dx < 0 ? step : -step));
        p.fillRect(QRectF(x, 0, width(), height()), m_desk);
        p.setClipRect(QRectF(x, 0, width(), height()));
        const QRectF target = side.sheet.translated(x, 0.0);
        p.fillRect(target, side.paper);
        if (const QPixmap* page = m_thumbs.get(side.key)) {
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawPixmap(target, *page, QRectF(page->rect()));
        }
    }

private:
    QPixmap m_frame;
    QColor m_desk;
    Side m_prev, m_next;
    bool m_canPrev = false, m_canNext = false;
};

bool CanvasWidget::beginPageSwipe(double dx) {
    const QRectF sheet = activeFiniteSheetRect();
    if (m_doc.pageCount() < 2 || sheet.isEmpty() || dx == 0.0 || m_mode != InteractionMode::None || m_pinching)
        return false;
    // Ampliada, primero se recorre la hoja: solo pasa si el gesto empieza ya en el borde.
    const Viewport vp = m_doc.viewport();
    const double side = sheetMargins().side;
    const bool fits = sheet.width() * vp.zoom <= width() - side * 2.0 + 0.5;
    const bool canPrev = fits || vp.x >= side - sheet.left() * vp.zoom - 1.0;
    const bool canNext = fits || vp.x <= width() - side - sheet.right() * vp.zoom + 1.0;
    if (dx < 0 ? !canNext : !canPrev)
        return false;
    if (m_textEditor)
        finishTextEditor(true);
    clearPenCursor();
    if (!m_swipe)
        m_swipe = new PageSwipe(this);
    m_swipe->drop();

    const double dpr = devicePixelRatioF();
    QPixmap frame(QSize(qCeil(width() * dpr), qCeil(height() * dpr)));
    frame.setDevicePixelRatio(dpr);
    {
        QPainter p(&frame);
        composeFrame(p, rect());
    }
    const PageLook look = pageLookOf(*this);
    const auto neighbour = [&](int index) {
        PageSwipe::Side out;
        if (index < 0 || index >= m_doc.pageCount())
            return out;
        const PageData& page = m_doc.page(index);
        out.page = index;
        out.key = QByteArray::number(index);
        out.paper = page.backdrop && page.backdrop->isValid()
            ? page.backdrop->solidColor
            : effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()).background;
        QRectF paper = !page.notesSheetRect.isEmpty() ? page.notesSheetRect : sheetRectForPageFormat(m_doc.pageFormat());
        for (const ImageItem& image : page.images) {
            if (image.isPdfPage && !image.rect.isEmpty()) {
                paper = image.rect;
                break;
            }
        }
        if (paper.isEmpty()) { // pizarra sin límites entre páginas de PDF
            out.sheet = rect();
            return out;
        }
        const Viewport at = openingViewport(page);
        out.sheet = QRectF(paper.topLeft() * at.zoom + QPointF(at.x, at.y), paper.size() * at.zoom);
        QSizeF px = out.sheet.size() * dpr;
        px *= std::min(1.0, width() * dpr / px.width()); // más fina que la pantalla no hace falta
        m_swipe->m_thumbs.render(out.key, page, look, px.toSize(), 0.0);
        return out;
    };
    const int now = m_doc.currentPageIndex();
    const bool dark = m_uiDarkMode || effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()).isDark;
    // Primero la de hacia donde va el dedo.
    PageSwipe::Side ahead = neighbour(dx < 0 ? now + 1 : now - 1);
    PageSwipe::Side behind = neighbour(dx < 0 ? now - 1 : now + 1);
    if (dx < 0)
        std::swap(ahead, behind);
    m_swipe->open(frame, dark ? QColor("#0b0b0d") : QColor("#f2f2f6"), ahead, behind, canPrev, canNext);
    return true;
}

void CanvasWidget::movePageSwipe(double dx) {
    if (m_swipe && m_swipe->active())
        m_swipe->drag(dx);
}

void CanvasWidget::releasePageSwipe(double speed) {
    if (!m_swipe || !m_swipe->active())
        return;
    const double dx = m_swipe->m_dx;
    const bool back = dx * speed < 0 && std::abs(speed) > kTurnSpeed; // se arrepintió
    const bool turns = dx != 0.0 && m_swipe->towards(dx).page >= 0 && !back
        && (std::abs(dx) > width() * kTurnShare || std::abs(speed) > kTurnSpeed);
    m_swipeTarget = turns ? m_swipe->towards(dx).page : -1;
    const double end = turns ? std::copysign(width() + kGap, dx) : 0.0;
    auto& slide = m_swipe->m_slide;
    slide.stop();
    slide.setDuration(std::clamp(int(std::abs(end - dx) / 4.0), 140, 280));
    slide.setStartValue(dx);
    slide.setEndValue(end);
    disconnect(&slide, &QVariantAnimation::finished, this, nullptr);
    connect(&slide, &QVariantAnimation::finished, this, &CanvasWidget::settlePageSwipe);
    slide.start();
}

void CanvasWidget::settlePageSwipe() {
    const int target = std::exchange(m_swipeTarget, -1);
    cancelPageSwipe();
    if (target >= 0)
        goToPage(target);
}

void CanvasWidget::cancelPageSwipe() {
    m_swipeTarget = -1;
    if (m_swipe && m_swipe->active())
        m_swipe->drop();
}

} // namespace finily
