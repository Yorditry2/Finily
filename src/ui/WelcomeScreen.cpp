#include "ui/WelcomeScreen.h"

#include "core/Utils.h"
#include "ui/DesignTokens.h"

#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace finily {
namespace {

const QString kSeenKey = QStringLiteral("welcome/seen");
constexpr int kPages = 5;
constexpr QSizeF kStage(620.0, 300.0); // el dibujo de cada pantalla

struct PageText {
    const char* title;
    const char* body;
};
constexpr PageText kText[kPages] = {
    {"Te damos la bienvenida a Finily", "Escribe, dibuja y enseña en el mismo lugar."},
    {"Escribe y borra con el lápiz", "Mantén apretado su botón para borrar. Suéltalo y sigue escribiendo."},
    {"Lo demás, con los dedos", "Tu mano puede descansar en la pantalla: solo escribe el lápiz."},
    {"Figuras perfectas", "Dibújala y deja quieto el lápiz un momento: se endereza sola."},
    {"¿Claro u oscuro?", "Puedes cambiarlo cuando quieras en Ajustes."},
};

struct Gesture {
    const char* name;
    const char* does;
};
constexpr Gesture kGestures[] = {
    {"Un dedo", "Mueve la hoja"}, {"Pellizco", "Acerca o aleja"},
    {"Toque con dos dedos", "Deshacer"}, {"Toque con tres dedos", "Rehacer"}};
constexpr qreal kGestureTime = 1.9;

// 0 antes de «from», 1 después de «to», y suave entre medio.
qreal ramp(qreal t, qreal from, qreal to) {
    const qreal k = std::clamp((t - from) / std::max(1e-6, to - from), 0.0, 1.0);
    return k * k * (3.0 - 2.0 * k);
}

QPointF mix(const QPointF& a, const QPointF& b, qreal k) { return a + (b - a) * k; }

void drawCentered(QPainter& p, const QRectF& r, const QFont& font, const QColor& color, const QString& text) {
    p.setFont(font);
    p.setPen(color);
    p.drawText(r, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, text);
}

} // namespace

bool WelcomeScreen::pending() {
    return !readAppSetting(kSeenKey, false).toBool();
}

WelcomeScreen::WelcomeScreen(bool dark, QWidget* parent)
    : QWidget(parent), m_pal(editorPaletteFor(dark)), m_dark(dark) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setGeometry(parent->rect());
    parent->installEventFilter(this);
    // «hola», letra por letra. El último trozo es el palito de la a.
    m_hello = inkThrough({
        {{0, -3}, {13, -24}, {29, -60}, {35, -90}, {28, -103}, {18, -93}, {14, -60}, {12, -28}, {11, 0}},
        {{11, 0}, {15, -20}, {26, -38}, {38, -38}, {41, -22}, {42, -7}, {50, -1}, {60, -7}, {66, -18}, {74, -33}, {87, -41}},
        {{87, -41}, {74, -33}, {66, -18}, {73, -2}, {87, -2}, {97, -17}, {96, -33}, {87, -41}},
        {{87, -41}, {93, -33}, {106, -31}, {121, -48}, {134, -78}, {136, -98}, {128, -103}, {119, -88}, {115, -52},
         {117, -14}, {126, -1}, {137, -6}, {145, -17}, {152, -31}, {164, -40}, {180, -39}},
        {{180, -39}, {164, -40}, {152, -31}, {145, -17}, {152, -1}, {166, -6}, {176, -24}, {180, -39}},
        {{180, -39}, {177, -18}, {181, -3}, {191, -1}, {206, -13}},
    });
    QPolygonF wave;
    for (int i = 0; i <= 48; ++i)
        wave.append(QPointF(i * 9.0, -34.0 * std::sin(i / 48.0 * 6.0 * M_PI) * (0.75 + 0.25 * std::cos(i * 0.35))));
    m_wave = inkThrough({wave});

    m_frame.setInterval(16);
    m_frame.setTimerType(Qt::PreciseTimer);
    connect(&m_frame, &QTimer::timeout, this, [this] {
        update(QRectF(m_stage.left() - 40.0, 0.0, m_stage.width() + 80.0, m_stage.bottom() + 10.0).toAlignedRect()); // la pluma sobresale por arriba
        if (m_page == 0 && seconds() > 3.2) // ya está escrito: no se gasta más
            m_frame.stop();
    });
    m_turn.setDuration(tokens::motion::Travel);
    m_turn.setEasingCurve(tokens::motion::glide());
    m_turn.setStartValue(0.0);
    m_turn.setEndValue(1.0);
    connect(&m_turn, &QVariantAnimation::valueChanged, this, [this] { update(); });
    m_clock.start();
    m_frame.start();
}

