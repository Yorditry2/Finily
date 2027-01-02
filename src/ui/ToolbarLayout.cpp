#include "ui/FloatingToolbar.h"
#include "ui/Notices.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"
#include "platform/AudioSession.h"
#include "ui/CanvasWidget.h"
#include "ui/editor/EditorAudioPanel.h"
#include "ui/editor/EditorChrome.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/editor/EditorExportSheet.h"
#include "ui/editor/EditorHandwritingPanel.h"
#include "ui/editor/EditorLayersPopover.h"
#include "ui/editor/EditorMagnifier.h"
#include "ui/editor/EditorModals.h"
#include "ui/editor/EditorOptionsBar.h"
#include "ui/editor/EditorOverlayPills.h"
#include "ui/editor/EditorPagesPopover.h"
#include "ui/editor/EditorPagesViewer.h"
#include "ui/editor/EditorPaperSheet.h"
#include "ui/editor/EditorSheet.h"
#include "ui/editor/EditorSidePanels.h"
#include "ui/editor/EditorStepsPanel.h"
#include "ui/editor/EditorToolPanels.h"
#include "ui/editor/EditorToolsBar.h"
#include "ui/home/HomeMenu.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QTabletEvent>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>

namespace finily {

int edgeGap();

namespace {
bool toolDraws(ToolType t) {
    return t == ToolType::Pen || t == ToolType::Ballpoint || t == ToolType::Highlighter || t == ToolType::Laser
        || t == ToolType::Shape || t == ToolType::Lasso;
}

QPointF pointerPos(const QEvent* event) {
    return static_cast<const QSinglePointEvent*>(event)->position();
}
} // namespace

int FloatingToolbar::barsOn(ToolbarDockMode side) const { return int(m_dockMode == side) + int(m_optionsMode == side); }

// Pegadas al borde: cada una con las esquinas de su lado, o las dos sobre una franja si van arriba o apiladas.
void FloatingToolbar::seatBars() {
    m_strips.clear();
    const bool fixed = EditorBar::isFixed(), stacked = m_dockMode == ToolbarDockMode::Float && m_optionsMode == ToolbarDockMode::Float;
    pcSheetMargins() = kPcSheetMargins;
    // Si no cabe en la franja inferior, necesita su propio fondo sobre la hoja.
    const int bottomHeight = barsOn(ToolbarDockMode::Float) * EditorBar::thick();
    m_pageCapsule->setBare(fixed && !tabletUi() && bottomHeight > 0
                           && m_pageCapsule->y() >= height() - bottomHeight);
    if (fixed && !tabletUi()) { // en PC, un marco entero: cada borde con barra es una franja de lado a lado
        for (EditorBar* bar : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
            bar->setSeat(EditorBar::Seat::Strip);
            if ((bar == m_toolsBar ? m_dockMode : m_optionsMode) == ToolbarDockMode::Top && bar->isVisible() && bar->y() >= topBarHeight())
                m_strips.append(QRect(0, bar->y(), width(), bar->height()));
        }
        const int top = topBarHeight(), thick = EditorBar::thick();
        if (const int n = barsOn(ToolbarDockMode::Left))
            m_strips.append(QRect(0, top, n * thick, height() - top));
        if (const int n = barsOn(ToolbarDockMode::Right))
            m_strips.append(QRect(width() - n * thick, top, n * thick, height() - top));
        if (const int n = barsOn(ToolbarDockMode::Float))
            m_strips.append(QRect(0, height() - n * thick, width(), n * thick));
        SheetMargins& room = pcSheetMargins();
        room.side = std::max(room.side, std::max(barsOn(ToolbarDockMode::Left), barsOn(ToolbarDockMode::Right)) * thick + 12.0);
        room.bottom = std::max(room.bottom, barsOn(ToolbarDockMode::Float) * thick + 12.0);
        for (const QRect& strip : std::as_const(m_strips))
            if (strip.y() < height() / 2 && strip.height() <= thick)
                room.top = std::max(room.top, strip.bottom() + 13.0);
        return;
    }
    for (EditorBar* bar : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
        const ToolbarDockMode mode = bar == m_toolsBar ? m_dockMode : m_optionsMode;
        const bool strip = fixed && (mode == ToolbarDockMode::Top || (stacked && mode == ToolbarDockMode::Float));
        bar->setSeat(!fixed ? EditorBar::Seat::Loose : strip ? EditorBar::Seat::Strip : EditorBar::Seat::Edge);
        if (strip && bar->isVisible() && bar->y() >= topBarHeight())
            m_strips.append(QRect(0, bar->y(), width(), bar->height()));
    }
    if (tabletUi() && m_canvas) {
        int top = topBarHeight();
        for (EditorBar* bar : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)})
            if (bar->isVisible() && (bar == m_toolsBar ? m_dockMode : m_optionsMode) == ToolbarDockMode::Top)
                top = std::max(top, bar->geometry().bottom() + 1);
        m_canvas->setBarMargins(top + (fixed || top == 0 ? 0 : 8), height() - bottomFreeY() + (fixed ? 0 : 4));
    }
}

