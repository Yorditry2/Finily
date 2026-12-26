#include "ui/home/HomeMenu.h"

#include "engine/LibraryStore.h"
#include "ui/DesignTokens.h"
#include "ui/UiIcons.h"

#include <QApplication>
#include <QFontMetrics>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>

#include <algorithm>

namespace finily {
namespace {

constexpr int kPad = 7;
constexpr int kSepH = 13;
constexpr int kHeadH = 34;
constexpr int kDotsH = 44;
constexpr int kTilesH = 66;

QFont uiFont(qreal px, int weight) {
    QFont f = QApplication::font();
    f.setPixelSize(qRound(px));
    f.setWeight(QFont::Weight(weight));
    return f;
}

bool hasButtons(HomeMenuItem::Kind k) {
    return k == HomeMenuItem::Kind::Tiles || k == HomeMenuItem::Kind::Pair;
}

bool isSelectableKind(HomeMenuItem::Kind k) {
    return k == HomeMenuItem::Kind::Action || k == HomeMenuItem::Kind::Check;
}

} // namespace

// ============================================================== HomeMenu
HomeMenu::HomeMenu(QWidget* parent)
    : QWidget(parent) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    m_anim = new QPropertyAnimation(this, "progress", this);
    connect(m_anim, &QPropertyAnimation::finished, this, [this] {
        if (!m_closing)
            return;
        m_closing = false;
        m_panels.clear();
        m_submenuOf = -1;
        hide();
    });
    hide();
}

void HomeMenu::setProgress(qreal p) {
    m_progress = std::clamp(p, 0.0, 1.0);
    update();
}

void HomeMenu::applyTheme(bool dark) {
    m_dark = dark;
    update();
}

int HomeMenu::itemHeight(const HomeMenuItem& it) const {
    switch (it.kind) {
        case HomeMenuItem::Kind::Separator: return kSepH;
        case HomeMenuItem::Kind::Header: return kHeadH;
        case HomeMenuItem::Kind::Swatches: return kDotsH;
        case HomeMenuItem::Kind::Tiles: return kTilesH;
        default: return tokens::size::MenuRow;
    }
}

int HomeMenu::swatchCount(const HomeMenuItem& it) {
    return it.kind == HomeMenuItem::Kind::Swatches ? LibraryStore::kCoverColorCount
        : hasButtons(it.kind) ? int(it.children.size()) : 0;
}

int HomeMenu::panelHeight(const Panel& p) const {
    int h = 2 * kPad;
    for (const auto& it : p.items)
        h += itemHeight(it);
    return h;
}

void HomeMenu::layoutPanel(Panel& p, const QPoint& at, bool preferLeftOf, int leftEdge) {
    const int h = panelHeight(p);
    int x = at.x();
    if (x + m_width > width() - 10)
        x = preferLeftOf ? leftEdge - m_width - 6 : width() - 10 - m_width;
    const int y = std::clamp(at.y(), 12, std::max(12, height() - h - 12));
    p.rect = QRect(std::max(10, x), y, m_width, h);
}

QRect HomeMenu::itemRect(const Panel& p, int index) const {
    int y = p.rect.top() + kPad;
    for (int i = 0; i < index; ++i)
        y += itemHeight(p.items.at(i));
    return QRect(p.rect.left() + kPad, y, m_width - 2 * kPad, itemHeight(p.items.at(index)));
}

QRect HomeMenu::swatchRect(const HomeMenuItem& it, const QRect& row, int i) const {
    if (it.kind == HomeMenuItem::Kind::Tiles) {
        const qreal w = (row.width() - 4 - 6.0 * (it.children.size() - 1)) / it.children.size();
        return QRectF(row.left() + 2 + i * (w + 6), row.top() + 2, w, 62).toRect();
    }
    if (it.kind == HomeMenuItem::Kind::Pair)
        return QRect(row.right() + 1 - 4 - 44 - (int(it.children.size()) - 1 - i) * 50, row.center().y() - 15, 44, 32);
    return QRect(row.left() + 8 + i * 30, row.top() + 8, 28, 28); // ocho colores en una fila
}