WelcomeScreen::Ink WelcomeScreen::inkThrough(const QVector<QPolygonF>& points) {
    Ink ink;
    for (const QPolygonF& pts : points) {
        QPolygonF run{pts.first()};
        const qsizetype last = pts.size() - 1;
        for (qsizetype i = 0; i < last; ++i) { // curva que pasa por todos los puntos
            const QPointF a = pts[std::max<qsizetype>(0, i - 1)], b = pts[i], c = pts[i + 1], d = pts[std::min(last, i + 2)];
            for (int k = 1; k <= 10; ++k) {
                const qreal t = k / 10.0, t2 = t * t, t3 = t2 * t;
                run.append(0.5 * (2.0 * b + (c - a) * t + (2.0 * a - 5.0 * b + 4.0 * c - d) * t2 + (3.0 * b - a - 3.0 * c + d) * t3));
            }
        }
        for (qsizetype i = 1; i < run.size(); ++i)
            ink.length += QLineF(run[i - 1], run[i]).length();
        ink.runs.append(run);
    }
    return ink;
}

QPointF WelcomeScreen::drawInk(QPainter& p, const Ink& ink, qreal from, qreal to) const {
    const qreal start = from * ink.length, end = to * ink.length;
    qreal walked = 0.0;
    QPointF tip = ink.runs.first().first();
    QPainterPath path;
    for (const QPolygonF& run : ink.runs) {
        bool drawing = false;
        for (qsizetype i = 1; i < run.size() && walked < end; ++i) {
            const QPointF a = run[i - 1], b = run[i];
            const qreal len = std::max(1e-6, QLineF(a, b).length());
            if (walked + len > start) {
                if (!drawing)
                    path.moveTo(mix(a, b, std::max(0.0, start - walked) / len));
                drawing = true;
                tip = mix(a, b, std::min(1.0, (end - walked) / len));
                path.lineTo(tip);
            }
            walked += len;
        }
    }
    p.drawPath(path);
    return tip;
}

bool WelcomeScreen::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        setGeometry(parentWidget()->rect());
    return false;
}

void WelcomeScreen::layoutPage() {
    const qreal w = width(), h = height();
    const qreal k = std::min(1.35, std::min((w - 80.0) / kStage.width(), (h - 330.0) / kStage.height()));
    const QSizeF stage = kStage * std::max(0.6, k);
    const qreal free = std::max(0.0, h - 290.0 - stage.height());
    m_stage = QRectF(QPointF((w - stage.width()) * 0.5, 40.0 + free * 0.4), stage);
    m_next = QRectF(w * 0.5 - 110.0, h - 108.0, 220.0, 52.0);
    m_skip = QRectF(w - 128.0, 22.0, 104.0, 44.0);
}

void WelcomeScreen::resizeEvent(QResizeEvent*) {
    layoutPage();
}

void WelcomeScreen::showPage(int page) {
    page = std::clamp(page, 0, kPages - 1);
    if (page == m_page)
        return;
    m_leaving = std::exchange(m_page, page);
    m_clock.restart();
    m_turn.stop();
    m_turn.start();
    if (page == kPages - 1)
        m_frame.stop(); // esta no se mueve
    else
        m_frame.start();
}

bool WelcomeScreen::goBack() {
    if (m_page == 0)
        return false;
    showPage(m_page - 1);
    return true;
}

void WelcomeScreen::finish() {
    m_frame.stop();
    writeAppSetting(kSeenKey, true);
    emit finished();
}

QRectF WelcomeScreen::themeCard(bool dark) const {
    const qreal gap = 28.0, w = (m_stage.width() - gap) * 0.5, h = std::min(m_stage.height(), w * 0.72);
    return QRectF(m_stage.left() + (dark ? w + gap : 0.0), m_stage.center().y() - h * 0.5, w, h);
}

