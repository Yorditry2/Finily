#include "ui/home/ObjectCard.h"

#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"
#include "ui/home/LibraryObjects.h"

#include <QAbstractAnimation>
#include <QApplication>
#include <QContextMenuEvent>
#include <QFontMetrics>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>
#include <QTimer>
#include <QVariantAnimation>

#include <algorithm>
#include <functional>

namespace finily {
namespace {
QPainterPath starIconPath(const QRectF& target) {
    // Misma geometría que resources/icons/ui/star.svg (viewBox 24x24).
    static constexpr QPointF pts[10] = {
        {12.0, 3.5}, {14.6, 8.8}, {20.4, 9.6}, {16.2, 13.7}, {17.2, 19.5},
        {12.0, 16.8}, {6.8, 19.5}, {7.8, 13.7}, {3.6, 9.6}, {9.4, 8.8},
    };
    QPainterPath path;
    for (int i = 0; i < 10; ++i) {
        const QPointF p(target.left() + (pts[i].x() / 24.0) * target.width(),
                        target.top() + (pts[i].y() / 24.0) * target.height());
        if (i == 0)
            path.moveTo(p);
        else
            path.lineTo(p);
    }
    path.closeSubpath();
    return path;
}

class RenameKeyFilter : public QObject {
public:
    RenameKeyFilter(QObject* parent, std::function<void()> onCancel)
        : QObject(parent), m_onCancel(std::move(onCancel)) {}

protected:
    bool eventFilter(QObject* o, QEvent* e) override {
        if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
            m_onCancel();
            return true;
        }
        return QObject::eventFilter(o, e);
    }

private:
    std::function<void()> m_onCancel;
};

} // namespace

ObjectCard::ObjectCard(QWidget* parent)
    : QWidget(parent) {
    setCursor(Qt::PointingHandCursor);
    setAttribute(Qt::WA_StyledBackground, false);
    setAttribute(Qt::WA_Hover, true);
    setAutoFillBackground(false);
    setMouseTracking(true);

    m_hoverAnim = new QPropertyAnimation(this, "hoverProgress", this);
}

void ObjectCard::setHoverProgress(qreal v) {
    m_hover = std::clamp(v, 0.0, 1.0);
    update();
}

void ObjectCard::playPopIn() {
    if (m_appearFadeAnim) {
        m_appearFadeAnim->stop();
        m_appearFadeAnim->deleteLater();
        m_appearFadeAnim = nullptr;
    }

    m_appearOpacity = 0.0;
    auto* fade = new QVariantAnimation(this);
    fade->setDuration(tokens::motion::Fade);
    fade->setEasingCurve(QEasingCurve::Linear);
    fade->setStartValue(0.0);
    fade->setEndValue(1.0);
    connect(fade, &QVariantAnimation::valueChanged, this, [this](const QVariant& val) {
        m_appearOpacity = std::clamp(val.toReal(), 0.0, 1.0);
        update();
    });
    connect(fade, &QVariantAnimation::finished, this, [this, fade]() {
        if (m_appearFadeAnim == fade)
            m_appearFadeAnim = nullptr;
        m_appearOpacity = 1.0;
        update();
    });
    m_appearFadeAnim = fade;
    fade->start(QAbstractAnimation::DeleteWhenStopped);
}

void ObjectCard::setPalette(const HomePalette& pal, bool dark) {
    m_pal = pal;
    m_dark = dark;
    if (m_renameEdit)
        updateRenameStyle();
    update();
}

void ObjectCard::setSelected(bool on) {
    if (m_selected == on)
        return;
    m_selected = on;
    update();
}

void ObjectCard::setDropTarget(bool on) {
    if (m_dropTarget == on)
        return;
    m_dropTarget = on;
    update();
}

void ObjectCard::setDimmed(bool on) {
    if (m_dimmed == on)
        return;
    m_dimmed = on;
    update();
}

void ObjectCard::setFavoriteBadge(bool on) {
    if (m_favoriteBadge == on)
        return;
    m_favoriteBadge = on;
    update();
}

