#include "ui/editor/EditorChrome.h"

#include "ui/CanvasWidget.h"
#include "ui/UiIcons.h"

#include <QEventLoop>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QResizeEvent>
#include <QTimer>
#include <QVariantAnimation>
#include <QWindow>

#include <algorithm>
#include <cmath>

namespace finily {

namespace {

struct ToolSpec {
    ToolType tool;
    const char* icon;
    bool hasSub;
    bool sepBefore;
    bool isElements = false;
};

const QVector<ToolSpec>& canonicalTools() {
    static const QVector<ToolSpec> list = {
#ifdef Q_OS_ANDROID
        {ToolType::Pen, "pen", true, false},
        {ToolType::Highlighter, "hl", true, false},
        {ToolType::Eraser, "er", true, false},
        {ToolType::Lasso, "lasso", true, true},
        {ToolType::Laser, "laser", false, true},
#else
        {ToolType::Select, "sel", false, false},
        {ToolType::Hand, "hand", false, false},
        {ToolType::Pen, "pen", true, true},
        {ToolType::Highlighter, "hl", true, false},
        {ToolType::Eraser, "er", true, false},
        {ToolType::Fill, "fill", true, false},
        {ToolType::Lasso, "lasso", true, true},
        {ToolType::Shape, "shapes", true, true},
        // Texto y "Elementos e inserción" ocultos por ahora (simplificación 2026-11-30).
        {ToolType::Laser, "laser", false, false},
#endif
    };
    return list;
}

bool toolUsesColors(ToolType t) {
    return t == ToolType::Pen || t == ToolType::Ballpoint || t == ToolType::Highlighter ||
           t == ToolType::Fill || t == ToolType::Shape || t == ToolType::Polyline ||
           t == ToolType::Text || t == ToolType::Laser;
}

bool toolUsesWidth(ToolType t) {
    return t == ToolType::Pen || t == ToolType::Ballpoint || t == ToolType::Highlighter ||
           t == ToolType::Eraser || t == ToolType::Shape || t == ToolType::Polyline;
}

bool isPenGroup(ToolType t) {
    return t == ToolType::Pen || t == ToolType::Ballpoint;
}

bool isShapeGroup(ToolType t) {
    return t == ToolType::Shape || t == ToolType::Polyline;
}

qreal pillHeightForTool(ToolType t, double mm) {
    if (t == ToolType::Highlighter)
        return std::clamp(mm * 0.45, 2.5, 8.0);
    if (t == ToolType::Eraser)
        return std::clamp(mm * 0.28, 2.5, 8.0);
#ifdef Q_OS_ANDROID
    return std::clamp(mm * 1.9, 1.8, 7.6);
#else
    return std::clamp(mm * 1.15, 2.0, 8.0);
#endif
}

} // namespace

// ---------------- EditorDropdownMenu ----------------

EditorDropdownMenu::EditorDropdownMenu(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::PopoverSolid);
    setCornerRadius(12.0);
    setMouseTracking(true);
    hide();
}

void EditorDropdownMenu::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
}

QVector<QRectF> EditorDropdownMenu::rowRects() const {
    QVector<QRectF> rects;
    rects.reserve(m_items.size());
    qreal y = 6.0;
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).separatorBefore && i > 0)
            y += 9.0;
        rects.append(QRectF(6.0, y, m_menuWidth - 12.0, 32.0));
        y += 33.0;
    }
    return rects;
}

int EditorDropdownMenu::totalHeight() const {
    qreal y = 6.0;
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items.at(i).separatorBefore && i > 0)
            y += 9.0;
        y += 33.0;
    }
    return int(std::ceil(y + 6.0));
}

void EditorDropdownMenu::openMenu(const QVector<EditorDropdownItem>& items,
                                  const QPoint& posInParent,
                                  const QSize& bounds,
                                  std::function<void(int id)> callback,
                                  int minWidth) {
    m_items = items;
    m_callback = std::move(callback);
    m_hoverIndex = -1;

    const QFontMetricsF fm(editorFont(12.0, QFont::Medium));
    qreal reqW = minWidth;
    for (const auto& it : m_items) {
        qreal w = 24.0 + std::ceil(fm.horizontalAdvance(it.label));
        if (!it.iconName.isEmpty())
            w += 24.0;
        if (!it.shortcut.isEmpty())
            w += 22.0 + std::ceil(fm.horizontalAdvance(it.shortcut));
        else if (it.checked)
            w += 22.0;
        reqW = std::max(reqW, w);
    }
    m_menuWidth = std::clamp(int(std::ceil(reqW)), minWidth, std::max(minWidth, bounds.width() - 24));
    const int h = std::min(totalHeight(), std::max(100, bounds.height() - 24));
    setFixedSize(m_menuWidth, h);

    int x = posInParent.x();
    int y = posInParent.y();
    if (x + m_menuWidth > bounds.width() - 10)
        x = bounds.width() - m_menuWidth - 10;
    if (y + h > bounds.height() - 10)
        y = posInParent.y() - h - 6;
    move(std::max(10, x), std::max(10, y));
    show();
    raise();
    update();
}

void EditorDropdownMenu::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QVector<QRectF> rects = rowRects();
    for (int i = 0; i < m_items.size(); ++i) {
        const auto& item = m_items.at(i);
        const QRectF& rr = rects.at(i);

        if (item.separatorBefore && i > 0) {
            p.setPen(QPen(m_pal.borderSoft, 1.0));
            p.drawLine(QPointF(12.0, rr.top() - 5.0), QPointF(width() - 12.0, rr.top() - 5.0));
        }

        if (i == m_hoverIndex && item.enabled) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(rr, 8.0, 8.0);
        }

        QColor fg = item.danger ? m_pal.danger : m_pal.text;
        if (!item.enabled)
#ifdef Q_OS_ANDROID
            fg = m_pal.checkOff;
#else
            fg.setAlphaF(0.4);
#endif

        qreal tx = rr.left() + 10.0;
        if (!item.iconName.isEmpty()) {
            const QRectF ir(tx, rr.center().y() - 7.5, 15.0, 15.0);
            paintUiIcon(&p, ir, item.iconName, item.danger ? m_pal.danger : m_pal.icon, item.iconPack);
            tx += 23.0;
        }

        qreal rightEdge = rr.right() - 10.0;
        if (item.checked) {
            const QRectF cr(rightEdge - 14.0, rr.center().y() - 7.0, 14.0, 14.0);
            paintUiIcon(&p, cr, QStringLiteral("check"), m_pal.accent, QStringLiteral("ui"));
            rightEdge -= 20.0;
        } else if (!item.shortcut.isEmpty()) {
            p.setFont(editorFont(10.5, QFont::Medium));
            p.setPen(m_pal.muted);
            const QRectF sr(rr.right() - 80.0, rr.top(), 70.0, rr.height());
            p.drawText(sr, Qt::AlignRight | Qt::AlignVCenter, item.shortcut);
            rightEdge -= 64.0;
        }

        p.setFont(editorFont(12.0, item.checked ? QFont::DemiBold : QFont::Medium));
        p.setPen(fg);
        p.drawText(QRectF(tx, rr.top(), std::max<qreal>(40.0, rightEdge - tx), rr.height()),
                   Qt::AlignLeft | Qt::AlignVCenter, item.label);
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
#ifdef Q_OS_ANDROID
    m_hoverIndex = -1;
#endif
    const QVector<QRectF> rects = rowRects();
    for (int i = 0; i < rects.size(); ++i) {
        if (rects.at(i).contains(event->position()) && m_items.at(i).enabled) {
            auto cb = std::move(m_callback);
            const int id = m_items.at(i).id;
            hide();
            emit menuClosed();
            if (cb)
                cb(id);
            return;
        }
    }
}

// ---------------- EditorToast ----------------

EditorToast::EditorToast(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::ContextCapsule);
    setCornerRadius(18.0);
    setMouseTracking(true);
    hide();
    m_timer = new QTimer(this);
    m_timer->setSingleShot(true);
    connect(m_timer, &QTimer::timeout, this, [this] {
        hide();
        emit visibilityChanged();
    });
    m_barAnim = new QVariantAnimation(this);
    m_barAnim->setEasingCurve(QEasingCurve::Linear);
    connect(m_barAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        m_countdown = v.toReal();
        update();
    });
}

void EditorToast::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
}

void EditorToast::showToast(const QString& msg, bool withUndo, int durationMs) {
    m_msg = msg;
    m_withUndo = withUndo;
    m_hoverUndo = false;
    m_countdown = 1.0;
    const QFontMetricsF fm(editorFont(12.5, QFont::Medium));
    const int textW = int(std::ceil(fm.horizontalAdvance(msg)));
    const int w = std::clamp(textW + (withUndo ? 116 : 36), 120, 520);
    setFixedSize(w, withUndo ? 40 : 36);
    setCornerRadius(withUndo ? 12.0 : 18.0);
    show();
    raise();
    emit visibilityChanged();
    update();
    if (m_barAnim)
        m_barAnim->stop();
    if (durationMs > 0) {
        m_timer->start(durationMs);
        if (withUndo && m_barAnim && !tokens::reducedMotion()) {
            m_barAnim->setDuration(durationMs);
            m_barAnim->setStartValue(1.0);
            m_barAnim->setEndValue(0.0);
            m_barAnim->start();
        }
    }
}