void WelcomeScreen::mousePressEvent(QMouseEvent* event) {
    m_press = event->position();
    event->accept();
}

void WelcomeScreen::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    const QPointF at = event->position(), moved = at - m_press;
    if (std::abs(moved.x()) > 50.0 && std::abs(moved.x()) > std::abs(moved.y()) * 1.5) { // pasar con el dedo
        showPage(m_page + (moved.x() < 0.0 ? 1 : -1));
        return;
    }
    if (m_next.contains(at) && m_next.contains(m_press)) {
        if (m_page == kPages - 1)
            finish();
        else
            showPage(m_page + 1);
    } else if (m_page < kPages - 1 && m_skip.contains(at) && m_skip.contains(m_press)) {
        finish();
    } else if (m_page == kPages - 1) {
        for (const bool dark : {false, true}) {
            if (!themeCard(dark).contains(at) || dark == m_dark)
                continue;
            m_dark = dark;
            m_pal = editorPaletteFor(dark);
            update();
            emit themeChosen(dark);
        }
    }
}

void WelcomeScreen::tabletEvent(QTabletEvent* event) {
    event->ignore(); // el lápiz también pulsa botones
}

void WelcomeScreen::paintEvent(QPaintEvent* event) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(event->rect(), m_pal.surfaceSolid);

    const qreal t = m_turn.state() == QAbstractAnimation::Running ? m_turn.currentValue().toReal() : 1.0;
    const qreal side = m_page > m_leaving ? 1.0 : -1.0;
    if (t < 1.0) {
        p.save();
        p.setOpacity(std::max(0.0, 1.0 - t * 2.0));
        p.translate(-side * 70.0 * t, 0.0);
        paintPage(p, m_leaving);
        p.restore();
    }
    p.save();
    p.setOpacity(t);
    p.translate(side * 70.0 * (1.0 - t), 0.0);
    paintPage(p, m_page);
    p.restore();

    if (!event->rect().intersects(m_next.toAlignedRect().adjusted(0, 0, 0, 40)) && !event->rect().intersects(m_skip.toAlignedRect()))
        return;
    p.setPen(Qt::NoPen);
    p.setBrush(m_pal.accent);
    p.drawRoundedRect(m_next, m_next.height() * 0.5, m_next.height() * 0.5);
    p.setFont(editorFont(17.0, QFont::DemiBold));
    p.setPen(m_pal.accentFg);
    p.drawText(m_next, Qt::AlignCenter, m_page == kPages - 1 ? tr("Empezar") : tr("Siguiente"));

    const qreal from = std::clamp<qreal>(m_leaving, 0, kPages - 1), now = from + (m_page - from) * t;
    qreal x = width() * 0.5 - (kPages - 1) * 9.0 - 9.0;
    p.setPen(Qt::NoPen);
    for (int i = 0; i < kPages; ++i) { // el punto de esta pantalla es más largo
        const qreal near = std::max(0.0, 1.0 - std::abs(now - i));
        QColor dot = m_pal.text;
        dot.setAlphaF(float(0.22 + 0.78 * near));
        p.setBrush(dot);
        const qreal w = 7.0 + 18.0 * near;
        p.drawRoundedRect(QRectF(x, m_next.bottom() + 22.0, w, 7.0), 3.5, 3.5);
        x += w + 11.0;
    }
    if (m_page < kPages - 1) {
        p.setFont(editorFont(16.0, QFont::Medium));
        p.setPen(m_pal.text2);
        p.drawText(m_skip, Qt::AlignCenter, tr("Saltar"));
    }
}

void WelcomeScreen::paintPage(QPainter& p, int page) const {
    const qreal top = m_stage.bottom() + 26.0;
    drawCentered(p, QRectF(30.0, top, width() - 60.0, 44.0), editorFont(31.0, QFont::DemiBold), m_pal.text,
                 QString::fromUtf8(kText[page].title));
    drawCentered(p, QRectF(width() * 0.5 - 320.0, top + 50.0, 640.0, 60.0), editorFont(17.0), m_pal.text2,
                 QString::fromUtf8(kText[page].body));
    if (page == kPages - 1) {
        paintThemes(p);
        return;
    }
    p.save();
    p.translate(m_stage.topLeft());
    p.scale(m_stage.width() / kStage.width(), m_stage.height() / kStage.height());
    switch (page) {
    case 0: paintHello(p); break;
    case 1: paintPencil(p); break;
    case 2: paintFingers(p); break;
    case 3: paintShapes(p); break;
    default: break;
    }
    p.restore();
}

