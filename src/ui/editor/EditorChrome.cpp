#include "ui/DesignTokens.h"
#include "ui/Motion.h"
#include "ui/editor/EditorChrome.h"

#include "ui/editor/EditorBar.h"
#include "ui/editor/EditorToolPanels.h"
#include "ui/home/HomeTheme.h"

#include "ui/CanvasWidget.h"
#include "ui/ToolShortcuts.h"
#include "engine/LibraryStore.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QHelpEvent>
#include <QVariantAnimation>
#include <QEventLoop>
#include <QFileInfo>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QTimer>
#include <QWheelEvent>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

// Recorta un título largo conservando el sufijo « (13)» al final, igual que elip() en v6.
QString elideKeepNumberSuffix(const QFontMetricsF& fm, const QString& title, qreal maxWidth) {
    if (fm.horizontalAdvance(title) <= maxWidth)
        return title;
    static const QRegularExpression kSuffix(QStringLiteral(R"(^(.*?)(\s*\(\d+\))$)"));
    const auto m = kSuffix.match(title);
    if (m.hasMatch()) {
        const QString base = m.captured(1);
        const QString suf = m.captured(2);
        const qreal sufW = fm.horizontalAdvance(suf);
        if (maxWidth > sufW + 24.0)
            return fm.elidedText(base, Qt::ElideRight, maxWidth - sufW) + suf;
    }
    return fm.elidedText(title, Qt::ElideRight, maxWidth);
}

// Máscara redondeada con margen de +2 px sobre la curva pintada para no recortar
// ningún píxel suavizado del borde, manteniendo las esquinas exteriores libres al lápiz.
QRegion smoothRoundedMask(const QRect& r, int radius) {
    if (r.isEmpty())
        return {};
    const QRect exp = r.adjusted(-2, -2, 2, 2);
    const int rad = std::clamp(radius + 2, 0, std::min(exp.width(), exp.height()) / 2);
    if (rad <= 0)
        return QRegion(exp);
    const int d = rad * 2;
    QRegion reg;
    reg += QRegion(exp.left() + rad, exp.top(), std::max(0, exp.width() - d), exp.height());
    reg += QRegion(exp.left(), exp.top() + rad, exp.width(), std::max(0, exp.height() - d));
    reg += QRegion(QRect(exp.left(), exp.top(), d, d), QRegion::Ellipse);
    reg += QRegion(QRect(exp.right() - d + 1, exp.top(), d, d), QRegion::Ellipse);
    reg += QRegion(QRect(exp.left(), exp.bottom() - d + 1, d, d), QRegion::Ellipse);
    reg += QRegion(QRect(exp.right() - d + 1, exp.bottom() - d + 1, d, d), QRegion::Ellipse);
    return reg;
}

} // namespace

// ---------------- EditorTooltipPill ----------------

EditorTooltipPill::EditorTooltipPill(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFocusPolicy(Qt::NoFocus);
    m_pal = editorPaletteFor(false);
    m_delayTimer = new QTimer(this);
    m_delayTimer->setSingleShot(true);
    connect(m_delayTimer, &QTimer::timeout, this, &EditorTooltipPill::revealNow);
    m_leaveTimer = new QTimer(this); // con el lápiz el cursor se queda encima del botón: se va solo
    m_leaveTimer->setSingleShot(true);
    m_leaveTimer->setInterval(1500);
    connect(m_leaveTimer, &QTimer::timeout, this, &EditorTooltipPill::hideTooltip);
    hide();
}

void EditorTooltipPill::applyEditorTheme(bool dark) {
    m_dark = dark;
    m_pal = editorPaletteFor(dark);
    if (isVisible())
        update();
}

void EditorTooltipPill::scheduleShow(const QString& text, const QRect& anchorInParent, bool preferAbove, bool beside) {
    if (tabletUi()) {
        hideTooltip();
        return;
    }
    const QString clean = text.trimmed();
    if (clean.isEmpty() || !parentWidget()) {
        hideTooltip();
        return;
    }
    if (clean == m_text && anchorInParent == m_anchor && preferAbove == m_preferAbove
        && (isVisible() || m_delayTimer->isActive())) {
        return;
    }
    m_text = clean;
    m_anchor = anchorInParent;
    m_preferAbove = preferAbove;
    m_beside = beside;
    if (isVisible()) {
        revealNow();
    } else {
        m_delayTimer->start(280);
    }
}

void EditorTooltipPill::hideTooltip() {
    m_delayTimer->stop();
    m_leaveTimer->stop();
    m_text.clear();
    m_elidedText.clear();
    if (isVisible()) {
        hide();
        emit visibilityChanged();
    }
}

void EditorTooltipPill::updatePositionAndSize() {
    if (!parentWidget() || m_text.isEmpty())
        return;
    const QFontMetricsF fm(editorFont(13.0, QFont::Medium));
    m_elidedText = fm.elidedText(m_text, Qt::ElideRight, 260.0);
    const int w = std::max(44, int(std::ceil(fm.horizontalAdvance(m_elidedText))) + 24);
    const int h = 30;
    const QRect bounds = parentWidget()->rect().adjusted(8, 8, -8, -8);
    const int x = std::clamp(m_anchor.center().x() - w / 2, bounds.left(),
                             std::max(bounds.left(), bounds.right() - w + 1));
    const int belowY = m_anchor.bottom() + 6;
    const int aboveY = m_anchor.top() - h - 6;
    int y = belowY;
    if (m_preferAbove) {
        y = (aboveY >= bounds.top()) ? aboveY : std::min(belowY, bounds.bottom() - h + 1);
    } else if (belowY + h - 1 > bounds.bottom() && aboveY >= bounds.top()) {
        y = aboveY;
    }
    setFixedSize(w, h);
    if (m_beside) {
        const bool left = m_anchor.center().x() < parentWidget()->width() / 2;
        move(left ? m_anchor.right() + 12 : m_anchor.left() - w - 11,
             std::clamp(m_anchor.center().y() - h / 2, bounds.top(), std::max(bounds.top(), bounds.bottom() - h + 1)));
        return;
    }
    move(x, y);
}

void EditorTooltipPill::revealNow() {
    if (m_text.isEmpty() || !parentWidget())
        return;
    const bool wasVis = isVisible();
    const QRect prevGeom = geometry();
    updatePositionAndSize();
    if (!wasVis)
        show();
    m_leaveTimer->start();
    raise();
    update();
    if (!wasVis || prevGeom != geometry())
        emit visibilityChanged();
}

void EditorTooltipPill::paintEvent(QPaintEvent*) {
    if (m_elidedText.isEmpty())
        return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    // Mismo material que los menús.
    p.setPen(QPen(m_pal.borderSoft, 1.0));
    p.setBrush(m_pal.surfaceSolid);
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10.0, 10.0);

    p.setFont(editorFont(13.0, QFont::Medium));
    p.setPen(m_pal.text);
    p.drawText(QRectF(rect()), Qt::AlignCenter, m_elidedText);
}

// ---------------- AppTooltips ----------------

bool AppTooltips::eventFilter(QObject* watched, QEvent* event) {
    auto* w = qobject_cast<QWidget*>(watched);
    if (!w)
        return false;
    switch (event->type()) {
    case QEvent::ContextMenu:
        return qobject_cast<QLineEdit*>(w) || qobject_cast<QPlainTextEdit*>(w)
            || qobject_cast<QPlainTextEdit*>(w->parentWidget());
    case QEvent::ToolTip: {
        if (w->toolTip().isEmpty())
            return false;
        QWidget* win = w->window();
        if (!m_pill || m_pill->parentWidget() != win) {
            delete m_pill;
            m_pill = new EditorTooltipPill(win);
        }
        // En lienzos y paneles grandes la píldora va junto al puntero, no junto al borde.
        const QPoint pos = static_cast<QHelpEvent*>(event)->pos();
        const QRect local = w->width() > 90 || w->height() > 90 ? QRect(pos - QPoint(8, 8), QSize(16, 28)) : w->rect();
        const QRect anchor(w->mapTo(win, local.topLeft()), local.size());
        m_owner = w;
        m_pill->applyEditorTheme(win->property("finilyDark").toBool());
        m_pill->scheduleShow(w->toolTip(), anchor, anchor.center().y() > win->height() / 2);
        return true;
    }
    case QEvent::Leave:
    case QEvent::Hide:
    case QEvent::MouseButtonPress:
    case QEvent::Wheel:
        if (m_pill && watched == m_owner)
            m_pill->hideTooltip();
        return false;
    default:
        return false;
    }
}

// ---------------- EditorDropdownMenu ----------------

EditorDropdownMenu::EditorDropdownMenu(QWidget* parent)
    : EditorGlassCard(parent) {
    setMouseTracking(true);
    hide();
}

QVector<QRectF> EditorDropdownMenu::rowRects() const {
    QVector<QRectF> rects;
    rects.reserve(m_items.size());
    qreal y = 7.0;
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).separatorBefore && i > 0)
            y += 13.0;
        rects.append(QRectF(7.0, y, m_menuWidth - 14.0, tokens::size::MenuRow));
        y += tokens::size::MenuRow;
    }
    return rects;
}