void HomeMenu::start() {
    m_progress = 0.0;
    show();
    raise();
    setFocus(Qt::PopupFocusReason);
    tokens::motion::run(m_anim, 0.0, true);
}

void HomeMenu::popup(const QPoint& posInParent, const QVector<HomeMenuItem>& items, int width) {
    if (!parentWidget())
        return;
    m_anim->stop();
    m_closing = false;
    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    if (isVisible())
        hide();
    setGeometry(parentWidget()->rect());
    m_panels.clear();
    m_submenuOf = -1;
    m_shot = {};
    m_width = width;
    Panel main;
    main.items = items;
    layoutPanel(main, posInParent + QPoint(2, 2), false, posInParent.x());
    if (main.rect.left() < posInParent.x() && posInParent.x() - m_width - 2 >= 10)
        main.rect.moveLeft(posInParent.x() - m_width - 2); // abre hacia la izquierda si no cabe
    m_panels.append(main);
    start();
}

void HomeMenu::popupBeside(const QPixmap& shot, const QRect& from, const QVector<HomeMenuItem>& items) {
    popup(from.topRight(), items);
    if (m_panels.isEmpty() || from.isEmpty())
        return;
    const qreal k = std::min({1.0, qreal(width() - m_width - 44) / std::max(1, from.width()),
                              qreal(height() - 28) / std::max(1, from.height())});
    const qreal w = from.width() * k, h = from.height() * k;
    const qreal mid = QRectF(from).center().x();
    const bool right = mid + w / 2 + 18 + m_width < width() - 10;
    const qreal x = right ? std::max(10.0, mid - w / 2)
                          : std::min(width() - w - 10, std::max(m_width + 28.0, mid - w / 2));
    const qreal y = std::clamp(QRectF(from).center().y() - h / 2, 12.0, std::max(12.0, height() - h - 12));
    m_shot = shot;
    m_shotFrom = from;
    m_shotTo = QRectF(x, y, w, h);
    layoutPanel(m_panels[0], QPoint(qRound(right ? x + w + 18 : x - m_width - 18), qRound(y - 4)), false, 0);
}

void HomeMenu::closeMenu() {
    if (!isVisible() || m_closing)
        return;
    m_closing = true;
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    tokens::motion::run(m_anim, m_progress, false);
}

void HomeMenu::openSubmenu(int item) {
    if (m_submenuOf == item)
        return;
    while (m_panels.size() > 1)
        m_panels.removeLast();
    m_submenuOf = -1;
    if (item < 0 || m_panels.isEmpty())
        return;
    const HomeMenuItem& it = m_panels[0].items.at(item);
    if (it.children.isEmpty() || !it.enabled)
        return;
    Panel sub;
    sub.items = it.children;
    const QRect row = itemRect(m_panels[0], item);
    layoutPanel(sub, QPoint(m_panels[0].rect.right() + 6, row.top()), true, m_panels[0].rect.left());
    m_panels.append(sub);
    m_submenuOf = item;
}

bool HomeMenu::hitTest(const QPoint& pos, int* panel, int* item, int* swatch) const {
    for (int pi = int(m_panels.size()) - 1; pi >= 0; --pi) {
        const Panel& p = m_panels.at(pi);
        if (!p.rect.contains(pos))
            continue;
        *panel = pi;
        *item = -1;
        *swatch = -1;
        for (int i = 0; i < p.items.size(); ++i) {
            const QRect r = itemRect(p, i);
            if (!r.contains(pos))
                continue;
            *item = i;
            for (int s = 0; s < swatchCount(p.items.at(i)); ++s)
                if (swatchRect(p.items.at(i), r, s).contains(pos))
                    *swatch = s;
            break;
        }
        return true;
    }
    return false;
}

