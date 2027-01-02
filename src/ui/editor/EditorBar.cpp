#include "ui/editor/EditorBar.h"

#include "core/Utils.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorPenDrawing.h"

#include <QFontMetricsF>
#include <QGraphicsOpacityEffect>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QTimer>
#include <QVariantAnimation>

#include <algorithm>
#include <cmath>
#include <utility>

namespace finily {

namespace {
constexpr qreal kGrip = 16.0;   // el asa para mover la barra
constexpr qreal kGap = 2.0;     // entre piezas
constexpr qreal kGroup = 17.0;  // entre grupos, con la rayita en medio
constexpr qreal kEnd = 10.0;    // antes de la curva del final
constexpr qreal kButton = 42.0;
constexpr qreal kButtonRadius = 14.0;
constexpr qreal kKnob = 9.0;
constexpr qreal kRestStrength = 0.78;
constexpr int kRestDelay = 1500;

QColor blend(const QColor& a, const QColor& b, qreal t) {
    const auto mix = [t](int x, int y) { return int(std::lround(x + (y - x) * t)); };
    return QColor(mix(a.red(), b.red()), mix(a.green(), b.green()), mix(a.blue(), b.blue()));
}
} // namespace

EditorBar::EditorBar(QWidget* parent)
    : EditorGlassCard(parent), m_repeat(new QTimer(this)), m_longPress(new QTimer(this)) {
    setCornerRadius(thick() * 0.5);
    setMouseTracking(true);
    m_longPress->setSingleShot(true);
    m_longPress->setInterval(600);
    connect(m_longPress, &QTimer::timeout, this, [this] {
        if (m_pressed >= 0 && m_pressed < m_items.size() && m_items.at(m_pressed).menu) {
            const Item it = m_items.at(m_pressed);
            m_pressed = -1;
            m_longPressed = true;
            update();
            it.menu(anchorOf(it));
        }
    });
    connect(m_repeat, &QTimer::timeout, this, [this] {
        m_repeat->setInterval(80);
        if (m_pressed >= 0 && m_pressed < m_items.size() && m_items.at(m_pressed).repeats) {
            const auto tap = m_items.at(m_pressed).tap; // al tocar, la lista se rehace
            tap(anchorOf(m_items.at(m_pressed)));
        } else {
            m_repeat->stop();
        }
    });
    m_knobAnim = new QVariantAnimation(this);
    m_knobAnim->setDuration(tokens::motion::Slide);
    m_knobAnim->setEasingCurve(tokens::motion::easeOut());
    m_knobAnim->setStartValue(0.0);
    m_knobAnim->setEndValue(1.0);
    connect(m_knobAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        const qreal t = v.toReal();
        m_knob = QRectF(m_knobFrom.topLeft() + (m_knobTo.topLeft() - m_knobFrom.topLeft()) * t, m_knobTo.size());
        m_knobColor = blend(m_knobColorFrom, m_knobColorTo, t);
        update();
    });
    m_restTimer = new QTimer(this);
    m_restTimer->setSingleShot(true);
    m_restTimer->setInterval(kRestDelay);
    connect(m_restTimer, &QTimer::timeout, this, [this] {
        const bool busy = m_slide >= 0 || m_moving || (focusWidget() && focusWidget()->hasFocus())
            || (m_staysAwake && m_staysAwake());
        if (busy)
            m_restTimer->start();
        else
            setResting(true);
    });
    m_strengthAnim = new QVariantAnimation(this);
    m_strengthAnim->setEasingCurve(tokens::motion::easeOut());
    connect(m_strengthAnim, &QVariantAnimation::valueChanged, this,
            [this](const QVariant& v) { setStrength(v.toReal()); });
    hide();
}

bool EditorBar::dimsWhenIdle() {
    if (isFixed() && !tabletUi()) // no tapa la hoja
        return false;
    return readAppSetting(QStringLiteral("toolbar/dimWhenIdle"), !tabletUi()).toBool();
}