QRectF EditorToast::undoRect() const {
    return QRectF(width() - 84.0, 6.0, 74.0, height() - 14.0);
}

void EditorToast::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setFont(editorFont(12.5, QFont::Medium));
    p.setPen(m_pal.text);
    const QRectF textR(14.0, 0.0, width() - (m_withUndo ? 104.0 : 28.0), height() - (m_withUndo ? 4.0 : 0.0));
    p.drawText(textR, (m_withUndo ? Qt::AlignLeft : Qt::AlignCenter) | Qt::AlignVCenter, m_msg);

    if (m_withUndo) {
        const QRectF ur = undoRect();
        if (m_hoverUndo) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(ur, 8.0, 8.0);
        }
        p.setFont(editorFont(12.5, QFont::DemiBold));
        p.setPen(m_pal.accent);
        p.drawText(ur, Qt::AlignCenter, QStringLiteral("Deshacer"));

        // Barra de cuenta regresiva de 2 px en el borde inferior
        const QRectF barTrack(10.0, height() - 6.0, width() - 20.0, 2.0);
        p.setPen(Qt::NoPen);
        p.setBrush(m_dark ? QColor(255, 255, 255, 26) : QColor(15, 23, 42, 24));
        p.drawRoundedRect(barTrack, 1.0, 1.0);
        if (m_countdown > 0.005) {
            p.setBrush(m_pal.accent);
            p.drawRoundedRect(QRectF(barTrack.left(), barTrack.top(),
                                     barTrack.width() * m_countdown, barTrack.height()), 1.0, 1.0);
        }
    }
}

void EditorToast::mouseMoveEvent(QMouseEvent* event) {
    const bool over = m_withUndo && undoRect().contains(event->position());
    if (over != m_hoverUndo) {
        m_hoverUndo = over;
        setCursor(over ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorToast::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_withUndo && undoRect().contains(event->position())) {
        m_timer->stop();
        hide();
        emit visibilityChanged();
        emit undoRequested();
    }
}

// ---------------- EditorConfirmCard ----------------

EditorConfirmCard::EditorConfirmCard(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::ModalCard);
    setCornerRadius(18.0);
    setFixedSize(376, 174);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    hide();
}

void EditorConfirmCard::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
}

QRectF EditorConfirmCard::btnRect(int idx) const {
    const qreal y = height() - 48.0;
    if (idx == 0)
        return QRectF(18.0, y, 88.0, 32.0);
    if (idx == 1)
        return QRectF(width() - 196.0, y, 88.0, 32.0);
    return QRectF(width() - 100.0, y, 82.0, 32.0);
}

int EditorConfirmCard::execModal(QWidget* overlayParent, const QString& title, const QString& body) {
    if (!overlayParent)
        return 0;
    m_title = title;
    m_body = body;
    m_hoverBtn = -1;
    m_result = 0;

    setParent(overlayParent);
    move((overlayParent->width() - width()) / 2, (overlayParent->height() - height()) / 2);
    show();
    raise();
    setFocus();
    emit visibilityChanged();
    update();

    QPointer<EditorConfirmCard> self(this);
    QEventLoop loop;
    auto conn = connect(this, &EditorConfirmCard::visibilityChanged, &loop, [&] {
        if (!isVisible())
            loop.quit();
    });
    auto dConn = connect(this, &QObject::destroyed, &loop, &QEventLoop::quit);
    loop.exec();
    if (!self)
        return 0;
    disconnect(conn);
    disconnect(dConn);
    return m_result;
}

void EditorConfirmCard::cancel() {
    if (!isVisible())
        return;
    m_result = 0;
    hide();
    emit visibilityChanged();
}

void EditorConfirmCard::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.setFont(editorFont(14.0, QFont::Bold));
    p.setPen(m_pal.text);
    p.drawText(QRectF(20.0, 18.0, width() - 40.0, 24.0), Qt::AlignLeft | Qt::AlignVCenter, m_title);

    p.setFont(editorFont(12.0, QFont::Normal));
    p.setPen(m_pal.muted);
    p.drawText(QRectF(20.0, 48.0, width() - 40.0, 56.0),
               Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, m_body);

    const QString labels[3] = {QStringLiteral("Cancelar"), QStringLiteral("Descartar"), QStringLiteral("Guardar")};
    for (int i = 0; i < 3; ++i) {
        const QRectF r = btnRect(i);
        p.setPen(Qt::NoPen);
        if (i == 2)
            p.setBrush(m_pal.accent);
        else if (i == 1)
            p.setBrush(m_hoverBtn == i ? QColor(m_pal.danger.red(), m_pal.danger.green(), m_pal.danger.blue(), 42)
                                       : QColor(m_pal.danger.red(), m_pal.danger.green(), m_pal.danger.blue(), 22));
        else
            p.setBrush(m_hoverBtn == i ? m_pal.hover : m_pal.subtle);
        p.drawRoundedRect(r, 9.0, 9.0);

        p.setFont(editorFont(11.5, QFont::DemiBold));
        p.setPen(i == 2 ? m_pal.accentFg : (i == 1 ? m_pal.danger : m_pal.text));
        p.drawText(r, Qt::AlignCenter, labels[i]);
    }
}

void EditorConfirmCard::mouseMoveEvent(QMouseEvent* event) {
    int h = -1;
    for (int i = 0; i < 3; ++i) {
        if (btnRect(i).contains(event->position())) {
            h = i;
            break;
        }
    }
    if (h != m_hoverBtn) {
        m_hoverBtn = h;
        setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorConfirmCard::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
    for (int i = 0; i < 3; ++i) {
        if (btnRect(i).contains(event->position())) {
            m_result = (i == 2) ? 1 : (i == 1 ? 2 : 0);
            hide();
            emit visibilityChanged();
            return;
        }
    }
}

void EditorConfirmCard::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        m_result = 0;
        hide();
        emit visibilityChanged();
        return;
    }
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        m_result = 1;
        hide();
        emit visibilityChanged();
        return;
    }
    EditorGlassCard::keyPressEvent(event);
}

// ---------------- EditorTopBar ----------------

EditorTopBar::EditorTopBar(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::BarGlass);
    setCornerRadius(0.0);
#ifdef Q_OS_ANDROID
    setFixedHeight(56);
#else
    setFixedHeight(98);
#endif
    setMouseTracking(true);

    m_renameEdit = new EditorLineEdit(this);
    m_renameEdit->hide();
    m_renameEdit->installEventFilter(this);
    connect(m_renameEdit, &QLineEdit::editingFinished, this, [this] { finishInlineRename(true); });
    connect(m_renameEdit, &QLineEdit::returnPressed, this, [this] { finishInlineRename(true); });

    m_wedgeSlider = new EditorWedgeSlider(this);
    m_wedgeSlider->hide();
    connect(m_wedgeSlider, &EditorWedgeSlider::valueChanged, this, [this](double mm) {
        emit toolWidthChanged(m_activeTool, mm);
    });

    // Figuras: un slider continuo de grosor (los puntos fijos son para lápiz/resaltador/borrador).
    m_shapeSlider = new EditorSlider(this);
    m_shapeSlider->setRange(0.5, 12.0, 0.1);
    m_shapeSlider->hide();
    connect(m_shapeSlider, &EditorSlider::valueChanged, this, [this](double mm) {
        emit toolWidthChanged(m_activeTool, mm);
    });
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
    if (m_renameEdit)
        m_renameEdit->applyEditorTheme(dark);
    if (m_wedgeSlider)
        m_wedgeSlider->applyEditorTheme(dark);
}