void EditorDropdownMenu::openMenu(const QVector<EditorDropdownItem>& items, const QRect& anchor, const QSize& bounds,
                                  std::function<void(int id)> callback) {
    m_items = items;
    m_callback = std::move(callback);
    m_hoverIndex = -1;

    const QFontMetricsF fm(editorFont(15.0, QFont::DemiBold));
    qreal wanted = 236.0;
    for (const auto& it : m_items) {
        qreal w = 44.0 + std::ceil(fm.horizontalAdvance(it.label));
        if (!it.iconName.isEmpty())
            w += 36.0;
        if (!it.shortcut.isEmpty())
            w += 22.0 + std::ceil(fm.horizontalAdvance(it.shortcut));
        else if (it.checked)
            w += 30.0;
        wanted = std::max(wanted, w);
    }
    m_menuWidth = std::min(int(wanted), std::max(236, bounds.width() - 20));
    const int h = m_items.isEmpty() ? 16 : int(rowRects().constLast().bottom()) + 7;
    setFixedSize(m_menuWidth, std::min(h, std::max(100, bounds.height() - 20)));

    // Centrado bajo su botón, o encima si no cabe. Un punto suelto lo abre desde ahí.
    const bool point = anchor.width() <= 1;
    const int gap = point ? 0 : 14;
    const int x = point ? anchor.x() : anchor.center().x() - width() / 2;
    int y = anchor.bottom() + gap;
    if (y + height() > bounds.height() - 10 && anchor.top() > bounds.height() / 2)
        y = anchor.top() - height() - gap;
    move(std::clamp(x, 10, std::max(10, bounds.width() - width() - 10)),
         std::clamp(y, 10, std::max(10, bounds.height() - height() - 10)));
    show();
    raise();
    playEntry(this);
    qApp->installEventFilter(this);
}

// Tocar en cualquier otro sitio cierra el menú, y ese toque no hace nada más.
bool EditorDropdownMenu::eventFilter(QObject* watched, QEvent* event) {
    const auto type = event->type();
    const bool press = type == QEvent::MouseButtonPress || type == QEvent::TabletPress;
    const bool release = type == QEvent::MouseButtonRelease || type == QEvent::TabletRelease;
    auto* w = press || release ? qobject_cast<QWidget*>(watched) : nullptr;
    if (!w)
        return false;
    if (press && !isVisible()) { // se cerró por otro lado
        qApp->removeEventFilter(this);
        return false;
    }
    const auto inside = [this, event]() {
        const QPointF gp = static_cast<QSinglePointEvent*>(event)->globalPosition();
        return rect().contains(mapFromGlobal(gp.toPoint()));
    };
    if (press && w != this && !isAncestorOf(w) && !inside()) {
        hide();
        emit menuClosed();
        event->accept();
        return true;
    }
    if (release && !isVisible()) {
        qApp->removeEventFilter(this);
        event->accept();
        return w != this && !isAncestorOf(w);
    }
    return false;
}

void EditorDropdownMenu::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QVector<QRectF> rects = rowRects();
    for (int i = 0; i < m_items.size(); ++i) {
        const auto& item = m_items.at(i);
        const QRectF& r = rects.at(i);
        if (item.separatorBefore && i > 0)
            p.fillRect(QRectF(r.left() + 14.0, r.top() - 7.0, r.width() - 28.0, 1.0), m_pal.sep);
        if (i == m_hoverIndex && item.enabled) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(r, tokens::radius::Row, tokens::radius::Row);
        }
        p.setOpacity(item.enabled ? 1.0 : 0.4);
        const QColor ink = item.danger ? m_pal.danger : m_pal.text;
        QRectF text = r.adjusted(13.0, 0.0, -13.0, 0.0);
        if (!item.iconName.isEmpty()) {
            paintUiIcon(&p, QRectF(text.left(), r.center().y() - 10.0, 20.0, 20.0), item.iconName, ink, item.iconPack);
            text.setLeft(text.left() + 32.0);
        }
        if (item.checked) {
            paintUiIcon(&p, QRectF(text.right() - 18.0, r.center().y() - 9.0, 18.0, 18.0), QStringLiteral("check"),
                        m_pal.selectionBlue, QStringLiteral("ui"));
        } else if (!item.shortcut.isEmpty()) {
            p.setFont(editorFont(13.0, QFont::Medium));
            p.setPen(m_pal.text2);
            p.drawText(text, Qt::AlignRight | Qt::AlignVCenter, item.shortcut);
        }
        p.setFont(editorFont(15.0, item.checked ? QFont::DemiBold : QFont::Medium));
        p.setPen(ink);
        p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, item.label);
        p.setOpacity(1.0);
    }
}

void EditorDropdownMenu::mouseMoveEvent(QMouseEvent* event) {
    const QVector<QRectF> rects = rowRects();
    int hit = -1;
    for (int i = 0; i < rects.size(); ++i) {
        if (rects.at(i).contains(event->position()) && m_items.at(i).enabled) {
            hit = i;
            break;
        }
    }
    if (hit != m_hoverIndex) {
        m_hoverIndex = hit;
        setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorDropdownMenu::leaveEvent(QEvent*) {
    if (m_hoverIndex != -1) {
        m_hoverIndex = -1;
        update();
    }
}

void EditorDropdownMenu::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    const QVector<QRectF> rects = rowRects();
    for (int i = 0; i < rects.size(); ++i) {
        if (rects.at(i).contains(event->position()) && m_items.at(i).enabled) {
            auto cb = std::move(m_callback);
            const int id = m_items.at(i).id;
            qApp->removeEventFilter(this);
            hide();
            emit menuClosed();
            if (cb)
                cb(id);
            return;
        }
    }
}

// ---------------- EditorTopBar ----------------

EditorTopBar::EditorTopBar(QWidget* parent)
    : EditorGlassCard(parent) {
    setCornerRadius(0.0);
    setFixedHeight(50);
    setMouseTracking(true);

    m_renameEdit = new EditorLineEdit(this);
    m_renameEdit->hide();
    m_renameEdit->installEventFilter(this);
    connect(m_renameEdit, &QLineEdit::editingFinished, this, [this] { finishInlineRename(true); });
    connect(m_renameEdit, &QLineEdit::returnPressed, this, [this] { finishInlineRename(true); });
}

bool EditorTopBar::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_renameEdit && event->type() == QEvent::KeyPress) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->key() == Qt::Key_Escape) {
            finishInlineRename(false);
            return true;
        }
    }
    return EditorGlassCard::eventFilter(watched, event);
}

void EditorTopBar::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    m_renameEdit->applyEditorTheme(dark);
    // El nombre se escribe donde estaba, sin otra caja dentro de la isla.
    m_renameEdit->setFont(editorFont(14.0, QFont::DemiBold));
    m_renameEdit->setStyleSheet(m_renameEdit->styleSheet()
        + QStringLiteral("QLineEdit, QLineEdit:focus { border: none; border-radius: 16px; padding: 0 0 0 8px; }"));
}

void EditorTopBar::setOpenDocsMode(int mode) {
    const int clamped = std::clamp(mode, 0, 1);
    if (m_openDocsMode == clamped)
        return;
    finishInlineRename(false);
    m_openDocsMode = clamped;
    rebuildHits();
    update();
}

void EditorTopBar::setTabs(const QVector<EditorTabItem>& tabs) {
    const bool keepRename = m_renameEdit && m_renameEdit->isVisible()
        && m_renamingTab >= 0 && m_renamingTab < tabs.size();
    if (!keepRename)
        finishInlineRename(false);
    m_tabs = tabs;
    rebuildHits();
    if (keepRename) {
        for (const auto& h : m_hits) {
            if (h.kind == HitKind::Tab && h.index == m_renamingTab) {
                m_renameEdit->setGeometry(h.rect.adjusted(26, 4, -24, -4).toRect());
                break;
            }
        }
    }
    update();
}

void EditorTopBar::setSplitViewOpen(bool open) {
    if (m_splitViewOpen == open)
        return;
    m_splitViewOpen = open;
    update();
}

void EditorTopBar::setMagnifierOpen(bool open) {
    if (m_magnifierOpen == open)
        return;
    m_magnifierOpen = open;
    update();
}

void EditorTopBar::setLayersOpen(bool open) {
    if (m_layersOpen == open)
        return;
    m_layersOpen = open;
    update();
}

void EditorTopBar::syncFromCanvas(CanvasWidget* canvas) {
    if (!canvas || (m_canUndo == canvas->canUndo() && m_canRedo == canvas->canRedo()))
        return;
    m_canUndo = canvas->canUndo();
    m_canRedo = canvas->canRedo();
    update();
}

void EditorTopBar::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    if (m_renameEdit && m_renameEdit->isVisible())
        finishInlineRename(false);
    rebuildHits();
}