void HomeMenu::trigger(int panel, int item, int swatch) {
    if (panel < 0 || panel >= m_panels.size() || item < 0)
        return;
    HomeMenuItem& mutItem = m_panels[panel].items[item];
    if (!mutItem.enabled)
        return;
    if (hasButtons(mutItem.kind)) {
        if (swatch < 0 || !mutItem.children.at(swatch).enabled)
            return;
        const auto fn = mutItem.children.at(swatch).action;
        closeMenu();
        fn();
        return;
    }
    if (mutItem.kind == HomeMenuItem::Kind::Swatches) {
        if (swatch < 0 || !mutItem.swatchPicked)
            return;
        auto fn = mutItem.swatchPicked;
        closeMenu();
        fn(swatch);
        return;
    }
    if (mutItem.kind == HomeMenuItem::Kind::Check) {
        mutItem.checked = !mutItem.checked;
        const bool nextState = mutItem.checked;
        auto onToggle = mutItem.checkToggled;
        auto onAct = mutItem.action;
        if (!mutItem.keepOpenOnTrigger)
            closeMenu();
        else
            update();
        if (onToggle)
            onToggle(nextState);
        else if (onAct)
            onAct();
        return;
    }
    if (mutItem.kind != HomeMenuItem::Kind::Action)
        return;
    if (panel == 0 && !mutItem.children.isEmpty()) {
        openSubmenu(item);
        update();
        return;
    }
    if (!mutItem.action)
        return;
    auto fn = mutItem.action;
    closeMenu();
    fn();
}

void HomeMenu::mouseMoveEvent(QMouseEvent* e) {
    if (m_closing)
        return;
    int pi = -1, ii = -1, si = -1;
    const bool inside = hitTest(e->position().toPoint(), &pi, &ii, &si);
    for (auto& p : m_panels) {
        p.hovered = -1;
        p.hoveredSwatch = -1;
        p.hoveredRow = -1;
    }
    if (inside && ii >= 0) {
        const auto& it = m_panels[pi].items.at(ii);
        if (isSelectableKind(it.kind) && it.enabled)
            m_panels[pi].hovered = ii;
        m_panels[pi].hoveredSwatch = si;
        m_panels[pi].hoveredRow = ii;
        if (pi == 0)
            openSubmenu(it.children.isEmpty() || hasButtons(it.kind) ? -1 : ii);
    }
    if (m_submenuOf >= 0 && !m_panels.isEmpty() && m_panels[0].hovered < 0)
        m_panels[0].hovered = m_submenuOf;
    setCursor(inside && ii >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
}

void HomeMenu::mousePressEvent(QMouseEvent* e) {
    if (m_closing)
        return;
    int pi = -1, ii = -1, si = -1;
    if (!hitTest(e->position().toPoint(), &pi, &ii, &si))
        closeMenu();
}

void HomeMenu::mouseReleaseEvent(QMouseEvent* e) {
    if (m_closing || e->button() != Qt::LeftButton)
        return;
    int pi = -1, ii = -1, si = -1;
    if (hitTest(e->position().toPoint(), &pi, &ii, &si))
        trigger(pi, ii, si);
}

void HomeMenu::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        closeMenu();
        return;
    }
    if (m_panels.isEmpty() || m_closing)
        return;
    Panel& p = m_panels.last();
    const int n = int(p.items.size());
    auto selectable = [&](int i) {
        return isSelectableKind(p.items.at(i).kind) && p.items.at(i).enabled;
    };
    if (e->key() == Qt::Key_Down || e->key() == Qt::Key_Up) {
        const int step = e->key() == Qt::Key_Down ? 1 : -1;
        int i = p.hovered;
        for (int k = 0; k < n; ++k) {
            i = (i + step + n) % n;
            if (selectable(i))
                break;
        }
        p.hovered = i;
        update();
    } else if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && p.hovered >= 0) {
        if (m_panels.size() == 1 && !p.items.at(p.hovered).children.isEmpty()) {
            openSubmenu(p.hovered);
            update();
        } else {
            trigger(int(m_panels.size()) - 1, p.hovered, -1);
        }
    } else if (e->key() == Qt::Key_Right && m_panels.size() == 1 && p.hovered >= 0
               && !p.items.at(p.hovered).children.isEmpty()) {
        openSubmenu(p.hovered);
        update();
    } else if (e->key() == Qt::Key_Left && m_panels.size() > 1) {
        openSubmenu(-1);
        update();
    }
}