void ObjectCard::setFavoriteButton(bool on) {
    m_favoriteButton = on;
    update();
}

void ObjectCard::setDots(const QVector<QColor>& dots) {
    m_dots = dots;
    update();
}

void ObjectCard::setPicking(bool on) {
    if (m_picking == on)
        return;
    m_picking = on;
    update();
}

void ObjectCard::setShowDetail(bool show) {
    if (m_showDetail == show)
        return;
    m_showDetail = show;
    update();
}

void ObjectCard::setShowMoreButton(bool show) {
    if (m_showMoreButton == show)
        return;
    m_showMoreButton = show;
    update();
}

QRectF ObjectCard::tile() const {
    return QRectF(0, 0, width(), height() - 51);
}

QColor ObjectCard::tileColor() const {
    return m_dark ? QColor(QStringLiteral("#2a2a2e")) : QColor(QStringLiteral("#e4e4ea"));
}

// Marco igual para todo: fondo, contenido recortado y filo fino.
void ObjectCard::paintFrame(QPainter& painter) {
    const qreal radius = 16.0;
    QPainterPath outline;
    outline.addRoundedRect(tile().adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    painter.fillPath(outline, tileColor());
    painter.save();
    painter.setClipPath(outline);
    paintTile(painter, tile());
    painter.restore();
    painter.setPen(QPen(sheetColors(m_dark).sep, 0.75));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(outline);
}

bool ObjectCard::isActionButtonAt(const QPointF& pos) const {
    if (m_picking)
        return false;
    return (m_showMoreButton && moreButtonRect().contains(pos)) || (m_favoriteButton && starRect().contains(pos));
}

QRect ObjectCard::visualRectInCard() const {
    return tile().toAlignedRect().intersected(rect());
}

QPixmap ObjectCard::grabVisualPixmap() const {
    const QRect r = visualRectInCard();
    if (r.isEmpty())
        return {};
    constexpr qreal kDpr = 2.0;
    QPixmap pix(int(r.width() * kDpr), int(r.height() * kDpr));
    pix.setDevicePixelRatio(kDpr);
    pix.fill(Qt::transparent);
    QPainter p(&pix);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.translate(-r.topLeft());
    const_cast<ObjectCard*>(this)->paintFrame(p);
    p.end();
    return pix;
}

// Botones redondos sobre la tarjeta: estrella arriba a la derecha (como .fv en la maqueta).
QRectF ObjectCard::moreButtonRect() const {
    const QRectF v = tile();
    return QRectF(v.right() - 46.0, v.bottom() - 46.0, 36.0, 36.0);
}

QRectF ObjectCard::starRect() const {
    const QRectF v = tile();
    return QRectF(v.right() - 44.0, v.top() + 10.0, 34.0, 34.0);
}

void ObjectCard::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);

    if (m_appearOpacity < 1.0)
        painter.setOpacity(m_appearOpacity);

    const tokens::Palette tk = tokens::paletteFor(m_dark);

    const qreal itemOpacity = contentOpacity();

    painter.save();
    painter.setOpacity(painter.opacity() * itemOpacity * (m_picking && m_selected ? 0.62 : 1.0));
    paintFrame(painter);
    painter.restore();

    const qreal nameTop = tile().bottom() + 11.0;
    const qreal detailTop = nameTop + 22.0;
    const qreal w = width() - 4.0;
    QFont nf = QApplication::font();
    nf.setPixelSize(15);
    nf.setWeight(QFont::DemiBold);
    painter.save();
    painter.setOpacity(painter.opacity() * itemOpacity);
    painter.setFont(nf);
    painter.setPen(m_pal.text);
    if (!m_renameEdit) {
        const QFontMetrics fm(nf);
        const QString shown = fm.elidedText(nameText(), Qt::ElideRight, int(w));
        if (!m_highlight.isEmpty()) {
            const int at = shown.indexOf(m_highlight, 0, Qt::CaseInsensitive);
            if (at >= 0) {
                const qreal x0 = 2.0 + fm.horizontalAdvance(shown.left(at));
                const qreal mw = fm.horizontalAdvance(shown.mid(at, m_highlight.size()));
                painter.setPen(Qt::NoPen);
                painter.setBrush(m_dark ? QColor(250, 204, 21, 80) : QColor(250, 204, 21, 115));
                painter.drawRoundedRect(QRectF(x0 - 1, nameTop + 0.5, mw + 2, 19), 3, 3);
                painter.setPen(m_pal.text);
            }
        }
        painter.drawText(QRectF(2, nameTop, w, 20), Qt::AlignLeft | Qt::AlignVCenter, shown);
    }

    if (!m_renameError.isEmpty()) {
        QFont ef = QApplication::font();
        ef.setPixelSize(11);
        ef.setWeight(QFont::Medium);
        const QString errShown = QFontMetrics(ef).elidedText(m_renameError, Qt::ElideRight, int(width() - 24));
        const qreal tw = QFontMetrics(ef).horizontalAdvance(errShown);
        const qreal pw = std::min(width() - 12.0, tw + 14.0);
        const QRectF pill(0.0, nameTop + 25.0, pw, 18.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(tk.dangerSoft);
        painter.drawRoundedRect(pill, 6.0, 6.0);
        painter.setFont(ef);
        painter.setPen(tk.danger);
        painter.drawText(pill, Qt::AlignCenter, errShown);
    } else if (m_showDetail) {
        QFont df = QApplication::font();
        df.setPixelSize(13);
        df.setWeight(QFont::Medium);
        painter.setFont(df);
        const int dotsW = m_dots.isEmpty() ? 0 : int(m_dots.size()) * 6 + 3 + 5;
        const QString line = QFontMetrics(df).elidedText(m_hasDetailOverride ? m_detailOverride : detailText(),
                                                         Qt::ElideMiddle, int(w) - dotsW);
        const int tw = QFontMetrics(df).horizontalAdvance(line);
        constexpr qreal textLeft = 2.0;
        qreal x = textLeft;
        for (const QColor& dot : m_dots) { // montados uno sobre otro, con borde del fondo
            painter.setPen(QPen(tk.bg, 1.5));
            painter.setBrush(dot);
            painter.drawEllipse(QRectF(x - 0.75, detailTop + 3.25, 10.5, 10.5));
            x += 6;
        }
        painter.setPen(m_pal.muted);
        painter.drawText(QRectF(textLeft + dotsW, detailTop, tw + 2, 18),
                         Qt::AlignLeft | Qt::AlignVCenter, line);
    }
    painter.restore();

    if (m_picking) {
        const QRectF v = tile();
        const QRectF mark(v.right() - 38.0, v.top() + 10.0, 28.0, 28.0);
        const QColor blue = tokens::paletteFor(m_dark).accent;
        painter.setPen(m_selected ? QPen(Qt::white, 2.0) : QPen(QColor(0, 0, 0, 70), 1.0));
        painter.setBrush(m_selected ? blue : QColor(255, 255, 255, 225));
        painter.drawEllipse(mark.adjusted(1, 1, -1, -1));
        if (m_selected)
            paintUiIcon(&painter, mark.adjusted(6, 6, -6, -6), QStringLiteral("check"), Qt::white);
        return;
    }

#ifdef Q_OS_ANDROID
    const qreal shown = 1.0; // con el dedo no hay «pasar por encima»
#else
    const qreal shown = std::clamp((m_hover - 0.3) / 0.7, 0.0, 1.0);
#endif
    const SheetColors sc = sheetColors(m_dark);
    painter.save();
    if (m_favoriteBadge || (m_favoriteButton && shown > 0.0)) {
        const QRectF at = starRect();
        painter.setOpacity(m_appearOpacity * (m_favoriteBadge ? 1.0 : shown));
        painter.setPen(QPen(sc.edge, 0.75));
        painter.setBrush(m_favoriteBadge ? sc.menu : QColor(20, 20, 23, 185));
        painter.drawEllipse(at);
        const QPainterPath star = starIconPath(at.adjusted(6, 6, -6, -6));
        if (m_favoriteBadge)
            painter.fillPath(star, QColor(0xF5, 0xA3, 0x00));
        else
            painter.strokePath(star, QPen(Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    }
    if (m_showMoreButton && shown > 0.0) {
        const QRectF at = moreButtonRect();
        painter.setOpacity(m_appearOpacity * shown);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(20, 20, 23, 185));
        painter.drawEllipse(at);
        paintUiIcon(&painter, at.adjusted(6, 6, -6, -6), QStringLiteral("more"), Qt::white);
    }
    painter.restore();
}

bool ObjectCard::event(QEvent* event) {
    if (m_longPressTimer
        && (event->type() == QEvent::UngrabMouse || event->type() == QEvent::TouchCancel
            || event->type() == QEvent::Hide || event->type() == QEvent::WindowDeactivate)) {
        m_longPressTimer->stop();
    }
    return QWidget::event(event);
}

void ObjectCard::enterEvent(QEnterEvent*) {
    m_hoverAnim->stop();
    m_hoverAnim->setDuration(tokens::motion::Slide);
    m_hoverAnim->setEasingCurve(tokens::motion::easeOut());
    m_hoverAnim->setStartValue(m_hover);
    m_hoverAnim->setEndValue(1.0);
    m_hoverAnim->start();
}

void ObjectCard::leaveEvent(QEvent*) {
    if (m_longPressTimer)
        m_longPressTimer->stop();
    m_hoverAnim->stop();
    m_hoverAnim->setDuration(tokens::motion::Slide);
    m_hoverAnim->setEasingCurve(tokens::motion::easeOut());
    m_hoverAnim->setStartValue(m_hover);
    m_hoverAnim->setEndValue(0.0);
    m_hoverAnim->start();
}

void ObjectCard::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        m_pressPos = event->position().toPoint();
        m_draggingOut = false;
        m_longPressed = false;
        if (m_longPressTimer)
            m_longPressTimer->stop();
        m_canStartDrag = !m_renameEdit && !isActionButtonAt(event->position());
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void ObjectCard::mouseMoveEvent(QMouseEvent* event) {
    if (m_longPressTimer && m_longPressTimer->isActive()) {
        if ((event->position().toPoint() - m_pressPos).manhattanLength() >= std::max(10, QApplication::startDragDistance()))
            m_longPressTimer->stop();
    }
    if ((event->buttons() & Qt::LeftButton) && m_canStartDrag && !m_draggingOut && !m_renameEdit) {
        if ((event->position().toPoint() - m_pressPos).manhattanLength() >= QApplication::startDragDistance()) {
            m_draggingOut = true;
            m_canStartDrag = false;
            emit dragStarted(this, event->globalPosition().toPoint());
            event->accept();
            return;
        }
    }
    QWidget::mouseMoveEvent(event);
}

void ObjectCard::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        if (m_longPressTimer)
            m_longPressTimer->stop();
        const bool wasLongPressed = m_longPressed;
        m_longPressed = false;
        const bool wasDraggingOut = m_draggingOut;
        m_canStartDrag = false;

        if (wasDraggingOut || wasLongPressed) {
            m_draggingOut = false;
            event->accept();
            return;
        }

        if (rect().contains(event->pos())) {
            if (m_picking) {
                emit selectionClicked(this, event->modifiers() | Qt::ControlModifier);
                event->accept();
                return;
            }
            if (m_favoriteButton && starRect().contains(event->position())) {
                emit favoriteToggled(this);
                event->accept();
                return;
            }
            if (m_showMoreButton && moreButtonRect().contains(event->position())) {
                emit menuRequested(mapToGlobal(moreButtonRect().bottomLeft().toPoint() + QPoint(0, 4)));
                event->accept();
                return;
            }
            if (isActionButtonAt(event->position())) {
                QWidget::mouseReleaseEvent(event);
                return;
            }
            if (!m_renameEdit) {
                if (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier))
                    emit selectionClicked(this, event->modifiers());
                else
                    activate();
            }
        }
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void ObjectCard::mouseDoubleClickEvent(QMouseEvent* event) {
    // Un clic ya abre; ignorar el doble clic evita abrir dos veces.
    event->accept();
}