void FloatingToolbar::paintEvent(QPaintEvent*) {
    if (m_strips.isEmpty())
        return;
    QPainter p(this);
    const EditorPalette& pal = m_topBar->palette();
    if (!tabletUi()) {
        QRegion frame;
        for (const QRect& strip : std::as_const(m_strips))
            frame += strip;
        for (const QRect& r : frame)
            p.fillRect(r, pal.fixedBarSurface());
        // El filo, solo donde toca la hoja.
        const QRect sheet = (QRegion(rect().adjusted(0, topBarHeight(), 0, 0)) - frame).boundingRect();
        for (const QRect& line : {QRect(sheet.left() - 1, sheet.top(), 1, sheet.height()), QRect(sheet.right() + 1, sheet.top(), 1, sheet.height()),
                                  QRect(sheet.left() - 1, sheet.bottom() + 1, sheet.width() + 2, 1)})
            p.fillRect(line, pal.border);
        return;
    }
    for (const QRect& strip : std::as_const(m_strips)) {
        p.fillRect(strip, pal.surfaceSolid);
        p.fillRect(QRect(0, strip.y() > height() / 2 ? strip.top() : strip.bottom(), width(), 1), pal.border);
    }
}

void FloatingToolbar::positionAll() {
    const int W = width();
    const int H = height();
    if (W <= 0 || H <= 0)
        return;

    if (m_presentMode) {
        m_strips.clear();
        for (QWidget* w : {static_cast<QWidget*>(m_topBar), m_topLine,
                           static_cast<QWidget*>(m_toolsBar), static_cast<QWidget*>(m_optionsBar),
                           static_cast<QWidget*>(m_pageCapsule), static_cast<QWidget*>(m_zoomPill),
                           static_cast<QWidget*>(m_audioPill), static_cast<QWidget*>(m_magnifier),
                           static_cast<QWidget*>(m_magnifierFrame), static_cast<QWidget*>(m_elementsPanel),
                           static_cast<QWidget*>(m_stepsPanel),
                           static_cast<QWidget*>(m_pagesViewer)}) {
            if (w && w->isVisible())
                w->hide();
        }
        if (tabletUi() && m_canvas)
            m_canvas->setBarMargins(0, m_playing ? kPlayRoom : 0);
        if (m_presentPill && m_playing) {
            m_presentPill->hide();
        } else if (m_presentPill) {
            if (m_canvas)
                static_cast<EditorPresentPill*>(m_presentPill)->syncState(m_canvas->tool(), m_canvas->currentPageIndex(), m_canvas->pageCount());
            m_presentPill->move(std::max(10, W - m_presentPill->width() - 14),
                                std::max(10, H - m_presentPill->height() - 14));
            m_presentPill->show();
            m_presentPill->raise();
        }
        if (m_playing)
            placeAudiencePill((W + m_audiencePill->width()) / 2, H - m_audiencePill->height() - 18);
        else
            placeAudiencePill(W - 14, 14);
        m_toast->setArea(rect());
        if (m_confirm->isVisible())
            m_confirm->setGeometry(rect());
        for (EditorSheet* sheet : sheets())
            if (sheet->isVisible())
                sheet->setGeometry(rect());
        updateOverlayMask();
        if (const int h = topBarHeight(); h != m_lastTopBarHeight) {
            m_lastTopBarHeight = h;
            emit topBarHeightChanged();
        }
        return;
    }
    if (m_presentPill && m_presentPill->isVisible())
        m_presentPill->hide();

    const bool fixed = EditorBar::isFixed();
    const bool topHidden = tabletUi() && readAppSetting(QStringLiteral("toolbar/topHidden"), false).toBool();
    if (fixed)
        m_topBar->setGeometry(0, 0, W, 50);
    else
        m_topBar->setGeometry(edgeGap() - 1, edgeGap() - 1, W - 2 * edgeGap() + 2, 50);
    m_topBar->setVisible(!topHidden);
    m_topLine->setVisible(topHidden);
    m_topLine->move((W - m_topLine->width()) / 2, 0);
    const QRect gap = topHidden ? QRect() : m_topBar->freeSpan();
    const bool toolsAway = topHidden && m_dockMode == ToolbarDockMode::Top; // se van con la fila de arriba
    m_optionsBar->setToolButton(toolsAway);
    const bool stepping = tabletUi() && m_stepsPanel->isVisible(); // al animar no hacen falta opciones, y el panel va en su sitio
    const int space = fixed ? 0 : 10; // entre una barra y otra
    const int capGap = std::max(edgeGap(), tabletUi() ? 0 : 10);
    const int activeLeft = m_splitLeftOffset;
    const int activeRight = std::max(activeLeft + 260, W - m_splitRightWidth);
    // Reservar el lateral configurado aunque se oculte la segunda pieza.
    const int left = edgeGap() + (m_dockMode == ToolbarDockMode::Left || m_optionsMode == ToolbarDockMode::Left ? EditorBar::thick() + 10 : 0);
    const int right = W - edgeGap() - (m_dockMode == ToolbarDockMode::Right || m_optionsMode == ToolbarDockMode::Right ? EditorBar::thick() + 10 : 0);
    const int start = (topHidden ? 14 : topBarHeight() + space) + (m_canvas ? std::max(0,m_canvas->y()) : 0);
    int sideTop = start, rightEdge = activeRight - edgeGap();
    const bool split = m_splitLeftOffset > 0 || m_splitRightWidth > 0;
    if (m_canvas)
        syncPageCapsule(split);
    // En la tableta el zoom va con los dedos y las páginas, arriba; solo sale si hay a dónde volver.
    const bool showPgCap = m_canvas && (!tabletUi() || split || m_pageCapsule->hasReturnPage())
        && !(m_pagesViewer && m_pagesViewer->isVisible());

    // 1) Colocar primero las piezas horizontales (Arriba / Abajo) para que la cápsula
    //    inferior derecha pueda esquivarlas antes de acotar los docks verticales derechos.
    auto placeHoriz = [&](EditorBar* dock, ToolbarDockMode side, int offset) {
        if (side == ToolbarDockMode::Left || side == ToolbarDockMode::Right)
            return;
        dock->fitLength(std::max(1, right - left));
        if (dock->isEmpty() || (toolsAway && dock == m_toolsBar) || (stepping && dock == m_optionsBar)) {
            dock->hide();
            return;
        }
        const bool top = side == ToolbarDockMode::Top;
        const int centered = (W - dock->width()) / 2;
        int x = std::clamp(centered, left, std::max(left, right - dock->width()));
        int y = top ? start : H - edgeGap() - dock->height() - offset;
        if (top && offset) {
            y = toolsAway ? start : std::max(start, m_toolsBar->geometry().bottom() + 1 + (fixed ? 0 : 9));
        } else if (top && !gap.isEmpty() && !(tabletUi() && dock == m_optionsBar)) { // los lápices, debajo
            const int first = edgeGap() + gap.left() + 10;
            const int last = edgeGap() + gap.right() - 9 - dock->width();
            // En modo fijo el margen es cero. No recortar las puntas al compartir la cabecera.
            const int inlineY = m_topBar->y() + (m_topBar->height() - dock->height()) / 2;
            if (first <= centered && centered <= last && inlineY >= 0) {
                x = centered;
                y = inlineY;
            }
        }
        if (!top && !tabletUi() && showPgCap) // se corre lo justo para no empujar la cápsula de páginas hacia la hoja
            if (const int free = W - capGap - m_pageCapsule->width() - 10 - dock->width(); free >= left)
                x = std::min(x, free);
        dock->move(x, y);
        if (top) sideTop = std::max(start, y + dock->height() + space);
        dock->show();
    };
    placeHoriz(m_toolsBar, m_dockMode, 0);
    placeHoriz(m_optionsBar, m_optionsMode, m_optionsMode == m_dockMode ? EditorBar::thick() + (fixed ? 0 : 8) : 0);
    if (m_imeBottomPx > 0 && m_optionsBar->isVisible() && m_optionsMode == ToolbarDockMode::Float) {
        if (QWidget* fw = QApplication::focusWidget(); fw && m_optionsBar->isAncestorOf(fw)) {
            const int liftedY = std::min(m_optionsBar->y(),
                                         std::max(start, H - m_imeBottomPx - m_optionsBar->height() - 10));
            m_optionsBar->move(m_optionsBar->x(), liftedY);
        }
    }

    // 2) Colocar la cápsula inferior derecha (páginas + zoom), subiéndola si tocaría una pieza en Abajo.
    if (showPgCap) {
        const int px = std::max(edgeGap(), W - capGap - m_pageCapsule->width());
        int py = H - capGap - m_pageCapsule->height();
        if (fixed && !tabletUi() && barsOn(ToolbarDockMode::Float) == 1) // centrada en la franja de abajo
            py = H - (EditorBar::thick() + m_pageCapsule->height()) / 2;
        for (int pass = 0; pass < 3; ++pass) {
            bool moved = false;
            for (EditorBar* dock : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
                const ToolbarDockMode mode = (dock == m_toolsBar) ? m_dockMode : m_optionsMode;
                if (mode != ToolbarDockMode::Float || !dock->isVisible())
                    continue;
                if (dock->geometry().intersects(QRect(QPoint(px, py), m_pageCapsule->size()))) {
                    py = dock->y() - m_pageCapsule->height() - 10;
                    moved = true;
                }
            }
            if (!moved)
                break;
        }
        py = std::max(sideTop, py);
        m_pageCapsule->move(px, py);
        m_pageCapsule->show();
    } else {
        m_pageCapsule->hide();
    }

    // 3) Colocar las piezas verticales (Izquierda / Derecha) respetando siempre la cápsula inferior derecha
    //    con una cota independiente de si la segunda pieza está oculta en la herramienta actual.
    const int capPx = std::max(edgeGap(), W - capGap - m_pageCapsule->width());
    const bool bottomMayLiftCap = showPgCap
        && (m_dockMode == ToolbarDockMode::Float || m_optionsMode == ToolbarDockMode::Float)
        && (W / 2 + 550 > capPx); // media barra de las más largas
    const int reservedCapY = bottomMayLiftCap
        ? std::min(m_pageCapsule->y(), H - edgeGap() - EditorBar::thick() - 10 - m_pageCapsule->height())
        : m_pageCapsule->y();
    auto placeVert = [&](EditorBar* dock, ToolbarDockMode side, int offset) {
        if (side != ToolbarDockMode::Left && side != ToolbarDockMode::Right)
            return;
        const int bottomLimit = (side == ToolbarDockMode::Right && m_pageCapsule->isVisible())
            ? (reservedCapY - 10)
            : (H - edgeGap());
        dock->fitLength(std::max(1, bottomLimit - start));
        if (dock->isEmpty() || (stepping && dock == m_optionsBar)) {
            dock->hide();
            return;
        }
        const int in = edgeGap() + offset;
        dock->move(side == ToolbarDockMode::Left ? in : W - in - dock->width(),
                   std::clamp((H - dock->height()) / 2, start, std::max(start, bottomLimit - dock->height())));
        if (side == ToolbarDockMode::Right)
            rightEdge = std::min(rightEdge, dock->x() - 10);
        dock->show();
    };
    placeVert(m_toolsBar, m_dockMode, 0);
    placeVert(m_optionsBar, m_optionsMode, m_optionsMode == m_dockMode ? EditorBar::thick() + (fixed ? 0 : 8) : 0);

    if (m_elementsPanel->isVisible())
        placeSidePanel(m_elementsPanel);
    if (m_stepsPanel->isVisible())
        placeStepsPanel();
    if (m_pagesViewer && m_pagesViewer->isVisible())
        m_pagesViewer->setGeometry(rect());

    const int topPillY = topHidden ? 24 : std::max(topBarHeight() + (fixed ? 8 : 16), sideTop + 4);
    if (m_audioPill && m_audioSession && m_audioSession->isRecordingOrPaused()) {
        if (sheetOpen() || (m_pagesViewer && m_pagesViewer->isVisible())) {
            m_audioPill->hide();
        } else {
            m_audioPill->move((W - m_audioPill->width()) / 2, topPillY);
            m_audioPill->show();
            m_audioPill->raise();
        }
    } else if (m_audioPill && m_audioPill->isVisible()) {
        m_audioPill->hide();
    }

    placeAudiencePill(rightEdge, topPillY);

    if (m_zoomPill) {
        if (!tabletUi() || sheetOpen() || (m_pagesViewer && m_pagesViewer->isVisible())) {
            if (m_zoomPill->isVisible())
                m_zoomPill->hide();
        } else if (m_zoomPill->isVisible()) {
            const int zTop = (m_audioPill && m_audioPill->isVisible())
                ? (m_audioPill->geometry().bottom() + 8)
                : topPillY;
            m_zoomPill->move((W - m_zoomPill->width()) / 2, zTop);
            m_zoomPill->raise();
        }
    }

    if (m_magnifier && m_magnifier->isOpen()) {
        const bool blocked = sheetOpen() || (m_pagesViewer && m_pagesViewer->isVisible());
        if (blocked) {
            m_magnifier->hide();
            if (m_magnifierFrame)
                m_magnifierFrame->hide();
        } else {
            const int mw = std::max(320, activeRight - m_splitLeftOffset);
            const int mh = m_magnifier->preferredHeight(H);
            const int my = m_magnifier->preferredY(H, start, mh);
            m_magnifier->setGeometry(m_splitLeftOffset, my, mw, mh);
            m_magnifier->show();
            m_magnifier->raise();
            if (m_magnifierFrame && m_canvas) {
                m_magnifierFrame->syncFrom(m_magnifier, m_canvas);
                m_magnifierFrame->raise();
            }
            for (EditorBar* dock : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
                const ToolbarDockMode mode = (dock == m_toolsBar) ? m_dockMode : m_optionsMode;
                if (mode == ToolbarDockMode::Float && dock->isVisible() && dock->geometry().intersects(m_magnifier->geometry()))
                    dock->move(dock->x(), std::max(start, m_magnifier->y() - dock->height() - 10));
            }
        }
    } else if (m_magnifierFrame && m_magnifierFrame->isVisible()) {
        m_magnifierFrame->hide();
    }

    if (m_openPopover && m_openPopover->isVisible()) {
        positionFloatingCard(m_openPopover, m_openPopoverAnchor);
    }

    // Abajo del todo, a la altura del zoom; por encima si ahí ya hay barras o la ventana es estrecha.
    const bool busy = m_splitLeftOffset > 0 || m_splitRightWidth > 0 || W < 1260 || bottomFreeY() < H - edgeGap();
    const int toastBottom = busy ? std::min(H - edgeGap() - tokens::size::Bar, bottomFreeY()) : H;
    m_toast->setArea(QRect(m_splitLeftOffset, 0, activeRight - m_splitLeftOffset, toastBottom));
    if (m_confirm->isVisible())
        m_confirm->setGeometry(rect());
    for (EditorSheet* sheet : sheets())
        if (sheet->isVisible())
            sheet->setGeometry(rect());

    seatBars();
    updateOverlayMask();
    if (const int h = topBarHeight(); h != m_lastTopBarHeight) {
        m_lastTopBarHeight = h;
        emit topBarHeightChanged();
    }
}

