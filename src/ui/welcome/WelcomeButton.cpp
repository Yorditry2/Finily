#include "WelcomeButton.h"
#include "WelcomeDrawing.h"

#include <QEnterEvent>
#include <QFocusEvent>
#include <QFontMetricsF>
#include <QPainterPath>

namespace finily::welcome {

Button::Button(Kind kind, const QString& label, QWidget* parent)
    : QAbstractButton(parent), m_kind(kind) {
    setText(label);
    setAccessibleName(label);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::TabFocus);
    setAttribute(Qt::WA_Hover);
    m_hover.setDuration(kind == Kind::Arrow ? 200 : kind == Kind::Primary ? 150 : 450);
    QEasingCurve easing(QEasingCurve::BezierSpline);
    easing.addCubicBezierSegment({.25,.1}, {.25,1}, {1,1});
    m_hover.setEasingCurve(easing);
    connect(&m_hover, &QVariantAnimation::valueChanged, this, [this] { update(); });
}

QSize Button::sizeHint() const {
    if (m_kind == Kind::Arrow)
        return {64, 64};
    const int width = qCeil(QFontMetricsF(welcome::font(17, m_kind == Kind::Primary ? QFont::DemiBold
                                                                         : QFont::Medium)).horizontalAdvance(text()));
    return m_kind == Kind::Skip ? QSize(width + 1, 45) : QSize(width + 64, 50);
}

void Button::setAppearance(double opacity, bool night) {
    const bool changed = m_opacity != opacity || m_night != night;
    m_opacity = opacity;
    m_night = night;
    setVisible(opacity > 0);
    if (changed)
        update();
}

void Button::animateHover(bool on) {
    const double previous = m_hover.currentValue().toDouble();
    m_hover.stop();
    m_hover.setStartValue(previous);
    m_hover.setEndValue(on ? 1.0 : 0.0);
    m_hover.start();
}

void Button::enterEvent(QEnterEvent* event) {
    animateHover(true);
    QAbstractButton::enterEvent(event);
}

void Button::leaveEvent(QEvent* event) {
    animateHover(false);
    QAbstractButton::leaveEvent(event);
}

void Button::focusInEvent(QFocusEvent* event) {
    m_keyboardFocus = event->reason() == Qt::TabFocusReason || event->reason() == Qt::BacktabFocusReason;
    QAbstractButton::focusInEvent(event);
}

void Button::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double hover = m_hover.currentValue().toDouble();
    const QColor fg(m_night ? "#F5F5F7" : "#1D1D1F");
    p.setOpacity(m_opacity);
    p.setPen(Qt::NoPen);
    QRectF box(rect());
    if (m_kind == Kind::Arrow) {
        p.setBrush(fg);
        p.drawEllipse(box);
        p.translate(box.center() + QPointF(3*hover, 0));
        p.scale(26.0/24, 26.0/24);
        p.setPen(QPen(m_night ? QColor("#1D1D1F") : QColor(Qt::white),
                      1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(-7,0), QPointF(7,0));
        QPainterPath path(QPointF(1,-6));
        path.lineTo(7,0);
        path.lineTo(1,6);
        p.strokePath(path, p.pen());
        p.resetTransform();
    } else {
        p.setFont(welcome::font(17, m_kind == Kind::Primary ? QFont::DemiBold : QFont::Medium));
        if (m_kind == Kind::Primary) {
            if (isDown())
                box.adjust(width()*.015, .75, -width()*.015, -.75);
            const auto brighter = [hover](int v) { return std::min(255, qRound(v*(1 + .12*hover))); };
            p.setBrush(QColor(brighter(51), brighter(71), brighter(214)));
            p.drawRoundedRect(box, 25, 25);
            p.setPen(Qt::white);
        } else {
            p.setOpacity(m_opacity * mix(.55, 1, hover));
            p.setPen(fg);
        }
        p.drawText(box, Qt::AlignCenter, text());
    }
    if (hasFocus() && m_keyboardFocus) {
        p.setOpacity(m_opacity);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(QColor("#3347D6"), 2));
        p.drawRoundedRect(QRectF(rect()).adjusted(2,2,-2,-2), height()/2.0 - 2, height()/2.0 - 2);
    }
}

} // namespace finily::welcome