bool EditorTopBar::showWindowControls() const {
    return drawsWindowControls() && !window()->isFullScreen();
}

QVector<int> EditorTopBar::tabOrder() const {
    QVector<int> order;
    int side[2] = {-1, -1};
    for (int i = 0; i < m_tabs.size(); ++i)
        if (m_tabs.at(i).side == 0 || m_tabs.at(i).side == 1)
            side[m_tabs.at(i).side] = i;
    const bool pair = side[0] >= 0 && side[1] >= 0;
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (!pair || (i != side[0] && i != side[1]))
            order.append(i);
        else if (i == std::min(side[0], side[1]))
            order << side[0] << side[1];
    }
    return order;
}

void EditorTopBar::rebuildHits() {
    m_hits.clear();
    m_islands.clear();
    const int W = width();
    if (W <= 60)
        return;

    const bool winCtrls = showWindowControls();

    // Fila superior (50 px, botones circulares de 40×40, relleno 5 px, radio 25 px).
    m_hits.append({QRectF(5, 5, 40, 40), HitKind::Home, 0, QStringLiteral("home"), {}});

    // A la derecha, dos lados, hoja, exportar y ajustes. Deshacer y rehacer van junto al título.
    // En la tableta, solo páginas y «más»: lo que se usa poco va dentro.
    const QVector<QPair<HitKind, QString>> actions = tabletUi()
        ? QVector<QPair<HitKind, QString>>{{HitKind::Magnifier, QStringLiteral("search")},
                                           {HitKind::Layers, QStringLiteral("layers")},
                                           {HitKind::Pages, QStringLiteral("pages")},
                                           {HitKind::More, QStringLiteral("more")}}
        : QVector<QPair<HitKind, QString>>{{HitKind::Layers, QStringLiteral("layers")},
                                           {HitKind::Split, {}},
                                           {HitKind::Paper, QStringLiteral("paper")},
                                           {HitKind::Export, QStringLiteral("export")},
                                           {HitKind::More, QStringLiteral("more")},
                                           {HitKind::Gear, QStringLiteral("gear")}};
    constexpr int kHistoryW = 5 + 40 + 1 + 40 + 5, kIslandGap = 8, kWindowW = 7 + 3 * 30 + 2 * 4 + 7;
    const int kActionsW = 5 + int(actions.size()) * 41 - 1 + 5;
    const int rightUsed = kActionsW + kHistoryW + kIslandGap + (winCtrls ? kWindowW + kIslandGap : 0);

    int activeIdx = 0;
    for (int i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs.at(i).active) {
            activeIdx = i;
            break;
        }
    }

    int leftIslandRight = 50;
    const int maxLeftEnd = std::max(140, W - rightUsed - 16);

    if (m_openDocsMode == 0) {
        const QString title = m_tabs.isEmpty() ? QStringLiteral("Sin título") : m_tabs.at(activeIdx).title;
        const bool dirty = !m_tabs.isEmpty() && m_tabs.at(activeIdx).dirty;
        const QFontMetricsF fm(editorFont(14.0, QFont::DemiBold));
        const qreal idealW = 14.0 + std::ceil(fm.horizontalAdvance(title)) + (dirty ? 12.0 : 0.0) + 7.0 + 15.0 + 10.0;
        const qreal maxTitleW = std::max<qreal>(88.0, std::min<qreal>(340.0, maxLeftEnd - 46.0 - 5.0));
        const qreal titleW = std::clamp(idealW, 88.0, maxTitleW);
        m_hits.append({QRectF(46, 5, titleW, 40), HitKind::TitleMenu, activeIdx, {}, title});
        leftIslandRight = int(std::ceil(46.0 + titleW)) + 5;
    } else {
        const int tabStartX = 46;
        const int tabMaxEnd = std::max(tabStartX + 120, maxLeftEnd - 46);
        const int nTabs = std::max(1, int(m_tabs.size()));
        const int availForTabs = std::max(60, tabMaxEnd - tabStartX);
        const int tabW = std::clamp((availForTabs - (nTabs - 1) * 2) / nTabs, 86, 210);

        int tx = tabStartX;
        for (const int i : tabOrder()) {
            const QRectF tr(tx, 5, tabW, 40);
            m_hits.append({tr, HitKind::Tab, i, {}, m_tabs.at(i).title});
            if (m_tabs.size() > 1)
                m_hits.append({QRectF(tr.right() - 32, tr.center().y() - 13, 26, 26), HitKind::TabClose, i, {}, {}});
            tx += tabW + (m_tabs.at(i).side == 0 ? 0 : 2);
        }
        m_hits.append({QRectF(tx + 1, 5, 40, 40), HitKind::NewTab, 0, QStringLiteral("plus"), {}});
        leftIslandRight = tx + 41 + 5;
    }

    if (winCtrls) {
        m_hits.append({QRectF(W - 105, 10, 30, 30), HitKind::WinMinimize, 0, {}, {}});
        m_hits.append({QRectF(W - 71, 10, 30, 30), HitKind::WinMaximize, 0, {}, {}});
        m_hits.append({QRectF(W - 37, 10, 30, 30), HitKind::WinClose, 0, {}, {}});
    }

    const int historyX = leftIslandRight + kIslandGap;
    m_hits.append({QRectF(historyX + 5, 5, 40, 40), HitKind::Undo, 0, QStringLiteral("undo"), {}});
    m_hits.append({QRectF(historyX + 46, 5, 40, 40), HitKind::Redo, 0, QStringLiteral("redo"), {}});

    const int actionsX = (winCtrls ? W - kWindowW - kIslandGap : W) - kActionsW;
    for (int i = 0; i < actions.size(); ++i)
        m_hits.append({QRectF(actionsX + 5 + 41 * i, 5, 40, 40), actions[i].first, 0, actions[i].second, {}});

    if (actionsX > historyX + kHistoryW + 10) {
        // En la tableta, tan altas como la barra de herramientas que va en su misma fila.
        const int inset = tabletUi() && !EditorBar::isFixed() ? std::max(0, (height() - EditorBar::thick()) / 2) : 0;
        const int tall = height() - 2 * inset;
        m_islands = {QRect(0, inset, leftIslandRight, tall), QRect(historyX, inset, kHistoryW, tall),
                     QRect(actionsX, inset, kActionsW, tall)};
        if (winCtrls) // con su propio fondo: sueltos no se veían sobre una pizarra oscura
            m_islands.append(QRect(W - kWindowW, inset, kWindowW, tall));
        QRegion reg;
        for (const QRect& island : std::as_const(m_islands))
            reg += smoothRoundedMask(island, tall / 2);
        const int dragLeft = historyX + kHistoryW;
        if (winCtrls && actionsX > dragLeft)
            reg += QRect(dragLeft, 0, actionsX - dragLeft, std::min(height(), 24));
        if (EditorBar::isFixed())
            clearMask(); // una sola franja; las islas solo dicen dónde hay hueco
        else
            setMask(reg);
    } else {
        m_islands = {rect()};
        clearMask();
    }
}

int EditorTopBar::hitIndexAt(const QPointF& pos) const {
    // El botón × de cierre solo intercepta clics en la pestaña activa o cuando la pestaña ya tiene hover.
    for (int i = 0; i < m_hits.size(); ++i) {
        const auto& h = m_hits.at(i);
        if (h.kind == HitKind::TabClose && h.rect.contains(pos) && h.index < m_tabs.size()) {
            const bool activeTab = m_tabs.at(h.index).active;
            const bool parentOrCloseHovered = (m_hoverHit >= 0)
                && (m_hits.at(m_hoverHit).kind == HitKind::Tab || m_hits.at(m_hoverHit).kind == HitKind::TabClose)
                && (m_hits.at(m_hoverHit).index == h.index);
            if (activeTab || parentOrCloseHovered)
                return i;
        }
    }
    for (int i = 0; i < m_hits.size(); ++i) {
        const auto& h = m_hits.at(i);
        if (h.kind != HitKind::TabClose && h.rect.contains(pos))
            return i;
    }
    return -1;
}

QRect EditorTopBar::freeSpan() const {
    return m_islands.size() < 3 ? QRect() : QRect(QPoint(m_islands.at(1).right() + 1, 0), QPoint(m_islands.at(2).left() - 1, height() - 1));
}

QRect EditorTopBar::titleButtonRect() const {
    for (const auto& h : m_hits) {
        if (h.kind == HitKind::TitleMenu || (h.kind == HitKind::Tab && h.index < m_tabs.size() && m_tabs.at(h.index).active))
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    }
    return QRect(mapTo(parentWidget(), QPoint(46, 5)), QSize(180, 40));
}

QRect EditorTopBar::splitButtonRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::Split)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return {};
}

void EditorTopBar::paintEvent(QPaintEvent*) {
    paintKept(1.0, [this](QPainter& p) { paintBar(p); });
}