void EditorTopBar::setDockMode(ToolbarDockMode mode) {
    if (m_dockMode == mode)
        return;
    finishInlineRename(false);
    m_dockMode = mode;
#ifdef Q_OS_ANDROID
    setFixedHeight(mode == ToolbarDockMode::Top ? 56 : 42);
#else
    setFixedHeight(mode == ToolbarDockMode::Top ? 98 : 42);
#endif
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

void EditorTopBar::setElementsPanelOpen(bool open) {
    if (m_elementsOpen == open)
        return;
    m_elementsOpen = open;
    update();
}

void EditorTopBar::syncFromCanvas(CanvasWidget* canvas) {
    if (!canvas)
        return;
    m_activeTool = canvas->tool();
    m_canUndo = canvas->canUndo();
    m_canRedo = canvas->canRedo();
    m_zoomPercent = std::max(10, qRound(canvas->viewport().zoom * 100.0));
    m_pageCurrent = canvas->currentPageIndex() + 1;
    m_pageCount = std::max(1, canvas->pageCount());
    m_infinitePage = (canvas->pageFormat() == PageFormat::Infinite);
    m_darkSheet = canvas->isCurrentSheetDark();
    m_presentation = canvas->isPresentationDocument();

    m_widths = canvas->toolWidths(m_activeTool);
    m_activeWidthSlot = canvas->activeWidthSlot(m_activeTool);
    m_showShapeSlider = toolUsesWidth(m_activeTool) && isShapeGroup(m_activeTool);
    m_showWidths = toolUsesWidth(m_activeTool) && !m_showShapeSlider;
    m_showWedge = false;

    m_colors = canvas->toolPalette(m_activeTool);
    if (m_colors.size() > 5)
        m_colors.resize(5);
    m_activeColorIdx = canvas->activeColorIndex(m_activeTool);
    m_showColors = toolUsesColors(m_activeTool);

    const auto penPal = canvas->toolPalette(ToolType::Pen);
    const int penIdx = canvas->activeColorIndex(ToolType::Pen);
    m_penNibColor = penPal.isEmpty()
        ? resolveAdaptableInkColor(canvas->inkColor(), m_darkSheet)
        : resolveAdaptableInkColor(penPal.at(std::clamp(penIdx, 0, int(penPal.size()) - 1)), m_darkSheet);

    const auto hlPal = canvas->toolPalette(ToolType::Highlighter);
    const int hlIdx = canvas->activeColorIndex(ToolType::Highlighter);
    m_hlBarColor = hlPal.isEmpty()
        ? QColor("#FACC15")
        : hlPal.at(std::clamp(hlIdx, 0, int(hlPal.size()) - 1));

    const auto fillPal = canvas->toolPalette(ToolType::Fill);
    const int fillIdx = canvas->activeColorIndex(ToolType::Fill);
    m_fillBarColor = fillPal.isEmpty()
        ? m_penNibColor
        : resolveAdaptableInkColor(fillPal.at(std::clamp(fillIdx, 0, int(fillPal.size()) - 1)), m_darkSheet);

    if (m_wedgeSlider) {
        const int curTip = canvas->penTip();
        const bool shouldAnim = (m_lastWedgeTool != m_activeTool)
            || (isPenGroup(m_activeTool) && m_lastPenTip != -1 && m_lastPenTip != curTip);
        m_lastWedgeTool = m_activeTool;
        m_lastPenTip = curTip;

        if (m_activeTool == ToolType::Eraser) {
            m_wedgeSlider->setRange(6.0, 60.0, 1.0);
            m_wedgeSlider->setPresetKey(QStringLiteral("widthPresets/eraser"));
            m_wedgeSlider->setEraserStyle(true);
            m_wedgeSlider->setValue(canvas->eraserSize(), shouldAnim);
        } else if (m_activeTool == ToolType::Highlighter) {
            m_wedgeSlider->setRange(4.0, 28.0, 1.0);
            m_wedgeSlider->setPresetKey(QStringLiteral("widthPresets/highlighter"));
            m_wedgeSlider->setEraserStyle(false);
            m_wedgeSlider->setThumbColor(m_hlBarColor);
            m_wedgeSlider->setValue(canvas->strokeSize(), shouldAnim);
        } else if (isShapeGroup(m_activeTool)) {
            if (m_shapeSlider) {
                m_shapeSlider->setValue(canvas->strokeSize());
                m_shapeSlider->applyEditorTheme(m_darkSheet);
            }
            m_wedgeSlider->setRange(0.5, 12.0, 0.5);
            m_wedgeSlider->setPresetKey(QStringLiteral("widthPresets/shape"));
            m_wedgeSlider->setEraserStyle(false);
            m_wedgeSlider->setThumbColor(m_penNibColor);
            m_wedgeSlider->setValue(canvas->strokeSize(), shouldAnim);
        } else {
            m_wedgeSlider->setRange(0.3, 8.0, 0.1);
            m_wedgeSlider->setPresetKey(QStringLiteral("widthPresets/pen%1").arg(curTip));
            m_wedgeSlider->setEraserStyle(false);
            m_wedgeSlider->setThumbColor(m_penNibColor);
            m_wedgeSlider->setValue(canvas->penTipWidth(curTip), shouldAnim);
        }
    }

    rebuildHits();
    update();
}

void EditorTopBar::resizeEvent(QResizeEvent* event) {
    EditorGlassCard::resizeEvent(event);
    if (m_renameEdit && m_renameEdit->isVisible())
        finishInlineRename(false);
    rebuildHits();
}

bool EditorTopBar::showWindowControls() const {
#ifdef Q_OS_WIN
    const QWidget* win = window();
    return !(win && win->isFullScreen());
#else
    return false;
#endif
}

void EditorTopBar::rebuildHits() {
    m_hits.clear();
    m_row2Dividers.clear();
    const int W = width();
    if (W <= 60)
        return;

#ifdef Q_OS_ANDROID
    if (m_wedgeSlider)
        m_wedgeSlider->hide();
    if (m_shapeSlider)
        m_shapeSlider->hide();

    // En tablet Android: barra única limpia de 56 px (sin fila de pestañas ni zoom +/-).
    const bool compact = (W < 820);
    const bool tight = (W < 640);
    const qreal btnSz = tight ? 32.0 : (compact ? 36.0 : 40.0);
    const qreal btnY = (56.0 - btnSz) * 0.5;
    const qreal step = btnSz + (tight ? 2.0 : 4.0);

    qreal lx = tight ? 6.0 : 10.0;
    m_hits.append({QRectF(lx, btnY, btnSz, btnSz), HitKind::Home, 0, ToolType::Pen, false, QStringLiteral("home"), {}});
    lx += step;
    m_hits.append({QRectF(lx, btnY, btnSz, btnSz), HitKind::Undo, 0, ToolType::Pen, false, QStringLiteral("undo"), {}});
    lx += step;
    m_hits.append({QRectF(lx, btnY, btnSz, btnSz), HitKind::Redo, 0, ToolType::Pen, false, QStringLiteral("redo"), {}});
    lx += btnSz;

    qreal rx = W - (tight ? 6.0 : 10.0);
    rx -= btnSz;
    m_hits.append({QRectF(rx, btnY, btnSz, btnSz), HitKind::Fullscreen, 0, ToolType::Pen, false, QStringLiteral("fit"), {}});
    rx -= step;
    m_hits.append({QRectF(rx, btnY, btnSz, btnSz), HitKind::Export, 0, ToolType::Pen, false, QStringLiteral("export"), {}});
    rx -= step;
    m_hits.append({QRectF(rx, btnY, btnSz, btnSz), HitKind::Paper, 0, ToolType::Pen, false, QStringLiteral("paper"), {}});

    const int leftBound = int(std::ceil(lx)) + (tight ? 6 : 10);
    const int rightBound = int(std::floor(rx)) - (tight ? 6 : 10);
    const int availCenter = std::max(180, rightBound - leftBound);

    const auto& tools = canonicalTools();
    const int colorSlots = 5;
    qreal sepGap = tight ? 6.0 : (compact ? 9.0 : 14.0);
    qreal toolBtnW = btnSz;
    qreal toolStep = btnSz + (tight ? 2.0 : 3.0);
    qreal widthSlotW = tight ? 24.0 : (compact ? 28.0 : 34.0);
    qreal widthStep = widthSlotW + 2.0;
    qreal swatchSz = tight ? 16.0 : (compact ? 19.0 : 22.0);
    qreal colorStep = swatchSz + (tight ? 3.0 : 5.0);

    auto measureCenter = [&] {
        qreal total = 0.0;
        for (const auto& t : tools) {
            if (t.sepBefore)
                total += sepGap;
            total += toolStep;
        }
        total += sepGap + 3.0 * widthStep;
        total += sepGap + colorSlots * colorStep + swatchSz + 2.0;
        return int(std::ceil(total));
    };

    int reservedCenterW = measureCenter();
    if (reservedCenterW > availCenter) {
        sepGap = 5.0;
        toolBtnW = std::max(26.0, toolBtnW - 4.0);
        toolStep = toolBtnW + 1.0;
        widthSlotW = 22.0;
        widthStep = 23.0;
        swatchSz = 15.0;
        colorStep = 17.0;
        reservedCenterW = measureCenter();
    }
    if (reservedCenterW > availCenter) {
        const qreal scale = qreal(availCenter) / std::max(1, reservedCenterW);
        sepGap *= scale;
        toolBtnW = std::max(22.0, toolBtnW * scale);
        toolStep *= scale;
        widthSlotW = std::max(18.0, widthSlotW * scale);
        widthStep *= scale;
        swatchSz = std::max(13.0, swatchSz * scale);
        colorStep *= scale;
        reservedCenterW = measureCenter();
    }

    const int cx = std::clamp((W - reservedCenterW) / 2, leftBound,
                              std::max(leftBound, rightBound - reservedCenterW));
    qreal x = cx;
    const qreal toolY = (56.0 - toolBtnW) * 0.5;
    for (const auto& t : tools) {
        if (t.sepBefore) {
            m_row2Dividers.append(x + sepGap * 0.5);
            x += sepGap;
        }
        m_hits.append({QRectF(x, toolY, toolBtnW, toolBtnW),
                       t.isElements ? HitKind::Elements : HitKind::Tool,
                       0, t.tool, t.hasSub, QString::fromLatin1(t.icon), {}});
        x += toolStep;
    }

    if (m_showWidths) {
        m_row2Dividers.append(x + sepGap * 0.5);
        x += sepGap;
        const qreal wy = (56.0 - 30.0) * 0.5;
        for (int i = 0; i < 3; ++i) {
            m_hits.append({QRectF(x, wy, widthSlotW, 30.0), HitKind::WidthSlot, i, m_activeTool, false, {}, {}});
            x += widthStep;
        }
    } else {
        x += sepGap + 3.0 * widthStep;
    }

    if (m_showColors) {
        m_row2Dividers.append(x + sepGap * 0.5);
        x += sepGap;
        const qreal sy = (56.0 - swatchSz) * 0.5;
        for (int i = 0; i < m_colors.size(); ++i) {
            m_hits.append({QRectF(x, sy, swatchSz, swatchSz), HitKind::ColorSwatch, i, m_activeTool, false, {}, {}});
            x += colorStep;
        }
    }
#else

    const bool winCtrls = showWindowControls();

    // Fila 1 (42 px): Inicio + pestañas + (+) + controles derecha (si Left/Float) + Pantalla completa (+ controles de ventana en Windows)
    m_hits.append({QRectF(8, 4, 34, 34), HitKind::Home, 0, ToolType::Pen, false, QStringLiteral("home"), {}});

    int rightUsed = 4 + (winCtrls ? 108 : 0); // fullscreen button (+ window controls) on right
#ifndef Q_OS_ANDROID
    if (m_presentation)
        rightUsed += 42;
#endif
    if (m_dockMode != ToolbarDockMode::Top) {
#ifndef Q_OS_ANDROID
        rightUsed += 34 + 34 + 12; // undo + redo + div
#endif
        rightUsed += 34 + 8 + 30 + 58 + 30 + 8 + 34 + 12; // paper + zoom(-,%,+) + export + gap
#ifndef Q_OS_ANDROID
        rightUsed += 34; // gear
#endif
    }

    const int tabStartX = 48;
    const int tabMaxEnd = std::max(tabStartX + 120, W - rightUsed - 42);
    const int nTabs = std::max(1, int(m_tabs.size()));
    const int availForTabs = std::max(60, tabMaxEnd - tabStartX);
    const int tabW = std::clamp((availForTabs - (nTabs - 1) * 4) / nTabs, 64, 210);

    int tx = tabStartX;
    for (int i = 0; i < m_tabs.size(); ++i) {
        const QRectF tr(tx, 8, tabW, 34);
        m_hits.append({tr, HitKind::Tab, i, ToolType::Pen, false, {}, m_tabs.at(i).title});
        if (m_tabs.size() > 1)
            m_hits.append({QRectF(tr.right() - 24, tr.center().y() - 9, 18, 18), HitKind::TabClose, i, ToolType::Pen, false, {}, {}});
        tx += tabW + 4;
    }
    m_hits.append({QRectF(tx + 4, 4, 34, 34), HitKind::NewTab, 0, ToolType::Pen, false, QStringLiteral("plus"), {}});

    if (winCtrls) {
        m_hits.append({QRectF(W - 108, 6, 30, 30), HitKind::WinMinimize, 0, ToolType::Pen, false, {}, {}});
        m_hits.append({QRectF(W - 74, 6, 30, 30), HitKind::WinMaximize, 0, ToolType::Pen, false, {}, {}});
        m_hits.append({QRectF(W - 40, 6, 30, 30), HitKind::WinClose, 0, ToolType::Pen, false, {}, {}});
    }

    int rx = winCtrls ? (W - 148) : (W - 42);
#ifndef Q_OS_ANDROID
    if (m_presentation) {
        rx -= 42;
        m_hits.append({QRectF(rx, 4, 34, 34), HitKind::Present, 0, ToolType::Pen, false, QStringLiteral("present"), {}});
    }
#endif
    // Botón de pantalla completa oculto por ahora (F11 sigue funcionando).
    rx += 44;

    if (m_dockMode != ToolbarDockMode::Top) {
        rx -= 10;
#ifndef Q_OS_ANDROID
        rx -= 34; m_hits.append({QRectF(rx, 4, 34, 34), HitKind::Gear, 0, ToolType::Pen, false, QStringLiteral("gear"), {}});
#endif
        rx -= 36; m_hits.append({QRectF(rx, 4, 34, 34), HitKind::Export, 0, ToolType::Pen, false, QStringLiteral("export"), {}});
        rx -= 8;
        rx -= 30; m_hits.append({QRectF(rx, 4, 30, 34), HitKind::ZoomIn, 0, ToolType::Pen, false, QStringLiteral("plus"), {}});
        rx -= 58; m_hits.append({QRectF(rx, 5, 56, 32), HitKind::ZoomReset, 0, ToolType::Pen, false, {}, QStringLiteral("%1 %").arg(m_zoomPercent)});
        rx -= 30; m_hits.append({QRectF(rx, 4, 30, 34), HitKind::ZoomOut, 0, ToolType::Pen, false, QStringLiteral("minus"), {}});
        rx -= 8;
        rx -= 34; m_hits.append({QRectF(rx, 4, 34, 34), HitKind::Paper, 0, ToolType::Pen, false, QStringLiteral("paper"), {}});
        rx -= 10;
#ifndef Q_OS_ANDROID
        rx -= 34; m_hits.append({QRectF(rx, 4, 34, 34), HitKind::Redo, 0, ToolType::Pen, false, QStringLiteral("redo"), {}});
        rx -= 36; m_hits.append({QRectF(rx, 4, 34, 34), HitKind::Undo, 0, ToolType::Pen, false, QStringLiteral("undo"), {}});
#endif
    }

    if (m_dockMode != ToolbarDockMode::Top) {
        if (m_wedgeSlider)
            m_wedgeSlider->hide();
            if (m_shapeSlider)
                m_shapeSlider->hide();
        return;
    }

    // Fila 2 (y = 42..98, alto 56 px, botones 40 px centrados en y2 = 50)
    const qreal y2 = 50.0;
#ifndef Q_OS_ANDROID
    m_hits.append({QRectF(10, y2, 40, 40), HitKind::Undo, 0, ToolType::Pen, false, QStringLiteral("undo"), {}});
    m_hits.append({QRectF(52, y2, 40, 40), HitKind::Redo, 0, ToolType::Pen, false, QStringLiteral("redo"), {}});
#endif

    // Calcular bloque derecho primero para evitar solapamientos
    int r2x = W - 10;
#ifndef Q_OS_ANDROID
    r2x -= 40; m_hits.append({QRectF(r2x, y2, 40, 40), HitKind::Gear, 0, ToolType::Pen, false, QStringLiteral("gear"), {}});
#endif
    r2x -= 42; m_hits.append({QRectF(r2x, y2, 40, 40), HitKind::Export, 0, ToolType::Pen, false, QStringLiteral("export"), {}});
    m_row2Dividers.append(r2x - 9.5);
    r2x -= 19; // 9 px margen + 1 px divisor + 9 px margen
    r2x -= 34; m_hits.append({QRectF(r2x, y2 + 2, 34, 36), HitKind::ZoomIn, 0, ToolType::Pen, false, QStringLiteral("plus"), {}});
    r2x -= 62; m_hits.append({QRectF(r2x, y2 + 3, 60, 34), HitKind::ZoomReset, 0, ToolType::Pen, false, {}, QStringLiteral("%1 %").arg(m_zoomPercent)});
    r2x -= 36; m_hits.append({QRectF(r2x, y2 + 2, 34, 36), HitKind::ZoomOut, 0, ToolType::Pen, false, QStringLiteral("minus"), {}});
    m_row2Dividers.append(r2x - 9.5);
    r2x -= 19; // vdiv
    r2x -= 40; m_hits.append({QRectF(r2x, y2, 40, 40), HitKind::Paper, 0, ToolType::Pen, false, QStringLiteral("paper"), {}});

    // Reservar ancho fijo (herramientas + slider-cuña + 5 colores + arcoíris) para que los iconos
    // de herramientas no salten horizontalmente al cambiar entre herramientas.
    const auto& tools = canonicalTools();
#ifdef Q_OS_ANDROID
    const int leftBound = 10;
#else
    const int leftBound = 102;
#endif
    const int rightBound = r2x - 10;
    const int availCenter = std::max(320, rightBound - leftBound);

    const int colorSlots = 5;
    const int fullToolsW = int(tools.size()) * 42 + 3 * 19;
    const int fullReservedW = fullToolsW + (19 + 130) + (19 + colorSlots * 24 + 20 + 4);
    const bool compact = (availCenter < fullReservedW);

    const qreal sepGap = compact ? 11.0 : 19.0;
    const qreal toolBtnW = compact ? 34.0 : 40.0;
    const qreal toolStep = compact ? 36.0 : 42.0;
    const qreal widthSlotW = compact ? 26.0 : 30.0;
    const qreal widthStep = widthSlotW + 2.0;
    const int wedgeW = int(3.0 * widthStep);
    const qreal swatchSz = compact ? 18.0 : 20.0;
    const qreal colorStep = compact ? 20.0 : 24.0;

    int toolsW = 0;
    for (const auto& t : tools) {
        if (t.sepBefore)
            toolsW += int(sepGap);
        toolsW += int(toolStep);
    }
    const int reservedCenterW = toolsW
        + (int(sepGap) + wedgeW)
        + (int(sepGap) + colorSlots * int(colorStep) + int(swatchSz) + 4);

    const int cx = std::clamp((W - reservedCenterW) / 2, leftBound, std::max(leftBound, rightBound - reservedCenterW));

    qreal x = cx;

    for (const auto& t : tools) {
        if (t.sepBefore) {
            m_row2Dividers.append(x + sepGap * 0.5);
            x += sepGap;
        }
        m_hits.append({QRectF(x, y2 + (40.0 - toolBtnW) * 0.5, toolBtnW, toolBtnW),
                       t.isElements ? HitKind::Elements : HitKind::Tool,
                       0, t.tool, t.hasSub, QString::fromLatin1(t.icon), {}});
        x += toolStep;
    }

    if (m_wedgeSlider)
        m_wedgeSlider->hide();
    if (m_shapeSlider)
        m_shapeSlider->setVisible(m_showShapeSlider);
    if (m_showShapeSlider && m_shapeSlider) {
        m_row2Dividers.append(x + sepGap * 0.5);
        x += sepGap;
        m_shapeSlider->setFixedSize(wedgeW, 28);
        m_shapeSlider->move(int(std::round(x)), int(std::round(y2 + 6.0)));
        x += wedgeW;
    }
    if (m_showWidths) {
        m_row2Dividers.append(x + sepGap * 0.5);
        x += sepGap;
        const qreal wy = y2 + (40.0 - 30.0) * 0.5;
        for (int i = 0; i < 3; ++i) {
            m_hits.append({QRectF(x, wy, widthSlotW, 30.0), HitKind::WidthSlot, i, m_activeTool, false, {}, {}});
            x += widthStep;
        }
    }

    if (m_showColors) {
        m_row2Dividers.append(x + sepGap * 0.5);
        x += sepGap;
        const qreal sy = y2 + (40.0 - swatchSz) * 0.5;
        for (int i = 0; i < m_colors.size(); ++i) {
            m_hits.append({QRectF(x, sy, swatchSz, swatchSz), HitKind::ColorSwatch, i, m_activeTool, false, {}, {}});
            x += colorStep;
        }
    }
#endif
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
        if (m_hits.at(i).kind != HitKind::TabClose && m_hits.at(i).rect.contains(pos))
            return i;
    }
    return -1;
}