void FloatingToolbar::updateOverlayMask() {
    if (m_updatingMask)
        return;
    m_updatingMask = true;

    const bool fullCover = sheetOpen() ||
        (m_pagesViewer && m_pagesViewer->isVisible()) ||
        m_confirm->isVisible() || m_dropdownMenu->isVisible() || m_sheetMenu->isVisible();

    QRegion region;
    for (const QRect& strip : std::as_const(m_strips))
        region += strip;
    if (fullCover) {
        region = QRegion(rect());
    } else {
        for (QWidget* w : {static_cast<QWidget*>(m_topBar),
                           static_cast<QWidget*>(m_toolsBar), static_cast<QWidget*>(m_optionsBar),
                           static_cast<QWidget*>(m_pageCapsule),
                           static_cast<QWidget*>(m_zoomPill),
                           static_cast<QWidget*>(m_audioPill),
                           m_presentPill,
                           m_audiencePill,
                           static_cast<QWidget*>(m_magnifier),
                           static_cast<QWidget*>(m_magnifierFrame),
                           static_cast<QWidget*>(m_tooltipPill),
                           static_cast<QWidget*>(m_toast),
                           static_cast<QWidget*>(m_elementsPanel),
                           static_cast<QWidget*>(m_stepsPanel),
                           m_topLine, m_dockHint}) {
            if (w && w->isVisibleTo(this)) {
                const QPoint tl = (w->parentWidget() == this) ? w->pos() : w->mapTo(this, QPoint(0, 0));
                const auto* bar = qobject_cast<EditorBar*>(w);
                if ((bar && bar->seat() == EditorBar::Seat::Loose) || w == m_pageCapsule || w == m_zoomPill || w == m_audioPill || w == m_presentPill || w == m_audiencePill) {
                    const QRect exp = QRect(tl, w->size()).adjusted(-2, -2, 2, 2);
                    const int rad = std::clamp(int(std::lround((w == m_pageCapsule ? 25.0 : w == m_audiencePill ? w->height() * 0.5 : (w == m_zoomPill || w == m_audioPill || w == m_presentPill) ? 19.0 : std::min(w->width(), w->height()) * 0.5))) + 2,
                                               0, std::min(exp.width(), exp.height()) / 2);
                    const int d = rad * 2;
                    region += QRegion(exp.left() + rad, exp.top(), std::max(0, exp.width() - d), exp.height());
                    region += QRegion(exp.left(), exp.top() + rad, exp.width(), std::max(0, exp.height() - d));
                    region += QRegion(QRect(exp.left(), exp.top(), d, d), QRegion::Ellipse);
                    region += QRegion(QRect(exp.right() - d + 1, exp.top(), d, d), QRegion::Ellipse);
                    region += QRegion(QRect(exp.left(), exp.bottom() - d + 1, d, d), QRegion::Ellipse);
                    region += QRegion(QRect(exp.right() - d + 1, exp.bottom() - d + 1, d, d), QRegion::Ellipse);
                    continue;
                }
                if ((w == m_topBar || w == m_magnifierFrame) && !w->mask().isEmpty()) {
                    region += w->mask().translated(tl);
                    continue;
                }
                region += QRect(tl, w->size());
            }
        }
        for (const QPointer<EditorGlassCard>& card : std::as_const(m_glassCards)) {
            if (card && card != m_topBar && card != m_toolsBar && card != m_optionsBar
                && card != m_pageCapsule && card->isVisibleTo(this)) {
                const QPoint tl = card->mapTo(this, QPoint(0, 0));
                region += QRect(tl, card->size());
            }
        }
    }

    if (region != m_lastOverlayMask) {
        const QRegion removed = m_lastOverlayMask - region;
        m_lastOverlayMask = region;
        setMask(region);
        update();
        if (!removed.isEmpty()) {
            const QRect exposed = removed.boundingRect().adjusted(-6, -6, 6, 6);
            if (m_canvas)
                m_canvas->update(exposed);
            if (parentWidget())
                parentWidget()->update(exposed);
        }
    }
    m_updatingMask = false;
}