void EditorBar::setDimsWhenIdle(bool dims) {
    writeAppSetting(QStringLiteral("toolbar/dimWhenIdle"), dims);
}

namespace {
int& cachedSize() {
    static int value = std::clamp(readAppSetting(QStringLiteral("toolbar/size"), 1).toInt(), 0, 2);
    return value;
}
bool& cachedLock() {
    static bool value = readAppSetting(QStringLiteral("toolbar/locked"), false).toBool();
    return value;
}
bool& cachedFixed() {
    static bool value = readAppSetting(QStringLiteral("toolbar/fixed"), tabletUi()).toBool();
    return value;
}
} // namespace

bool EditorBar::isFixed() { return cachedFixed(); }

void EditorBar::setFixed(bool fixed) {
    writeAppSetting(QStringLiteral("toolbar/fixed"), fixed);
    cachedFixed() = fixed;
}

void EditorBar::setSeat(Seat seat) {
    if (std::exchange(m_seat, seat) != seat)
        update();
}

void EditorBar::setSizeIndex(int index) {
    cachedSize() = std::clamp(index, 0, 2);
    writeAppSetting(QStringLiteral("toolbar/size"), cachedSize());
}

int EditorBar::sizeIndex() { return cachedSize(); }

qreal EditorBar::scale() {
    static constexpr qreal kScales[] = {0.84, 1.0, 1.2};
    return kScales[cachedSize()];
}

int EditorBar::thick() { return qRound(inner() * scale()); }
bool EditorBar::isLocked() { return cachedLock(); }

void EditorBar::setLocked(bool locked) {
    writeAppSetting(QStringLiteral("toolbar/locked"), locked);
    cachedLock() = locked;
}

void EditorBar::refreshLook() {
    setCornerRadius(thick() * 0.5);
    m_knobTo = m_knob = {}; // que el fondo de lo elegido no llegue volando
    rebuild(m_side);
    update();
}

void EditorBar::wake() {
    m_restTimer->stop();
    setResting(false);
}

void EditorBar::rest() {
    setHover(-1); // el lápiz pasa a la hoja sin avisar de que salió de aquí
    if (m_side == ToolbarDockMode::Float && !m_resting && !m_restTimer->isActive() && dimsWhenIdle())
        m_restTimer->start();
}

void EditorBar::setResting(bool resting) {
    if (m_resting == resting)
        return;
    m_resting = resting;
    m_strengthAnim->stop();
    m_strengthAnim->setDuration(resting ? tokens::motion::Slide : tokens::motion::Close);
    m_strengthAnim->setStartValue(m_strength);
    m_strengthAnim->setEndValue(resting ? kRestStrength : 1.0);
    m_strengthAnim->start();
}

void EditorBar::setStrength(qreal strength) {
    m_strength = strength;
    for (const Item& it : std::as_const(m_items)) {
        if (!it.field)
            continue;
        auto* effect = qobject_cast<QGraphicsOpacityEffect*>(it.field->graphicsEffect());
        if (!effect && strength < 1.0)
            it.field->setGraphicsEffect(effect = new QGraphicsOpacityEffect(it.field));
        if (effect) {
            effect->setOpacity(strength);
            effect->setEnabled(strength < 1.0);
        }
    }
    update();
}

void EditorBar::moveKnob() {
    const auto it = std::find_if(m_items.cbegin(), m_items.cend(), [](const Item& i) { return i.on && i.onColor.isValid(); });
    const QRectF to = it == m_items.cend() ? QRectF() : it->rect;
    const QColor color = it == m_items.cend() ? QColor() : it->onColor;
    if (to == m_knobTo && color == m_knobColorTo)
        return;
    const bool slides = isVisible() && !to.isEmpty() && !m_knob.isEmpty() && m_knobTo.size() == to.size()
        && to.topLeft() != m_knobTo.topLeft();
    m_knobAnim->stop();
    m_knobFrom = m_knob;
    m_knobColorFrom = m_knobColor;
    m_knobTo = to;
    m_knobColorTo = color;
    if (slides) {
        m_knobAnim->start();
    } else {
        m_knob = to;
        m_knobColor = color;
    }
}