void EditorTopBar::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

#ifdef Q_OS_ANDROID
    p.fillRect(rect(), m_pal.surfaceSolid);
    p.setPen(QPen(m_pal.border, 1.0));
    p.drawLine(QPointF(0, height() - 0.5), QPointF(width(), height() - 0.5));
    p.setPen(QPen(m_pal.borderSoft, 1.0));
    for (const qreal rawX : m_row2Dividers) {
        const qreal dx = std::round(rawX) + 0.5;
        p.drawLine(QPointF(dx, 15.0), QPointF(dx, 41.0));
    }
#else
    p.fillRect(rect(), m_pal.surfaceGlass);
    p.fillRect(QRectF(0, 0, width(), 42), m_pal.tabsBg);
    p.setPen(QPen(m_pal.borderSoft, 1.0));
    p.drawLine(QPointF(0, 41.5), QPointF(width(), 41.5));
    if (m_dockMode == ToolbarDockMode::Top) {
        p.setPen(QPen(m_pal.border, 1.0));
        p.drawLine(QPointF(0, height() - 0.5), QPointF(width(), height() - 0.5));
    }

    // Dibujar separadores verticales de fila 2 (1 px, 24 px alto, rgba(255,255,255,.07))
    if (m_dockMode == ToolbarDockMode::Top) {
        const QColor divCol = m_dark ? QColor(255, 255, 255, 18) : QColor(15, 23, 42, 20);
        p.setPen(QPen(divCol, 1.0));
        for (const qreal rawX : m_row2Dividers) {
            const qreal dx = std::round(rawX) + 0.5;
            p.drawLine(QPointF(dx, 58.0), QPointF(dx, 82.0));
        }
    }
