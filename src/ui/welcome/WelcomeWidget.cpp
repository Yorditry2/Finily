#include "WelcomeWidget.h"
#include "WelcomeArt.h"
#include "WelcomeButton.h"
#include "WelcomeDrawing.h"

#include <QKeyEvent>
#include <QTextLayout>
#include <QWheelEvent>

namespace finily::welcome {
namespace {

double ease(double progress, QPointF first = {.25,.1}, QPointF second = {.25,1}) {
    QEasingCurve curve(QEasingCurve::BezierSpline);
    curve.addCubicBezierSegment(first, second, {1,1});
    return curve.valueForProgress(unit(progress));
}

double textStart(int from, int to) {
    return rideSeconds(to) * (from == 0 ? .95 : .82) - (from == 0 ? .35 : 0);
}

void drawCaption(QPainter& p, QSizeF size, int index, bool night, double opacity, double offset) {
    if (index < 1 || index >= lastStop || opacity <= 0)
        return;
    const Stop& entry = stop(index);
    const double titleSize = std::clamp(size.width()*.036, 30.0, 52.0);
    const double width = std::min(620.0, size.width()*.7);
    const double titleScale = titleSize / qRound(titleSize);
    const auto layout = [](QTextLayout& text, double width, double height) {
        double y = 0;
        text.beginLayout();
        for (QTextLine line = text.createLine(); line.isValid(); line = text.createLine()) {
            line.setLineWidth(width);
            line.setPosition({0, y + (height - line.height())/2});
            y += height;
        }
        text.endLayout();
        return y;
    };
    QTextLayout title(QString::fromUtf8(entry.title), font(titleSize, QFont::DemiBold, -.03*titleSize), p.device());
    QTextLayout description(QString::fromUtf8(entry.description), font(19), p.device());
    const double titleHeight = layout(title, width/titleScale, titleSize*1.08);
    const double descriptionHeight = layout(description, width, 19*1.45);
    const double x = size.width()*.06;
    const double y = size.height()*.92 - titleHeight - 12 - descriptionHeight + offset;
    p.setPen(QColor(night ? "#F5F5F7" : "#1D1D1F"));
    p.setOpacity(opacity);
    p.save();
    p.translate(x, y);
    p.scale(titleScale, 1);
    title.draw(&p, {});
    p.restore();
    p.setOpacity(opacity*.68);
    description.draw(&p, {x,y + titleHeight + 12});
    p.setOpacity(1);
}

} // namespace

WelcomeWidget::WelcomeWidget(QWidget* parent)
    : QWidget(parent),
      m_next(new Button(Button::Kind::Arrow, tr("Siguiente"), this)),
      m_skip(new Button(Button::Kind::Skip, tr("Saltar"), this)),
      m_begin(new Button(Button::Kind::Primary, tr("Empezar"), this)) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::StrongFocus);
    m_next->setObjectName(QStringLiteral("welcomeNext"));
    m_skip->setObjectName(QStringLiteral("welcomeSkip"));
    m_begin->setObjectName(QStringLiteral("welcomeStart"));
    for (Button* button : {m_next, m_skip, m_begin}) {
        button->hide();
        button->installEventFilter(this);
    }
    connect(m_next, &Button::clicked, this, [this] { goTo(m_to + 1); });
    connect(m_skip, &Button::clicked, this, [this] { goTo(lastStop); });
    connect(m_begin, &Button::clicked, this, &WelcomeWidget::finished);
    m_timer.setTimerType(Qt::PreciseTimer);
    m_timer.setInterval(16);
    connect(&m_timer, &QTimer::timeout, this, &WelcomeWidget::tick);
}

WelcomeWidget::~WelcomeWidget() {
    clearImages();
}

void WelcomeWidget::start() {
    m_from = 0;
    m_to = 1;
    m_delay = .35;
    m_oldTextOpacity = 0;
    m_night = false;
    m_clock.start();
    setFocus(Qt::OtherFocusReason);
    tick();
}