qreal EditorBar::lengthOf(const QVector<Item>& items) const {
    qreal total = gripLength() + kEnd;
    for (int i = 0; i < items.size(); ++i)
        total += items.at(i).length + (i == 0 ? 0.0 : items.at(i).newGroup ? kGroup : kGap);
    return total;
}

void EditorBar::fitLength(int length) {
    length = int(length / scale());
    if (m_limit == length)
        return;
    m_limit = length;
    rebuild(m_side);
}

void EditorBar::rebuild(ToolbarDockMode side) {
    m_longPress->stop();
    m_side = side;
    const QString hoverKey = m_hover >= 0 && m_hover < m_items.size() ? m_items.at(m_hover).key : QString();
    const QString pressKey = m_pressed >= 0 && m_pressed < m_items.size() ? m_items.at(m_pressed).key : QString();
    const QString slideKey = m_slide >= 0 && m_slide < m_items.size() ? m_items.at(m_slide).key : QString();
    m_roomy = !vertical();
    QVector<Item> items = build(m_roomy);
    if (m_roomy && lengthOf(items) > m_limit) {
        m_roomy = false;
        items = build(false);
    }
    for (const Item& old : std::as_const(m_items)) {
        const auto same = [&old](const Item& it) { return it.field == old.field; };
        if (old.field && std::none_of(items.cbegin(), items.cend(), same))
            old.field->hide();
    }
    if (items.isEmpty()) {
        m_items.clear();
        moveKnob();
        m_hover = m_pressed = m_slide = -1;
        return;
    }
    const qreal total = lengthOf(items), scale = std::min(1.0, m_limit / total), zoom = EditorBar::scale();
    qreal pos = gripLength();
    for (int i = 0; i < items.size(); ++i) {
        Item& it = items[i];
        pos += i == 0 ? 0.0 : it.newGroup ? kGroup : kGap;
        const qreal cross = it.look == Look::Bare ? inner() : kButton, off = (inner() - cross) * 0.5;
        it.rect = vertical() ? QRectF(off, pos * scale, cross, it.length * scale)
                             : QRectF(pos * scale, off, it.length * scale, cross);
        pos += it.length;
        if (it.field) {
            it.field->setGeometry(QRectF((it.rect.left() + 2.0) * zoom, it.rect.center().y() * zoom - 16.0, (it.rect.width() - 4.0) * zoom, 32.0).toRect());
            it.field->show();
            it.field->raise();
        }
    }
    m_items = std::move(items);
    m_hover = indexOf(hoverKey);
    m_pressed = indexOf(pressKey);
    m_slide = indexOf(slideKey);
    const int length = int(std::ceil(total * scale * zoom));
    const QSize next = vertical() ? QSize(thick(), length) : QSize(length, thick());
    if (size() != next)
        setFixedSize(next);
    moveKnob();
    setStrength(m_strength); // también en las casillas recién puestas
    if (m_side != ToolbarDockMode::Float)
        wake();
}

int EditorBar::indexOf(const QString& key) const {
    for (int i = 0; i < m_items.size() && !key.isEmpty(); ++i)
        if (m_items.at(i).key == key)
            return i;
    return -1;
}

int EditorBar::indexAt(const QPointF& pos) const {
    for (int i = 0; i < m_items.size(); ++i)
        if (m_items.at(i).rect.adjusted(-1.0, -1.0, 1.0, 1.0).contains(pos))
            return i;
    return -1;
}

QRect EditorBar::anchorOf(const Item& item) const {
    return QRect(mapTo(parentWidget(), (item.rect.topLeft() * scale()).toPoint()), (item.rect.size() * scale()).toSize());
}

QRect EditorBar::itemRect(const QString& key) const {
    const int i = indexOf(key);
    return i < 0 ? geometry() : anchorOf(m_items.at(i));
}