#endif

    for (int i = 0; i < m_hits.size(); ++i) {
        const auto& h = m_hits.at(i);
        const bool hovered = (i == m_hoverHit);

        if (h.kind == HitKind::Tab) {
            const auto& tab = m_tabs.at(h.index);
            const bool active = tab.active;
            const bool tabHovered = hovered || (m_hoverHit >= 0 && m_hits.at(m_hoverHit).kind == HitKind::TabClose && m_hits.at(m_hoverHit).index == h.index);
            QPainterPath path;
            const qreal r = 10.0;
            const QRectF b = h.rect;
            path.moveTo(b.left(), b.bottom() + 1.0);
            path.lineTo(b.left(), b.top() + r);
            path.quadTo(b.left(), b.top(), b.left() + r, b.top());
            path.lineTo(b.right() - r, b.top());
            path.quadTo(b.right(), b.top(), b.right(), b.top() + r);
            path.lineTo(b.right(), b.bottom() + 1.0);
            if (active) {
                p.setPen(QPen(m_pal.border, 1.0));
                p.setBrush(m_pal.surfaceSolid);
                p.drawPath(path);
            } else if (tabHovered) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.hover);
                p.drawPath(path);
            }

            const QString docIcon = tab.isPdf ? QStringLiteral("pdf")
                                  : (tab.isBoard ? QStringLiteral("board") : QStringLiteral("book"));
            paintUiIcon(&p, QRectF(b.left() + 10.0, b.center().y() - 7.0, 14.0, 14.0),
                        docIcon, active ? m_pal.icon : m_pal.muted);

            qreal rightReserve = 12.0;
            if (m_tabs.size() > 1 && (active || tabHovered))
                rightReserve += 18.0;
            if (tab.dirty)
                rightReserve += 10.0;

            p.setFont(editorFont(13.0, active ? QFont::DemiBold : QFont::Medium));
            p.setPen(active ? m_pal.text : m_pal.muted);
            const QRectF titleRect(b.left() + 30.0, b.top(), std::max<qreal>(20.0, b.width() - 30.0 - rightReserve), b.height());
            const QString elided = QFontMetricsF(p.font()).elidedText(tab.title, Qt::ElideRight, titleRect.width());
            p.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter, elided);

            if (tab.dirty) {
                p.setPen(Qt::NoPen);
                p.setBrush(m_pal.unsavedAmber);
                const qreal dotX = b.right() - ((m_tabs.size() > 1 && (active || tabHovered)) ? 31.0 : 14.0);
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
                    p.setBrush(m_pal.hover);
                    p.drawRoundedRect(h.rect, 5.0, 5.0);
                }
                paintUiIcon(&p, h.rect.adjusted(2.5, 2.5, -2.5, -2.5), QStringLiteral("x"), hovered ? m_pal.text : m_pal.muted);
            }
            continue;
        }

        if (h.kind == HitKind::WidthSlot) {
            const qreal mm = m_widths[std::clamp(h.index, 0, 2)];
            const bool adaptInk = (m_activeTool != ToolType::Highlighter && m_activeTool != ToolType::Laser);
            const QColor col = m_colors.isEmpty()
                ? m_pal.text
                : (adaptInk ? resolveAdaptableInkColor(m_colors.at(std::clamp(m_activeColorIdx, 0, int(m_colors.size()) - 1)), m_darkSheet)
                            : m_colors.at(std::clamp(m_activeColorIdx, 0, int(m_colors.size()) - 1)));
            paintEditorWidthSlot(p, h.rect, pillHeightForTool(m_activeTool, mm),
                                 h.index == m_activeWidthSlot, hovered, col, m_pal);
            continue;
        }

        if (h.kind == HitKind::ColorSwatch) {
            const bool adaptInk = (m_activeTool != ToolType::Highlighter && m_activeTool != ToolType::Laser);
            const QColor c = (h.index < m_colors.size())
                ? (adaptInk ? resolveAdaptableInkColor(m_colors.at(h.index), m_darkSheet) : m_colors.at(h.index))
                : m_pal.text;
            paintEditorSwatch(p, h.rect, c, h.index == m_activeColorIdx, m_pal);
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

        if (h.kind == HitKind::Pages || h.kind == HitKind::ZoomReset) {
            p.setPen(Qt::NoPen);
            p.setBrush(hovered ? m_pal.hover : m_pal.subtle);
            p.drawRoundedRect(h.rect, 9.0, 9.0);
            p.setFont(editorTabularFont(13.0, QFont::DemiBold));
            p.setPen(m_pal.text);
            if (h.kind == HitKind::Pages) {
                paintUiIcon(&p, QRectF(h.rect.left() + 7.0, h.rect.center().y() - 7.0, 14.0, 14.0),
                            QStringLiteral("pages"), m_pal.icon);
                p.drawText(h.rect.adjusted(22.0, 0.0, -5.0, 0.0), Qt::AlignCenter, h.label);
            } else {
                p.drawText(h.rect, Qt::AlignCenter, h.label);
            }
            continue;
        }

        bool active = false;
        bool enabled = true;
        if (h.kind == HitKind::Tool) {
            if (isPenGroup(h.tool))
                active = isPenGroup(m_activeTool);
            else if (isShapeGroup(h.tool))
                active = isShapeGroup(m_activeTool);
            else
                active = (m_activeTool == h.tool);
        } else if (h.kind == HitKind::Elements) {
            active = m_elementsOpen;
        } else if (h.kind == HitKind::Undo) {
            enabled = m_canUndo;
        } else if (h.kind == HitKind::Redo) {
            enabled = m_canRedo;
        }

        const qreal btnRad = (h.rect.height() >= 38.0) ? 12.0 : 10.0;
        if (active) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.accent);
            p.drawRoundedRect(h.rect, btnRad, btnRad);
        } else if (hovered && enabled) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(h.rect, btnRad, btnRad);
        }

        QColor fg = active ? m_pal.accentFg : m_pal.icon;
        if (!enabled)