// La pluma vista de lado, apoyada en «tip». El botón se enciende al apretarlo.
void WelcomeScreen::paintStylus(QPainter& p, const QPointF& tip, bool pressed, qreal opacity) const {
    if (opacity <= 0.0)
        return;
    p.save();
    p.setOpacity(p.opacity() * opacity);
    p.translate(tip);
    p.rotate(38.0);
    QPainterPath body;
    body.moveTo(0.0, 0.0);
    body.lineTo(-7.5, -24.0);
    body.lineTo(-7.5, -138.0);
    body.arcTo(QRectF(-7.5, -145.5, 15.0, 15.0), 180.0, -180.0);
    body.lineTo(7.5, -24.0);
    body.closeSubpath();
    p.setPen(QPen(m_pal.text, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(m_pal.surfaceSolid);
    p.drawPath(body);
    p.drawLine(QPointF(-7.5, -24.0), QPointF(7.5, -24.0));
    p.setPen(QPen(pressed ? m_pal.accentText : m_pal.text, 2.0));
    p.setBrush(pressed ? m_pal.accentText : m_pal.surfaceSolid);
    p.drawRoundedRect(QRectF(-2.8, -66.0, 5.6, 26.0), 2.8, 2.8);
    p.restore();
}

void WelcomeScreen::paintFinger(QPainter& p, const QPointF& at, qreal strength) const {
    if (strength <= 0.0)
        return;
    QColor fill = m_pal.accentText;
    fill.setAlphaF(float(0.20 * strength));
    QColor edge = m_pal.accentText;
    edge.setAlphaF(float(strength));
    p.setPen(QPen(edge, 2.0));
    p.setBrush(fill);
    const qreal r = 17.0 + 5.0 * (1.0 - strength);
    p.drawEllipse(at, r, r);
}

void WelcomeScreen::paintHello(QPainter& p) const {
    const qreal t = seconds(), write = ramp(t, 0.35, 2.55);
    constexpr qreal k = 2.15;
    p.save();
    p.translate(kStage.width() * 0.5 - 103.0 * k, 262.0);
    p.scale(k, k);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(m_pal.text, 5.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPointF tip = m_hello.runs.first().first();
    if (write > 0.0)
        tip = drawInk(p, m_hello, 0.0, write);
    p.restore();
    const QPointF at(kStage.width() * 0.5 - 103.0 * k + tip.x() * k, 262.0 + tip.y() * k);
    const qreal away = ramp(t, 2.6, 3.1);
    paintStylus(p, at + QPointF(46.0, -34.0) * (away + 1.0 - ramp(t, 0.0, 0.35)), false, ramp(t, 0.0, 0.3) * (1.0 - away));
}

void WelcomeScreen::paintPencil(QPainter& p) const {
    // Escribe, aprieta y borra el medio, suelta y lo vuelve a escribir.
    const qreal t = std::fmod(seconds(), 7.6);
    const qreal first = ramp(t, 0.3, 2.0), erase = ramp(t, 2.9, 4.0), again = ramp(t, 4.9, 6.0);
    constexpr qreal a = 0.36, b = 0.70;
    const bool pressed = t > 2.5 && t < 4.35;
    p.save();
    p.translate(94.0, 176.0);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(m_pal.text, 6.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPointF tip;
    if (erase <= 0.0) {
        tip = drawInk(p, m_wave, 0.0, std::max(0.001, first));
        if (t > 2.0)
            tip = mix(tip, m_wave.runs.first().at(int(b * 480)), ramp(t, 2.1, 2.8));
    } else {
        drawInk(p, m_wave, 0.0, a);
        drawInk(p, m_wave, b, 1.0);
        const qreal gone = b - (b - a) * erase;
        if (erase < 1.0)
            tip = drawInk(p, m_wave, a, gone);
        else
            tip = again > 0.0 ? drawInk(p, m_wave, a, a + (b - a) * again) : m_wave.runs.first().at(int(a * 480));
    }
    if (pressed) {
        p.setPen(QPen(m_pal.accentText, 2.0));
        p.drawEllipse(tip, 15.0, 15.0);
    }
    paintStylus(p, tip, pressed);
    p.restore();

    const QString say = pressed ? tr("Botón apretado: borra") : t >= 4.35 ? tr("Suelto: sigue escribiendo") : tr("Escribe");
    drawCentered(p, QRectF(0.0, 262.0, kStage.width(), 30.0), editorFont(17.0, QFont::DemiBold),
                 pressed ? m_pal.accentText : m_pal.text2, say);
}

void WelcomeScreen::paintFingers(QPainter& p) const {
    const qreal t = std::fmod(seconds(), kGestureTime * 4.0);
    const int now = int(t / kGestureTime);
    const qreal u = (t - now * kGestureTime) / kGestureTime; // de 0 a 1 en cada gesto
    const qreal touch = ramp(u, 0.04, 0.16) * (1.0 - ramp(u, 0.78, 0.92));
    const qreal tap = ramp(u, 0.18, 0.30) * (1.0 - ramp(u, 0.44, 0.60));

    // La hoja, con una figura y un trazo encima.
    const QRectF sheet(6.0, 26.0, 286.0, 248.0);
    p.setPen(QPen(m_pal.border, 1.5));
    p.setBrush(m_pal.subtle);
    p.drawRoundedRect(sheet, 20.0, 20.0);
    const QPointF c = sheet.center();
    const qreal go = ramp(u, 0.18, 0.55) * (1.0 - ramp(u, 0.86, 1.0));
    p.save();
    QPainterPath clip;
    clip.addRoundedRect(sheet.adjusted(1.0, 1.0, -1.0, -1.0), 19.0, 19.0);
    p.setClipPath(clip, Qt::IntersectClip);
    p.translate(c + (now == 0 ? QPointF(46.0, -26.0) * go : QPointF()));
    const qreal zoom = now == 1 ? 1.0 + 0.55 * go : 1.0;
    p.scale(zoom, zoom);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(m_pal.text, 4.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolygon(QPolygonF({{-58.0, 40.0}, {-58.0, -38.0}, {44.0, 40.0}}));
    const qreal last = now == 2 ? 1.0 - ramp(u, 0.36, 0.48) : now == 3 ? ramp(u, 0.36, 0.48) : 1.0;
    if (last > 0.0) { // lo último que se dibujó: se quita y vuelve
        QColor ink = m_pal.accentText;
        ink.setAlphaF(float(last));
        p.setPen(QPen(ink, 4.0, Qt::SolidLine, Qt::RoundCap));
        p.drawEllipse(QPointF(52.0, -26.0), 25.0, 25.0);
    }
    p.restore();
    switch (now) {
    case 0: paintFinger(p, c + QPointF(-20.0, 66.0) + QPointF(46.0, -26.0) * go, touch); break;
    case 1:
        paintFinger(p, c + QPointF(-1.0, 0.55) * (26.0 + 50.0 * go), touch);
        paintFinger(p, c + QPointF(1.0, -0.55) * (26.0 + 50.0 * go), touch);
        break;
    default:
        for (int i = 0; i < now; ++i)
            paintFinger(p, c + QPointF((i - (now - 1) * 0.5) * 54.0, 74.0 - (i == 1 && now == 3 ? 12.0 : 0.0)), tap);
    }

    for (int i = 0; i < 4; ++i) {
        const QRectF row(324.0, 26.0 + i * 63.0, 290.0, 59.0);
        if (i == now) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.fill1);
            p.drawRoundedRect(row, 14.0, 14.0);
        }
        p.setFont(editorFont(17.0, QFont::DemiBold));
        p.setPen(i == now ? m_pal.accentText : m_pal.text);
        p.drawText(row.adjusted(18.0, 8.0, -10.0, 0.0), Qt::AlignLeft | Qt::AlignTop, QString::fromUtf8(kGestures[i].does));
        p.setFont(editorFont(14.0));
        p.setPen(m_pal.text2);
        p.drawText(row.adjusted(18.0, 0.0, -10.0, -8.0), Qt::AlignLeft | Qt::AlignBottom, QString::fromUtf8(kGestures[i].name));
    }
}

void WelcomeScreen::paintShapes(QPainter& p) const {
    constexpr qreal kEach = 3.4;
    const qreal t = std::fmod(seconds(), kEach * 3.0);
    const int which = int(t / kEach);
    const qreal u = t - which * kEach;
    const QPointF c(kStage.width() * 0.5, 150.0);
    const auto exact = [&](qreal k) { // el borde de la figura, de 0 a 1
        if (which == 0)
            return c + QPointF(std::cos(k * 2.0 * M_PI - 1.2), std::sin(k * 2.0 * M_PI - 1.2)) * 96.0;
        const QPolygonF corners = which == 1 ? QPolygonF({{0.0, -98.0}, {112.0, 88.0}, {-112.0, 88.0}, {0.0, -98.0}})
                                             : QPolygonF({{-92.0, -92.0}, {92.0, -92.0}, {92.0, 92.0}, {-92.0, 92.0}, {-92.0, -92.0}});
        const qreal at = std::clamp(k, 0.0, 1.0) * (corners.size() - 1);
        const int i = std::min(int(at), int(corners.size()) - 2);
        return c + mix(corners[i], corners[i + 1], at - i);
    };
    const qreal write = ramp(u, 0.1, 1.45), hold = ramp(u, 1.5, 2.0), perfect = ramp(u, 2.0, 2.2);
    const qreal fade = 1.0 - ramp(u, kEach - 0.25, kEach);
    QPolygonF line;
    constexpr int kSteps = 120;
    for (int i = 0; i <= int(write * kSteps); ++i) {
        const qreal k = i / qreal(kSteps);
        const QPointF wobble(6.0 * std::sin(k * 13.0) + 2.0 * std::sin(k * 29.0 + 1.0), 5.5 * std::cos(k * 11.0) + 2.0 * std::sin(k * 25.0));
        line.append(exact(k) + wobble * (1.0 - perfect));
    }
    if (line.isEmpty())
        return;
    p.save();
    p.setOpacity(p.opacity() * fade);
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(perfect > 0.0 ? m_pal.accentText : m_pal.text, 6.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPolyline(line);
    const QPointF tip = line.last();
    if (hold > 0.0 && perfect < 1.0) { // la espera
        p.setPen(QPen(m_pal.accentText, 3.0, Qt::SolidLine, Qt::RoundCap));
        p.drawArc(QRectF(tip - QPointF(17.0, 17.0), QSizeF(34.0, 34.0)), 90 * 16, int(-360 * 16 * hold));
    }
    paintStylus(p, tip + QPointF(30.0, -24.0) * ramp(u, 2.3, 2.6), false, 1.0 - ramp(u, 2.3, 2.6));
    p.restore();
}

void WelcomeScreen::paintThemes(QPainter& p) const {
    for (const bool dark : {false, true}) {
        const EditorPalette pal = editorPaletteFor(dark);
        const QRectF card = themeCard(dark);
        const bool on = dark == m_dark;
        p.setPen(on ? QPen(m_pal.accentText, 3.0) : QPen(m_pal.border, 1.5));
        p.setBrush(pal.bg);
        p.drawRoundedRect(card, 22.0, 22.0);
        // Una pizarra en pequeño: su hoja, un garabato y la barra.
        const QRectF sheet = card.adjusted(26.0, 24.0, -26.0, -64.0);
        p.setPen(QPen(pal.border, 1.0));
        p.setBrush(pal.surfaceSolid);
        p.drawRoundedRect(sheet, 12.0, 12.0);
        p.save();
        const qreal k = std::min(sheet.width() / 270.0, sheet.height() / 160.0);
        p.translate(sheet.center() + QPointF(-103.0 * k, 50.0 * k));
        p.scale(k, k);
        p.setBrush(Qt::NoBrush);
        p.setPen(QPen(pal.text, 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        drawInk(p, m_hello, 0.0, 1.0);
        p.restore();
        p.setFont(editorFont(17.0, on ? QFont::DemiBold : QFont::Medium));
        p.setPen(pal.text);
        p.drawText(QRectF(card.left(), card.bottom() - 54.0, card.width(), 44.0), Qt::AlignCenter, dark ? tr("Oscuro") : tr("Claro"));
    }
}

} // namespace finily