// Sitio para lo que se pone desde Elementos: en el trozo de hoja más holgado que el panel deja a la vista.
QPointF FloatingToolbar::panelDropPoint(const QWidget* panelWidget, int nth) const {
    const auto toCanvas = [this](const QWidget* w) {
        return QRectF(m_canvas->mapFromGlobal(w->mapToGlobal(QPoint(0, 0))), QSizeF(w->size()));
    };
    QRectF view(m_canvas->rect());
    if (m_topBar->isVisible())
        view.setTop(std::max(view.top(), toCanvas(m_topBar).bottom() + 8.0));
    const QRectF panel = (panelWidget && panelWidget->isVisible())
        ? toCanvas(panelWidget).adjusted(-12.0, -12.0, 12.0, 12.0)
        : QRectF();
    QRectF sheet;
    if (const PageData* page = m_canvas->pageDataAt(m_canvas->currentPageIndex())) {
        sheet = !page->notesSheetRect.isEmpty() ? page->notesSheetRect : sheetRectForPageFormat(m_canvas->pageFormat());
        for (const ImageItem& image : page->images)
            if (image.isPdfPage && !image.rect.isEmpty())
                sheet = image.rect;
    }
    const Viewport vp = m_canvas->viewport();
    const QRectF onScreen = sheet.isEmpty()
        ? view : QRectF(sheet.topLeft() * vp.zoom + QPointF(vp.x, vp.y), sheet.size() * vp.zoom).intersected(view);
    if (panel.isEmpty())
        return onScreen.isEmpty() ? view.center() : onScreen.center();

    const auto roomiest = [&panel](const QRectF& area) {
        QRectF best;
        for (QRectF r : {QRectF(area.topLeft(), QPointF(panel.left(), area.bottom())),
                         QRectF(QPointF(panel.right(), area.top()), area.bottomRight()),
                         QRectF(QPointF(area.left(), panel.bottom()), area.bottomRight()),
                         QRectF(area.topLeft(), QPointF(area.right(), panel.top()))}) {
            r = r.intersected(area);
            if (r.width() > 0.0 && r.height() > 0.0
                && std::min(r.width(), r.height()) > std::min(best.width(), best.height()))
                best = r;
        }
        return best;
    };
    QRectF free = roomiest(onScreen);
    if (std::min(free.width(), free.height()) < 140.0) // casi no se ve hoja: mejor fuera que debajo del panel
        free = roomiest(view);
    if (free.isEmpty())
        return view.center();
    // Sitios repartidos por esa zona, del centro hacia fuera; al llenarse se vuelve a empezar un poco corrido.
    const int cols = std::max(1, int(free.width() / 210.0));
    const int rows = std::max(1, int(free.height() / 170.0));
    QVector<QPointF> spots;
    for (int r = 0; r < rows; ++r)
        for (int c = 0; c < cols; ++c)
            spots.append(QPointF(free.left() + (c + 0.5) * free.width() / cols, free.top() + (r + 0.5) * free.height() / rows));
    const auto fromCenter = [&free](const QPointF& p) { return QLineF(p, free.center()).length(); };
    std::stable_sort(spots.begin(), spots.end(),
                     [&](const QPointF& a, const QPointF& b) { return fromCenter(a) < fromCenter(b) - 0.5; });
    const double again = double(nth / spots.size() % 4) * 24.0;
    return spots.at(nth % spots.size()) + QPointF(again, again);
}