void EditorTopBar::paintBar(QPainter& p) {
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setBrush(m_pal.surfaceSolid);
    p.setPen(QPen(m_pal.border, 0.75));
    if (EditorBar::isFixed()) {
        p.fillRect(rect(), tabletUi() ? m_pal.surfaceSolid : m_pal.fixedBarSurface());
        p.fillRect(QRectF(0.0, height() - 1.0, width(), 1.0), m_pal.border);
    } else {
        for (const QRect& island : std::as_const(m_islands))
            p.drawRoundedRect(QRectF(island).adjusted(0.5, 0.5, -0.5, -0.5), island.height() * 0.5, island.height() * 0.5);
    }

    // Las dos pestañas de la vista dividida comparten pastilla.
    QRectF pair;
    for (const auto& h : std::as_const(m_hits))
        if (h.kind == HitKind::Tab && m_tabs.at(h.index).side >= 0)
            pair |= h.rect;
    if (!pair.isEmpty()) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.subtle);
        p.drawRoundedRect(pair, 10.0, 10.0);
        p.fillRect(QRectF(std::round(pair.center().x()), pair.top() + 8.0, 1.0, pair.height() - 16.0), m_pal.border);
    }

    for (int i = 0; i < m_hits.size(); ++i) {
        const auto& h = m_hits.at(i);
        const bool hovered = (i == m_hoverHit);

        if (h.kind == HitKind::TitleMenu) {
            const QRectF b = h.rect;
            if (hovered) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawRoundedRect(b, 20.0, 20.0);
            }
            const bool dirty = h.index < m_tabs.size() && m_tabs.at(h.index).dirty;
            const qreal chevSz = 15.0;
            const qreal chevX = b.right() - 10.0 - chevSz;
            const qreal rightEdge = chevX - 7.0 - (dirty ? 12.0 : 0.0);
            const QRectF titleRect(b.left() + 14.0, b.top(), std::max<qreal>(20.0, rightEdge - (b.left() + 14.0)), b.height());
            const QFont tf = editorFont(14.0, QFont::DemiBold);
            p.setFont(tf);
            p.setPen(m_pal.text);
            const QString elided = elideKeepNumberSuffix(QFontMetricsF(tf), h.label, titleRect.width());
            p.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, elided);
            if (dirty) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.unsavedAmber);
                p.drawEllipse(QPointF(chevX - 11.0, b.center().y()), 3.0, 3.0);
            }
            paintMenuChevron(p, QPointF(chevX + chevSz * 0.5, b.center().y()), 15.0, m_pal.text2);
            continue;
        }

        if (h.kind == HitKind::Tab) {
            const auto& tab = m_tabs.at(h.index);
            const bool active = tab.active;
            const bool tabHovered = hovered || (m_hoverHit >= 0 && m_hits.at(m_hoverHit).kind == HitKind::TabClose && m_hits.at(m_hoverHit).index == h.index);
            const QRectF b = h.rect;
            if ((active && tab.side < 0) || (tabHovered && !active)) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawRoundedRect(b, 20.0, 20.0);
            }

            qreal rightReserve = 14.0;
            if (m_tabs.size() > 1 && (active || tabHovered))
                rightReserve += 26.0;
            if (tab.dirty)
                rightReserve += 10.0;

            const QFont tf = editorFont(14.0, active ? QFont::DemiBold : QFont::Medium);
            p.setFont(tf);
            p.setPen(active ? m_pal.text : m_pal.text2);
            const QRectF titleRect(b.left() + 14.0, b.top(), std::max<qreal>(20.0, b.width() - 14.0 - rightReserve), b.height());
            const QString elided = elideKeepNumberSuffix(QFontMetricsF(tf), tab.title, titleRect.width());
            p.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, elided);

            if (tab.dirty) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.unsavedAmber);
                const qreal dotX = b.right() - ((m_tabs.size() > 1 && (active || tabHovered)) ? 37.0 : 14.0);
                p.drawEllipse(QPointF(dotX, b.center().y()), 3.0, 3.0);
            }
            continue;
        }

        if (h.kind == HitKind::TabClose) {
            const auto& tab = m_tabs.at(h.index);
            const bool parentHovered = (m_hoverHit >= 0 && m_hits.at(m_hoverHit).kind == HitKind::Tab && m_hits.at(m_hoverHit).index == h.index);
            if (tab.active || hovered || parentHovered) {
                if (hovered) {
                    p.setPen(Qt::NoPen);
                    p.setBrush(m_dark ? QColor(255, 255, 255, 41) : QColor(0, 0, 0, 23));
                    p.drawRoundedRect(h.rect, 13.0, 13.0);
                }
                paintUiIcon(&p, h.rect.adjusted(6.0, 6.0, -6.0, -6.0), QStringLiteral("x"), hovered ? m_pal.text : m_pal.text2);
            }
            continue;
        }

        if (h.kind == HitKind::WinMinimize || h.kind == HitKind::WinMaximize || h.kind == HitKind::WinClose) {
            p.setPen(Qt::NoPen);
            if (hovered) {
                p.setBrush(h.kind == HitKind::WinClose ? QColor(220, 38, 38, 220) : m_pal.hover);
                p.drawRoundedRect(h.rect, 8.0, 8.0);
            }
            const QColor fg = (hovered && h.kind == HitKind::WinClose) ? QColor(Qt::white) : m_pal.icon;
            p.setPen(QPen(fg, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            const QPointF c = h.rect.center();
            if (h.kind == HitKind::WinMinimize) {
                p.drawLine(QPointF(c.x() - 5.0, c.y() + 1.0), QPointF(c.x() + 5.0, c.y() + 1.0));
            } else if (h.kind == HitKind::WinMaximize) {
                const bool maxed = window() && window()->isMaximized();
                if (maxed) {
                    p.drawRect(QRectF(c.x() - 4.5, c.y() - 2.5, 7.0, 7.0));
                    p.drawLine(QPointF(c.x() - 2.0, c.y() - 4.5), QPointF(c.x() + 4.5, c.y() - 4.5));
                    p.drawLine(QPointF(c.x() + 4.5, c.y() - 4.5), QPointF(c.x() + 4.5, c.y() + 2.0));
                } else {
                    p.drawRoundedRect(QRectF(c.x() - 4.5, c.y() - 4.5, 9.0, 9.0), 1.5, 1.5);
                }
            } else {
                p.drawLine(QPointF(c.x() - 4.2, c.y() - 4.2), QPointF(c.x() + 4.2, c.y() + 4.2));
                p.drawLine(QPointF(c.x() + 4.2, c.y() - 4.2), QPointF(c.x() - 4.2, c.y() + 4.2));
            }
            continue;
        }

        const bool enabled = h.kind == HitKind::Undo ? m_canUndo : h.kind != HitKind::Redo || m_canRedo;

        const qreal btnRad = h.rect.height() * 0.5;
        if (hovered && enabled) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(h.rect, btnRad, btnRad);
        }

        QColor fg = m_pal.text;
        if (!enabled)
            fg.setAlphaF(0.28);

        const qreal icSz = 22.0;
        if ((h.kind == HitKind::Magnifier && m_magnifierOpen)
            || (h.kind == HitKind::Layers && m_layersOpen)) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.selectionBlue);
            p.drawRoundedRect(h.rect.adjusted(2.0, 2.0, -2.0, -2.0), btnRad - 2.0, btnRad - 2.0);
            paintUiIcon(&p, QRectF(h.rect.center().x() - icSz * 0.5, h.rect.center().y() - icSz * 0.5, icSz, icSz),
                        h.iconName, Qt::white);
            continue;
        }
        if (h.kind == HitKind::Split) {
            if (m_splitViewOpen) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_dark ? QColor(255, 255, 255, 41) : QColor(0, 0, 0, 23));
                p.drawRoundedRect(h.rect, btnRad, btnRad);
            } else if (hovered) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawRoundedRect(h.rect, btnRad, btnRad);
            }
            const QColor col = m_pal.text;
            const QRectF ir(h.rect.center().x() - 8.5, h.rect.center().y() - 7.0, 17.0, 14.0);
            p.setPen(QPen(col, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(ir, 2.8, 2.8);
            p.drawLine(QPointF(ir.center().x(), ir.top()), QPointF(ir.center().x(), ir.bottom()));
            continue;
        }
        if (h.kind == HitKind::NewTab) {
            paintUiIcon(&p, QRectF(h.rect.center().x() - 10.0, h.rect.center().y() - 10.0, 20.0, 20.0),
                        QStringLiteral("plus"), fg, QStringLiteral("ui"));
            continue;
        }
        const QRectF ir(h.rect.center().x() - icSz * 0.5, h.rect.center().y() - icSz * 0.5, icSz, icSz);
        paintUiIcon(&p, ir, h.iconName, fg);
    }
}

