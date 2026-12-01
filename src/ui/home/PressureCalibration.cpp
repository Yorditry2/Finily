#include "ui/home/PressureCalibration.h"

#include "ui/DesignTokens.h"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QTabletEvent>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

constexpr int kLinesPerStep = 3;
constexpr double kMinSample = 0.005; // ignora el contacto previo sin presión real

double percentile(QVector<double> v, double q) {
    if (v.isEmpty())
        return 0.0;
    std::sort(v.begin(), v.end());
    const double pos = std::clamp(q, 0.0, 1.0) * double(v.size() - 1);
    const int lo = int(std::floor(pos));
    const int hi = std::min(lo + 1, int(v.size()) - 1);
    return v[lo] + (v[hi] - v[lo]) * (pos - lo);
}

QFont pxFont(const QFont& base, qreal px, int weight) {
    QFont f = base;
    f.setPixelSize(int(std::round(px)));
    f.setWeight(QFont::Weight(weight));
    return f;
}

} // namespace

std::optional<PressureCurve> computePressureCalibration(const QVector<double>& soft,
                                                        const QVector<double>& firm) {
    if (soft.size() < 12 || firm.size() < 12)
        return std::nullopt;
    const double lo = percentile(soft, 0.20);
    const double hi = percentile(firm, 0.80);
    if (!std::isfinite(lo) || !std::isfinite(hi) || hi - lo < 0.10)
        return std::nullopt;
    QVector<double> all = soft;
    all += firm;
    const double mid = percentile(all, 0.50);
    const double t = std::clamp((mid - lo) / (hi - lo), 0.05, 0.95);
    // t^gamma = 0.5  =>  la presión "normal" cae en el centro del rango útil.
    const double gamma = std::clamp(std::log(0.5) / std::log(t), 0.5, 2.5);
    PressureCurve c{float(lo), float(hi), float(gamma)};
    c = c.sanitized();
    if (!c.isValid())
        return std::nullopt;
    return c;
}

PressureCalibrationOverlay::PressureCalibrationOverlay(QWidget* parent)
    : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_AcceptTouchEvents, false);
    hide();
}

void PressureCalibrationOverlay::setDark(bool dark) {
    m_dark = dark;
    update();
}

void PressureCalibrationOverlay::start() {
    restart();
    m_noTablet = false;
    setGeometry(parentWidget()->rect());
    raise();
    show();
    setFocus();
}

void PressureCalibrationOverlay::restart() {
    m_step = Step::Soft;
    m_linesDone = 0;
    m_soft.clear();
    m_firm.clear();
    m_lines.clear();
    m_current.clear();
    m_drawing = false;
    m_livePressure = 0.0;
    m_rangeTooNarrow = false;
    m_result.reset();
    update();
}

QRectF PressureCalibrationOverlay::cardRect() const {
    const qreal w = std::min<qreal>(620.0, width() - 32.0);
    const qreal h = std::min<qreal>(460.0, height() - 32.0);
    return QRectF((width() - w) / 2.0, (height() - h) / 2.0, w, h);
}

QRectF PressureCalibrationOverlay::drawRect() const {
    const QRectF c = cardRect();
    return QRectF(c.left() + 24, c.top() + 96, c.width() - 48, c.height() - 96 - 112);
}

QRectF PressureCalibrationOverlay::plotRect() const {
    const QRectF d = drawRect();
    return QRectF(d.left(), d.top(), std::min<qreal>(190.0, d.width() * 0.4), d.height());
}

QRectF PressureCalibrationOverlay::testRect() const {
    const QRectF d = drawRect();
    const QRectF pr = plotRect();
    return QRectF(pr.right() + 12, d.top(), d.right() - pr.right() - 12, d.height());
}

QRectF PressureCalibrationOverlay::buttonRect(int index) const {
    const QRectF c = cardRect();
    const qreal bw = 104, bh = 34;
    const qreal y = c.bottom() - 24 - bh;
    if (index == 0)
        return QRectF(c.left() + 24, y, bw, bh);
    return QRectF(c.right() - 24 - bw * (index == 2 ? 1 : 2) - (index == 2 ? 0 : 10), y, bw, bh);
}

void PressureCalibrationOverlay::finishLine() {
    if (m_current.size() < 2) {
        m_current.clear();
        return;
    }
    if (m_step == Step::Result) {
        m_lines.append(m_current);
        if (m_lines.size() > 4)
            m_lines.removeFirst();
        m_current.clear();
        return;
    }
    m_lines.append(m_current);
    m_current.clear();
    if (++m_linesDone < kLinesPerStep)
        return;
    m_linesDone = 0;
    m_lines.clear();
    if (m_step == Step::Soft) {
        m_step = Step::Firm;
    } else {
        m_result = computePressureCalibration(m_soft, m_firm);
        m_rangeTooNarrow = !m_result.has_value();
        m_step = Step::Result;
    }
}