#ifdef Q_OS_ANDROID
            fg = m_pal.checkOff;
#else
            fg.setAlphaF(0.32);
#endif

        const qreal icSz = (h.rect.height() >= 38.0) ? 22.0 : ((h.rect.height() <= 30.0) ? 16.0 : 19.0);
        const bool hasColorBar = (h.kind == HitKind::Tool
            && (h.tool == ToolType::Pen || h.tool == ToolType::Highlighter || h.tool == ToolType::Fill));
        const qreal icYOff = hasColorBar ? -1.5 : 0.0;
        const QRectF ir(h.rect.center().x() - icSz * 0.5, h.rect.center().y() - icSz * 0.5 + icYOff, icSz, icSz);
        paintUiIcon(&p, ir, h.iconName, fg,
                    h.kind == HitKind::Present ? QStringLiteral("editor") : QStringLiteral("tools"));

        if (hasColorBar) {
            const QColor barCol = (h.tool == ToolType::Pen) ? m_penNibColor
                : ((h.tool == ToolType::Highlighter) ? m_hlBarColor : m_fillBarColor);
            const QRectF barR(h.rect.center().x() - 5.0, h.rect.bottom() - 7.0, 10.0, 3.0);
            p.setPen(Qt::NoPen);
            p.setBrush(barCol);
            p.drawRoundedRect(barR, 1.5, 1.5);
        }

        if (h.hasSub)
            paintEditorSubChevron(p, h.rect, fg);
    }
}

void EditorTopBar::mouseMoveEvent(QMouseEvent* event) {
    const int idx = hitIndexAt(event->position());
    if (idx != m_hoverHit) {
        m_hoverHit = idx;
        setCursor(idx >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        setToolTip(idx >= 0 && m_hits.at(idx).kind == HitKind::Present
                   ? QStringLiteral("Presentar (F5)") : QString());
        update();
    }
}

void EditorTopBar::leaveEvent(QEvent*) {
    if (m_hoverHit != -1) {
        m_hoverHit = -1;
        setCursor(Qt::ArrowCursor);
        setToolTip(QString());
        update();
    }
}

void EditorTopBar::mousePressEvent(QMouseEvent* event) {
    const int idx = hitIndexAt(event->position());
    if (idx < 0) {
#ifdef Q_OS_WIN
        if (event->button() == Qt::LeftButton && event->position().y() <= 42.0) {
            if (QWidget* w = window()) {
                if (QWindow* wh = w->windowHandle())
                    wh->startSystemMove();
            }
        }
#endif
        return;
    }
    const auto& h = m_hits.at(idx);

    if (event->button() == Qt::RightButton) {
        if (h.kind == HitKind::Tab)
            emit tabMenuRequested(h.index, event->globalPosition().toPoint());
        else if (h.kind == HitKind::WidthSlot)
            emit fineWidthRequested(h.tool, QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize()));
        return;
    }
}

void EditorTopBar::mouseDoubleClickEvent(QMouseEvent* event) {
    const int idx = hitIndexAt(event->position());
    if (idx >= 0 && m_hits.at(idx).kind == HitKind::Tab) {
        m_renamingTab = m_hits.at(idx).index;
        const QRect r = m_hits.at(idx).rect.adjusted(26, 4, -24, -4).toRect();
        m_renameEdit->setGeometry(r);
        m_renameEdit->setText(m_tabs.at(m_renamingTab).title);
        m_renameEdit->show();
        m_renameEdit->selectAll();
        m_renameEdit->setFocus();
    }
#ifdef Q_OS_WIN
    else if (idx < 0 && event->button() == Qt::LeftButton && event->position().y() <= 42.0) {
        if (QWidget* w = window()) {
            if (w->isMaximized())
                w->showNormal();
            else
                w->showMaximized();
            update();
        }
    }
#endif
}

void EditorTopBar::startInlineRenameActiveTab() {
    for (const auto& h : m_hits) {
        if (h.kind == HitKind::Tab && h.index < m_tabs.size() && m_tabs.at(h.index).active) {
            m_renamingTab = h.index;
            m_renameEdit->setGeometry(h.rect.adjusted(26, 4, -24, -4).toRect());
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

#ifdef Q_OS_ANDROID
    if (m_hoverHit != -1) {
        m_hoverHit = -1;
        update();
    }
#endif
    const int idx = hitIndexAt(event->position());
    if (idx < 0)
        return;
    const auto h = m_hits.at(idx);
    const QRect anchorInParent(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());

    switch (h.kind) {
    case HitKind::Home: emit homeRequested(); break;
    case HitKind::Tab: emit tabSelected(h.index); break;
    case HitKind::TabClose: emit closeTabRequested(h.index); break;
    case HitKind::NewTab: emit addTabRequested(anchorInParent); break;
    case HitKind::Present: emit presentationRequested(); break;
    case HitKind::Fullscreen: emit fullscreenRequested(); break;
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
    case HitKind::Elements: emit elementsPanelToggled(); break;
    case HitKind::Pages: emit pagesRequested(); break;
    case HitKind::Paper: emit paperRequested(anchorInParent); break;
    case HitKind::ZoomOut: emit zoomOutRequested(); break;
    case HitKind::ZoomReset: emit zoomResetRequested(); break;
    case HitKind::ZoomIn: emit zoomInRequested(); break;
    case HitKind::Export: emit exportRequested(anchorInParent); break;
    case HitKind::Gear: emit gearRequested(); break;
    case HitKind::ColorSwatch:
        // Toque sobre el color ya activo: editarlo ahí mismo (selector de color).
        if (h.index == m_activeColorIdx)
            emit customColorRequested(h.tool, anchorInParent);
        else
            emit colorSwatchSelected(h.tool, h.index);
        break;
    case HitKind::WidthSlot:
        if (h.index == m_activeWidthSlot)
            emit fineWidthRequested(h.tool, anchorInParent);
        else
            emit widthSlotSelected(h.tool, h.index);
        break;
    case HitKind::Tool: {
        const bool alreadyActive = (isPenGroup(h.tool) && isPenGroup(m_activeTool)) ||
                                   (isShapeGroup(h.tool) && isShapeGroup(m_activeTool)) ||
                                   (m_activeTool == h.tool);
        if (alreadyActive && h.hasSub)
            emit toolPanelToggled(h.tool, anchorInParent);
        else
            emit toolSelected(h.tool);
        break;
    }
    default: break;
    }
}

QRect EditorTopBar::anchorRectForTool(ToolType tool) const {
    for (const auto& h : m_hits) {
        if (h.kind == HitKind::Tool &&
            ((isPenGroup(tool) && isPenGroup(h.tool)) || (isShapeGroup(tool) && isShapeGroup(h.tool)) || h.tool == tool)) {
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
        }
    }
    return QRect(120, 50, 40, 40);
}

QRect EditorTopBar::paperButtonRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::Paper)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(width() - 180, 50, 40, 40);
}

QRect EditorTopBar::pagesButtonRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::Pages)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(width() - 240, 50, 60, 34);
}

QRect EditorTopBar::exportButtonRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::Export)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(width() - 80, 50, 40, 40);
}

QRect EditorTopBar::activeColorAreaRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::ColorSwatch && h.index == m_activeColorIdx)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(width() / 2, 48, 20, 20);
}

QRect EditorTopBar::activeWidthSlotRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::WidthSlot && h.index == m_activeWidthSlot)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(width() / 2 - 40, 48, 30, 28);
}

// ---------------- EditorDetachedDock ----------------

EditorDetachedDock::EditorDetachedDock(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::BarGlass);
    setCornerRadius(14.0);
    setMouseTracking(true);
    hide();
}

void EditorDetachedDock::applyEditorTheme(bool dark) {
    EditorGlassCard::applyEditorTheme(dark);
}