void EditorTopBar::mouseMoveEvent(QMouseEvent* event) {
    if (tabletUi() && event->buttons().testFlag(Qt::LeftButton) && !m_skipRelease && !m_draggingTab) {
        const QPointF d = event->position() - m_pressPos;
        if (d.y() < -10.0 && -d.y() > std::abs(d.x())) {
            m_skipRelease = true;
            m_pressedTab = -1;
            emit swipedUp();
            return;
        }
    }
    if (m_pressedTab >= 0 && event->buttons().testFlag(Qt::LeftButton)) {
        const QPointF d = event->position() - m_tabPressPos;
        if (!m_draggingTab && std::hypot(d.x(), d.y()) > 10.0) {
            m_draggingTab = true;
            setCursor(Qt::ClosedHandCursor);
            emit tooltipRequested(QString(), QRect(), false);
        }
        if (m_draggingTab)
            emit tabDragged(m_pressedTab, event->globalPosition().toPoint(), false);
        return;
    }
    const int idx = hitIndexAt(event->position());
    if (idx != m_hoverHit) {
        m_hoverHit = idx;
        setCursor(idx >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        QString tip;
        QRect anchorInParent;
        if (idx >= 0) {
            const auto& h = m_hits.at(idx);
            anchorInParent = QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
            switch (h.kind) {
            case HitKind::Home: tip = QStringLiteral("Inicio"); break;
            case HitKind::TitleMenu: tip = (shortcuts::kKeyboard ? QStringLiteral("%1 · Doble clic para cambiarle el nombre")
                                                             : QStringLiteral("%1 · Toca dos veces para cambiarle el nombre")).arg(h.label); break;
            case HitKind::Tab: tip = h.label; break;
            case HitKind::TabClose: tip = shortcuts::withKey(QStringLiteral("Cerrar pestaña"), QStringLiteral("Ctrl W")); break;
            case HitKind::NewTab: tip = QStringLiteral("Crear o abrir"); break;
            case HitKind::Undo: tip = shortcuts::withKey(QStringLiteral("Deshacer"), QStringLiteral("Ctrl Z")); break;
            case HitKind::Redo: tip = shortcuts::withKey(QStringLiteral("Rehacer"), QStringLiteral("Ctrl Y")); break;
            case HitKind::Paper: tip = QStringLiteral("Color y rayado de la hoja"); break;
            case HitKind::Split: tip = m_splitViewOpen ? QStringLiteral("Volver a un solo lado") : QStringLiteral("Ver dos a la vez"); break;
            case HitKind::Export: tip = shortcuts::withKey(QStringLiteral("Exportar"), QStringLiteral("Ctrl E")); break;
            case HitKind::Gear: tip = QStringLiteral("Ajustes"); break;
            case HitKind::Magnifier: tip = QStringLiteral("Lupa para escribir"); break;
            case HitKind::Pages: tip = QStringLiteral("Páginas"); break;
            case HitKind::Layers: tip = QStringLiteral("Capas"); break;
            case HitKind::More: tip = QStringLiteral("Más"); break;
            case HitKind::None:
            case HitKind::WinMinimize:
            case HitKind::WinMaximize:
            case HitKind::WinClose:
                break;
            }
        }
        emit tooltipRequested(tip, anchorInParent, false);
        update();
    }
}

void EditorTopBar::leaveEvent(QEvent*) {
    if (m_hoverHit != -1) {
        m_hoverHit = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
    emit tooltipRequested(QString(), QRect(), false);
}

void EditorTopBar::mousePressEvent(QMouseEvent* event) {
    m_skipRelease = false;
    m_pressPos = event->position();
    emit tooltipRequested(QString(), QRect(), false);
    const int idx = hitIndexAt(event->position());
    if (idx < 0) {
        if (drawsWindowControls() && event->button() == Qt::LeftButton && event->position().y() <= 42.0) {
            if (QWidget* w = window()) {
                if (QWindow* wh = w->windowHandle())
                    wh->startSystemMove();
            }
        }
        return;
    }
    const auto& h = m_hits.at(idx);
    m_draggingTab = false;
    m_pressedTab = event->button() == Qt::LeftButton && h.kind == HitKind::Tab ? h.index : -1;
    m_tabPressPos = event->position();

    if (event->button() == Qt::RightButton) {
        if (m_renameEdit->isVisible())
            return;
        if (h.kind == HitKind::Tab || h.kind == HitKind::TitleMenu)
            // Pegado a su botón, no al puntero: con el lápiz salía flotando lejos.
            emit tabMenuRequested(h.index, mapToGlobal(h.rect.bottomLeft().toPoint() + QPoint(0, 10)));
        return;
    }
}

void EditorTopBar::mouseDoubleClickEvent(QMouseEvent* event) {
    const int idx = hitIndexAt(event->position());
    if (idx >= 0 && (m_hits.at(idx).kind == HitKind::Tab || m_hits.at(idx).kind == HitKind::TitleMenu)) {
        if (event->button() == Qt::LeftButton) {
            m_skipRelease = true; // soltar el segundo clic volvía a abrir la lista de documentos
            startInlineRename(m_hits.at(idx).index);
        }
    }
    else if (drawsWindowControls() && idx < 0 && event->button() == Qt::LeftButton && event->position().y() <= 42.0) {
        if (QWidget* w = window()) {
            if (w->isMaximized())
                w->showNormal();
            else
                w->showMaximized();
            update();
        }
    }
}

void EditorTopBar::startInlineRenameActiveTab() {
    for (int i = 0; i < m_tabs.size(); ++i)
        if (m_tabs.at(i).active)
            startInlineRename(i);
}

void EditorTopBar::startInlineRename(int tab) {
    for (const auto& h : m_hits) {
        if ((h.kind == HitKind::Tab || h.kind == HitKind::TitleMenu) && h.index == tab && tab < m_tabs.size()) {
            emit renameStarted();
            m_renamingTab = tab;
            m_renameEdit->setGeometry(h.rect.adjusted(5, 4, -23, -4).toRect());
            m_renameEdit->setText(m_tabs.at(m_renamingTab).title);
            m_renameEdit->show();
            m_renameEdit->selectAll();
            m_renameEdit->setFocus();
            return;
        }
    }
}

void EditorTopBar::finishInlineRename(bool accept) {
    if (!m_renameEdit || !m_renameEdit->isVisible())
        return;
    const QString text = m_renameEdit->text().trimmed();
    const int idx = m_renamingTab;
    m_renamingTab = -1;
    m_renameEdit->hide();
    if (accept && idx >= 0 && !text.isEmpty())
        emit tabRenamed(idx, text);
}

void EditorTopBar::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    const int pressedTab = std::exchange(m_pressedTab, -1);
    if (std::exchange(m_skipRelease, false))
        return;
    if (std::exchange(m_draggingTab, false)) {
        setCursor(Qt::ArrowCursor);
        emit tabDragged(pressedTab, event->globalPosition().toPoint(), true);
        return;
    }

    const int idx = hitIndexAt(event->position());
    if (idx < 0)
        return;
    const auto h = m_hits.at(idx);
    const QRect anchorInParent(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());

    switch (h.kind) {
    case HitKind::Home: emit homeRequested(); break;
    case HitKind::TitleMenu: emit titleMenuRequested(anchorInParent); break;
    case HitKind::Tab: emit tabSelected(h.index); break;
    case HitKind::TabClose: emit closeTabRequested(h.index); break;
    case HitKind::NewTab: emit addTabRequested(anchorInParent); break;
    case HitKind::WinMinimize:
        if (QWidget* w = window())
            w->showMinimized();
        break;
    case HitKind::WinMaximize:
        if (QWidget* w = window()) {
            if (w->isMaximized())
                w->showNormal();
            else
                w->showMaximized();
            update();
        }
        break;
    case HitKind::WinClose:
        if (QWidget* w = window())
            w->close();
        break;
    case HitKind::Undo: if (m_canUndo) emit undoRequested(); break;
    case HitKind::Redo: if (m_canRedo) emit redoRequested(); break;
    case HitKind::Paper: emit paperRequested(anchorInParent); break;
    case HitKind::Split: emit splitViewToggled(); break;
    case HitKind::Export: emit exportRequested(anchorInParent); break;
    case HitKind::Gear: emit gearRequested(); break;
    case HitKind::Magnifier: emit magnifierRequested(); break;
    case HitKind::Layers: emit layersRequested(anchorInParent); break;
    case HitKind::Pages: emit pagesRequested(anchorInParent); break;
    case HitKind::More: emit moreRequested(anchorInParent); break;
    default: break;
    }
}

QRect EditorTopBar::paperButtonRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::Paper)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(width() - 180, 50, 40, 40);
}

QRect EditorTopBar::layersButtonRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::Layers)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(width() - 260, 50, 40, 40);
}

// ---------------- EditorDocsPopover ----------------

EditorDocsPopover::EditorDocsPopover(QWidget* parent)
    : EditorGlassCard(parent) {
    setMouseTracking(true);
    hide();

    applyEditorTheme(false);
}

void EditorDocsPopover::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    update();
}

void EditorDocsPopover::configure(const QVector<EditorTabItem>& tabs) {
    m_picking = false;
    m_footer = {Footer::Board, Footer::Notebook, Footer::OpenAnother};
    loadRows(tabs);
    rebuildLayout();
}