void FloatingToolbar::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    positionAll();
}

void FloatingToolbar::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    positionAll();
}

void FloatingToolbar::tabletEvent(QTabletEvent* event) {
    event->ignore();
}

// Al acercarse el cursor, la barra de abajo despierta antes de llegar a ella; escribiendo cerca, no.
void FloatingToolbar::followPointer(QEvent* event) {
    const QEvent::Type type = event->type();
    const bool press = type == QEvent::MouseButtonPress || type == QEvent::TabletPress;
    if (!press && type != QEvent::MouseMove && type != QEvent::TabletMove)
        return;
    constexpr int kNear = 48;
    const bool drawing = press || static_cast<QSinglePointEvent*>(event)->buttons() != Qt::NoButton;
    const QPoint at = mapFromGlobal(m_canvas->mapToGlobal(pointerPos(event).toPoint()));
    for (EditorBar* bar : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
        if (!drawing && bar->geometry().adjusted(-kNear, -kNear, kNear, kNear).contains(at))
            bar->wake();
        else
            bar->rest();
    }
}

bool FloatingToolbar::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::ChildAdded) {
        auto* ce = static_cast<QChildEvent*>(event);
        if (auto* w = qobject_cast<QWidget*>(ce->child())) {
            if (qobject_cast<EditorGlassCard*>(w))
                w->installEventFilter(this);
            for (EditorGlassCard* card : w->findChildren<EditorGlassCard*>())
                card->installEventFilter(this);
        }
    } else if (!m_updatingMask && watched != this && watched != m_canvas
               && (event->type() == QEvent::Show || event->type() == QEvent::Hide
                   || event->type() == QEvent::Move || event->type() == QEvent::Resize)
               && qobject_cast<EditorGlassCard*>(watched)) {
        updateOverlayMask();
    }
    if (event->type() == QEvent::MouseButtonPress) {
        if (auto* w = qobject_cast<QWidget*>(watched)) {
            if (w == m_settingsModal && m_openPopover && m_openPopover->isVisible())
                closeTransientPopovers();
        }
    }
    if (event->type() == QEvent::ShortcutOverride && qobject_cast<QLineEdit*>(watched)) {
        auto* ke = static_cast<QKeyEvent*>(event);
        if (ke->modifiers() == Qt::NoModifier || ke->modifiers() == Qt::ShiftModifier) {
            const int k = ke->key();
            if ((k >= Qt::Key_A && k <= Qt::Key_Z) || (k >= Qt::Key_0 && k <= Qt::Key_9) ||
                k == Qt::Key_Space || k == Qt::Key_Backspace || k == Qt::Key_Delete ||
                k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Escape) {
                ke->accept();
                return true;
            }
        }
    }
    if (watched == m_canvas) {
        followPointer(event);
        if (m_dropper && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::TabletPress)) {
            const auto picked = std::exchange(m_dropper, {});
            const QPoint rawAt = pointerPos(event).toPoint();
            const QPoint at(std::clamp(rawAt.x(), 0, std::max(0, m_canvas->width() - 1)),
                            std::clamp(rawAt.y(), 0, std::max(0, m_canvas->height() - 1)));
            const QImage sample = m_canvas->grab(QRect(at, QSize(1, 1))).toImage();
            const QColor color = !sample.isNull() ? sample.pixelColor(0, 0) : QColor();
            m_swallowNextCanvasRelease = true; // ese toque no dibuja
            m_swallowTimer.restart();
            event->accept();
            m_toast->dismiss();
            if (color.isValid())
                picked(color);
            return true;
        }
        if (m_closingTap && (event->type() == QEvent::MouseMove || event->type() == QEvent::TabletMove)) {
            m_closingTap = QLineF(pointerPos(event), m_closingTapAt).length() < 6.0;
        } else if (m_closingTap && (event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::TabletRelease)) {
            m_closingTap = false;
            m_canvas->cancelInteraction(); // solo era un toque para cerrar: no deja un punto
        }
        if (event->type() == QEvent::Resize) {
            positionAll();
        } else if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::TabletPress) {
            // Con la tira de páginas abierta se sigue escribiendo.
            const bool anyPop = m_openPopover && m_openPopover->isVisible() && !m_openPopover->property("edgeStrip").toBool();
            if (anyPop) {
                closeTransientPopovers();
                // Dibujando, el trazo que cierra el menú también vale: nada de repetirlo.
                if (toolDraws(m_canvas->tool()) && !m_canvas->isDrawingPolyline()) {
                    m_closingTapAt = pointerPos(event);
                    m_closingTap = true;
                    return false;
                }
                // Sin nada elegido ni a medio escribir, ese toque ya elige o empieza un texto.
                if ((m_canvas->tool() == ToolType::Text || m_canvas->tool() == ToolType::Select) && !m_writing && !m_canvas->hasSelection())
                    return false;
                m_swallowNextCanvasRelease = true;
                m_swallowTimer.restart();
                if (event->type() == QEvent::TabletPress)
                    static_cast<QTabletEvent*>(event)->accept();
                return true;
            }
            if (m_swallowNextCanvasRelease && m_swallowTimer.isValid() && m_swallowTimer.elapsed() < 1200) {
                if (event->type() == QEvent::TabletPress)
                    static_cast<QTabletEvent*>(event)->accept();
                return true;
            }
            m_swallowNextCanvasRelease = false;
        } else if (m_swallowNextCanvasRelease) {
            if (!m_swallowTimer.isValid() || m_swallowTimer.elapsed() >= 1200) {
                m_swallowNextCanvasRelease = false;
            } else if (event->type() == QEvent::MouseMove || event->type() == QEvent::TabletMove
                       || event->type() == QEvent::MouseButtonDblClick) {
                if (event->type() == QEvent::TabletMove)
                    static_cast<QTabletEvent*>(event)->accept();
                return true;
            } else if (event->type() == QEvent::MouseButtonRelease || event->type() == QEvent::TabletRelease) {
                if (event->type() == QEvent::TabletRelease)
                    static_cast<QTabletEvent*>(event)->accept();
                QTimer::singleShot(80, this, [this] { m_swallowNextCanvasRelease = false; });
                return true;
            }
        }
    }
    return QWidget::eventFilter(watched, event);
}

