#include "ui/home/HomeMotion.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/HomeTheme.h"

#include <QAbstractAnimation>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

void initOverlayWidget(QWidget* widget) {
    widget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    widget->setAttribute(Qt::WA_StyledBackground, false);
    widget->setAutoFillBackground(false);
    widget->setFocusPolicy(Qt::NoFocus);
}

template <typename T>
void discardPreviousOverlays(QWidget* host) {
    for (T* prev : host->findChildren<T*>(QString(), Qt::FindDirectChildrenOnly)) {
        prev->hide();
        prev->deleteLater();
    }
}

QFont makeUiFont(const QFont& base, qreal px, int weight) {
    QFont f = base;
    f.setPixelSize(int(px + 0.5));
    f.setWeight(QFont::Weight(weight));
    return f;
}

QSizeF logicalPixmapSize(const QPixmap& pixmap) {
    const qreal dpr = std::max<qreal>(1.0, pixmap.devicePixelRatio());
    return QSizeF(pixmap.width() / dpr, pixmap.height() / dpr);
}

QRectF clampRectInside(QRectF r, const QRectF& bounds) {
    if (r.right() > bounds.right())
        r.moveRight(bounds.right());
    if (r.left() < bounds.left())
        r.moveLeft(bounds.left());
    if (r.bottom() > bounds.bottom())
        r.moveBottom(bounds.bottom());
    if (r.top() < bounds.top())
        r.moveTop(bounds.top());
    return r;
}

} // namespace

// ======================================================== FolderZoomOverlay

void FolderZoomOverlay::play(QWidget* host, const QPixmap& oldGrid, const QPixmap& newGrid,
                             const QRect& gridRectInHost, const QColor& bgColor) {
    if (!host || gridRectInHost.isEmpty() || (oldGrid.isNull() && newGrid.isNull()))
        return;
    discardPreviousOverlays<FolderZoomOverlay>(host);
    new FolderZoomOverlay(host, oldGrid, newGrid, gridRectInHost, bgColor);
}

FolderZoomOverlay::FolderZoomOverlay(QWidget* host, const QPixmap& oldGrid, const QPixmap& newGrid,
                                     const QRect& gridRectInHost, const QColor& bgColor)
    : QWidget(host)
    , m_oldGrid(oldGrid)
    , m_newGrid(newGrid)
    , m_bgColor(bgColor) {
    initOverlayWidget(this);
    setGeometry(gridRectInHost);
    raise();
    show();

    auto* anim = new QVariantAnimation(this);
    anim->setStartValue(0.0);
    anim->setEndValue(1.0);
    anim->setDuration(tokens::motion::Fade);
    anim->setEasingCurve(QEasingCurve(QEasingCurve::Linear));
    connect(anim, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        m_progress = std::clamp(value.toReal(), 0.0, 1.0);
        update();
    });
    connect(anim, &QVariantAnimation::finished, this, &QObject::deleteLater);
    anim->start(QAbstractAnimation::DeleteWhenStopped);
}

void FolderZoomOverlay::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.fillRect(rect(), m_bgColor);

    auto draw = [&](const QPixmap& pix, qreal opacity) {
        if (pix.isNull() || opacity <= 0.001)
            return;
        p.save();
        p.setOpacity(opacity);
        p.drawPixmap(QRect(QPoint(0, 0), size()), pix);
        p.restore();
    };
    draw(m_oldGrid, 1.0 - m_progress);
    draw(m_newGrid, m_progress);
}

// ========================================================== DropZoneOverlay

DropZoneOverlay::DropZoneOverlay(QWidget* parent)
    : QWidget(parent) {
    initOverlayWidget(this);
    hide();
}

void DropZoneOverlay::setDark(bool dark) {
    if (m_dark == dark)
        return;
    m_dark = dark;
    update();
}

void DropZoneOverlay::setTargetName(const QString& targetName) {
    if (m_targetName == targetName)
        return;
    m_targetName = targetName;
    update();
}