void EditorDetachedDock::setElementsPanelOpen(bool open) {
    if (m_elementsOpen == open)
        return;
    m_elementsOpen = open;
    update();
}

void EditorDetachedDock::syncFromCanvas(CanvasWidget* canvas, ToolbarDockMode mode) {
    if (!canvas)
        return;
    m_dockMode = mode;
    m_activeTool = canvas->tool();
    m_darkSheet = canvas->isCurrentSheetDark();
    m_widths = canvas->toolWidths(m_activeTool);
    m_activeWidthSlot = canvas->activeWidthSlot(m_activeTool);
    m_showWidths = false;
    m_colors = canvas->toolPalette(m_activeTool);
    if (m_colors.size() > 5)
        m_colors.resize(5);
    m_activeColorIdx = canvas->activeColorIndex(m_activeTool);
    m_showColors = toolUsesColors(m_activeTool);

    const auto penPal = canvas->toolPalette(ToolType::Pen);
    const int penIdx = canvas->activeColorIndex(ToolType::Pen);
    m_penNibColor = penPal.isEmpty()
        ? resolveAdaptableInkColor(canvas->inkColor(), m_darkSheet)
        : resolveAdaptableInkColor(penPal.at(std::clamp(penIdx, 0, int(penPal.size()) - 1)), m_darkSheet);

    const auto hlPal = canvas->toolPalette(ToolType::Highlighter);
    const int hlIdx = canvas->activeColorIndex(ToolType::Highlighter);
    m_hlBarColor = hlPal.isEmpty()
        ? QColor("#FACC15")
        : hlPal.at(std::clamp(hlIdx, 0, int(hlPal.size()) - 1));

    const auto fillPal = canvas->toolPalette(ToolType::Fill);
    const int fillIdx = canvas->activeColorIndex(ToolType::Fill);
    m_fillBarColor = fillPal.isEmpty()
        ? m_penNibColor
        : resolveAdaptableInkColor(fillPal.at(std::clamp(fillIdx, 0, int(fillPal.size()) - 1)), m_darkSheet);

    rebuildLayoutAndHits();
    update();
}

void EditorDetachedDock::rebuildLayoutAndHits() {
    m_hits.clear();
    const auto& tools = canonicalTools();
    const bool vertical = (m_dockMode == ToolbarDockMode::Left);

    if (vertical) {
#ifdef Q_OS_ANDROID
        constexpr qreal buttonX = 7.0;
        constexpr qreal buttonW = 40.0;
        constexpr qreal buttonH = 36.0;
        constexpr qreal buttonStep = 43.0;
        qreal y = 7.0;
        for (const auto& t : tools) {
            if (t.sepBefore)
                y += 10.0;
            m_hits.append({QRectF(buttonX, y, buttonW, buttonH),
                           t.isElements ? HitKind::Elements : HitKind::Tool,
                           0, t.tool, t.hasSub, QString::fromLatin1(t.icon)});
            y += buttonStep;
        }
        if (m_showWidths) {
            y += 10.0;
            for (int i = 0; i < 3; ++i) {
                m_hits.append({QRectF(buttonX, y, buttonW, 26.0), HitKind::WidthSlot, i, m_activeTool, false, {}});
                y += 29.0;
            }
        }
        if (m_showColors) {
            y += 10.0;
            for (int i = 0; i < m_colors.size(); ++i) {
                m_hits.append({QRectF(16.0, y, 22.0, 22.0), HitKind::ColorSwatch, i, m_activeTool, false, {}});
                y += 26.0;
            }
            y += 24.0;
        }
        setFixedSize(54, int(std::ceil(y + 7.0)));
#else
        qreal y = 6.0;
        for (const auto& t : tools) {
            if (t.sepBefore)
                y += 7.0;
            m_hits.append({QRectF(6.0, y, 34.0, 32.0),
                           t.isElements ? HitKind::Elements : HitKind::Tool,
                           0, t.tool, t.hasSub, QString::fromLatin1(t.icon)});
            y += 33.0;
        }
        if (m_showWidths) {
            y += 7.0;
            for (int i = 0; i < 3; ++i) {
                m_hits.append({QRectF(6.0, y, 34.0, 22.0), HitKind::WidthSlot, i, m_activeTool, false, {}});
                y += 23.0;
            }
        }
        if (m_showColors) {
            y += 8.0;
            for (int i = 0; i < m_colors.size(); ++i) {
                m_hits.append({QRectF(13.0, y, 20.0, 20.0), HitKind::ColorSwatch, i, m_activeTool, false, {}});
                y += 23.0;
            }
            y += 22.0;
        }
        setFixedSize(46, int(std::ceil(y + 6.0)));
#endif
    } else {
        qreal x = 6.0;
        for (const auto& t : tools) {
            if (t.sepBefore)
                x += 8.0;
            m_hits.append({QRectF(x, 6.0, 34.0, 34.0),
                           t.isElements ? HitKind::Elements : HitKind::Tool,
                           0, t.tool, t.hasSub, QString::fromLatin1(t.icon)});
            x += 36.0;
        }
        if (m_showWidths) {
            x += 8.0;
            for (int i = 0; i < 3; ++i) {
                m_hits.append({QRectF(x, 9.0, 30.0, 28.0), HitKind::WidthSlot, i, m_activeTool, false, {}});
                x += 31.0;
            }
        }
        if (m_showColors) {
            x += 8.0;
            for (int i = 0; i < m_colors.size(); ++i) {
                m_hits.append({QRectF(x, 13.0, 20.0, 20.0), HitKind::ColorSwatch, i, m_activeTool, false, {}});
                x += 24.0;
            }
            x += 22.0;
        }
        setFixedSize(int(std::ceil(x + 6.0)), 46);
    }
}

int EditorDetachedDock::hitIndexAt(const QPointF& pos) const {
    for (int i = 0; i < m_hits.size(); ++i)
        if (m_hits.at(i).rect.contains(pos))
            return i;
    return -1;
}

void EditorDetachedDock::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const bool vertical = (m_dockMode == ToolbarDockMode::Left);
    p.setPen(QPen(m_pal.border, 1.0));
    for (int i = 1; i < m_hits.size(); ++i) {
        const auto& prev = m_hits.at(i - 1);
        const auto& cur = m_hits.at(i);
        const qreal gap = vertical ? (cur.rect.top() - prev.rect.bottom()) : (cur.rect.left() - prev.rect.right());
        if (gap >= 6.0) {
            if (vertical) {
                const qreal dy = std::round((prev.rect.bottom() + cur.rect.top()) * 0.5) + 0.5;
                p.drawLine(QPointF(11.0, dy), QPointF(width() - 11.0, dy));
            } else {
                const qreal dx = std::round((prev.rect.right() + cur.rect.left()) * 0.5) + 0.5;
                p.drawLine(QPointF(dx, 13.0), QPointF(dx, height() - 13.0));
            }
        }
    }

    for (int i = 0; i < m_hits.size(); ++i) {
        const auto& h = m_hits.at(i);
        const bool hovered = (i == m_hoverHit);

        if (h.kind == HitKind::WidthSlot) {
            const qreal mm = m_widths[std::clamp(h.index, 0, 2)];
            const bool adaptInk = (m_activeTool != ToolType::Highlighter && m_activeTool != ToolType::Laser);
            const QColor col = m_colors.isEmpty()
                ? m_pal.text
                : (adaptInk ? resolveAdaptableInkColor(m_colors.at(std::clamp(m_activeColorIdx, 0, int(m_colors.size()) - 1)), m_darkSheet)
                            : m_colors.at(std::clamp(m_activeColorIdx, 0, int(m_colors.size()) - 1)));
            paintEditorWidthSlot(p, h.rect, pillHeightForTool(m_activeTool, mm),
                                 h.index == m_activeWidthSlot, hovered, col, m_pal);
            continue;
        }
        if (h.kind == HitKind::ColorSwatch) {
            const bool adaptInk = (m_activeTool != ToolType::Highlighter && m_activeTool != ToolType::Laser);
            const QColor c = (h.index < m_colors.size())
                ? (adaptInk ? resolveAdaptableInkColor(m_colors.at(h.index), m_darkSheet) : m_colors.at(h.index))
                : m_pal.text;
            paintEditorSwatch(p, h.rect, c, h.index == m_activeColorIdx, m_pal);
            continue;
        }

        bool active = false;
        if (h.kind == HitKind::Tool)
            active = (isPenGroup(h.tool) && isPenGroup(m_activeTool)) ||
                     (isShapeGroup(h.tool) && isShapeGroup(m_activeTool)) ||
                     (m_activeTool == h.tool);
        else if (h.kind == HitKind::Elements)
            active = m_elementsOpen;

        if (active) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.accent);
            p.drawRoundedRect(h.rect, 11.0, 11.0);
        } else if (hovered) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(h.rect, 11.0, 11.0);
        }

        const QColor fg = active ? m_pal.accentFg : m_pal.icon;
        const bool hasColorBar = (h.kind == HitKind::Tool
            && (h.tool == ToolType::Pen || h.tool == ToolType::Highlighter || h.tool == ToolType::Fill));