bool HomeMenu::event(QEvent* event) {
    if (event->type() == QEvent::Show || event->type() == QEvent::Hide)
        emit visibilityChanged(event->type() == QEvent::Show);
    if (event->type() == QEvent::ToolTip) {
        int pi = -1, ii = -1, si = -1;
        QString tip;
        if (hitTest(static_cast<QHelpEvent*>(event)->pos(), &pi, &ii, &si) && ii >= 0 && si >= 0) {
            const HomeMenuItem& it = m_panels.at(pi).items.at(ii);
            if (it.kind == HomeMenuItem::Kind::Pair)
                tip = it.children.at(si).label;
        }
        setToolTip(tip);
    }
    return QWidget::event(event);
}

void HomeMenu::paintPanel(QPainter& painter, const Panel& p) {
    const SheetColors c = sheetColors(m_dark);
    paintSheetPanel(painter, QRectF(p.rect), tokens::radius::Panel, c.menu, m_dark);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(p.rect).adjusted(1, 1, -1, -1), 21, 21);
    painter.save();
    painter.setClipPath(clip);

    for (int i = 0; i < p.items.size(); ++i) {
        const HomeMenuItem& it = p.items.at(i);
        const QRect r = itemRect(p, i);
        if (it.kind == HomeMenuItem::Kind::Separator) {
            painter.fillRect(QRect(r.left() + 13, r.center().y(), r.width() - 26, 1), c.sep);
            continue;
        }
        if (i == p.hovered) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(c.fill);
            painter.drawRoundedRect(QRectF(r), tokens::radius::Row, tokens::radius::Row);
        }

        if (it.kind == HomeMenuItem::Kind::Header) {
            painter.setFont(uiFont(14.0, QFont::Medium));
            painter.setPen(c.text2);
            painter.drawText(r.adjusted(13, 2, -13, 0), Qt::AlignLeft | Qt::AlignVCenter,
                             QFontMetrics(painter.font()).elidedText(it.label, Qt::ElideRight, r.width() - 26));
            continue;
        }
        if (hasButtons(it.kind)) {
            const bool tiles = it.kind == HomeMenuItem::Kind::Tiles;
            painter.setFont(uiFont(15, QFont::Medium));
            painter.setPen(c.text);
            painter.drawText(r.adjusted(13, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, it.label);
            for (int s = 0; s < it.children.size(); ++s) {
                const HomeMenuItem& button = it.children.at(s);
                const QRectF cell(swatchRect(it, r, s));
                painter.save();
                if (!button.enabled)
                    painter.setOpacity(painter.opacity() * 0.32);
                painter.setPen(Qt::NoPen);
                painter.setBrush(s == p.hoveredSwatch && i == p.hoveredRow && button.enabled ? c.fill2 : c.fill);
                painter.drawRoundedRect(cell, tokens::radius::Row, tokens::radius::Row);
                const qreal size = tiles ? 21.0 : 20.0;
                paintUiIcon(&painter, QRectF(cell.center().x() - size / 2, tiles ? cell.top() + 10 : cell.center().y() - size / 2,
                                             size, size), button.icon, c.text, button.pack);
                if (tiles) {
                    painter.setFont(uiFont(13, QFont::Medium));
                    painter.setPen(c.text);
                    painter.drawText(QRectF(cell.left(), cell.top() + 34, cell.width(), 20), Qt::AlignCenter, button.label);
                }
                painter.restore();
            }
            continue;
        }
        if (it.kind == HomeMenuItem::Kind::Swatches) {
            for (int s = 0; s < swatchCount(it); ++s) {
                const QRectF cell(swatchRect(it, r, s));
                if (s == p.hoveredSwatch) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(c.fill);
                    painter.drawEllipse(cell);
                }
                const QColor col = tokens::folderColor(s).body2;
                const bool active = s == it.swatchCurrent;
                const qreal d = active ? 18.0 : 22.0;
                const QRectF dot(cell.center().x() - d / 2, cell.center().y() - d / 2, d, d);
                if (active) {
                    painter.setPen(QPen(col, 2.5));
                    painter.setBrush(Qt::NoBrush);
                    painter.drawEllipse(dot.adjusted(-3.5, -3.5, 3.5, 3.5));
                }
                painter.setPen(Qt::NoPen);
                painter.setBrush(col);
                painter.drawEllipse(dot);
            }
            continue;
        }

        const QColor fg = !it.enabled ? c.text3 : (it.danger ? c.danger : c.text);
        int left = r.left() + 13;
        if (it.dotColor.isValid()) {
            if (!it.icon.isEmpty()) {
                paintUiIcon(&painter, QRectF(left, r.center().y() - 10, 20, 20), it.icon, it.dotColor);
                left += 32;
            } else {
                painter.setPen(Qt::NoPen);
                painter.setBrush(it.dotColor);
                painter.drawEllipse(QRectF(left + 4, r.center().y() - 6, 12, 12));
                left += 30;
            }
        } else if (!it.icon.isEmpty()) {
            paintUiIcon(&painter, QRectF(left, r.center().y() - 10, 20, 20), it.icon, fg, it.pack);
            left += 32;
        }

        int right = r.right() - 13;
        const bool check = it.kind == HomeMenuItem::Kind::Check;
        if (check) {
            if (it.checked)
                paintUiIcon(&painter, QRectF(right - 18, r.center().y() - 9, 18, 18),
                            QStringLiteral("check"), kMarkBlue);
            right -= 24;
        } else if (!it.children.isEmpty()) {
            paintUiIcon(&painter, QRectF(right - 16, r.center().y() - 8, 16, 16),
                        QStringLiteral("chevR"), c.text2);
            right -= 22;
        } else if (!it.shortcut.isEmpty()) {
            const QFont kf = uiFont(13, QFont::Medium);
            const int kw = QFontMetrics(kf).horizontalAdvance(it.shortcut);
            painter.setFont(kf);
            painter.setPen(it.enabled ? c.text2 : c.text3);
            painter.drawText(QRect(right - kw, r.top(), kw, r.height()), Qt::AlignVCenter, it.shortcut);
            right -= kw + 10;
        }

        const QFont lf = uiFont(15, QFont::Medium);
        painter.setFont(lf);
        painter.setPen(fg);
        painter.drawText(QRect(left, r.top(), std::max(0, right - left), r.height()),
                         Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(lf).elidedText(it.label, Qt::ElideRight, std::max(0, right - left)));
    }
    painter.restore();
}