void PressureCalibrationOverlay::tabletEvent(QTabletEvent* event) {
    event->accept();
    const QPointF pos = event->position();
    const double pressure = std::clamp(double(event->pressure()), 0.0, 1.0);
    const QRectF area = (m_step == Step::Result) ? testRect() : drawRect();
    switch (event->type()) {
    case QEvent::TabletPress:
        m_noTablet = false;
        if (area.contains(pos)) {
            m_drawing = true;
            m_current.clear();
            m_livePressure = pressure;
            m_current.append({pos, pressure});
        } else {
            // Los botones también responden al lápiz (el ratón sintetizado queda aceptado aquí).
            for (int i = 0; i < 3; ++i) {
                if (!buttonRect(i).contains(pos))
                    continue;
                if (i == 0) { emit closed(); hide(); }
                else if (i == 1) restart();
                else if (m_result) { emit saved(*m_result); emit closed(); hide(); }
                break;
            }
        }
        break;
    case QEvent::TabletMove:
        if (m_drawing) {
            m_livePressure = pressure;
            m_current.append({pos, pressure});
            if (m_step == Step::Soft && pressure > kMinSample)
                m_soft.append(pressure);
            else if (m_step == Step::Firm && pressure > kMinSample)
                m_firm.append(pressure);
        }
        break;
    case QEvent::TabletRelease:
        if (m_drawing) {
            m_drawing = false;
            m_livePressure = 0.0;
            finishLine();
        }
        break;
    default:
        break;
    }
    update();
}

void PressureCalibrationOverlay::mousePressEvent(QMouseEvent* event) {
    event->accept();
    const QPointF pos = event->position();
    for (int i = 0; i < 3; ++i) {
        if (!buttonRect(i).contains(pos))
            continue;
        if (i == 0) {
            emit closed();
            hide();
        } else if (i == 1) {
            restart();
        } else if (m_result) {
            emit saved(*m_result);
            emit closed();
            hide();
        }
        return;
    }
    // Un ratón sobre el área de dibujo = no hay tableta: avisar y no calibrar.
    if (drawRect().contains(pos)) {
        m_noTablet = true;
        update();
    }
}

void PressureCalibrationOverlay::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        emit closed();
        hide();
        return;
    }
    QWidget::keyPressEvent(event);
}

void PressureCalibrationOverlay::paintLine(QPainter& p, const Line& line, bool useCurve) const {
    p.setPen(Qt::NoPen);
    for (int i = 1; i < line.size(); ++i) {
        const auto raw = [&](double v) {
            return useCurve && m_result ? applyPressureCurve(v, *m_result) : v;
        };
        const double r0 = 1.0 + 6.0 * raw(line[i - 1].pressure);
        const double r1 = 1.0 + 6.0 * raw(line[i].pressure);
        const QPointF a = line[i - 1].pos, b = line[i].pos;
        const int steps = std::max(1, int(std::ceil(std::hypot(b.x() - a.x(), b.y() - a.y()) / 1.5)));
        for (int k = 0; k <= steps; ++k) {
            const double t = double(k) / steps;
            p.drawEllipse(a + (b - a) * t, r0 + (r1 - r0) * t, r0 + (r1 - r0) * t);
        }
    }
}

