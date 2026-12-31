#include "ui/editor/EditorOverlayPills.h"
#include "ui/UiIcons.h"

#include <QCoreApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QTabletEvent>

#include <algorithm>
#include <utility>

namespace finily {

// ---------------- EditorPresentPill ----------------

EditorPresentPill::EditorPresentPill(QWidget* parent) : QWidget(parent) {
    m_pal = editorPaletteFor(false);
    setCursor(Qt::PointingHandCursor);
    updateSize();
    hide();
}

void EditorPresentPill::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    update();
}

void EditorPresentPill::syncState(ToolType tool, int page, int totalPages) {
    m_tool = tool;
    m_page = page;
    m_totalPages = std::max(1, totalPages);
    update();
}

void EditorPresentPill::setCollapsed(bool collapsed) {
    if (m_collapsed == collapsed)
        return;
    m_collapsed = collapsed;
    updateSize();
    if (onLayoutChanged)
        onLayoutChanged();
    update();
}

void EditorPresentPill::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    if (m_collapsed) {
        p.setOpacity(0.42);
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(m_pal.sep, 1.0));
        p.setBrush(m_pal.panel);
        p.drawEllipse(r);
        paintUiIcon(&p, r.adjusted(9.0, 9.0, -9.0, -9.0), QStringLiteral("expand"), m_pal.text);
        return;
    }
    const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(m_pal.sep, 1.0));
    p.setBrush(m_pal.panel);
    p.drawRoundedRect(r, 19.0, 19.0);

    const auto drawBtn = [&](const QRectF& box, const QString& icon, bool active, bool danger = false) {
        if (active) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.selectionBlue);
            p.drawEllipse(box);
        }
        const QColor col = active ? Qt::white : (danger ? m_pal.danger : m_pal.text);
        paintUiIcon(&p, box.adjusted(6.0, 6.0, -6.0, -6.0), icon, col);
    };
    drawBtn(slotRect(0), QStringLiteral("pen"), m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint);
    drawBtn(slotRect(1), QStringLiteral("laser"), m_tool == ToolType::Laser);
    drawBtn(slotRect(2), QStringLiteral("er"), m_tool == ToolType::Eraser);

    p.setPen(QPen(m_pal.sep, 1.0));
    p.drawLine(QPointF(108.0, 9.0), QPointF(108.0, height() - 9.0));

    drawBtn(prevRect(), QStringLiteral("chevL"), false);
    p.setFont(editorTabularFont(12.0, QFont::DemiBold));
    p.setPen(m_pal.text2);
    p.drawText(QRectF(142.0, 0.0, 44.0, height()), Qt::AlignCenter,
               QStringLiteral("%1/%2").arg(m_page + 1).arg(m_totalPages));
    drawBtn(nextRect(), QStringLiteral("chevR"), false);

    p.setPen(QPen(m_pal.sep, 1.0));
    p.drawLine(QPointF(218.0, 9.0), QPointF(218.0, height() - 9.0));

    drawBtn(collapseRect(), QStringLiteral("minus"), false);
    drawBtn(exitRect(), QStringLiteral("x"), false, true);
}

void EditorPresentPill::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    if (m_collapsed) {
        setCollapsed(false);
        return;
    }
    const QPointF pt = event->position();
    if (slotRect(0).contains(pt)) { if (onSelectTool) onSelectTool(ToolType::Pen); }
    else if (slotRect(1).contains(pt)) { if (onSelectTool) onSelectTool(ToolType::Laser); }
    else if (slotRect(2).contains(pt)) { if (onSelectTool) onSelectTool(ToolType::Eraser); }
    else if (prevRect().contains(pt)) { if (onPageStep) onPageStep(-1); }
    else if (nextRect().contains(pt)) { if (onPageStep) onPageStep(1); }
    else if (collapseRect().contains(pt)) { setCollapsed(true); }
    else if (exitRect().contains(pt)) { if (onExit) onExit(); }
}

void EditorPresentPill::tabletEvent(QTabletEvent* event) {
    event->ignore();
}

void EditorPresentPill::updateSize() { setFixedSize(m_collapsed ? 36 : 292, m_collapsed ? 36 : 38); }
QRectF EditorPresentPill::slotRect(int i) { return QRectF(8.0 + i * 32.0, 4.0, 30.0, 30.0); }
QRectF EditorPresentPill::prevRect() { return QRectF(112.0, 4.0, 30.0, 30.0); }
QRectF EditorPresentPill::nextRect() { return QRectF(186.0, 4.0, 30.0, 30.0); }
QRectF EditorPresentPill::collapseRect() { return QRectF(224.0, 4.0, 30.0, 30.0); }
QRectF EditorPresentPill::exitRect() { return QRectF(256.0, 4.0, 30.0, 30.0); }

// ---------------- AudiencePill ----------------

AudiencePill::AudiencePill(QWidget* parent) : QWidget(parent), m_pal(editorPaletteFor(false)) {
    setObjectName(QStringLiteral("audiencePill"));
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
    setFixedSize(int(buttonRect(Close).right()) + (tabletUi() ? 6 : 8), tabletUi() ? 56 : 38);
    hide();
}

QRectF AudiencePill::buttonRect(int action) {
    if (tabletUi()) { // la clase va en la propia hoja: ni pausa, ni lupa, ni orden
        switch (action) {
        case Previous: return {6.0, 6.0, 44.0, 44.0};
        case Next: return {54.0, 6.0, 132.0, 44.0};
        case Restart: return {190.0, 6.0, 44.0, 44.0};
        case Close: return {236.0, 6.0, 44.0, 44.0};
        default: return {};
        }
    }
    constexpr double kNext = 104.0;
    const double x = action <= Next ? 8.0 + action * 32.0 : 8.0 + 32.0 + kNext + 4.0 + (action - Pause) * 32.0;
    return {x, 4.0, action == Next ? kNext : 30.0, 30.0};
}