void ObjectCard::contextMenuEvent(QContextMenuEvent* event) {
    emit menuRequested(event->globalPos());
}

void ObjectCard::updateRenameStyle() {
    if (!m_renameEdit)
        return;
    const tokens::Palette tk = tokens::paletteFor(m_dark);
    const QColor borderCol = m_renameError.isEmpty() ? tk.accent : tk.danger;
    m_renameEdit->setStyleSheet(QStringLiteral(
        "QLineEdit { background: %1; color: %2; border: 1.5px solid %3; border-radius: 9px;"
        " padding: 0 4px; selection-background-color: rgba(10,132,255,0.24); selection-color: %2; }")
        .arg(tk.surface.name(), tk.text.name(), borderCol.name()));
}

void ObjectCard::openRenameEditor(const QString& initialText) {
    if (m_renameEdit)
        return;
    m_renameEdit = new QLineEdit(initialText, this);
    m_renameEdit->setFrame(false);
    QFont nf = QApplication::font();
    nf.setPixelSize(15);
    nf.setWeight(QFont::DemiBold);
    m_renameEdit->setFont(nf);
    updateRenameStyle();
    m_renameEdit->setGeometry(0, int(tile().bottom()) + 7, std::min(width(), 360), 28);
    m_renameEdit->installEventFilter(new RenameKeyFilter(m_renameEdit, [this] { finishRename(false); }));
    connect(m_renameEdit, &QLineEdit::textChanged, this, [this] {
        if (!m_renameError.isEmpty()) {
            m_renameError.clear();
            updateRenameStyle();
            update();
        }
    });
    connect(m_renameEdit, &QLineEdit::returnPressed, this, [this] { finishRename(true); });
    connect(m_renameEdit, &QLineEdit::editingFinished, this, [this] {
        finishRename(m_renameError.isEmpty());
    });
    m_renameEdit->show();
    m_renameEdit->setFocus(Qt::OtherFocusReason);
    m_renameEdit->selectAll();
    update();
}