void PressureCalibrationOverlay::paintCurvePlot(QPainter& p, const QRectF& r) const {
    const auto tk = tokens::paletteFor(m_dark);
    p.setPen(QPen(tk.border, 1));
    p.setBrush(tk.field);
    p.drawRoundedRect(r, 12, 12);
    const QRectF in = r.adjusted(16, 16, -16, -26);
    p.setPen(QPen(tk.guide, 1, Qt::DashLine));
    p.drawLine(in.bottomLeft(), in.topRight());
    if (m_result) {
        QPainterPath path;
        for (int i = 0; i <= 64; ++i) {
            const double x = double(i) / 64.0;
            const double y = applyPressureCurve(x, *m_result);
            const QPointF pt(in.left() + x * in.width(), in.bottom() - y * in.height());
            i == 0 ? path.moveTo(pt) : path.lineTo(pt);
        }
        p.setPen(QPen(tk.accent, 2.2, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }
    p.setPen(tk.faint);
    p.setFont(pxFont(font(), 10.5, QFont::Medium));
    p.drawText(QRectF(r.left(), r.bottom() - 22, r.width(), 18), Qt::AlignCenter,
               QStringLiteral("presión real → efecto"));
}

void PressureCalibrationOverlay::paintEvent(QPaintEvent*) {
    const auto tk = tokens::paletteFor(m_dark);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), QColor(0, 0, 0, m_dark ? 150 : 90));

    const QRectF card = cardRect();
    p.setPen(QPen(tk.borderPop, 1));
    p.setBrush(tk.surface);
    p.drawRoundedRect(card, 18, 18);

    QString title, sub;
    switch (m_step) {
    case Step::Soft:
        title = QStringLiteral("Paso 1 de 2 · Líneas suaves");
        sub = QStringLiteral("Traza 3 líneas apoyando el lápiz con la menor fuerza que uses al escribir. (%1/3)")
                  .arg(m_linesDone + 1);
        break;
    case Step::Firm:
        title = QStringLiteral("Paso 2 de 2 · Líneas firmes");
        sub = QStringLiteral("Ahora traza 3 líneas presionando fuerte, como si subrayaras. (%1/3)")
                  .arg(m_linesDone + 1);
        break;
    case Step::Result:
        title = QStringLiteral("Tu curva de presión");
        sub = m_result ? QStringLiteral("Prueba una línea a la derecha. Si te gusta, guarda la calibración.")
                       : QStringLiteral("El rango de presión es muy estrecho. Repite con más contraste entre suave y firme.");
        break;
    }
    p.setPen(tk.text);
    p.setFont(pxFont(font(), 17, QFont::Bold));
    p.drawText(QRectF(card.left() + 24, card.top() + 20, card.width() - 48, 26), Qt::AlignLeft | Qt::AlignVCenter, title);
    p.setPen(tk.muted);
    p.setFont(pxFont(font(), 12, QFont::Normal));
    p.drawText(QRectF(card.left() + 24, card.top() + 48, card.width() - 48, 40),
               Qt::AlignLeft | Qt::TextWordWrap, sub);

    // Área de dibujo(s)
    const QRectF dr = (m_step == Step::Result) ? testRect() : drawRect();
    if (m_step == Step::Result)
        paintCurvePlot(p, plotRect());
    p.setPen(QPen(tk.guide, 1, Qt::DashLine));
    p.setBrush(tk.field);
    p.drawRoundedRect(dr, 12, 12);

    p.save();
    QPainterPath clip;
    clip.addRoundedRect(dr.adjusted(1, 1, -1, -1), 11, 11);
    p.setClipPath(clip);
    p.setBrush(tk.text);
    const bool useCurve = (m_step == Step::Result);
    for (const auto& line : m_lines)
        paintLine(p, line, useCurve);
    if (m_current.size() >= 2)
        paintLine(p, m_current, useCurve);
    p.restore();

    if (m_noTablet) {
        p.setPen(tk.danger);
        p.setFont(pxFont(font(), 12.5, QFont::DemiBold));
        p.drawText(dr.adjusted(16, 0, -16, 0), Qt::AlignCenter | Qt::TextWordWrap,
                   QStringLiteral("No se detecta tableta ni lápiz con presión. Usa el lápiz sobre esta área; con ratón no se puede calibrar."));
    } else if (m_lines.isEmpty() && m_current.isEmpty()) {
        p.setPen(tk.faint);
        p.setFont(pxFont(font(), 12, QFont::Medium));
        p.drawText(dr, Qt::AlignCenter,
                   m_step == Step::Result ? QStringLiteral("Prueba aquí") : QStringLiteral("Dibuja aquí"));
    }

    // Barra de presión en vivo
    const QRectF bar(card.left() + 24, dr.bottom() + 16, card.width() - 48, 8);
    p.setPen(Qt::NoPen);
    p.setBrush(tk.field);
    p.drawRoundedRect(bar, 4, 4);
    p.setBrush(tk.accent);
    p.drawRoundedRect(QRectF(bar.left(), bar.top(), bar.width() * m_livePressure, bar.height()), 4, 4);
    p.setPen(tk.muted);
    p.setFont(pxFont(font(), 11, QFont::Medium));
    p.drawText(QRectF(bar.left(), bar.bottom() + 4, bar.width(), 16), Qt::AlignLeft | Qt::AlignVCenter,
               QStringLiteral("Presión en vivo: %1%").arg(int(std::round(m_livePressure * 100.0))));

    // Botones
    struct Btn { int idx; QString text; bool primary; bool enabled; };
    const Btn btns[] = {{0, QStringLiteral("Cancelar"), false, true},
                        {1, QStringLiteral("Repetir"), false, true},
                        {2, QStringLiteral("Guardar"), true, m_step == Step::Result && m_result.has_value()}};
    for (const auto& b : btns) {
        const QRectF r = buttonRect(b.idx);
        p.setPen(b.primary ? Qt::NoPen : QPen(tk.border, 1));
        p.setBrush(b.primary ? (b.enabled ? tk.accent : tk.field) : tk.surface);
        p.drawRoundedRect(r, 17, 17);
        p.setFont(pxFont(font(), 12.5, QFont::DemiBold));
        p.setPen(b.primary ? (b.enabled ? tk.accentFg : tk.faint) : tk.icon);
        p.drawText(r, Qt::AlignCenter, b.text);
    }
}

} // namespace finily