double WelcomeWidget::elapsed() const {
    return m_clock.isValid() ? m_clock.elapsed()/1000.0 - m_delay : -.35;
}

void WelcomeWidget::goTo(int index) {
    const double t = elapsed();
    if (index < 1 || index > lastStop || index == m_to
        || (index != lastStop && t < rideSeconds(m_to)))
        return;
    m_oldTextOpacity = ease((t - textStart(m_from, m_to))/.45);
    m_from = m_to;
    m_to = index;
    m_delay = 0;
    m_clock.restart();
    setFocus(Qt::OtherFocusReason);
    tick();
}

void WelcomeWidget::tick() {
    m_frameTime = elapsed();
    const double end = m_to == lastStop ? rideSeconds(m_to) + sceneEnd(m_to)
                                        : rideSeconds(m_to)*.8 + sceneEnd(m_to);
    if (m_frameTime >= std::max(end, rideSeconds(m_to) + .6))
        m_timer.stop();
    else if (isVisible() && !m_timer.isActive())
        m_timer.start();
    layoutControls();
    update();
}

void WelcomeWidget::layoutControls() {
    const auto place = [this](Button* button, double right, double bottom) {
        const QSize size = button->sizeHint();
        button->setGeometry(qRound(right - size.width()), qRound(bottom - size.height()),
                            size.width(), size.height());
    };
    const double right = width()*.94;
    place(m_next, right, height()*.92);
    place(m_skip, right, height()*.05 + m_skip->sizeHint().height());
    place(m_begin, (width() + m_begin->sizeHint().width())/2.0, height()*.89);
    const double opacity = ease((m_frameTime - textStart(m_from, m_to))/.45);
    m_next->setAppearance(m_to < lastStop ? opacity : 0, m_night);
    const double skip = m_from == 0 ? ease((m_frameTime + .35)/.45) : 1;
    m_skip->setAppearance(m_to < lastStop ? skip : 1 - ease(m_frameTime/.45), m_night);
    m_begin->setAppearance(m_to == lastStop ? ease((m_frameTime - rideSeconds(m_to) - 1.7)/.45) : 0, false);
}

void WelcomeWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    const bool night = paintRide(p, size(), m_from, m_to, m_frameTime);
    if (m_night != night) {
        m_night = night;
        layoutControls();
    }
    drawCaption(p, size(), m_from, night, m_oldTextOpacity*(1 - ease(m_frameTime/.45)),
                14*ease(m_frameTime/.6, {.2,.7}, {.2,1}));
    const double t = m_frameTime - textStart(m_from, m_to);
    drawCaption(p, size(), m_to, night, ease(t/.45), 14*(1 - ease(t/.6, {.2,.7}, {.2,1})));
}

void WelcomeWidget::resizeEvent(QResizeEvent*) { layoutControls(); }

void WelcomeWidget::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
    case Qt::Key_Escape: goTo(lastStop); break;
    case Qt::Key_Right:
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Space:
        if (m_to < lastStop)
            goTo(m_to + 1);
        else if (m_begin->isVisible())
            m_begin->click();
        break;
    case Qt::Key_Left: goTo(m_to - 1); break;
    default: QWidget::keyPressEvent(event); return;
    }
    event->accept();
}

void WelcomeWidget::wheelEvent(QWheelEvent* event) {
    const int delta = event->pixelDelta().isNull() ? event->angleDelta().y() : event->pixelDelta().y();
    if (std::abs(delta) > 8)
        goTo(m_to + (delta < 0 ? 1 : -1));
    event->accept();
}

bool WelcomeWidget::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress && watched != m_begin) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape || key->key() == Qt::Key_Left || key->key() == Qt::Key_Right) {
            keyPressEvent(key);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void WelcomeWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (m_clock.isValid())
        tick();
}

void WelcomeWidget::hideEvent(QHideEvent* event) {
    m_timer.stop();
    QWidget::hideEvent(event);
}

} // namespace finily::welcome