void DropZoneOverlay::paintEvent(QPaintEvent*) {
    const QRectF panel = QRectF(rect()).adjusted(14.0, 14.0, -14.0, -14.0);
    if (panel.width() < 40.0 || panel.height() < 40.0)
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const tokens::Palette tk = tokens::paletteFor(m_dark);

    QColor fill = tk.surface;
    fill.setAlpha(242);
    const QColor dashColor = m_dark ? QColor(244, 244, 245, 90) : QColor(24, 24, 27, 90);
    QPen dashPen(dashColor, 1.5, Qt::CustomDashLine, Qt::RoundCap);
    dashPen.setDashPattern({5.0, 4.0});
    p.setPen(dashPen);
    p.setBrush(fill);
    p.drawRoundedRect(panel.adjusted(0.75, 0.75, -0.75, -0.75), 16.0, 16.0);

    constexpr qreal kCardSize = 54.0;
    constexpr qreal kTotalHeight = 108.0;
    const qreal topY = panel.center().y() - kTotalHeight / 2.0;
    const QRectF iconCard(panel.center().x() - kCardSize / 2.0, topY, kCardSize, kCardSize);

    p.setPen(QPen(tk.borderPop, 1.0));
    p.setBrush(tk.surface);
    p.drawRoundedRect(iconCard.adjusted(0.5, 0.5, -0.5, -0.5), 16.0, 16.0);

    const QRectF iconRect(iconCard.center().x() - 11.0, iconCard.center().y() - 11.0, 22.0, 22.0);
    paintUiIcon(&p, iconRect, QStringLiteral("download"), tk.text);

    p.setFont(makeUiFont(font(), 15.0, QFont::DemiBold));
    p.setPen(tk.text);
    p.drawText(QRectF(panel.left() + 24.0, iconCard.bottom() + 12.0, panel.width() - 48.0, 22.0),
               Qt::AlignHCenter | Qt::AlignVCenter, QStringLiteral("Suelta para importar"));

    const QString destination = m_targetName.isEmpty() ? QStringLiteral("Documentos") : m_targetName;
    p.setFont(makeUiFont(font(), 13.0, QFont::Normal));
    p.setPen(tk.muted);
    p.drawText(QRectF(panel.left() + 24.0, iconCard.bottom() + 36.0, panel.width() - 48.0, 20.0),
               Qt::AlignHCenter | Qt::AlignVCenter,
               QStringLiteral("PDF, PNG o JPG · se guardarán en %1").arg(destination));
}

// ========================================================= DragGhostOverlay

DragGhostOverlay::DragGhostOverlay(QWidget* parent)
    : QWidget(parent) {
    initOverlayWidget(this);
    if (parent)
        setGeometry(parent->rect());
    hide();
}

void DragGhostOverlay::updateDrag(const QPixmap& snap, const QPoint& posInHost,
                                  int count, bool dark) {
    m_snap = snap;
    m_pos = posInHost;
    m_count = count;
    m_dark = dark;
    if (parentWidget() && geometry() != parentWidget()->rect())
        setGeometry(parentWidget()->rect());
    if (m_snap.isNull()) {
        hide();
        return;
    }
    if (!isVisible()) {
        raise();
        show();
    }
    update();
}

void DragGhostOverlay::clear() {
    m_snap = QPixmap();
    m_count = 0;
    hide();
}

void DragGhostOverlay::paintEvent(QPaintEvent*) {
    if (m_snap.isNull())
        return;

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const tokens::Palette tk = tokens::paletteFor(m_dark);

    // Pequeño y a un lado del cursor: así se ve el destino que se enciende debajo.
    const QSizeF sz = logicalPixmapSize(m_snap) * 0.6;
    const QRectF localGhost(-sz.width() / 2.0, -sz.height() / 2.0, sz.width(), sz.height());
    const QPointF center = QPointF(m_pos) + QPointF(14.0 + sz.width() / 2.0, 12.0 + sz.height() / 2.0);

    p.save();
    p.setOpacity(0.96);
    p.translate(center);
    p.rotate(3.0);
    p.drawPixmap(localGhost, m_snap, QRectF(m_snap.rect()));
    p.restore();

    const QRectF safeBounds = QRectF(rect()).adjusted(8.0, 8.0, -8.0, -8.0);

    if (m_count > 1) {
        const QString badgeText = QString::number(m_count);
        const QFont badgeFont = makeUiFont(font(), 13.0, QFont::Bold);
        const qreal badgeW = std::max(22.0, QFontMetricsF(badgeFont).horizontalAdvance(badgeText) + 12.0);
        const QPointF badgeCenter(center.x() + sz.width() * 0.46, center.y() - sz.height() * 0.46);
        const QRectF badgeRect = clampRectInside(
            QRectF(badgeCenter.x() - badgeW / 2.0, badgeCenter.y() - 11.0, badgeW, 22.0), safeBounds);

        p.setPen(QPen(tk.surface, 1.5));
        p.setBrush(tk.accent);
        p.drawRoundedRect(badgeRect, 11.0, 11.0);
        p.setFont(badgeFont);
        p.setPen(tk.accentFg);
        p.drawText(badgeRect, Qt::AlignCenter, badgeText);
    }
}

} // namespace finily