void FloatingToolbar::openMenuAt(const QRect& anchor, const QVector<EditorDropdownItem>& items,
                                 std::function<void(int)> cb) {
    closeTransientPopovers();
    openMenuOver(anchor, items, std::move(cb));
}

void FloatingToolbar::placeOpenCard() {
    if (m_openPopover && m_openPopover->isVisible())
        positionFloatingCard(m_openPopover, m_openPopoverAnchor);
}

void FloatingToolbar::openMenuOver(const QRect& anchor, const QVector<EditorDropdownItem>& items,
                                   std::function<void(int)> cb) {
    m_dropdownMenu->openMenu(items, anchor, size(),
                             [this, cb = std::move(cb)](int id) {
                                 updateOverlayMask();
                                 cb(id);
                             });
    updateOverlayMask();
}

void FloatingToolbar::openCardAt(const QRect& anchor, EditorGlassCard* card) {
    if (!m_glassCards.contains(card)) {
        m_glassCards.append(card);
        card->installEventFilter(this);
        for (QLineEdit* edit : card->findChildren<QLineEdit*>())
            edit->installEventFilter(this);
    }
    closeTransientPopovers();
    showToolCard(card, anchor);
}

void FloatingToolbar::openDocPicker(const QRect& anchor, const QString& title, const QString& sameLabel,
                                    const QString& exceptPath, std::function<void(const QString&)> picked,
                                    bool canCreate) {
    const bool wasOpen = isCardOpen(m_docsPopover) && m_docPicked;
    closeTransientPopovers();
    m_docPicked = {};
    if (wasOpen)
        return;
    QVector<NotebookMeta> docs = LibraryStore::listAllNotebooksRecursive();
    std::sort(docs.begin(), docs.end(), [](const NotebookMeta& a, const NotebookMeta& b) { return a.modified > b.modified; });
    const QString except = QFileInfo(exceptPath).canonicalFilePath();
    QVector<EditorTabItem> items;
    items.reserve(docs.size());
    for (const NotebookMeta& doc : std::as_const(docs)) {
        if (!except.isEmpty() && QFileInfo(doc.path).canonicalFilePath() == except)
            continue;
        EditorTabItem item;
        item.title = doc.title.isEmpty() ? QFileInfo(doc.path).completeBaseName() : doc.title;
        item.isBoard = !doc.hasPdf && doc.pageFormat == PageFormat::Infinite;
        item.isPdf = doc.hasPdf;
        item.filePath = doc.path;
        items.append(item);
    }
    m_docPicked = std::move(picked);
    m_docsPopover->configurePicker(title, sameLabel, items, canCreate);
    showToolCard(m_docsPopover, anchor);
}