qreal EditorBar::gripLength() const {
    return isLocked() ? kEnd : kGrip;
}

QRectF EditorBar::gripRect() const {
    return vertical() ? QRectF(0.0, 0.0, inner(), kGrip) : QRectF(0.0, 0.0, kGrip, inner());
}

EditorBar::Item EditorBar::icon(const QString& key, const QString& name, const QString& tip, bool on,
                                std::function<void()> tap, const QString& pack) {
    Item it;
    it.key = key;
    it.tip = tip;
    it.on = on;
    it.tap = [tap = std::move(tap)](const QRect&) { tap(); };
    it.paint = [this, name, pack](QPainter& p, const QRectF& r, bool) {
        paintUiIcon(&p, QRectF(r.center() - QPointF(11.0, 11.0), QSizeF(22.0, 22.0)), name, m_pal.text, pack);
    };
    return it;
}

EditorBar::Item EditorBar::chip(const QString& key, const QString& name, const QString& text, bool on,
                                std::function<void()> tap, const QString& pack) {
    Item it = icon(key, name, m_roomy ? QString() : text, on, std::move(tap), pack);
    if (!m_roomy)
        return it;
    const QFont font = editorFont(14.0, on ? QFont::DemiBold : QFont::Medium);
    const qreal lead = name.isEmpty() ? 14.0 : 42.0;
    it.length = lead + std::ceil(QFontMetricsF(editorFont(14.0, QFont::DemiBold)).horizontalAdvance(text)) + 14.0;
    it.paint = [this, name, pack, text, font, lead, on](QPainter& p, const QRectF& r, bool) {
        const QColor ink = on ? m_pal.text : m_pal.text2;
        if (!name.isEmpty())
            paintUiIcon(&p, QRectF(r.left() + 13.0, r.center().y() - 10.5, 21.0, 21.0), name, ink, pack);
        p.setFont(font);
        p.setPen(ink);
        p.drawText(r.adjusted(lead, 0.0, -8.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, text);
    };
    return it;
}

EditorBar::Item EditorBar::label(const QString& text, qreal length, bool strong) const {
    Item it;
    it.length = length;
    it.look = Look::Bare;
    it.paint = [this, text, strong](QPainter& p, const QRectF& r, bool) {
        p.setFont(strong ? editorTabularFont(15.0, QFont::DemiBold) : editorFont(14.0, QFont::Medium));
        p.setPen(strong ? m_pal.text : m_pal.text2);
        p.drawText(r, Qt::AlignCenter, text);
    };
    return it;
}

// De una pieza y luego tenue: si no, el fondo se vería a través de los lápices.
void EditorBar::paintEvent(QPaintEvent*) {
    paintKept(m_strength, [this](QPainter& p) { paintBar(p); });
}

void EditorBar::paintBack(QPainter& p) const {
    if (m_seat == Seat::Loose) {
        paintCard(p);
        return;
    }
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_seat == Seat::Strip)
        return;
    // Las esquinas del lado del borde quedan fuera.
    constexpr qreal kRound = 16.0, kOut = 24.0;
    QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    switch (m_side) {
    case ToolbarDockMode::Left: r.setLeft(-kOut); break;
    case ToolbarDockMode::Right: r.setRight(width() + kOut); break;
    case ToolbarDockMode::Top: r.setTop(-kOut); break;
    default: r.setBottom(height() + kOut); break;
    }
    p.setBrush(m_pal.panel);
    p.setPen(QPen(m_pal.border, 1.0));
    p.drawRoundedRect(r, kRound, kRound);
}