void ObjectCard::beginRename() {
    if (m_renameEdit)
        return;
    m_renameError.clear();
    m_lastRenameAttempt.clear();
    openRenameEditor(renameText());
}

void ObjectCard::setRenameError(const QString& message) {
    m_renameError = message.trimmed();
    if (m_renameError.isEmpty()) {
        if (m_renameEdit)
            updateRenameStyle();
        update();
        return;
    }
    if (!m_renameEdit) {
        const QString seed = !m_lastRenameAttempt.isEmpty() ? m_lastRenameAttempt : renameText();
        openRenameEditor(seed);
    } else {
        updateRenameStyle();
        m_renameEdit->setFocus(Qt::OtherFocusReason);
        m_renameEdit->selectAll();
    }
    update();
}

void ObjectCard::finishRename(bool commit) {
    if (!m_renameEdit)
        return;
    QLineEdit* edit = m_renameEdit;
    m_renameEdit = nullptr; // evita reentrar con editingFinished
    const QString text = edit->text().trimmed();
    edit->hide();
    edit->deleteLater();
    if (commit && !text.isEmpty() && text != renameText()) {
        m_lastRenameAttempt = text;
        m_renameError.clear();
        update();
        emit renameCommitted(text);
        return;
    }
    m_renameError.clear();
    m_lastRenameAttempt.clear();
    update();
}

void ObjectCard::setHighlight(const QString& needle) {
    m_highlight = needle.trimmed();
    update();
}

void ObjectCard::setDetailOverride(const QString& detail) {
    m_detailOverride = detail;
    m_hasDetailOverride = true;
    update();
}

} // namespace finily