#ifdef Q_OS_ANDROID
        const qreal icSz = 24.0;
#else
        const qreal icSz = 20.0;
#endif
        const qreal icYOff = hasColorBar ? -1.5 : 0.0;
        const QRectF ir(h.rect.center().x() - icSz * 0.5, h.rect.center().y() - icSz * 0.5 + icYOff, icSz, icSz);
        paintUiIcon(&p, ir, h.iconName, fg, QStringLiteral("tools"));

        if (hasColorBar) {
            const QColor barCol = (h.tool == ToolType::Pen) ? m_penNibColor
                : ((h.tool == ToolType::Highlighter) ? m_hlBarColor : m_fillBarColor);
            const QRectF barR(h.rect.center().x() - 5.0, h.rect.bottom() - 6.0, 10.0, 3.0);
            p.setPen(Qt::NoPen);
            p.setBrush(barCol);
            p.drawRoundedRect(barR, 1.5, 1.5);
        }

        if (h.hasSub)
            paintEditorSubChevron(p, h.rect, fg);
    }
}

void EditorDetachedDock::mouseMoveEvent(QMouseEvent* event) {
    const int idx = hitIndexAt(event->position());
    if (idx != m_hoverHit) {
        m_hoverHit = idx;
        setCursor(idx >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorDetachedDock::leaveEvent(QEvent*) {
    if (m_hoverHit != -1) {
        m_hoverHit = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
}

void EditorDetachedDock::mousePressEvent(QMouseEvent* event) {
    const int idx = hitIndexAt(event->position());
    if (idx < 0)
        return;
    const auto& h = m_hits.at(idx);
    if (event->button() == Qt::RightButton && h.kind == HitKind::WidthSlot) {
        emit fineWidthRequested(h.tool, QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize()));
        return;
    }
}

void EditorDetachedDock::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
#ifdef Q_OS_ANDROID
    if (m_hoverHit != -1) {
        m_hoverHit = -1;
        update();
    }
#endif
    const int idx = hitIndexAt(event->position());
    if (idx < 0)
        return;
    const auto h = m_hits.at(idx);
    const QRect anchorInParent(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());

    switch (h.kind) {
    case HitKind::Elements: emit elementsPanelToggled(); break;
    case HitKind::ColorSwatch:
        // Toque sobre el color ya activo: editarlo ahí mismo (selector de color).
        if (h.index == m_activeColorIdx)
            emit customColorRequested(h.tool, anchorInParent);
        else
            emit colorSwatchSelected(h.tool, h.index);
        break;
    case HitKind::WidthSlot:
        if (h.index == m_activeWidthSlot)
            emit fineWidthRequested(h.tool, anchorInParent);
        else
            emit widthSlotSelected(h.tool, h.index);
        break;
    case HitKind::Tool: {
        const bool alreadyActive = (isPenGroup(h.tool) && isPenGroup(m_activeTool)) ||
                                   (isShapeGroup(h.tool) && isShapeGroup(m_activeTool)) ||
                                   (m_activeTool == h.tool);
        if (alreadyActive && h.hasSub)
            emit toolPanelToggled(h.tool, anchorInParent);
        else
            emit toolSelected(h.tool);
        break;
    }
    default: break;
    }
}

QRect EditorDetachedDock::anchorRectForTool(ToolType tool) const {
    for (const auto& h : m_hits) {
        if (h.kind == HitKind::Tool &&
            ((isPenGroup(tool) && isPenGroup(h.tool)) || (isShapeGroup(tool) && isShapeGroup(h.tool)) || h.tool == tool)) {
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
        }
    }
    return QRect(mapTo(parentWidget(), QPoint(0, 0)), size());
}

QRect EditorDetachedDock::activeColorAreaRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::ColorSwatch && h.index == m_activeColorIdx)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(mapTo(parentWidget(), QPoint(0, 0)), size());
}

QRect EditorDetachedDock::activeWidthSlotRect() const {
    for (const auto& h : m_hits)
        if (h.kind == HitKind::WidthSlot && h.index == m_activeWidthSlot)
            return QRect(mapTo(parentWidget(), h.rect.topLeft().toPoint()), h.rect.size().toSize());
    return QRect(mapTo(parentWidget(), QPoint(0, 0)), size());
}

// ---------------- EditorPageCapsule ----------------

EditorPageCapsule::EditorPageCapsule(QWidget* parent)
    : EditorGlassCard(parent) {
    setRole(Role::ContextCapsule);
    setCornerRadius(12.0);
#ifdef Q_OS_ANDROID
    setFixedSize(164, 38);
#else
    setFixedSize(142, 34);
#endif
    setMouseTracking(true);
    hide();
}

void EditorPageCapsule::setPageInfo(int current, int count) {
    m_current = std::max(1, current);
    m_count = std::max(1, count);
    update();
}

void EditorPageCapsule::setPagesPanelOpen(bool open) {
    if (m_panelOpen == open)
        return;
    m_panelOpen = open;
    update();
}

void EditorPageCapsule::paintEvent(QPaintEvent* event) {
    EditorGlassCard::paintEvent(event);
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

#ifdef Q_OS_ANDROID
    const QRectF rPrev(4, 4, 32, 30);
    const QRectF rLbl(38, 4, 54, 30);
    const QRectF rNext(94, 4, 32, 30);
    const QRectF rAdd(128, 4, 32, 30);
#else
    const QRectF rPrev(4, 4, 26, 26);
    const QRectF rLbl(32, 4, 50, 26);
    const QRectF rNext(84, 4, 26, 26);
    const QRectF rAdd(112, 4, 26, 26);
#endif
    const QRectF zones[4] = {rPrev, rLbl, rNext, rAdd};
    const bool enabledZone[4] = {m_current > 1, true, m_current < m_count, true};

    for (int i = 0; i < 4; ++i) {
        if (i == 1 && m_panelOpen) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.accent);
            p.drawRoundedRect(zones[i], 7.0, 7.0);
        } else if (m_hoverPart == i && enabledZone[i]) {
            p.setPen(Qt::NoPen);
            p.setBrush(m_pal.hover);
            p.drawRoundedRect(zones[i], 7.0, 7.0);
        }
    }

    QColor prevCol = m_pal.icon;
    if (m_current <= 1)
#ifdef Q_OS_ANDROID
        prevCol = m_pal.checkOff;
#else
        prevCol.setAlphaF(0.32);
#endif
    paintUiIcon(&p, rPrev.adjusted(7, 7, -7, -7), QStringLiteral("chevL"), prevCol);

    p.setFont(editorFont(11.5, QFont::DemiBold));
    p.setPen(m_panelOpen ? m_pal.accentFg : m_pal.text);
    p.drawText(rLbl, Qt::AlignCenter, QStringLiteral("%1 / %2").arg(m_current).arg(m_count));

    QColor nextCol = m_pal.icon;
    if (m_current >= m_count)
#ifdef Q_OS_ANDROID
        nextCol = m_pal.checkOff;
#else
        nextCol.setAlphaF(0.32);
#endif
    paintUiIcon(&p, rNext.adjusted(7, 7, -7, -7), QStringLiteral("chevR"), nextCol);

    paintUiIcon(&p, rAdd.adjusted(7, 7, -7, -7), QStringLiteral("plus"), m_pal.icon);
}

void EditorPageCapsule::mouseMoveEvent(QMouseEvent* event) {
    const qreal x = event->position().x();
#ifdef Q_OS_ANDROID
    int part = (x < 37) ? 0 : (x < 93 ? 1 : (x < 127 ? 2 : 3));
#else
    int part = (x < 31) ? 0 : (x < 83 ? 1 : (x < 111 ? 2 : 3));
#endif
    const bool enabled = (part == 0) ? (m_current > 1) : ((part == 2) ? (m_current < m_count) : true);
    if (!enabled)
        part = -1;
    if (part != m_hoverPart) {
        m_hoverPart = part;
        setCursor(part >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void EditorPageCapsule::leaveEvent(QEvent*) {
    if (m_hoverPart != -1) {
        m_hoverPart = -1;
        setCursor(Qt::ArrowCursor);
        update();
    }
}

void EditorPageCapsule::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton)
        return;
#ifdef Q_OS_ANDROID
    if (m_hoverPart != -1) {
        m_hoverPart = -1;
        update();
    }
#endif
    const qreal x = event->position().x();
#ifdef Q_OS_ANDROID
    if (x < 37) {
        if (m_current > 1) emit prevPageRequested();
    } else if (x < 93) {
        emit pagesPanelRequested();
    } else if (x < 127) {
        if (m_current < m_count) emit nextPageRequested();
    } else {
        emit addPageRequested();
    }
#else
    if (x < 31) {
        if (m_current > 1) emit prevPageRequested();
    } else if (x < 83) {
        emit pagesPanelRequested();
    } else if (x < 111) {
        if (m_current < m_count) emit nextPageRequested();
    } else {
        emit addPageRequested();
    }
#endif
}

} // namespace finily