void EditorBar::paintBar(QPainter& p) {
    paintBack(p);
    p.scale(scale(), scale());
    p.setPen(Qt::NoPen);
    p.setBrush(m_gripped ? m_pal.text2 : m_pal.checkOff);
    const QPointF c = gripRect().center() + (vertical() ? QPointF(0.0, 3.0) : QPointF(3.0, 0.0));
    if (!isLocked())
        p.drawRoundedRect(vertical() ? QRectF(c.x() - 11.0, c.y() - 1.75, 22.0, 3.5)
                                 : QRectF(c.x() - 1.75, c.y() - 11.0, 3.5, 22.0), 1.75, 1.75);

    if (!m_knob.isEmpty()) {
        p.setBrush(m_knobColor);
        p.drawRoundedRect(m_knob, kButtonRadius, kButtonRadius);
    }

    for (int i = 0; i < m_items.size(); ++i) {
        const Item& it = m_items.at(i);
        if (it.newGroup && i > 0) {
            const QRectF before = m_items.at(i - 1).rect;
            p.setPen(QPen(m_pal.sep, 1.0));
            if (vertical()) {
                const qreal y = std::round((before.bottom() + it.rect.top()) * 0.5) + 0.5;
                p.drawLine(QPointF(19.0, y), QPointF(inner() - 19.0, y));
            } else {
                const qreal x = std::round((before.right() + it.rect.left()) * 0.5) + 0.5;
                p.drawLine(QPointF(x, 17.0), QPointF(x, inner() - 17.0));
            }
        }
        const bool hovered = i == m_hover && it.tap;
        if (it.look == Look::Button && !it.onColor.isValid() && (it.on || hovered)) {
            p.setPen(Qt::NoPen);
            p.setBrush(it.on ? m_pal.fill2 : m_pal.hover);
            p.drawRoundedRect(it.rect, kButtonRadius, kButtonRadius);
        }
        if (it.paint) {
            p.save();
            it.paint(p, it.rect, i == m_hover);
            p.restore();
        }
        if (it.slide) {
            const qreal from = it.rect.left() + kKnob + 4.0, to = it.rect.right() - kKnob - 4.0;
            if (it.steps > 1)
                paintWidthSteps(p, QRectF(from, it.rect.top(), to - from, it.rect.height()), 1 + int(std::lround(it.value * (it.steps - 1))), 0,
                                kKnob, m_pal.text2, m_pal.fill2);
            else
                paintEditorKnob(p, QPointF(from + it.value * (to - from), it.rect.center().y()), kKnob);
        }
    }
}

void EditorBar::setHover(int index) {
    if (index == m_hover)
        return;
    m_hover = index;
    const Item* it = index >= 0 ? &m_items.at(index) : nullptr;
    setCursor(it && (it->tap || it->slide) ? Qt::PointingHandCursor : Qt::ArrowCursor);
    emit tooltipRequested(it ? it->tip : QString(), it ? anchorOf(*it) : QRect(),
                          m_side == ToolbarDockMode::Float, vertical());
    update();
}

void EditorBar::slideTo(const QPointF& pos, bool finished) {
    const Item it = m_items.at(m_slide); // al avisar, la lista se rehace
    const qreal from = it.rect.left() + kKnob + 4.0, to = it.rect.right() - kKnob - 4.0;
    double value = std::clamp((pos.x() - from) / std::max(1.0, to - from), 0.0, 1.0);
    if (it.steps > 1)
        value = std::round(value * (it.steps - 1)) / (it.steps - 1);
    m_items[m_slide].value = value;
    update();
    if (finished) {
        m_slide = -1;
        m_live.finish([&] { it.slide(value, true); });
    } else {
        m_live.drag([set = it.slide, value] { set(value, false); });
    }
}

void EditorBar::mousePressEvent(QMouseEvent* event) {
    wake();
    emit tooltipRequested(QString(), QRect(), false, false);
    event->accept();
    if (event->button() != Qt::LeftButton)
        return;
    m_pressPos = event->position() / scale();
    m_pressed = indexAt(m_pressPos);
    if (m_pressed < 0) {
        m_gripped = !isLocked() && gripRect().contains(m_pressPos);
        update();
        return;
    }
    m_longPressed = false;
    m_longPress->stop();
    setProperty("longPressMenu", bool(m_items.at(m_pressed).menu));
    if (m_items.at(m_pressed).slide) {
        m_slide = m_pressed;
        slideTo(m_pressPos, false);
    } else if (m_items.at(m_pressed).repeats) {
        m_repeat->start(400);
    } else if (m_items.at(m_pressed).menu) {
        m_longPress->start();
    }
}

