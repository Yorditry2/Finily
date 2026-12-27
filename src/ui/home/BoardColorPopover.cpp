#include "ui/home/BoardColorPopover.h"

#include "ui/Motion.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/home/HomeTheme.h"

#include <QApplication>
#include <QKeyEvent>

#include <algorithm>

namespace finily {

BoardColorPopover::BoardColorPopover(QWidget* parent)
    : QWidget(parent) {
    m_card = new EditorColorPopover(this);
    m_card->show();
    connect(m_card, &EditorColorPopover::colorPicked, this, &BoardColorPopover::colorChanged);
    connect(m_card, &EditorColorPopover::finished, this, &QWidget::hide);
    m_card->setDropperVisible(false); // aquí no hay hoja de donde copiar
    connect(m_card, &EditorColorPopover::panelResized, this, &BoardColorPopover::placeCard);
    hide();
}

void BoardColorPopover::setDark(bool dark) {
    m_card->applyEditorTheme(dark);
}

void BoardColorPopover::openAt(const QRect& anchorInParent, const QColor& current, bool dark) {
    m_anchor = anchorInParent;
    setDark(dark);
    m_card->setColor(current);
    placeCard();
    show();
    raise();
    playEntry(this);
}

// Centrado bajo el punto que lo abrió, o encima si no cabe.
void BoardColorPopover::placeCard() {
    if (!parentWidget())
        return;
    const QSize room = parentWidget()->size(), size = m_card->size();
    const int x = std::clamp(m_anchor.center().x() - size.width() / 2, 12, std::max(12, room.width() - size.width() - 12));
    int y = m_anchor.bottom() + 10;
    if (y + size.height() > room.height() - 12)
        y = std::max(12, m_anchor.top() - 10 - size.height());
    setGeometry(QRect(QPoint(x, y), size));
}

void BoardColorPopover::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    qApp->installEventFilter(this);
}

void BoardColorPopover::hideEvent(QHideEvent* event) {
    qApp->removeEventFilter(this);
    QWidget::hideEvent(event);
}

// Tocar fuera, o Escape, solo lo cierra.
bool BoardColorPopover::eventFilter(QObject* watched, QEvent* event) {
    const auto type = event->type();
    const bool escape = type == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape;
    if (type != QEvent::MouseButtonPress && type != QEvent::TabletPress && !escape)
        return false;
    auto* w = qobject_cast<QWidget*>(watched);
    if (!w || (!escape && (w == m_card || m_card->isAncestorOf(w)
            || m_card->rect().contains(m_card->mapFromGlobal(
                static_cast<QSinglePointEvent*>(event)->globalPosition().toPoint())))))
        return false;
    hide();
    event->accept();
    return true;
}

} // namespace finily