void HomeMenu::paintEvent(QPaintEvent*) {
    if (m_panels.isEmpty())
        return;
    QPainter painter(this);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    if (!m_shot.isNull()) {
        QColor scrim = sheetColors(m_dark).scrim;
        scrim.setAlphaF(float(scrim.alphaF() * 0.6 * m_progress));
        painter.fillRect(rect(), scrim);
        const auto mix = [this](qreal a, qreal b) { return a + (b - a) * m_progress; };
        const QRectF at(mix(m_shotFrom.x(), m_shotTo.x()), mix(m_shotFrom.y(), m_shotTo.y()),
                        mix(m_shotFrom.width(), m_shotTo.width()), mix(m_shotFrom.height(), m_shotTo.height()));
        painter.drawPixmap(at, m_shot, QRectF(m_shot.rect()));
    }
    const QRect first = m_panels.first().rect;
    const bool leftOfShot = !m_shot.isNull() && first.left() < m_shotTo.left();
    painter.save();
    const QPointF origin(leftOfShot ? first.right() : first.left(), first.top() + (m_shot.isNull() ? 0.0 : first.height() * 0.2));
    tokens::motion::applyEntry(painter, m_progress, origin);
    for (const Panel& p : m_panels)
        paintPanel(painter, p);
    painter.restore();
}

} // namespace finily