QRect FloatingToolbar::splitButtonRect() const {
    return m_topBar->splitButtonRect();
}

int FloatingToolbar::bottomFreeY() const {
    int y = height() - edgeGap();
    if (m_magnifier && m_magnifier->isVisible() && m_magnifier->geometry().bottom() >= height() - 40)
        y = std::min(y, m_magnifier->y() - 10);
    if (m_dockMode == ToolbarDockMode::Float && m_toolsBar->isVisible())
        y = std::min(y, m_toolsBar->y() - 10);
    if (m_optionsMode == ToolbarDockMode::Float && m_optionsBar->isVisible())
        y = std::min(y, m_optionsBar->y() - 10);
    return y;
}

void FloatingToolbar::setImeBottomInset(int px) {
    const int next = std::max(0, px);
    if (m_imeBottomPx == next)
        return;
    m_imeBottomPx = next;
    if (isVisible())
        positionAll();
}

int FloatingToolbar::zoomCapsuleLeft() const {
    return m_pageCapsule && m_pageCapsule->isVisible() ? m_pageCapsule->x() : width();
}

void FloatingToolbar::setSplitViewOpen(bool open) {
    if (m_topBar)
        m_topBar->setSplitViewOpen(open);
}

void FloatingToolbar::setSplitBounds(int leftOffsetPx, int rightWidthPx) {
    const int l = std::max(0, leftOffsetPx);
    const int r = std::max(0, rightWidthPx);
    if (m_splitLeftOffset == l && m_splitRightWidth == r)
        return;
    m_splitLeftOffset = l;
    m_splitRightWidth = r;
    positionAll();
}

int FloatingToolbar::topBarHeight() const {
    return (m_topBar && !m_topBar->isHidden()) ? m_topBar->geometry().bottom()+1 : 0;
}


} // namespace finily