void EditorDocsPopover::configurePicker(const QString& title, const QString& sameLabel, const QVector<EditorTabItem>& docs,
                                        bool canCreate) {
    m_picking = true;
    m_footer = canCreate ? QVector<Footer>{Footer::Board, Footer::Notebook} : QVector<Footer>{};
    m_title = title;
    m_sameLabel = sameLabel;
    loadRows(docs);
    rebuildLayout();
}

void EditorDocsPopover::loadRows(const QVector<EditorTabItem>& items) {
    m_rows.clear();
    m_scroll = 0.0;
    m_hoverRow = -1;
    m_hoverClose = -1;

    QHash<QString, NotebookMeta> metaByPath;
    for (const NotebookMeta& m : LibraryStore::listAllNotebooksRecursive()) {
        const QString canon = QFileInfo(m.path).canonicalFilePath();
        metaByPath.insert(canon.isEmpty() ? m.path : canon, m);
    }

    for (const EditorTabItem& t : items) {
        DocRow r;
        r.item = t;
        if (!t.filePath.isEmpty()) {
            const QString canon = QFileInfo(t.filePath).canonicalFilePath();
            auto it = metaByPath.constFind(canon.isEmpty() ? t.filePath : canon);
            if (it != metaByPath.constEnd()) {
                r.preview = it->preview;
                if (t.isBoard)
                    r.bg = effectiveThemeConfig(it->theme, it->customBackground).background;
            }
        }
        m_rows.append(std::move(r));
    }
    update();
}

// Al elegir, crear va encima del título de la lista; en el menú de abiertos, debajo.
qreal EditorDocsPopover::createTop() const {
    return m_picking ? m_footer.size() * 46.0 : 0.0;
}

qreal EditorDocsPopover::listTop() const {
    if (!m_picking)
        return 8.0;
    if (m_rows.isEmpty() && !m_footer.isEmpty())
        return createTop() + 8.0; // sin nada que abrir sobra el título
    return createTop() + (m_sameLabel.isEmpty() ? 42.0 : 102.0);
}

QRectF EditorDocsPopover::sameRect() const {
    return m_picking && !m_sameLabel.isEmpty() ? QRectF(8.0, createTop() + 42.0, width() - 16.0, 54.0) : QRectF();
}

void EditorDocsPopover::rebuildLayout() {
    const int kW = m_picking ? 330 : 320;
    constexpr int kPad = 8;
    constexpr int kRowH = 54;
    const int footerH = m_picking ? -2 : int(m_footer.size()) * 46;

    const int rawListH = int(m_rows.size()) * kRowH;
    const int listH = int(listClipRect().height());
    m_maxScroll = std::max(0.0, qreal(rawListH - listH));
    m_scroll = std::clamp(m_scroll, 0.0, m_maxScroll);

    const int totalH = int(listTop()) + listH + 2 + footerH + kPad;
    setFixedSize(kW, totalH);
}

QRectF EditorDocsPopover::listClipRect() const {
    const int listH = std::min(int(m_rows.size()) * 54, m_picking && m_footer.isEmpty() ? 420 : 324);
    return QRectF(8.0, listTop(), width() - 16.0, listH);
}

QRectF EditorDocsPopover::rowRect(int idx) const {
    return QRectF(8.0, listTop() + idx * 54.0 - m_scroll, width() - 16.0, 54.0);
}

QRectF EditorDocsPopover::closeRect(int idx) const {
    const QRectF r = rowRect(idx);
    return QRectF(r.right() - 34.0, r.center().y() - 13.0, 26.0, 26.0);
}

QRectF EditorDocsPopover::footerRect(int idx) const {
    return QRectF(8.0, (m_picking ? 8.0 : listClipRect().bottom() + 2.0) + idx * 46.0, width() - 16.0, 46.0);
}

int EditorDocsPopover::footerAt(const QPointF& pos) const {
    for (int i = 0; i < m_footer.size(); ++i)
        if (footerRect(i).contains(pos))
            return i;
    return -1;
}

void EditorDocsPopover::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QColor onBg = m_dark ? QColor(255, 255, 255, 41) : QColor(0, 0, 0, 23);
    const QColor wellBg = m_dark ? QColor("#2a2a2e") : QColor("#e4e4ea");
    const QColor lineCol = m_dark ? QColor(255, 255, 255, 33) : QColor(0, 0, 0, 26);

    if (m_picking) {
        p.setFont(editorFont(14.0, QFont::DemiBold));
        p.setPen(m_pal.text);
        if (!m_rows.isEmpty() || m_footer.isEmpty())
            p.drawText(QRectF(20.0, createTop() + 8.0, width() - 40.0, 34.0), Qt::AlignLeft | Qt::AlignVCenter, m_title);
        if (const QRectF same = sameRect(); !same.isEmpty()) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_hoverRow == -3 ? onBg : m_pal.hover);
            p.drawRoundedRect(same, 14.0, 14.0);
            paintUiIcon(&p, QRectF(same.left() + 14.0, same.center().y() - 10.0, 20.0, 20.0),
                        QStringLiteral("pages"), m_pal.text, QStringLiteral("ui"));
            p.setFont(editorFont(14.0, QFont::Medium));
            p.setPen(m_pal.text);
            p.drawText(same.adjusted(46.0, 0.0, -14.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, m_sameLabel);
        }
    }

    const QRectF clip = listClipRect();
    p.save();
    p.setClipRect(clip);
    const QFont titleFont = editorFont(14.0, QFont::Medium);
    const QFont activeFont = editorFont(14.0, QFont::DemiBold);

    for (int i = 0; i < m_rows.size(); ++i) {
        const DocRow& row = m_rows.at(i);
        const QRectF r = rowRect(i);
        if (!r.intersects(clip))
            continue;
        if (row.item.active || m_hoverRow == i) {
            p.setPen(Qt::NoPen);
            p.setBrush(row.item.active ? onBg : m_pal.hover);
            p.drawRoundedRect(r, 14.0, 14.0);
        }

        // Miniatura (60×42, radio 8) igual que .dl .th en v6
        const QRectF th(r.left() + 8.0, r.top() + 6.0, 60.0, 42.0);
        QPainterPath thClip;
        thClip.addRoundedRect(th, 8.0, 8.0);
        p.save();
        p.setClipPath(thClip, Qt::IntersectClip); // sin esto, la miniatura borra el recorte de la lista
        p.fillRect(th, row.item.isBoard && row.bg.isValid() ? row.bg : wellBg);
        if (!row.preview.isNull()) {
            if (row.item.isBoard) {
                const QSizeF scaled = QSizeF(row.preview.size()).scaled(th.size(), Qt::KeepAspectRatioByExpanding);
                const QRectF dst(th.center().x() - scaled.width() * 0.5, th.center().y() - scaled.height() * 0.5,
                                 scaled.width(), scaled.height());
                p.drawImage(dst, row.preview);
            } else {
                const QRectF inner = th.adjusted(4.0, 4.0, -4.0, -4.0);
                const QSizeF scaled = QSizeF(row.preview.size()).scaled(inner.size(), Qt::KeepAspectRatio);
                const QRectF dst(inner.center().x() - scaled.width() * 0.5, inner.center().y() - scaled.height() * 0.5,
                                 scaled.width(), scaled.height());
                p.drawImage(dst, row.preview);
            }
        } else {
            const QString ic = row.item.isPdf ? QStringLiteral("pdf")
                             : (row.item.isBoard ? QStringLiteral("board") : QStringLiteral("book"));
            paintUiIcon(&p, QRectF(th.center().x() - 9.0, th.center().y() - 9.0, 18.0, 18.0),
                        ic, m_pal.text2, QStringLiteral("ui"));
        }
        p.restore();
        p.setPen(QPen(lineCol, 0.75));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(th.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);

        const bool hasClose = rowsClose();
        const qreal rightPad = hasClose ? 40.0 : 12.0;
        const QRectF textR(th.right() + 12.0, r.top(), std::max<qreal>(30.0, r.right() - rightPad - (th.right() + 12.0)), r.height());
        const QFont f = row.item.active ? activeFont : titleFont;
        p.setFont(f);
        p.setPen(m_pal.text);
        p.drawText(textR, Qt::AlignLeft | Qt::AlignVCenter,
                   elideKeepNumberSuffix(QFontMetricsF(f), row.item.title, textR.width()));

        if (hasClose) {
            const QRectF cr = closeRect(i);
            if (m_hoverClose == i) {
                p.setPen(Qt::NoPen);
                p.setBrush(onBg);
                p.drawRoundedRect(cr, 13.0, 13.0);
            }
            paintUiIcon(&p, cr.adjusted(6.0, 6.0, -6.0, -6.0), QStringLiteral("x"),
                        m_hoverClose == i ? m_pal.text : m_pal.text2, QStringLiteral("ui"));
        }
    }
    p.restore();

    p.setFont(editorFont(14.0, QFont::Medium));
    for (int i = 0; i < m_footer.size(); ++i) {
        const QRectF r = footerRect(i);
        if (m_hoverRow == -10 - i) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(r, 14.0, 14.0);
        }
        const Footer kind = m_footer.at(i);
        paintUiIcon(&p, QRectF(r.left() + 14.0, r.center().y() - 9.0, 18.0, 18.0),
                    kind == Footer::Board ? QStringLiteral("board")
                    : kind == Footer::Notebook ? QStringLiteral("book") : QStringLiteral("folder"),
                    m_pal.text, QStringLiteral("ui"));
        p.setPen(m_pal.text);
        p.drawText(r.adjusted(44.0, 0.0, -14.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter,
                   kind == Footer::Board ? tr("Nueva pizarra")
                   : kind == Footer::Notebook ? tr("Nuevo cuaderno") : tr("Crear o abrir"));
    }
}