void EditorBar::mouseMoveEvent(QMouseEvent* event) {
    if (m_longPress->isActive() && (event->position() - m_pressPos * scale()).manhattanLength() > 8.0)
        m_longPress->stop();
    if (m_slide >= 0) {
        slideTo(event->position() / scale(), false);
        return;
    }
    if (tabletUi() && event->buttons().testFlag(Qt::LeftButton) && !m_gripped && !m_moving && m_pressPos.x() >= 0.0) {
        // Con el dedo no hace falta atinarle al asa: se lleva desde cualquier parte.
        const QPointF d = event->position() - m_pressPos * scale();
        if (m_seat == Seat::Strip && m_side == ToolbarDockMode::Top && d.y() < -10.0 && -d.y() > std::abs(d.x())) {
            m_longPress->stop();
            m_repeat->stop();
            m_pressed = -1;
            m_pressPos = {-1.0, -1.0};
            emit swipedUp();
            return;
        }
        if (!isLocked() && std::hypot(d.x(), d.y()) > 16.0) {
            m_longPress->stop();
            m_repeat->stop();
            m_pressed = -1;
            m_gripped = true;
        }
    }
    if (m_gripped && event->buttons().testFlag(Qt::LeftButton)) {
        const QPoint at = mapTo(parentWidget(), event->position().toPoint());
        if (!m_moving && (event->position() - m_pressPos * scale()).manhattanLength() < 8.0)
            return;
        m_moving = true;
        setCursor(Qt::ClosedHandCursor);
        move(at - (m_pressPos * scale()).toPoint());
        emit moving(at);
        return;
    }
    if (event->buttons() != Qt::NoButton)
        return;
    wake();
    setHover(indexAt(event->position() / scale()));
    if (m_hover < 0)
        setCursor(!isLocked() && gripRect().contains(event->position() / scale()) ? Qt::OpenHandCursor : Qt::ArrowCursor);
}

void EditorBar::mouseReleaseEvent(QMouseEvent* event) {
    const bool repeated = m_repeat->isActive() && m_repeat->interval() < 400;
    m_repeat->stop();
    m_longPress->stop();
    if (event->button() == Qt::RightButton) {
        const int i = indexAt(event->position() / scale());
        if (i >= 0 && m_items.at(i).menu) {
            const Item it = m_items.at(i);
            it.menu(anchorOf(it));
        }
        return;
    }
    if (event->button() != Qt::LeftButton)
        return;
    if (std::exchange(m_longPressed, false)) {
        m_pressed = -1;
        update();
        return;
    }
    if (m_slide >= 0) {
        slideTo(event->position() / scale(), true);
        m_pressed = -1;
        return;
    }
    m_gripped = false;
    if (std::exchange(m_moving, false)) {
        setCursor(Qt::ArrowCursor);
        emit docked(mapTo(parentWidget(), event->position().toPoint()));
        return;
    }
    update();
    const int i = indexAt(event->position() / scale());
    if (i < 0 || i != std::exchange(m_pressed, -1) || repeated || !m_items.at(i).tap)
        return;
    const Item it = m_items.at(i);
    it.tap(anchorOf(it));
}

void EditorBar::enterEvent(QEnterEvent* event) {
    wake();
    EditorGlassCard::enterEvent(event);
}

void EditorBar::leaveEvent(QEvent*) {
    if (m_slide < 0 && !m_moving)
        rest();
}

void EditorBar::showEvent(QShowEvent* event) {
    EditorGlassCard::showEvent(event);
    wake(); // al aparecer se deja ver un momento
    rest();
}

} // namespace finily