void AudiencePill::applyEditorTheme(bool dark) {
    m_pal = editorPaletteFor(dark);
    update();
}

void AudiencePill::setPaused(bool paused) {
    m_paused = paused;
    update();
}

void AudiencePill::setZoomed(bool zoomed) {
    if (std::exchange(m_zoomed, zoomed) != zoomed)
        update();
}

void AudiencePill::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(QPen(m_pal.sep, 1.0));
    p.setBrush(m_pal.panel);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), height() / 2.0, height() / 2.0);
    const auto icon = [&](int action, const QString& name, const QColor& color) {
        const double in = tabletUi() ? 12.0 : 6.0;
        paintUiIcon(&p, buttonRect(action).adjusted(in, in, -in, -in), name, color);
    };
    icon(Previous, QStringLiteral("chevL"), m_pal.text);
    const QRectF next = buttonRect(Next);
    p.setPen(Qt::NoPen);
    p.setBrush(tabletUi() ? m_pal.accent : m_pal.selectionBlue);
    p.drawRoundedRect(next, next.height() / 2.0, next.height() / 2.0);
    p.setPen(tabletUi() ? m_pal.accentFg : QColor(Qt::white));
    p.setFont(editorFont(tabletUi() ? 16.0 : 13.0, QFont::DemiBold));
    p.drawText(next, Qt::AlignCenter,
               QCoreApplication::translate("finily::FloatingToolbar", "Siguiente"));
    if (tabletUi()) {
        icon(Restart, QStringLiteral("refresh"), m_pal.text);
        icon(Close, QStringLiteral("x"), m_pal.text);
        return;
    }

    const auto toggle = [&](int action, bool on) { // deja puesto el trazo de su dibujo
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.selectionBlue);
            p.drawEllipse(buttonRect(action));
        }
        p.setPen(QPen(on ? QColor(Qt::white) : m_pal.text, 1.8, Qt::SolidLine, Qt::RoundCap));
        p.setBrush(Qt::NoBrush);
        return buttonRect(action).center();
    };
    const QPointF lens = toggle(Zoom, m_zoomed) - QPointF(1.5, 1.5);
    p.drawEllipse(lens, 6.0, 6.0);
    p.drawLine(lens + QPointF(4.6, 4.6), lens + QPointF(9.0, 9.0));
    p.drawLine(lens - QPointF(2.6, 0.0), lens + QPointF(2.6, 0.0));
    if (!m_zoomed)
        p.drawLine(lens - QPointF(0.0, 2.6), lens + QPointF(0.0, 2.6));
    const QPointF c = toggle(Pause, m_paused);
    p.drawLine(c + QPointF(-3.0, -5.0), c + QPointF(-3.0, 5.0));
    p.drawLine(c + QPointF(3.0, -5.0), c + QPointF(3.0, 5.0));
    icon(Order, QStringLiteral("sort"), m_pal.text);
    icon(Restart, QStringLiteral("refresh"), m_pal.text);
    icon(Close, QStringLiteral("x"), m_pal.danger);
}

void AudiencePill::mouseMoveEvent(QMouseEvent* event) {
    const auto trText = [](const char* s) {
        return QCoreApplication::translate("finily::FloatingToolbar", s);
    };
    const QString tips[kCount] = {trText("Ocultar lo último"), {},
                                  m_paused ? trText("Seguir") : trText("Pausar lo que ven"),
                                  m_zoomed ? trText("Que vean toda la hoja") : trText("Acercar a los alumnos"),
                                  trText("Orden de la clase"),
                                  trText("Empezar la página de nuevo"), trText("Terminar")};
    const int at = actionAt(event->position());
    setToolTip(at < 0 ? QString() : tips[at]);
}

void AudiencePill::mousePressEvent(QMouseEvent* event) { event->accept(); }

void AudiencePill::mouseReleaseEvent(QMouseEvent* event) {
    const int at = actionAt(event->position());
    if (event->button() == Qt::LeftButton && at >= 0 && onAction)
        onAction(Action(at));
}

void AudiencePill::tabletEvent(QTabletEvent* event) { event->ignore(); }

int AudiencePill::actionAt(const QPointF& at) {
    for (int i = 0; i < kCount; ++i)
        if (buttonRect(i).contains(at))
            return i;
    return -1;
}

// ---------------- DockHint ----------------

void DockHint::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    QColor blue = editorPaletteFor(false).accent;
    p.setPen(QPen(blue, 1.5, Qt::DashLine));
    blue.setAlphaF(0.10f);
    p.setBrush(blue);
    const qreal radius = std::min(width(), height()) * 0.5 - 1.0;
    p.drawRoundedRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0), radius, radius);
}

// ---------------- TopLine ----------------

TopLine::TopLine(QWidget* parent) : QWidget(parent) {
    setFixedSize(160, 24);
    hide();
}

void TopLine::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0x8B, 0x8B, 0x92));
    p.drawRoundedRect(QRectF(width() / 2.0 - 22.0, 5.0, 44.0, 4.0), 2.0, 2.0);
}

void TopLine::mousePressEvent(QMouseEvent* event) { event->accept(); }
void TopLine::mouseReleaseEvent(QMouseEvent*) { onPulled(); }

} // namespace finily