void EditorDocsPopover::mouseMoveEvent(QMouseEvent* event) {
    const QPointF pos = event->position();
    int nextRow = -1;
    int nextClose = -1;
    if (const int f = footerAt(pos); f >= 0) {
        nextRow = -10 - f;
    } else if (sameRect().contains(pos)) {
        nextRow = -3;
    } else if (listClipRect().contains(pos)) {
        for (int i = 0; i < m_rows.size(); ++i) {
            if (rowsClose() && closeRect(i).contains(pos)) {
                nextRow = i;
                nextClose = i;
                break;
            }
            if (rowRect(i).contains(pos)) {
                nextRow = i;
                break;
            }
        }
    }
    if (nextRow != m_hoverRow || nextClose != m_hoverClose) {
        m_hoverRow = nextRow;
        m_hoverClose = nextClose;
        setCursor(nextRow != -1 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorDocsPopover::leaveEvent(QEvent*) {
    if (m_hoverRow != -1 || m_hoverClose != -1) {
        m_hoverRow = -1;
        m_hoverClose = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
}

void EditorDocsPopover::mousePressEvent(QMouseEvent* event) {
    event->accept();
}

void EditorDocsPopover::mouseReleaseEvent(QMouseEvent* event) {
    const QPointF pos = event->position();
    if (event->button() != Qt::LeftButton)
        return;
    if (sameRect().contains(pos)) {
        emit samePicked();
        return;
    }
    if (const int f = footerAt(pos); f >= 0) {
        const Footer kind = m_footer.at(f);
        if (kind == Footer::OpenAnother)
            emit openAnotherRequested();
        else
            emit createRequested(kind == Footer::Board ? DocumentKind::Board : DocumentKind::Notebook);
        return;
    }
    if (listClipRect().contains(pos)) {
        for (int i = 0; i < m_rows.size(); ++i) {
            if (rowsClose() && closeRect(i).contains(pos)) {
                emit closeTabRequested(i);
                return;
            }
            if (rowRect(i).contains(pos)) {
                if (m_picking) {
                    emit documentPicked(QString(m_rows.at(i).item.filePath));
                    return;
                }
                emit tabSelected(i);
                return;
            }
        }
    }
}

void EditorDocsPopover::wheelEvent(QWheelEvent* event) {
    if (m_maxScroll <= 0.0)
        return;
    const qreal dy = -wheelScroll(*event).y();
    const qreal next = std::clamp(m_scroll + dy, 0.0, m_maxScroll);
    if (std::abs(next - m_scroll) > 0.1) {
        m_scroll = next;
        update();
    }
    event->accept();
}

// ---------------- EditorPageCapsule ----------------

EditorPageCapsule::EditorPageCapsule(QWidget* parent)
    : EditorGlassCard(parent) {
    setCornerRadius(25.0);
    setMouseTracking(true);
    hide();
    applyEditorTheme(false);
    rebuildZones();
}

void EditorPageCapsule::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    update();
}

void EditorPageCapsule::rebuildZones() {
    m_zones.clear();
    m_sepX = -1.0;
    qreal x = 5.0;

    if (m_returnPage >= 0) {
        const qreal w = std::ceil(QFontMetricsF(editorTabularFont(14.0, QFont::DemiBold)).horizontalAdvance(returnLabel())) + 48.0;
        m_zones.append({Part::Return, QRectF(x, 6.0, w, 38.0), true});
        x += w + 1.0;
    }

    const bool showMultiPages = !m_splitView && m_count > 1;
    const bool showSinglePages = !m_splitView && m_count == 1;

    if (showMultiPages) {
        m_zones.append({Part::Prev, QRectF(x, 6.0, 38.0, 38.0), m_current > 1});
        x += 39.0;
        const QString lbl = QStringLiteral("%1 de %2").arg(m_current).arg(m_count);
        const QFontMetricsF fm(editorTabularFont(14.0, QFont::DemiBold));
        const qreal btnW = std::max<qreal>(72.0, std::ceil(fm.horizontalAdvance(lbl)) + 20.0);
        m_zones.append({Part::PageBtn, QRectF(x, 6.0, btnW, 38.0), true});
        x += btnW + 1.0;
        m_zones.append({Part::Next, QRectF(x, 6.0, 38.0, 38.0), m_current < m_count});
        x += 38.0;
    } else if (showSinglePages) {
        const QFontMetricsF fm(editorFont(14.0, QFont::Medium));
        const qreal btnW = std::max<qreal>(78.0, std::ceil(fm.horizontalAdvance(tr("Páginas"))) + 26.0);
        m_zones.append({Part::PageBtn, QRectF(x, 6.0, btnW, 38.0), true});
        x += btnW;
    }

    if (m_returnPage >= 0 || showMultiPages || showSinglePages) {
        m_sepX = x + 8.5;
        x += 17.0; // 8 px + 1 px + 8 px
    }

    m_zones.append({Part::ZoomOut, QRectF(x, 5.0, 40.0, 40.0), true});
    x += 41.0;
    const QString zoomLbl = QStringLiteral("%1 %").arg(m_zoomPercent);
    const QFontMetricsF zfm(editorTabularFont(14.0, QFont::Medium));
    const qreal zoomW = std::max<qreal>(56.0, std::ceil(zfm.horizontalAdvance(zoomLbl)) + 14.0);
    m_zones.append({Part::ZoomReset, QRectF(x, 5.0, zoomW, 40.0), true});
    x += zoomW + 1.0;
    m_zones.append({Part::ZoomIn, QRectF(x, 5.0, 40.0, 40.0), true});
    x += 45.0;

    setFixedSize(int(std::ceil(x)), 50);
}

QString EditorPageCapsule::returnLabel() const {
    return tr("Pág. %1").arg(m_returnPage + 1);
}

int EditorPageCapsule::zoneIndexAt(const QPointF& pos) const {
    for (int i = 0; i < m_zones.size(); ++i) {
        if (m_zones.at(i).enabled && m_zones.at(i).rect.contains(pos))
            return i;
    }
    return -1;
}

void EditorPageCapsule::setReturnPage(int pageIndex) {
    if (m_returnPage == pageIndex)
        return;
    m_returnPage = pageIndex;
    m_hoverIdx = -1;
    rebuildZones();
    update();
}

void EditorPageCapsule::setPageInfo(int current, int count, bool splitView) {
    const int nextCur = std::max(1, current);
    const int nextCnt = std::max(1, count);
    if (m_current == nextCur && m_count == nextCnt && m_splitView == splitView)
        return;
    m_current = nextCur;
    m_count = nextCnt;
    m_splitView = splitView;
    m_hoverIdx = -1;
    rebuildZones();
    update();
}

void EditorPageCapsule::setZoomPercent(int percent) {
    const int next = std::max(10, percent);
    if (m_zoomPercent == next)
        return;
    m_zoomPercent = next;
    rebuildZones();
    update();
}

void EditorPageCapsule::setBare(bool bare) {
    if (std::exchange(m_bare, bare) != bare)
        update();
}

void EditorPageCapsule::paintEvent(QPaintEvent* event) {
    if (!m_bare)
        EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    if (m_sepX > 0.0) {
        const QColor sepCol = m_dark ? QColor(255, 255, 255, 33) : QColor(0, 0, 0, 26);
        p.setPen(QPen(sepCol, 1.0));
        const qreal sx = std::round(m_sepX) + 0.5;
        p.drawLine(QPointF(sx, 14.0), QPointF(sx, 36.0));
    }

    for (int i = 0; i < m_zones.size(); ++i) {
        const Zone& z = m_zones.at(i);
        const bool hovered = (i == m_hoverIdx) && z.enabled;
        if (hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(z.rect, z.rect.height() * 0.5, z.rect.height() * 0.5);
        }

        const QPointF c = z.rect.center();
        if (z.part == Part::Return) {
            paintUiIcon(&p, QRectF(z.rect.left() + 12.0, c.y() - 9.0, 18.0, 18.0),
                        QStringLiteral("undo"), m_pal.text, QStringLiteral("ui"));
            p.setFont(editorTabularFont(14.0, QFont::DemiBold));
            p.setPen(m_pal.text);
            p.drawText(z.rect.adjusted(36.0, 0.0, 0.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter, returnLabel());
        } else if (z.part == Part::Prev || z.part == Part::Next) {
            QColor col = m_pal.text2;
            if (hovered)
                col = m_pal.text;
            if (!z.enabled)
                col.setAlphaF(0.28);
            paintUiIcon(&p, QRectF(c.x() - 9.5, c.y() - 9.5, 19.0, 19.0),
                        z.part == Part::Prev ? QStringLiteral("chevL") : QStringLiteral("chevR"),
                        col, QStringLiteral("ui"));
        } else if (z.part == Part::PageBtn) {
            const bool multi = m_count > 1;
            p.setFont(multi ? editorTabularFont(14.0, QFont::DemiBold) : editorFont(14.0, QFont::Medium));
            p.setPen(multi || hovered ? m_pal.text : m_pal.text2);
            const QString txt = multi ? QStringLiteral("%1 de %2").arg(m_current).arg(m_count) : tr("Páginas");
            p.drawText(z.rect, Qt::AlignCenter, txt);
        } else if (z.part == Part::ZoomOut || z.part == Part::ZoomIn) {
            paintUiIcon(&p, QRectF(c.x() - 10.0, c.y() - 10.0, 20.0, 20.0),
                        z.part == Part::ZoomOut ? QStringLiteral("minus") : QStringLiteral("plus"),
                        m_pal.text, QStringLiteral("ui"));
        } else if (z.part == Part::ZoomReset) {
            p.setFont(editorTabularFont(14.0, QFont::Medium));
            p.setPen(m_pal.text);
            p.drawText(z.rect, Qt::AlignCenter, QStringLiteral("%1 %").arg(m_zoomPercent));
        }
    }
}

void EditorPageCapsule::mouseMoveEvent(QMouseEvent* event) {
    const int idx = zoneIndexAt(event->position());
    if (idx != m_hoverIdx) {
        m_hoverIdx = idx;
        setCursor(idx >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
        QString tip;
        if (idx >= 0) {
            switch (m_zones.at(idx).part) {
            case Part::Return: tip = QStringLiteral("Volver a la página %1").arg(m_returnPage + 1); break;
            case Part::Prev: tip = QStringLiteral("Página anterior"); break;
            case Part::PageBtn: tip = QStringLiteral("Ver todas las páginas"); break;
            case Part::Next: tip = QStringLiteral("Página siguiente"); break;
            case Part::ZoomOut: tip = QStringLiteral("Alejar"); break;
            case Part::ZoomReset: tip = shortcuts::withKey(QStringLiteral("Ver todo"), QStringLiteral("Ctrl 0")); break;
            case Part::ZoomIn: tip = QStringLiteral("Acercar"); break;
            case Part::None: break;
            }
        }
        if (idx >= 0 && parentWidget()) {
            const QRect r = m_zones.at(idx).rect.toAlignedRect();
            emit tooltipRequested(tip, QRect(mapTo(parentWidget(), r.topLeft()), r.size()), true);
        } else {
            emit tooltipRequested(QString(), QRect(), true);
        }
    }
}

void EditorPageCapsule::leaveEvent(QEvent*) {
    if (m_hoverIdx != -1) {
        m_hoverIdx = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
    emit tooltipRequested(QString(), QRect(), true);
}

void EditorPageCapsule::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    emit tooltipRequested(QString(), QRect(), true);
    const int idx = zoneIndexAt(event->position());
    if (idx < 0)
        return;
    switch (m_zones.at(idx).part) {
    case Part::Return: emit returnPageRequested(m_returnPage); break;
    case Part::Prev: emit prevPageRequested(); break;
    case Part::PageBtn: emit pagesPanelRequested(m_zones.at(idx).rect.toRect().translated(pos())); break;
    case Part::Next: emit nextPageRequested(); break;
    case Part::ZoomOut: emit zoomOutRequested(); break;
    case Part::ZoomReset: emit zoomResetRequested(); break;
    case Part::ZoomIn: emit zoomInRequested(); break;
    case Part::None: break;
    }
}

// ---------------- EditorZoomPill ----------------

EditorZoomPill::EditorZoomPill(QWidget* parent)
    : EditorGlassCard(parent) {
    setCornerRadius(19.0);
    setMouseTracking(true);
    m_hideTimer = new QTimer(this);
    m_hideTimer->setSingleShot(true);
    m_hideTimer->setInterval(2200);
    connect(m_hideTimer, &QTimer::timeout, this, [this] {
        if (!m_locked)
            hideNow();
    });
    updateGeometryForText();
    hide();
}

void EditorZoomPill::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
    if (isVisible())
        update();
}

void EditorZoomPill::updateGeometryForText() {
    const QFontMetricsF fm(editorFont(13.0, QFont::DemiBold));
    const QString label = QStringLiteral("%1%").arg(m_percent);
    const int fitW = std::max(72, int(std::ceil(fm.horizontalAdvance(label))) + 38);
    constexpr int kLockW = 38;
    constexpr int kHeight = 38;
    setFixedSize(fitW + 1 + kLockW, kHeight);
}

QRectF EditorZoomPill::fitRect() const {
    return QRectF(3.0, 3.0, width() - 45.0, height() - 6.0);
}

QRectF EditorZoomPill::lockRect() const {
    return QRectF(width() - 41.0, 3.0, 38.0, height() - 6.0);
}

void EditorZoomPill::showBriefly(int percent, bool locked) {
    const bool wasVisible = isVisible();
    const QSize prevSize = size();
    m_percent = std::max(10, percent);
    m_locked = locked;
    updateGeometryForText();
    if (!wasVisible)
        show();
    raise();
    if (m_locked)
        m_hideTimer->stop();
    else
        m_hideTimer->start();
    update();
    if (!wasVisible || size() != prevSize)
        emit visibilityChanged();
}

void EditorZoomPill::setState(int percent, bool locked) {
    const QSize prevSize = size();
    m_percent = std::max(10, percent);
    m_locked = locked;
    updateGeometryForText();
    if (m_locked) {
        m_hideTimer->stop();
        if (!isVisible()) {
            show();
            raise();
            emit visibilityChanged();
            return;
        }
    }
    if (isVisible()) {
        update();
        if (size() != prevSize)
            emit visibilityChanged();
    }
}

void EditorZoomPill::hideNow() {
    m_hideTimer->stop();
    if (isVisible()) {
        hide();
        emit visibilityChanged();
    }
}

void EditorZoomPill::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF fit = fitRect();
    const QRectF lock = lockRect();
    if (m_hoverZone == 1) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.hover);
        p.drawRoundedRect(fit, 16.0, 16.0);
    }

    const QString label = QStringLiteral("%1%").arg(m_percent);
    p.setFont(editorFont(13.0, QFont::DemiBold));
    p.setPen(m_pal.text);
    const QRectF textRect(fit.left() + 8.0, fit.top(), fit.width() - 28.0, fit.height());
    p.drawText(textRect, Qt::AlignCenter, label);
    paintUiIcon(&p, QRectF(fit.right() - 21.0, fit.center().y() - 8.0, 16.0, 16.0),
                QStringLiteral("expand"), m_pal.text2, QStringLiteral("ui"));

    const qreal sepX = width() - 42.5;
    p.fillRect(QRectF(sepX, 9.0, 1.0, height() - 18.0), m_pal.sep);

    if (m_locked) {
        QColor tint = m_pal.selectionBlue;
        tint.setAlphaF(m_dark ? 0.24f : 0.14f);
        p.setPen(Qt::NoPen);
        p.setBrush(tint);
        p.drawRoundedRect(lock, 16.0, 16.0);
    } else if (m_hoverZone == 2) {
        p.setPen(Qt::NoPen);
        p.setBrush(m_pal.hover);
        p.drawRoundedRect(lock, 16.0, 16.0);
    }
    paintUiIcon(&p, QRectF(lock.center().x() - 8.5, lock.center().y() - 8.5, 17.0, 17.0),
                m_locked ? QStringLiteral("lock") : QStringLiteral("unlock"),
                m_locked ? m_pal.selectionBlue : m_pal.text2, QStringLiteral("editor"));
}

void EditorZoomPill::mouseMoveEvent(QMouseEvent* event) {
    int zone = 0;
    if (fitRect().contains(event->position()))
        zone = 1;
    else if (lockRect().contains(event->position()))
        zone = 2;
    if (zone != m_hoverZone) {
        m_hoverZone = zone;
        setCursor(zone ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorZoomPill::leaveEvent(QEvent*) {
    if (m_hoverZone != 0) {
        m_hoverZone = 0;
        setCursor(Qt::ArrowCursor);
        update();
    }
}

void EditorZoomPill::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    if (fitRect().contains(event->position())) {
        emit fitRequested();
        if (!m_locked)
            m_hideTimer->start();
    } else if (lockRect().contains(event->position())) {
        emit lockToggled();
    }
}

} // namespace finily

