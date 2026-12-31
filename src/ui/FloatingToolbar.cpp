#include "ui/FloatingToolbar.h"
#include "ui/Motion.h"
#include "ui/Notices.h"

#include "ui/ToolShortcuts.h"

#include "core/Utils.h"
#include "engine/LibraryStore.h"
#ifdef Q_OS_ANDROID
#include "platform/AndroidPlatform.h"
#include <QCoreApplication>
#include <QJniObject>
#endif
#include "platform/AudioSession.h"
#include "ui/CanvasWidget.h"
#include "ui/PointerLibrary.h"
#include "ui/UiIcons.h"
#include "ui/editor/EditorAudioPanel.h"
#include "ui/editor/EditorLayersPopover.h"
#include "ui/AudienceView.h"
#include "ui/editor/EditorChrome.h"
#include "ui/editor/EditorColorPopover.h"
#include "ui/editor/EditorEdgeMarkCapsule.h"
#include "ui/editor/EditorExportSheet.h"
#include "ui/editor/EditorHandwritingPanel.h"
#include "ui/editor/EditorMagnifier.h"
#include "ui/editor/EditorPackSheet.h"
#include "ui/editor/EditorPaperSheet.h"
#include "ui/editor/EditorModals.h"
#include "ui/editor/EditorOptionsBar.h"
#include "ui/editor/EditorPagesPopover.h"
#include "ui/editor/EditorPagesViewer.h"
#include "ui/editor/EditorPenEditor.h"
#include "ui/editor/EditorSheet.h"
#include "ui/editor/EditorSidePanels.h"
#include "ui/editor/EditorStepsPanel.h"
#include "ui/editor/EditorToolPanels.h"
#include "ui/editor/EditorToolsBar.h"
#include "ui/home/HomeMenu.h"
#include "ui/home/HomeTheme.h"
#include "ui/home/NewBoardSheet.h"
#include "ui/home/NewNotebookSheet.h"

#include <QApplication>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QKeyEvent>
#include <QSignalBlocker>
#include <QLineEdit>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QShortcut>
#include <QTabletEvent>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>

namespace finily {

namespace {
bool toolDraws(ToolType t) {
    return t == ToolType::Pen || t == ToolType::Ballpoint || t == ToolType::Highlighter || t == ToolType::Laser
        || t == ToolType::Shape || t == ToolType::Lasso;
}

QPointF pointerPos(const QEvent* event) {
    return static_cast<const QSinglePointEvent*>(event)->position();
}

// Cápsula mínima para presentar en tableta: pluma, láser, borrador, cambio de página, contraer y salir.
class EditorPresentPill : public QWidget {
public:
    explicit EditorPresentPill(QWidget* parent = nullptr) : QWidget(parent) {
        m_pal = editorPaletteFor(false);
        setCursor(Qt::PointingHandCursor);
        updateSize();
        hide();
    }

    std::function<void(ToolType)> onSelectTool;
    std::function<void(int)> onPageStep;
    std::function<void()> onExit;
    std::function<void()> onLayoutChanged;

    void applyEditorTheme(bool dark) {
        m_dark = dark;
        m_pal = editorPaletteFor(dark);
        update();
    }

    void syncState(ToolType tool, int page, int totalPages) {
        m_tool = tool;
        m_page = page;
        m_totalPages = std::max(1, totalPages);
        update();
    }

    void setCollapsed(bool collapsed) {
        if (m_collapsed == collapsed)
            return;
        m_collapsed = collapsed;
        updateSize();
        if (onLayoutChanged)
            onLayoutChanged();
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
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

    void mouseReleaseEvent(QMouseEvent* event) override {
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

    void tabletEvent(QTabletEvent* event) override {
        event->ignore();
    }

private:
    void updateSize() { setFixedSize(m_collapsed ? 36 : 292, m_collapsed ? 36 : 38); }
    static QRectF slotRect(int i) { return QRectF(8.0 + i * 32.0, 4.0, 30.0, 30.0); }
    static QRectF prevRect() { return QRectF(112.0, 4.0, 30.0, 30.0); }
    static QRectF nextRect() { return QRectF(186.0, 4.0, 30.0, 30.0); }
    static QRectF collapseRect() { return QRectF(224.0, 4.0, 30.0, 30.0); }
    static QRectF exitRect() { return QRectF(256.0, 4.0, 30.0, 30.0); }

    EditorPalette m_pal;
    bool m_dark = false;
    bool m_collapsed = false;
    ToolType m_tool = ToolType::Pen;
    int m_page = 0;
    int m_totalPages = 1;
};

// Mientras los alumnos miran: atrás, siguiente, pausa, volver a empezar la página y terminar.
class AudiencePill : public QWidget {
public:
    enum Action { Previous, Next, Pause, Zoom, Order, Restart, Close, kCount };

    explicit AudiencePill(QWidget* parent) : QWidget(parent), m_pal(editorPaletteFor(false)) {
        setObjectName(QStringLiteral("audiencePill"));
        setCursor(Qt::PointingHandCursor);
        setMouseTracking(true);
        setFixedSize(int(buttonRect(Close).right()) + (tabletUi() ? 6 : 8), tabletUi() ? 56 : 38);
        hide();
    }

    std::function<void(Action)> onAction;

    static QRectF buttonRect(int action) {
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

    void applyEditorTheme(bool dark) {
        m_pal = editorPaletteFor(dark);
        update();
    }
    void setPaused(bool paused) {
        m_paused = paused;
        update();
    }
    void setZoomed(bool zoomed) {
        if (std::exchange(m_zoomed, zoomed) != zoomed)
            update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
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
        p.drawText(next, Qt::AlignCenter, FloatingToolbar::tr("Siguiente"));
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
    void mouseMoveEvent(QMouseEvent* event) override {
        const QString tips[kCount] = {FloatingToolbar::tr("Ocultar lo último"), {},
                                      m_paused ? FloatingToolbar::tr("Seguir") : FloatingToolbar::tr("Pausar lo que ven"),
                                      m_zoomed ? FloatingToolbar::tr("Que vean toda la hoja") : FloatingToolbar::tr("Acercar a los alumnos"),
                                      FloatingToolbar::tr("Orden de la clase"),
                                      FloatingToolbar::tr("Empezar la página de nuevo"), FloatingToolbar::tr("Terminar")};
        const int at = actionAt(event->position());
        setToolTip(at < 0 ? QString() : tips[at]);
    }
    void mousePressEvent(QMouseEvent* event) override { event->accept(); }
    void mouseReleaseEvent(QMouseEvent* event) override {
        const int at = actionAt(event->position());
        if (event->button() == Qt::LeftButton && at >= 0 && onAction)
            onAction(Action(at));
    }
    void tabletEvent(QTabletEvent* event) override { event->ignore(); }

private:
    static int actionAt(const QPointF& at) {
        for (int i = 0; i < kCount; ++i)
            if (buttonRect(i).contains(at))
                return i;
        return -1;
    }

    EditorPalette m_pal;
    bool m_paused = false;
    bool m_zoomed = false;
};

// Lo que ocupan abajo los botones al reproducir en la tableta.
constexpr int kPlayRoom = 88;

// El hueco donde caería una barra al soltarla.
class DockHint : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        QColor blue = editorPaletteFor(false).accent;
        p.setPen(QPen(blue, 1.5, Qt::DashLine));
        blue.setAlphaF(0.10f);
        p.setBrush(blue);
        const qreal radius = std::min(width(), height()) * 0.5 - 1.0;
        p.drawRoundedRect(QRectF(rect()).adjusted(1.0, 1.0, -1.0, -1.0), radius, radius);
    }
};
// Lo que queda de la barra de arriba al esconderla: tocarla o deslizarla hacia abajo la trae.
class TopLine : public QWidget {
public:
    explicit TopLine(QWidget* parent) : QWidget(parent) {
        setFixedSize(160, 24);
        hide();
    }
    std::function<void()> onPulled;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x8B, 0x8B, 0x92));
        p.drawRoundedRect(QRectF(width() / 2.0 - 22.0, 5.0, 44.0, 4.0), 2.0, 2.0);
    }
    void mousePressEvent(QMouseEvent* event) override { event->accept(); }
    void mouseReleaseEvent(QMouseEvent*) override { onPulled(); }
};
} // namespace

// Todo lo que flota deja el mismo hueco hasta el borde.
int edgeGap() {
    return !tabletUi() ? 14 : EditorBar::isFixed() ? 0 : 20; // la tableta reserva el borde para sus gestos
}
int cardGap() { return std::max(edgeGap(), 10); } // lo que se abre encima nunca toca el borde

FloatingToolbar::FloatingToolbar(CanvasWidget* canvas, QWidget* parent)
    : QWidget(parent),
      m_canvas(canvas) {
    setObjectName(QStringLiteral("finilyToolbarOverlay"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_StyledBackground, false);
    setAutoFillBackground(false);
    setMouseTracking(true);

    // Las barras estrenan sitio: herramientas a la izquierda (arriba en la tableta) y opciones abajo. Después, donde se dejen.
    const int kLayout = tabletUi() ? 10 : 9;
    if (readAppSetting(QStringLiteral("toolbar/layout"), 0).toInt() < kLayout) {
        writeAppSetting(QStringLiteral("toolbar/layout"), kLayout);
        writeAppSetting(QStringLiteral("toolbar/dockMode"), int(tabletUi() ? ToolbarDockMode::Top : ToolbarDockMode::Left));
        writeAppSetting(QStringLiteral("toolbar/optionsMode"), int(ToolbarDockMode::Float));
    }
    m_dockMode = ToolbarDockMode(std::clamp(readAppSetting(QStringLiteral("toolbar/dockMode"), 1).toInt(), 0, 3));
    m_optionsMode = ToolbarDockMode(std::clamp(readAppSetting(QStringLiteral("toolbar/optionsMode"), 2).toInt(), 0, 3));
    m_openDocsMode = std::clamp(readAppSetting(QStringLiteral("toolbar/openDocsMode"), 0).toInt(), 0, 1);
    m_pageNavDir = PageNavDirection(std::clamp(readAppSetting(QStringLiteral("pages/navDir"), 0).toInt(), 0, 1));


    if (m_canvas) {
        m_canvas->installEventFilter(this);
        connect(m_canvas, &CanvasWidget::stateChanged, this, &FloatingToolbar::refreshFromCanvas);
        connect(m_canvas, &CanvasWidget::styleSliding, this, [this] { m_optionsBar->showSliding(); });
        connect(m_canvas, &CanvasWidget::pageStructureChanged, this, [this] {
            if (m_pagesViewer && m_pagesViewer->isVisible())
                m_pagesViewer->syncFromCanvas();
            if (m_canvas)
                m_lastTabletZoom = m_canvas->viewport().zoom;
            refreshFromCanvas();
        });
        connect(m_canvas, &CanvasWidget::pdfLinkJumped, this, [this](int fromIdx, int) {
            // De un apunte a su página ya se ha vuelto: no hace falta otro «volver».
            m_linkReturnPage = m_canvas->noteSourcePage(fromIdx) < 0 ? fromIdx : -1;
            refreshFromCanvas();
        });
        m_lastTabletZoom = m_canvas->viewport().zoom;
        connect(m_canvas, &CanvasWidget::viewportChanged, this, [this](double zoom) {
            if (m_pageCapsule) {
                const QSize prev = m_pageCapsule->size();
                m_pageCapsule->setZoomPercent(std::max(10, qRound(zoom * 100.0)));
                if (m_pageCapsule->size() != prev)
                    positionAll();
            }
            if (tabletUi() && m_zoomPill) {
                const int pct = std::max(10, qRound(zoom * 100.0));
                if (m_lastTabletZoom > 0.0 && std::abs(zoom - m_lastTabletZoom) > 0.005) {
                    m_zoomPill->showBriefly(pct, m_canvas && m_canvas->isZoomLocked());
                    positionAll();
                } else if (m_zoomPill->isVisible()) {
                    m_zoomPill->setState(pct, m_canvas && m_canvas->isZoomLocked());
                    positionAll();
                }
                m_lastTabletZoom = zoom;
            }
        });
        connect(m_canvas, &CanvasWidget::zoomLockChanged, this, [this](bool locked) {
            if (tabletUi() && m_zoomPill && m_canvas) {
                m_zoomPill->showBriefly(std::max(10, qRound(m_canvas->viewport().zoom * 100.0)), locked);
                positionAll();
            }
        });
        connect(m_canvas, &CanvasWidget::zoomBlocked, this, [this] {
            if (tabletUi() && m_zoomPill && m_canvas) {
                m_zoomPill->showBriefly(std::max(10, qRound(m_canvas->viewport().zoom * 100.0)), true);
                positionAll();
            }
        });
        connect(m_canvas, &CanvasWidget::toastRequested, this, [this](const QString& msg) {
            // Al poner un elemento ya se ve aparecer: el aviso solo taparía el panel, que sigue abierto.
            if (!m_elementsPanel->isPlacing())
                showToast(msg, false);
        });
        connect(m_canvas, &CanvasWidget::contextMenuRequested, this, &FloatingToolbar::showSheetMenu);
        connect(m_canvas, &CanvasWidget::noteAnchorMenuRequested, this,
                [this](const QPoint& globalPos, const QString& anchorId) {
            if (!m_canvas || !m_dropdownMenu)
                return;
            const int target = m_canvas->noteAnchorTargetPage(anchorId);
            const bool isReturn = m_canvas->noteAnchorIsReturn(anchorId);
            QVector<EditorDropdownItem> items = {
                {1, isReturn ? tr("Volver a la página") : tr("Ir al apunte"), {}, QStringLiteral("chevR"),
                 QStringLiteral("ui"), false, false, false, target >= 0},
                {2, tr("Abrir en vista dividida"), {}, QStringLiteral("pages"), QStringLiteral("ui"),
                 false, false, false, target >= 0},
                {3, tr("Eliminar marcador"), {}, QStringLiteral("trash"), QStringLiteral("ui"), true, true, false},
            };
            m_dropdownMenu->openMenu(items, QRect(mapFromGlobal(globalPos) + QPoint(4, 4), QSize(1, 1)), size(),
                                     [this, anchorId, target](int id) {
                updateOverlayMask();
                if (!m_canvas)
                    return;
                if (id == 1)
                    m_canvas->goToNoteAnchorTarget(anchorId);
                else if (id == 2 && target >= 0)
                    emit openPageInSplitRequested(target);
                else if (id == 3)
                    m_canvas->deleteNoteAnchorPair(anchorId);
                refreshFromCanvas();
            });
            updateOverlayMask();
        });
        connect(m_canvas, &CanvasWidget::edgeMarkMenuRequested, this, &FloatingToolbar::showEdgeMarkCapsule);
        connect(m_canvas, &CanvasWidget::inlineTextEditorChanged, this, [this](bool writing, const QRect&) {
            if (std::exchange(m_writing, writing) != writing)
                refreshFromCanvas();
        });
    }

    auto dropdownFn = [this](QWidget* anchor, const QVector<EditorDropdownItem>& items, std::function<void(int)> cb) {
        openDropdown(anchor, items, std::move(cb));
    };

    m_topBar = new EditorTopBar(this);
    m_topBar->setOpenDocsMode(m_openDocsMode);
    connect(m_topBar, &EditorTopBar::homeRequested, this, &FloatingToolbar::homeRequested);
    connect(m_topBar, &EditorTopBar::titleMenuRequested, this, &FloatingToolbar::openDocsPopover);
    connect(m_topBar, &EditorTopBar::tabSelected, this, &FloatingToolbar::switchTabRequested);
    connect(m_topBar, &EditorTopBar::closeTabRequested, this, &FloatingToolbar::closeTabRequested);
    connect(m_topBar, &EditorTopBar::renameStarted, this, &FloatingToolbar::closeTransientPopovers);
    connect(m_topBar, &EditorTopBar::addTabRequested, this, [this](const QRect& anchor) { showNewTabMenu(anchor); });
    connect(m_topBar, &EditorTopBar::tabRenamed, this, [this](int idx, const QString& title) {
        emit switchTabRequested(idx);
        emit renameRequested(title);
    });
    connect(m_topBar, &EditorTopBar::tabMenuRequested, this, &FloatingToolbar::showTabMenu);
    connect(m_topBar, &EditorTopBar::tabDragged, this, &FloatingToolbar::tabDragged);
    connect(m_topBar, &EditorTopBar::undoRequested, this, [this] {
        if (m_canvas) { m_canvas->undo(); refreshFromCanvas(); }
    });
    connect(m_topBar, &EditorTopBar::redoRequested, this, [this] {
        if (m_canvas) { m_canvas->redo(); refreshFromCanvas(); }
    });
    connect(m_topBar, &EditorTopBar::paperRequested, this, &FloatingToolbar::openPaperPanel);
    connect(m_topBar, &EditorTopBar::exportRequested, this, &FloatingToolbar::exportPdfDialog);
    connect(m_topBar, &EditorTopBar::splitViewToggled, this, &FloatingToolbar::splitViewToggled);
    connect(m_topBar, &EditorTopBar::gearRequested, this, [this] {
        openSettingsModal(QStringLiteral("lapiz"));
    });
    connect(m_topBar, &EditorTopBar::pagesRequested, this, &FloatingToolbar::pagesMenuRequested);
    connect(m_topBar, &EditorTopBar::magnifierRequested, this, &FloatingToolbar::toggleMagnifier);
    connect(m_topBar, &EditorTopBar::layersRequested, this, &FloatingToolbar::openLayersPopover);
    connect(m_topBar, &EditorTopBar::moreRequested, this, &FloatingToolbar::openMoreMenu);
    connect(m_topBar, &EditorTopBar::swipedUp, this, [this] { setTopHidden(true); });
    auto* line = new TopLine(this);
    line->onPulled = [this] { setTopHidden(false); };
    m_topLine = line;
    connect(m_topBar, &EditorTopBar::tooltipRequested, this,
            [this](const QString& text, const QRect& anchor, bool preferAbove) {
                if (m_tooltipPill)
                    m_tooltipPill->scheduleShow(text, anchor, preferAbove);
            });

    m_shapesPanel = new EditorShapesPanel(m_canvas, this);
    connect(m_shapesPanel, &EditorShapesPanel::shapeCommitted, this, &FloatingToolbar::closeTransientPopovers);

    m_toolsBar = new EditorToolsBar(m_canvas, this);
    m_toolsBar->setObjectName(QStringLiteral("tools"));
    connect(m_toolsBar, &EditorToolsBar::toolSelected, this, &FloatingToolbar::selectTool);
    connect(m_toolsBar, &EditorToolsBar::elementsToggled, this, [this] { openElements(); });
    m_optionsBar = new EditorOptionsBar(m_canvas, m_shapesPanel, this);
    m_optionsBar->setObjectName(QStringLiteral("options"));
    connect(m_toolsBar, &EditorBar::swipedUp, this, [this] { setTopHidden(true); });
    connect(m_optionsBar, &EditorOptionsBar::toolsRequested, this, [this](const QRect& anchor) {
        openMenuAt(anchor, EditorToolsBar::toolMenu(m_canvas->tool(), m_canvas->isAudienceWatching()), [this](int id) {
            id == EditorToolsBar::kElementsId ? openElements() : selectTool(ToolType(id));
        });
    });
    connectBar(m_toolsBar);
    connectBar(m_optionsBar);
    connect(m_optionsBar, &EditorOptionsBar::message, this, [this](const QString& text) { showToast(text); });
    connect(m_optionsBar, &EditorOptionsBar::popoversShouldClose, this, &FloatingToolbar::closeTransientPopovers);
    connect(m_optionsBar, &EditorOptionsBar::colorRequested, this, &FloatingToolbar::openColorPopover);
    connect(m_optionsBar, &EditorOptionsBar::selectionColorRequested, this, &FloatingToolbar::openSelectionColor);
    connect(m_optionsBar, &EditorOptionsBar::newPenRequested, this, &FloatingToolbar::openPenEditor);
    connect(m_optionsBar, &EditorOptionsBar::sliderRequested, this, [this](const EditorSliderSpec& spec, const QRect& anchor) {
        const bool wasOpen = isCardOpen(m_sliderPopover) && m_openPopoverAnchor == anchor;
        closeTransientPopovers();
        if (wasOpen)
            return;
        m_sliderPopover->configure(spec);
        showToolCard(m_sliderPopover, anchor);
    });
    connect(m_optionsBar, &EditorOptionsBar::eraserPanelRequested, this,
            [this](const QRect& anchor) { openToolPanel(ToolType::Eraser, anchor); });
    connect(m_optionsBar, &EditorOptionsBar::handwritingPanelRequested, this, [this](const QRect& anchor) {
        const bool wasOpen = isCardOpen(m_handwritingPanel);
        closeTransientPopovers();
        if (wasOpen)
            return;
        m_handwritingPanel->syncFromCanvas();
        showToolCard(m_handwritingPanel, anchor);
    });
    connect(m_optionsBar, &EditorOptionsBar::figuresRequested, this,
            [this] { openToolPanel(ToolType::Shape, m_optionsBar->itemRect(QStringLiteral("figures"))); });
    connect(m_optionsBar, &EditorOptionsBar::fontsRequested, this, [this](const QRect& anchor) {
        const bool wasOpen = isCardOpen(m_textPanel);
        closeTransientPopovers();
        if (wasOpen)
            return;
        m_textPanel->prepareToOpen();
        showToolCard(m_textPanel, anchor);
    });
    connect(m_optionsBar, &EditorOptionsBar::menuRequested, this, &FloatingToolbar::openMenuAt);
    connect(m_optionsBar, &EditorOptionsBar::elementSaved, this, [this] {
        if (m_elementsPanel->isVisible())
            m_elementsPanel->syncFromCanvas();
    });
    m_dockHint = new DockHint(this);
    m_dockHint->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_dockHint->hide();

    m_pageCapsule = new EditorPageCapsule(this);
    m_zoomPill = new EditorZoomPill(this);
    connect(m_zoomPill, &EditorZoomPill::fitRequested, this, [this] {
        if (m_canvas)
            m_canvas->resetViewport();
    });
    connect(m_zoomPill, &EditorZoomPill::lockToggled, this, [this] {
        if (m_canvas)
            m_canvas->setZoomLocked(!m_canvas->isZoomLocked());
    });
    connect(m_zoomPill, &EditorZoomPill::visibilityChanged, this, &FloatingToolbar::positionAll);
    connect(m_pageCapsule, &EditorPageCapsule::tooltipRequested, this,
            [this](const QString& text, const QRect& anchor, bool preferAbove) {
                if (m_tooltipPill)
                    m_tooltipPill->scheduleShow(text, anchor, preferAbove);
            });
    connect(m_pageCapsule, &EditorPageCapsule::prevPageRequested, this, [this] {
        m_linkReturnPage = -1;
        if (m_canvas) m_canvas->prevPage();
    });
    connect(m_pageCapsule, &EditorPageCapsule::nextPageRequested, this, [this] {
        m_linkReturnPage = -1;
        if (m_canvas) m_canvas->nextPage();
    });
    connect(m_pageCapsule, &EditorPageCapsule::returnPageRequested, this, [this](int idx) {
        m_linkReturnPage = -1;
        if (m_canvas && m_canvas->noteSourcePage(m_canvas->currentPageIndex()) >= 0)
            m_canvas->returnFromNote();
        else if (m_canvas)
            m_canvas->goToPage(idx);
    });
    connect(m_pageCapsule, &EditorPageCapsule::pagesPanelRequested, this, &FloatingToolbar::pagesMenuRequested);
    connect(m_pageCapsule, &EditorPageCapsule::zoomOutRequested, this, [this] {
        if (m_canvas) m_canvas->zoomOut();
    });
    connect(m_pageCapsule, &EditorPageCapsule::zoomResetRequested, this, [this] {
        if (m_canvas) m_canvas->resetViewport();
    });
    connect(m_pageCapsule, &EditorPageCapsule::zoomInRequested, this, [this] {
        if (m_canvas) m_canvas->zoomIn();
    });

    m_colorPopover = new EditorColorPopover(this);
    connect(m_colorPopover, &EditorColorPopover::colorPicked, this, [this](const QColor& c, bool live) {
        if (!m_canvas)
            return;
        applyPickedColor(m_colorFor, m_colorTargetTool, c, live);
    });
    connect(m_colorPopover, &EditorColorPopover::paletteChosen, this, [this](const QVector<QColor>& pal) {
        if (!m_canvas) return;
        m_canvas->setToolPalette(m_colorTargetTool, pal);
        m_colorPopover->setColor(m_canvas->toolColor(m_colorTargetTool));
        refreshFromCanvas();
    });
    connect(m_colorPopover, &EditorColorPopover::finished, this, &FloatingToolbar::closeTransientPopovers);
    connect(m_colorPopover, &EditorColorPopover::dropperRequested, this, [this] {
        closeTransientPopovers();
        pickFromSheet([this, target = m_colorFor, tool = m_colorTargetTool](const QColor& c) { applyPickedColor(target, tool, c); });
    });

    m_sliderPopover = new EditorSliderPopover(this);

    auto onPanelResized = [this](QWidget* panel) {
        if (m_openPopover == panel && panel && panel->isVisible())
            positionFloatingCard(panel, m_openPopoverAnchor);
        updateOverlayMask();
    };
    connect(m_colorPopover, &EditorColorPopover::panelResized, this, [this, onPanelResized] { onPanelResized(m_colorPopover); });

    m_penEditor = new EditorPenEditor(this);
    connect(m_penEditor, &EditorPenEditor::accepted, this, [this](const InkPreset& preset) {
        closeTransientPopovers();
        m_optionsBar->addPen(preset);
    });
    connect(m_penEditor, &EditorPenEditor::dropperRequested, this, [this] {
        const QRect anchor = m_openPopoverAnchor;
        closeTransientPopovers();
        pickFromSheet([this, anchor](const QColor& c) { // y se sigue haciendo el lápiz
            m_penEditor->setColor(c);
            showToolCard(m_penEditor, anchor);
        });
    });
    m_eraserPanel = new EditorEraserPanel(m_canvas, this);
    connect(m_eraserPanel, &EditorEraserPanel::clearPageRequested, this, [this] {
        if (!m_canvas) return;
        m_canvas->clearBoard();
        closeTransientPopovers();
        showToast(QStringLiteral("Se borraron las anotaciones de la página"), true);
    });

    m_handwritingPanel = new EditorHandwritingPanel(m_canvas, this);
    connect(m_handwritingPanel, &EditorHandwritingPanel::sizeChanged, this, [this, onPanelResized] {
        onPanelResized(m_handwritingPanel);
    });

    m_textPanel = new EditorTextPanel(m_canvas, this);
    connect(m_textPanel, &EditorTextPanel::closeRequested, this, &FloatingToolbar::closeTransientPopovers);

    m_paperPanel = new EditorPaperPanel(m_canvas, this);
    connect(m_paperPanel, &EditorPaperPanel::otherColorRequested, this, [this] {
        const QRect anchor = m_openPopoverAnchor;
        closeTransientPopovers();
        m_colorFor = ColorFor::Paper;
        m_colorPopover->setPaletteMode(false);
        m_colorPopover->setColor(m_canvas->paperColor());
        showToolCard(m_colorPopover, anchor);
    });

    m_elementsPanel = new EditorElementsPanel(m_canvas, this);
    m_elementsPanel->setDropdownOpener(dropdownFn);
    m_elementsPanel->setDropPoint([this](int nth) { return panelDropPoint(m_elementsPanel, nth); });
    connect(m_elementsPanel, &EditorElementsPanel::closeRequested, this, &FloatingToolbar::closeElements);
    connect(m_elementsPanel, &EditorElementsPanel::writeRequested, this, [this] { m_canvas->insertLatexFormulaAtCenter(); });
    connect(m_elementsPanel, &EditorElementsPanel::imageRequested, this, &FloatingToolbar::insertImageDialog);

    m_pagesViewer = new EditorPagesViewer(m_canvas, this);
    m_pagesViewer->setDropdownOpener(dropdownFn);
    connect(m_pagesViewer, &EditorPagesViewer::transientDismissRequested, this, [this] {
        if (m_dropdownMenu && m_dropdownMenu->isVisible()) {
            m_dropdownMenu->hide();
            updateOverlayMask();
        }
    });
    connect(m_pagesViewer, &EditorPagesViewer::closeRequested, this, [this] {
        m_pagesViewer->hide();
        if (m_canvas)
            m_canvas->setFocus();
        positionAll();
    });
    connect(m_pagesViewer, &EditorPagesViewer::openPageInSplitRequested, this, [this](int idx) {
        m_pagesViewer->hide();
        positionAll();
        emit openPageInSplitRequested(idx);
    });
    connect(m_pagesViewer, &EditorPagesViewer::undoOffered, this, [this](const QString& text) {
        if (text.isEmpty())
            m_toast->dismiss();
        else
            m_toast->showMessage(text, QStringLiteral("Deshacer"), [this] { m_pagesViewer->undoLast(); });
        positionAll();
    });

    m_edgeMarkCapsule = new EditorEdgeMarkCapsule(m_canvas, this);
    connect(m_edgeMarkCapsule, &EditorEdgeMarkCapsule::visibilityChanged, this, [this] { updateOverlayMask(); });

    m_dropdownMenu = new EditorDropdownMenu(this);
    connect(m_dropdownMenu, &EditorDropdownMenu::menuClosed, this, [this] { updateOverlayMask(); });
    m_sheetMenu = new HomeMenu(this);
    connect(m_sheetMenu, &HomeMenu::visibilityChanged, this, [this](bool visible) {
        updateOverlayMask();
        if (!visible && m_canvas)
            m_canvas->setFocus(Qt::PopupFocusReason);
    });

    m_docsPopover = new EditorDocsPopover(this);
    connect(m_docsPopover, &EditorDocsPopover::tabSelected, this, [this](int idx) {
        closeTransientPopovers();
        emit switchTabRequested(idx);
    });
    connect(m_docsPopover, &EditorDocsPopover::closeTabRequested, this, [this](int idx) {
        emit closeTabRequested(idx);
    });
    connect(m_docsPopover, &EditorDocsPopover::openAnotherRequested, this, [this] {
        showNewTabMenu(m_topBar->titleButtonRect(), false); // crear ya estaba en el menú del que viene
    });
    connect(m_docsPopover, &EditorDocsPopover::createRequested, this, [this](DocumentKind kind) {
        m_docPicked = {};
        closeTransientPopovers();
        emit newDocumentRequested(kind);
    });
    const auto picked = [this](const QString& path) {
        const auto cb = std::exchange(m_docPicked, {});
        closeTransientPopovers();
        if (cb)
            cb(path);
    };
    connect(m_docsPopover, &EditorDocsPopover::samePicked, this, [picked] { picked({}); });
    connect(m_docsPopover, &EditorDocsPopover::documentPicked, this, picked);

    m_toast = new Toast(this);
    connect(m_toast, &Toast::visibilityChanged, this, [this] { updateOverlayMask(); });

    m_tooltipPill = new EditorTooltipPill(this);
    connect(m_tooltipPill, &EditorTooltipPill::visibilityChanged, this, [this] { updateOverlayMask(); });

    m_confirm = new ConfirmDialog(this);
    connect(m_confirm, &ConfirmDialog::visibilityChanged, this, [this] { updateOverlayMask(); });

    m_settingsModal = new EditorSettingsModal(this);
    linkSettings(m_settingsModal);
    connect(m_settingsModal, &EditorSettingsModal::message, this, [this](const QString& text) { showToast(text); });

    m_exportSheet = new EditorExportSheet(m_canvas, this);
    connect(m_exportSheet, &EditorExportSheet::message, this, [this](const QString& text) { showToast(text); });
    m_paperSheet = new EditorPaperSheet(m_canvas, this);
    connect(m_paperSheet, &EditorPaperSheet::applied, this, [this] { refreshFromCanvas(); });
    m_magnifierFrame = new MagnifierTargetFrame(this);
    m_magnifier = new EditorMagnifier(m_canvas, this);
    m_audioSession = new AudioSession(this);
    m_audioPill = new EditorAudioPill(m_audioSession, this);
    m_audioPopover = new EditorAudioPopover(m_audioSession, this);
    m_layersPopover = new EditorLayersPopover(m_canvas, this);
    m_layersPopover->openMenu = [this](const QRect& anchor, const QVector<EditorDropdownItem>& items, std::function<void(int)> picked) {
        openMenuOver(anchor, items, std::move(picked));
    };
    m_stepsPanel = new EditorStepsPanel(m_canvas, this);
    connect(m_stepsPanel, &EditorStepsPanel::closeRequested, this, [this] { setStepsPanelOpen(false); });
    connect(m_stepsPanel, &EditorStepsPanel::playRequested, this, [this] { setPlaying(true); });
    connect(m_optionsBar, &EditorOptionsBar::stepMarked, this, [this] { setStepsPanelOpen(true); });
    connect(m_audioSession, &AudioSession::errorOccurred, this, [this](const QString& msg) {
        showToast(msg, false);
    });
    connect(m_audioSession, &AudioSession::recordingStateChanged, this, [this] {
        if (m_audioPill)
            m_audioPill->syncFromSession();
        if (m_openPopover == m_audioPopover)
            placeOpenCard();
        positionAll();
    });
    connect(m_audioSession, &AudioSession::playbackStateChanged, this, [this] {
        if (m_openPopover == m_audioPopover)
            placeOpenCard();
        updateOverlayMask();
    });
    connect(m_audioSession, &AudioSession::recordingsChanged, this, [this] {
        if (m_openPopover == m_audioPopover)
            placeOpenCard();
        updateOverlayMask();
    });
    connect(m_audioPill, &EditorAudioPill::openPanelRequested, this, [this](const QRect& anchor) {
        openAudioPanel(anchor);
    });
    auto* presentPill = new EditorPresentPill(this);
    m_presentPill = presentPill;
    presentPill->onSelectTool = [this](ToolType tool) {
        if (m_canvas) {
            m_canvas->setTool(tool);
            refreshFromCanvas();
        }
    };
    presentPill->onPageStep = [this](int step) {
        if (m_canvas) {
            const int target = std::clamp(m_canvas->currentPageIndex() + step, 0, std::max(0, m_canvas->pageCount() - 1));
            m_canvas->goToPage(target);
            refreshFromCanvas();
        }
    };
    auto* audiencePill = new AudiencePill(this);
    m_audiencePill = audiencePill;
    audiencePill->onAction = [this, audiencePill](AudiencePill::Action action) {
        if ((!m_audience && !m_playing) || !m_canvas)
            return;
        switch (action) {
        case AudiencePill::Previous: stepAudience(false); break;
        case AudiencePill::Next: stepAudience(true); break;
        case AudiencePill::Pause:
            m_audience->setFrozen(!m_audience->isFrozen());
            audiencePill->setPaused(m_audience->isFrozen());
            m_stepsPanel->update();
            break;
        case AudiencePill::Zoom:
            if (!m_canvas->isAudienceZoomOn())
                showToast(tr("Marca lo que verán de cerca"));
            m_canvas->toggleAudienceZoom();
            break;
        case AudiencePill::Order: setStepsPanelOpen(!m_stepsPanel->isVisible()); break;
        case AudiencePill::Restart: m_canvas->hideAllSteps(); break;
        default:
            setPlaying(false);
            setAudienceVisible(false);
            break;
        }
    };
    presentPill->onExit = [this] { setPresentationMode(false); };
    presentPill->onLayoutChanged = [this] { positionAll(); };
    connect(m_magnifier, &EditorMagnifier::targetRectChanged, this, [this] {
        if (m_magnifierFrame && m_canvas)
            m_magnifierFrame->syncFrom(m_magnifier, m_canvas);
        updateOverlayMask();
    });
    connect(m_magnifier, &EditorMagnifier::heightDragRequested, this, [this](int newHeight) {
        if (m_magnifier) {
            m_magnifier->setPreferredHeight(newHeight);
            positionAll();
        }
    });
    connect(m_magnifier, &EditorMagnifier::positionDragRequested, this, [this](int newY) {
        if (m_magnifier) {
            const int minY = (m_topBar && !m_topBar->isHidden()) ? (topBarHeight() + 8) : 14;
            m_magnifier->setPreferredY(newY, height(), minY);
            positionAll();
        }
    });
    connect(m_magnifier, &EditorMagnifier::closed, this, [this] {
        if (m_topBar)
            m_topBar->setMagnifierOpen(false);
        if (m_magnifierFrame)
            m_magnifierFrame->hide();
        positionAll();
    });
    if (m_canvas) {
        connect(m_canvas, &CanvasWidget::contentRepainted, this, [this] {
            if (m_magnifier && m_magnifier->isVisible())
                m_magnifier->refresh();
        });
        connect(m_canvas, &CanvasWidget::viewportChanged, this, [this] {
            if (m_magnifier && m_magnifier->isVisible() && m_magnifierFrame) {
                m_magnifierFrame->syncFrom(m_magnifier, m_canvas);
                updateOverlayMask();
            }
        });
    }
    m_packSheet = new EditorPackSheet(this);
    connect(m_packSheet, &EditorPackSheet::message, this, [this](const QString& text) { showToast(text); });
    connect(m_packSheet, &EditorPackSheet::saved, m_elementsPanel, &EditorElementsPanel::showPack);
    connect(m_packSheet, &EditorPackSheet::removed, m_elementsPanel, &EditorElementsPanel::syncFromCanvas);
    connect(m_elementsPanel, &EditorElementsPanel::packRequested, this, [this](PackKind kind, const MediaPack& pack) {
        m_packSheet->setGeometry(rect());
        m_packSheet->openPack(kind, pack);
        updateOverlayMask();
    });
    for (EditorSheet* sheet : sheets()) {
        connect(sheet, &EditorSheet::closed, this, [this] {
            if (m_canvas)
                m_canvas->setFocus();
            updateOverlayMask();
        });
    }

    m_settingsModal->installEventFilter(this);
    installEventFilter(this);
    const auto allGlassCards = findChildren<EditorGlassCard*>();
    m_glassCards.reserve(allGlassCards.size());
    for (EditorGlassCard* card : allGlassCards) {
        card->installEventFilter(this);
        m_glassCards.append(card);
    }
    for (QLineEdit* le : findChildren<QLineEdit*>())
        le->installEventFilter(this);

    applyThemeToAll(false);
    refreshFromCanvas();
#ifdef Q_OS_ANDROID
    writeAppSetting(QStringLiteral("android/lockTask"), false);
    const bool savedImmersive = readAppSetting(QStringLiteral("android/immersiveBars"), false).toBool();
    const bool savedStreamMode = m_canvas && m_canvas->streamMode();
    if (const QJniObject ctx = QNativeInterface::QAndroidApplication::context(); ctx.isValid()) {
        ctx.callMethod<void>("setImmersiveBars", "(Z)V", jboolean(savedImmersive));
        ctx.callMethod<void>("setStreamRefreshCap", "(Z)V", jboolean(savedStreamMode));
    }
#endif
}

void FloatingToolbar::syncPageCapsule(bool split) {
    const int page = m_canvas->currentPageIndex();
    const int noteSource = m_canvas->noteSourcePage(page);
    const int back = noteSource >= 0 ? noteSource : m_linkReturnPage;
    m_pageCapsule->setReturnPage(back == page || back >= m_canvas->pageCount() ? -1 : back);
    m_pageCapsule->setPageInfo(page + 1, std::max(1, m_canvas->pageCount()), split);
    m_pageCapsule->setZoomPercent(std::max(10, qRound(m_canvas->viewport().zoom * 100.0)));
}

void FloatingToolbar::linkSettings(EditorSettingsModal* modal) {
    connect(modal, &EditorSettingsModal::welcomeRequested, this, &FloatingToolbar::welcomeRequested);
    connect(modal, &EditorSettingsModal::recoverRequested, this, &FloatingToolbar::recoverRequested);
    connect(modal, &EditorSettingsModal::themeModeChanged, this, [this] {
        m_cachedThemeMode = -1; // que se relea el modo guardado ya, sin esperar al temporizador
        refreshFromCanvas();
    });
    connect(modal, &EditorSettingsModal::openDocsModeChanged, this, &FloatingToolbar::setOpenDocsMode);
    connect(modal, &EditorSettingsModal::barDimmingChanged, this, [this] {
        for (EditorBar* bar : std::initializer_list<EditorBar*>{m_toolsBar, m_optionsBar}) {
            bar->wake();
            bar->rest();
        }
    });
    connect(modal, &EditorSettingsModal::barsChanged, this, [this] {
        for (EditorBar* bar : std::initializer_list<EditorBar*>{m_toolsBar, m_optionsBar})
            bar->refreshLook();
        m_topBar->refreshLook();
        positionAll();
    });
    connect(modal, &EditorSettingsModal::padActionsChanged, this, &FloatingToolbar::padActionsChanged);
    connect(modal, &EditorSettingsModal::toolKeysChanged, this, &FloatingToolbar::toolKeysChanged);
    connect(modal, &EditorSettingsModal::presentRequested, this, [this] { setPresentationMode(true); });
}

void FloatingToolbar::usePen(int index) {
    if (m_canvas->tool() != ToolType::Highlighter)
        selectTool(ToolType::Pen);
    else
        closeTransientPopovers();
    m_optionsBar->usePen(index);
}

void FloatingToolbar::connectBar(EditorBar* bar) {
    connect(bar, &EditorBar::tooltipRequested, this, [this](const QString& text, const QRect& anchor, bool above, bool beside) {
        m_tooltipPill->scheduleShow(text, anchor, above, beside);
    });
    // Con su ventanita abierta sigue despierta.
    bar->setStaysAwake([this, bar] {
        return m_openPopover && m_openPopover->isVisible() && bar->geometry().contains(m_openPopoverAnchor.center());
    });
    connect(bar, &EditorBar::moving, this, [this, bar](const QPoint& at) {
        closeTransientPopovers();
        m_dockHint->setGeometry(sideHint(sideAt(at)));
        m_dockHint->show();
        bar->raise();
        updateOverlayMask();
    });
    connect(bar, &EditorBar::docked, this, [this, bar](const QPoint& at) {
        m_dockHint->hide();
        const QPoint from = bar->pos();
        bar == m_toolsBar ? setDockMode(sideAt(at)) : setOptionsMode(sideAt(at));
        auto* settle = new QPropertyAnimation(bar, "pos", bar);
        settle->setDuration(tokens::motion::Travel);
        settle->setEasingCurve(tokens::motion::glide());
        settle->setStartValue(from);
        settle->setEndValue(bar->pos());
        connect(settle, &QPropertyAnimation::finished, this, &FloatingToolbar::positionAll);
        settle->start(QAbstractAnimation::DeleteWhenStopped);
    });
}

ToolbarDockMode FloatingToolbar::sideAt(const QPoint& at) const {
    // Arriba y abajo cuentan algo más lejos: la pantalla es más ancha que alta.
    const std::pair<double, ToolbarDockMode> sides[] = {
        {double(at.x()), ToolbarDockMode::Left}, {double(width() - at.x()), ToolbarDockMode::Right},
        {at.y() * 1.25, ToolbarDockMode::Top}, {(height() - at.y()) * 1.25, ToolbarDockMode::Float}};
    return std::min_element(std::begin(sides), std::end(sides), [](const auto& a, const auto& b) { return a.first < b.first; })->second;
}

QRect FloatingToolbar::sideHint(ToolbarDockMode side) const {
    const bool standing = side == ToolbarDockMode::Left || side == ToolbarDockMode::Right;
    const int length = std::min(640, (standing ? height() : width()) - 120);
    QRect hint(0, 0, standing ? EditorBar::thick() : length, standing ? length : EditorBar::thick());
    hint.moveCenter(rect().center());
    if (side == ToolbarDockMode::Left) hint.moveLeft(edgeGap());
    else if (side == ToolbarDockMode::Right) hint.moveRight(width() - edgeGap());
    else if (side == ToolbarDockMode::Top) hint.moveTop(topBarHeight() + (EditorBar::isFixed() ? 0 : 10));
    else hint.moveBottom(height() - edgeGap());
    return hint;
}

void FloatingToolbar::setDockMode(ToolbarDockMode mode) {
    m_dockMode = mode;
    writeAppSetting(QStringLiteral("toolbar/dockMode"), int(mode));
    closeTransientPopovers();
    refreshFromCanvas();
}

void FloatingToolbar::setOptionsMode(ToolbarDockMode mode) {
    m_optionsMode = mode;
    writeAppSetting(QStringLiteral("toolbar/optionsMode"), int(mode));
    closeTransientPopovers();
    refreshFromCanvas();
}

std::array<EditorSheet*, 4> FloatingToolbar::sheets() const {
    return {m_settingsModal, m_exportSheet, m_packSheet, m_paperSheet};
}

bool FloatingToolbar::sheetOpen() const {
    const auto all = sheets();
    return std::any_of(all.cbegin(), all.cend(), [](const EditorSheet* sheet) { return sheet && sheet->isVisible(); });
}

void FloatingToolbar::setOpenDocsMode(int mode) {
    const int clamped = std::clamp(mode, 0, 1);
    if (m_openDocsMode == clamped)
        return;
    m_openDocsMode = clamped;
    writeAppSetting(QStringLiteral("toolbar/openDocsMode"), clamped);
    closeTransientPopovers();
    if (m_topBar)
        m_topBar->setOpenDocsMode(clamped);
    positionAll();
}

void FloatingToolbar::openDocsPopover(const QRect& anchorRect) {
    if (!m_docsPopover)
        return;
    if (m_openTabs.size() < 2) { // con uno solo no hay entre qué cambiar: directo a elegir otro
        showNewTabMenu(anchorRect);
        return;
    }
    const bool wasOpen = isCardOpen(m_docsPopover) && !m_docPicked;
    m_docPicked = {};
    closeTransientPopovers();
    if (wasOpen)
        return;
    QVector<EditorTabItem> items;
    items.reserve(m_openTabs.size());
    for (const auto& t : m_openTabs)
        items.append({t.title, t.isBoard, t.isPdf, t.dirty, t.active, t.side, t.filePath});
    m_docsPopover->configure(items);
    showToolCard(m_docsPopover, anchorRect);
}

void FloatingToolbar::setPageNavDirection(PageNavDirection dir) {
    if (m_pageNavDir == dir)
        return;
    m_pageNavDir = dir;
    writeAppSetting(QStringLiteral("pages/navDir"), int(dir));
    emit pageNavDirectionChanged(dir);
}

void FloatingToolbar::selectTool(ToolType tool) {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    closeElements();
    m_canvas->setTool(tool);
    refreshFromCanvas();
}

void FloatingToolbar::openElements(int tab) {
    if (m_elementsPanel->isVisible() && (tab < 0 || tab == m_elementsPanel->tab())) {
        closeElements();
        return;
    }
    closeTransientPopovers();
    if (m_pagesViewer->isVisible())
        m_pagesViewer->hide();
    setStepsPanelOpen(false);
    const bool entering = !m_elementsPanel->isVisible();
    placeSidePanel(m_elementsPanel);
    m_elementsPanel->openTab(tab);
    m_elementsPanel->show();
    m_elementsPanel->raise();
    if (entering)
        playEntry(m_elementsPanel);
    m_toolsBar->setElementsOpen(true);
    updateOverlayMask();
}

void FloatingToolbar::searchElements() {
    if (!m_elementsPanel->isVisible())
        openElements();
    m_elementsPanel->focusSearch();
}

void FloatingToolbar::closeElements() {
    if (!m_elementsPanel->isVisible())
        return;
    const QWidget* focused = QApplication::focusWidget();
    const bool hadFocus = focused && m_elementsPanel->isAncestorOf(focused);
    m_elementsPanel->hide();
    m_toolsBar->setElementsOpen(false);
    if (hadFocus)
        m_canvas->setFocus();
    updateOverlayMask();
}

void FloatingToolbar::startInlineRenameActiveTab() {
    if (m_topBar)
        m_topBar->startInlineRenameActiveTab();
}

void FloatingToolbar::openSettingsModal(const QString& section) {
    if (!m_settingsModal)
        return;
    closeTransientPopovers();
    closeElements();
    m_settingsModal->setGeometry(rect());
    m_settingsModal->syncFromCanvas(m_canvas);
    m_settingsModal->openSection(section);
    updateOverlayMask();
}

bool FloatingToolbar::hasModalOpen() const {
    return sheetOpen()
        || (m_pagesViewer && m_pagesViewer->isVisible())
        || (m_confirm && m_confirm->isVisible());
}

void FloatingToolbar::closeOpenModal() {
    if (m_dropdownMenu && m_dropdownMenu->isVisible()) {
        m_dropdownMenu->hide();
        updateOverlayMask();
        return;
    }
    if (m_pagesViewer && m_pagesViewer->isVisible()) {
        if (!m_pagesViewer->handleEscape()) {
            m_pagesViewer->hide();
            positionAll();
        }
        return;
    }
    if (m_confirm && m_confirm->isVisible()) {
        m_confirm->cancel();
        return;
    }
    if (m_settingsModal && m_settingsModal->isVisible()) {
        if (!m_settingsModal->goBack())
            m_settingsModal->closeSheet();
        return;
    }
    if (m_paperSheet && m_paperSheet->isVisible()) {
        if (!m_paperSheet->goBack())
            m_paperSheet->closeSheet();
        return;
    }
    for (EditorSheet* sheet : sheets())
        if (sheet && sheet->isVisible())
            sheet->closeSheet();
}

bool FloatingToolbar::handleEscape() {
    if (m_sheetMenu->isVisible()) {
        m_sheetMenu->closeMenu();
        return true;
    }
    if (m_dropdownMenu && m_dropdownMenu->isVisible()) {
        m_dropdownMenu->hide();
        updateOverlayMask();
        return true;
    }
    if (hasModalOpen()) {
        closeOpenModal();
        return true;
    }
    if (m_openPopover || m_dropper || (m_edgeMarkCapsule && m_edgeMarkCapsule->isVisible())) {
        closeTransientPopovers();
        return true;
    }
    if (m_elementsPanel->isVisible()) {
        if (!m_elementsPanel->goBack())
            closeElements();
        return true;
    }
    if (m_stepsPanel->isVisible()) {
        setStepsPanelOpen(false);
        return true;
    }
    if (m_magnifier && m_magnifier->isOpen()) {
        m_magnifier->closeMagnifier();
        return true;
    }
    if (m_presentMode) {
        setPresentationMode(false);
        return true;
    }
    return false;
}

void FloatingToolbar::setPresentationMode(bool enabled) {
    if (m_presentMode == enabled)
        return;
    m_presentMode = enabled;
    if (!enabled && std::exchange(m_playing, false) && m_canvas)
        m_canvas->setPlayingHere(false);
    closeTransientPopovers();
    closeElements();
    if (enabled && m_magnifier && m_magnifier->isOpen())
        m_magnifier->closeMagnifier();
    if (m_canvas)
        m_canvas->setPresentationMode(enabled);
    if (enabled && m_presentPill)
        static_cast<EditorPresentPill*>(m_presentPill)->setCollapsed(false);
    positionAll();
}

void FloatingToolbar::setPlaying(bool on) {
    if (!m_canvas || m_playing == on)
        return;
    if (!on) {
        setPresentationMode(false);
        return;
    }
    setStepsPanelOpen(false);
    m_playing = true;
    setPresentationMode(true); // primero sin barras: las escenas se encajan en lo que queda libre
    positionAll();
    m_canvas->setPlayingHere(true);
}

void FloatingToolbar::setAudienceVisible(bool visible) {
    if (!m_canvas || visible == !m_audience.isNull())
        return;
    if (!visible) {
        m_audience->close();
        return;
    }
    m_audience = new AudienceView(m_canvas, this);
    m_audienceAway = false;
    static_cast<AudiencePill*>(m_audiencePill)->setPaused(false);
    positionAll();
    connect(m_audience, &AudienceView::closed, this, [this] {
        m_audience = nullptr;
        positionAll();
        showToast(tr("Los alumnos ya no ven la hoja"));
    });
    if (QScreen* screen = AudienceView::screenFor(window())) {
        m_audience->showOn(screen);
        showToast(tr("Los alumnos ven la hoja"));
    } else {
        m_audience->showAsWindow(window());
        showToast(tr("Comparte la ventana «Alumnos — Finily»"));
    }
}

void FloatingToolbar::setAudienceAway(bool away) {
    if (!m_audience || (away ? m_audience->isFrozen() : !m_audienceAway))
        return;
    m_audienceAway = away;
    m_audience->setFrozen(away);
    static_cast<AudiencePill*>(m_audiencePill)->setPaused(away);
}

void FloatingToolbar::stepAudience(bool forward) {
    if ((!m_audience && !m_playing) || !m_canvas || (forward ? m_canvas->showNextStep() : m_canvas->hideLastStep()))
        return;
    const int page = m_canvas->currentPageIndex() + (forward ? 1 : -1);
    if (page >= 0 && page < m_canvas->pageCount()) {
        m_canvas->goToPage(page);
        refreshFromCanvas();
    }
}

void FloatingToolbar::setStepsPanelOpen(bool open) {
    if (!m_canvas || open == m_stepsPanel->isVisible())
        return;
    if (!open) {
        m_stepsPanel->hide();
        positionAll();
        return;
    }
    closeTransientPopovers();
    closeElements();
    if (!m_canvas->isAudienceWatching())
        m_canvas->setTool(ToolType::Select);
    if (tabletUi()) // cada escena llenará esta pantalla
        m_canvas->setAudienceAspect(double(std::max(1, width())) / std::max(1, height() - kPlayRoom));
    placeStepsPanel();
    m_stepsPanel->show();
    positionAll();
    m_stepsPanel->raise();
    playEntry(m_stepsPanel);
    refreshFromCanvas();
}

void FloatingToolbar::placeStepsPanel() {
    if (tabletUi()) { // pegado al borde, como la tira de páginas
        const bool toolsRight = m_dockMode == ToolbarDockMode::Right && m_toolsBar->isVisible();
        const int right = toolsRight ? m_toolsBar->x() : width(), w = EditorStepsPanel::panelWidth();
        int top = topBarHeight();
        if (m_dockMode == ToolbarDockMode::Top && m_toolsBar->isVisible())
            top = std::max(top, m_toolsBar->geometry().bottom() + 1);
        m_stepsPanel->setGeometry(right - w, top, w, height() - top);
        return;
    }
    placeSidePanel(m_stepsPanel);
    m_stepsPanel->setGeometry(m_stepsPanel->geometry().adjusted(m_stepsPanel->width() - EditorStepsPanel::panelWidth(), 0, 0, 0));
}

void FloatingToolbar::placeAudiencePill(int right, int top) {
    if (m_stepsPanel->isVisible())
        right = m_stepsPanel->x() - 10;
    const bool show = (m_audience || m_playing) && !sheetOpen() && !(m_pagesViewer && m_pagesViewer->isVisible());
    if (show) {
        m_audiencePill->move(right - m_audiencePill->width(), top);
        m_audiencePill->raise();
    }
    m_audiencePill->setVisible(show);
}

void FloatingToolbar::toggleMagnifier() {
    if (!m_magnifier)
        return;
    closeTransientPopovers();
    if (m_magnifier->isOpen()) {
        m_magnifier->closeMagnifier();
    } else {
        const int activeRight = width() - m_splitRightWidth;
        const int mw = std::max(320, activeRight - m_splitLeftOffset);
        const int mh = m_magnifier->preferredHeight(height());
        const int minY = (m_topBar && !m_topBar->isHidden()) ? (topBarHeight() + 8) : 14;
        m_magnifier->setGeometry(m_splitLeftOffset, m_magnifier->preferredY(height(), minY, mh), mw, mh);
        m_magnifier->openAtDefault();
    }
    if (m_topBar)
        m_topBar->setMagnifierOpen(m_magnifier->isOpen());
    positionAll();
}

void FloatingToolbar::toggleLayers() {
    openLayersPopover(m_topBar ? m_topBar->layersButtonRect() : QRect(width() - 260, 50, 40, 40));
}

void FloatingToolbar::setNotebookTabs(const QVector<TabEntry>& tabs) {
    m_openTabs = tabs;
    QVector<EditorTabItem> items;
    items.reserve(tabs.size());
    m_openTabPaths.clear();
    for (const auto& t : tabs) {
        items.append({t.title, t.isBoard, t.isPdf, t.dirty, t.active, t.side, t.filePath});
        if (!t.filePath.isEmpty()) {
            const QString canon = QFileInfo(t.filePath).canonicalFilePath();
            m_openTabPaths.append(canon.isEmpty() ? t.filePath : canon);
        }
    }
    if (m_topBar) {
        m_topBar->setTabs(items);
        positionAll();
    }
    if (m_docsPopover && m_docsPopover->isVisible() && !m_docPicked) {
        m_docsPopover->configure(items);
        positionFloatingCard(m_docsPopover, m_openPopoverAnchor);
        updateOverlayMask();
    }
}

void FloatingToolbar::setDocumentTitle(const QString&, bool) {
    // El título vive ahora en cada pestaña de Fila 1.
}

void FloatingToolbar::setUpdateAvailable(const QString& version) {
    m_availableUpdateVersion = version;
}

void FloatingToolbar::applyThemeToAll(bool dark) {
    m_darkUi = dark;
    if (m_canvas)
        m_canvas->setUiDarkMode(dark);
    m_topBar->applyEditorTheme(dark);
    m_toolsBar->applyEditorTheme(dark);
    m_optionsBar->applyEditorTheme(dark);
    m_pageCapsule->applyEditorTheme(dark);
    if (m_zoomPill)
        m_zoomPill->applyEditorTheme(dark);
    m_colorPopover->applyEditorTheme(dark);
    m_sliderPopover->applyEditorTheme(dark);
    m_penEditor->applyEditorTheme(dark);
    m_eraserPanel->applyEditorTheme(dark);
    m_handwritingPanel->applyEditorTheme(dark);
    m_textPanel->applyEditorTheme(dark);
    m_shapesPanel->applyEditorTheme(dark);
    m_paperPanel->applyEditorTheme(dark);
    if (m_magnifier)
        m_magnifier->applyEditorTheme(dark);
    if (m_magnifierFrame)
        m_magnifierFrame->applyEditorTheme(dark);
    if (m_audioPill)
        m_audioPill->applyEditorTheme(dark);
    if (m_audioPopover)
        m_audioPopover->applyEditorTheme(dark);
    if (m_layersPopover)
        m_layersPopover->applyEditorTheme(dark);
    if (m_presentPill)
        static_cast<EditorPresentPill*>(m_presentPill)->applyEditorTheme(dark);
    if (m_audiencePill)
        static_cast<AudiencePill*>(m_audiencePill)->applyEditorTheme(dark);
    m_elementsPanel->applyEditorTheme(dark);
    m_stepsPanel->applyEditorTheme(dark);
    if (m_pagesViewer)
        m_pagesViewer->applyEditorTheme(dark);
    m_edgeMarkCapsule->applyEditorTheme(dark);
    m_dropdownMenu->applyEditorTheme(dark);
    m_sheetMenu->applyTheme(dark);
    if (m_docsPopover)
        m_docsPopover->applyEditorTheme(dark);
    m_toast->applyTheme(dark);
    if (m_tooltipPill)
        m_tooltipPill->applyEditorTheme(dark);
    m_confirm->applyTheme(dark);
    for (EditorSheet* sheet : sheets())
        sheet->applyEditorTheme(dark);
    window()->setProperty("finilyDark", m_darkUi);
}

void FloatingToolbar::refreshFromCanvas() {
    if (!m_canvas)
        return;

    if (m_cachedThemeMode < 0 || !m_themeSettingTimer.isValid() || m_themeSettingTimer.elapsed() >= 1500) {
        m_cachedThemeMode = savedThemeMode();
        m_themeSettingTimer.restart();
    }
    const bool dark = m_cachedThemeMode == ThemeDark;
    if (dark != m_darkUi)
        applyThemeToAll(dark);

    // También puede cambiar la herramienta desde el teclado o el lápiz.
    if (m_openPopover && m_optionsBar->tool() != m_canvas->tool()
        && (m_openPopover == m_sliderPopover || m_openPopover == m_penEditor || m_openPopover == m_eraserPanel
            || m_openPopover == m_handwritingPanel || m_openPopover == m_shapesPanel || m_openPopover == m_colorPopover))
        closeTransientPopovers();
    static_cast<AudiencePill*>(m_audiencePill)->setZoomed(m_canvas->isAudienceZoomOn());
    if (m_stepsPanel && m_stepsPanel->isVisible())
        m_stepsPanel->syncFromCanvas();
    m_topBar->syncFromCanvas(m_canvas);
    m_toolsBar->syncFromCanvas(m_dockMode);
    m_optionsBar->syncFromCanvas(m_optionsMode);

    const bool split = m_splitLeftOffset > 0 || m_splitRightWidth > 0;
    syncPageCapsule(split);
    if (m_audioSession && m_audioSession->isRecordingOrPaused() && m_canvas)
        m_audioSession->addPageMark(m_canvas->currentPageIndex());
    if (m_openPopover == m_eraserPanel) m_eraserPanel->syncFromCanvas();
    else if (m_openPopover == m_handwritingPanel) m_handwritingPanel->syncFromCanvas();
    else if (m_openPopover == m_textPanel) m_textPanel->syncFromCanvas();
    else if (m_openPopover == m_shapesPanel) m_shapesPanel->syncFromCanvas();
    else if (m_openPopover == m_paperPanel) m_paperPanel->syncFromCanvas();
    else if (m_openPopover == m_audioPopover && m_canvas) m_audioPopover->setNotebookContext(m_canvas->currentFilePath(), m_canvas->currentPageIndex());
    else if (m_openPopover == m_layersPopover && m_layersPopover) {
        const QSize prev = m_layersPopover->size();
        m_layersPopover->syncFromCanvas();
        if (m_layersPopover->size() != prev)
            placeOpenCard();
    }
    else if (m_openPopover == m_colorPopover) m_colorPopover->setBarColors(m_canvas->toolPalette(m_colorTargetTool));

    if (m_pagesViewer && m_pagesViewer->isVisible())
        m_pagesViewer->syncActivePageOnly();
    if (m_presentMode && m_presentPill)
        static_cast<EditorPresentPill*>(m_presentPill)->syncState(m_canvas->tool(), m_canvas->currentPageIndex(), m_canvas->pageCount());

    positionAll();
}

bool FloatingToolbar::isCardOpen(const QWidget* card) const {
    return card && m_openPopover == card && card->isVisible();
}

void FloatingToolbar::showToolCard(EditorGlassCard* card, const QRect& anchorRect) {
    m_openPopover = card;
    m_openPopoverAnchor = anchorRect;
    positionFloatingCard(card, anchorRect);
    card->show();
    card->raise();
    playEntry(card);
    updateOverlayMask();
}

void FloatingToolbar::openPagesViewer() {
    if (!m_canvas)
        return;
    closeTransientPopovers();
    closeElements();
    m_pagesViewer->setGeometry(rect());
    m_pagesViewer->openViewer();
    positionAll();
}

void FloatingToolbar::openToolPanel(ToolType tool, const QRect& anchorRect) {
    EditorGlassCard* target = nullptr;
    if (tool == ToolType::Eraser) target = m_eraserPanel;
    else if (tool == ToolType::Shape || tool == ToolType::Polyline) target = m_shapesPanel;
    if (!target)
        return;

    const bool wasOpen = isCardOpen(target);
    closeTransientPopovers();
    if (wasOpen)
        return;

    if (target == m_eraserPanel) m_eraserPanel->syncFromCanvas();
    else if (target == m_shapesPanel) m_shapesPanel->prepareToOpen();
    showToolCard(target, anchorRect);
}

void FloatingToolbar::openPaperPanel(const QRect& anchorRect) {
    if (m_paperSheet) {
        closeTransientPopovers();
        m_paperSheet->setGeometry(rect());
        m_paperSheet->openPaper();
        updateOverlayMask();
        return;
    }
    const bool wasOpen = isCardOpen(m_paperPanel);
    closeTransientPopovers();
    if (wasOpen)
        return;
    m_paperPanel->syncFromCanvas();
    showToolCard(m_paperPanel, anchorRect);
}

void FloatingToolbar::openAudioPanel(const QRect& anchorRect) {
    const bool wasOpen = isCardOpen(m_audioPopover);
    closeTransientPopovers();
    if (wasOpen || !m_audioPopover)
        return;
    m_audioPopover->setNotebookContext(m_canvas ? m_canvas->currentFilePath() : QString(),
                                       m_canvas ? m_canvas->currentPageIndex() : 0);
    showToolCard(m_audioPopover, anchorRect);
}

void FloatingToolbar::openLayersPopover(const QRect& anchorRect) {
    const bool wasOpen = isCardOpen(m_layersPopover);
    closeTransientPopovers();
    if (wasOpen || !m_layersPopover)
        return;
    m_layersPopover->syncFromCanvas();
    if (m_topBar)
        m_topBar->setLayersOpen(true);
    showToolCard(m_layersPopover, anchorRect);
}

void FloatingToolbar::openColorPopover(ToolType tool, const QRect& anchorRect) {
    const bool wasOpen = isCardOpen(m_colorPopover);
    closeTransientPopovers();
    if (wasOpen)
        return;
    m_colorFor = ColorFor::Tool;
    m_colorTargetTool = tool;
    m_colorPopover->setPaletteMode(true, m_canvas->toolPalette(tool));
    m_colorPopover->setColor(m_canvas->toolColor(tool));
    showToolCard(m_colorPopover, anchorRect);
}

// El color de lo elegido, o el del texto que se escribe: ese no cambia los de la barra.
void FloatingToolbar::openSelectionColor(const QRect& anchorRect) {
    const bool wasOpen = isCardOpen(m_colorPopover);
    closeTransientPopovers();
    if (wasOpen)
        return;
    m_colorFor = ColorFor::Selection;
    const SelectionStyle style = m_canvas->selectionStyle();
    m_colorPopover->setPaletteMode(false);
    m_colorPopover->setColor(style.color ? *style.color : style.fillColor.value_or(m_canvas->textColor()));
    showToolCard(m_colorPopover, anchorRect);
}

void FloatingToolbar::openPenEditor(const QRect& anchorRect) {
    const bool wasOpen = isCardOpen(m_penEditor);
    closeTransientPopovers();
    if (wasOpen)
        return;
    m_penEditor->configure(m_canvas->inkPreset(m_canvas->tool()), m_canvas->isCurrentSheetDark(), m_canvas->paperColor());
    showToolCard(m_penEditor, anchorRect);
}

void FloatingToolbar::applyPickedColor(ColorFor target, ToolType tool, const QColor& color, bool live) {
    if (target == ColorFor::Paper) {
        m_canvas->setCustomBackground(color);
        return;
    }
    if (target == ColorFor::Tool)
        m_canvas->setCustomSwatchColor(tool, color, live);
    if (target == ColorFor::Selection || m_canvas->hasSelection())
        m_canvas->setTextOrSelectionColor(color, live);
}

void FloatingToolbar::pickFromSheet(std::function<void(const QColor&)> picked) {
    m_dropper = std::move(picked);
    showToast(tr("Toca en la hoja el color que quieres copiar"));
}

void FloatingToolbar::openDropdown(QWidget* anchor, const QVector<EditorDropdownItem>& items, std::function<void(int)> cb) {
    if (!m_dropdownMenu)
        return;
    closeTransientPopovers();
    const QRect at = anchor ? QRect(anchor->mapTo(this, QPoint(0, 0)), anchor->size()) : QRect(16, 48, 1, 1);
    m_dropdownMenu->openMenu(items, at, size(), [this, cb = std::move(cb)](int id) {
        updateOverlayMask();
        if (cb) cb(id);
    });
    updateOverlayMask();
}

void FloatingToolbar::showEdgeMarkCapsule(const QPointF& screenPos, const QPointF& worldPos) {
    if (!m_edgeMarkCapsule || !m_canvas)
        return;
    closeTransientPopovers();
    m_edgeMarkCapsule->showAtWorldPoint(worldPos, m_canvas->inkColor());
    const QPointF at = mapFromGlobal(m_canvas->mapToGlobal(screenPos)); // en dos lados el lienzo no empieza en 0,0
    const int x = std::clamp(int(at.x()) - m_edgeMarkCapsule->width() / 2,
                             12, std::max(12, width() - m_edgeMarkCapsule->width() - 12));
    int y = int(at.y()) - m_edgeMarkCapsule->height() - 16;
    const int minY = m_topBar ? m_topBar->geometry().bottom() + 8 : 48;
    if (y < minY)
        y = int(at.y()) + 18;
    m_edgeMarkCapsule->move(x, std::clamp(y, minY, std::max(minY, height() - m_edgeMarkCapsule->height() - 12)));
    updateOverlayMask();
}

void FloatingToolbar::closeTransientPopovers() {
    m_sheetMenu->closeMenu();
    if (std::exchange(m_dropper, {})) // se dejó sin elegir color
        m_toast->dismiss();
    QList<QWidget*> pops = {
        m_eraserPanel, m_handwritingPanel, m_penEditor,
        m_textPanel, m_shapesPanel, m_paperPanel, m_audioPopover, m_layersPopover,
        m_colorPopover, m_sliderPopover, m_edgeMarkCapsule, m_dropdownMenu, m_docsPopover
    };
    const QWidget* focused = QApplication::focusWidget();
    bool returnFocus = false;
    if (m_openPopover && !pops.contains(m_openPopover))
        pops.append(m_openPopover);
    for (QWidget* w : std::as_const(pops)) {
        if (w && w->isVisible()) {
            returnFocus = returnFocus || (focused && w->isAncestorOf(focused));
            w->hide();
        }
    }
    if (m_tooltipPill)
        m_tooltipPill->hideTooltip();
    if (m_topBar)
        m_topBar->setLayersOpen(false);
    m_openPopover = nullptr;
    // Si se escribía en un buscador, el teclado vuelve al lienzo (o al texto a medio escribir).
    if (returnFocus && m_canvas) {
        if (m_canvas->isInlineTextEditing())
            m_canvas->focusInlineTextEditor();
        else
            m_canvas->setFocus();
    }
    updateOverlayMask();
}

void FloatingToolbar::positionFloatingCard(QWidget* card, const QRect& anchorRect) {
    if (card && card->property("edgeStrip").toBool()) { // las páginas de la tableta
        card->move(width() - card->width(), height() - card->height());
        return;
    }
    if (!card)
        return;
    if (card == m_shapesPanel) {
        placeSidePanel(card);
        return;
    }
    const int minY = (m_topBar && m_topBar->isVisible()) ? topBarHeight() + 8 : cardGap();
    const int maxBottom = height() - m_imeBottomPx - cardGap();
    QRect free = rect().adjusted(cardGap(),minY,-cardGap(),-cardGap());
    free.setBottom(std::min(free.bottom(), maxBottom));
    for (EditorBar* dock : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
        if (!dock->isVisible())
            continue;
        switch (dock == m_toolsBar ? m_dockMode : m_optionsMode) {
        case ToolbarDockMode::Top: break; // depende de dónde quede el menú: se mira al final
        case ToolbarDockMode::Float: free.setBottom(std::min(free.bottom(),dock->y()-10)); break;
        case ToolbarDockMode::Left: free.setLeft(std::max(free.left(),dock->geometry().right()+10)); break;
        case ToolbarDockMode::Right: free.setRight(std::min(free.right(),dock->x()-10)); break;
        }
    }
    if (card == m_textPanel)
        m_textPanel->fitHeight(std::max(160, free.height()));

    // Centrado bajo el botón que lo abrió.
    int x = anchorRect.center().x() - card->width() / 2;
    int y = anchorRect.bottom() + 14;
    // Junto al borde de abajo se abre hacia arriba, para no tapar el botón.
    if (y + card->height() + cardGap() > height() && anchorRect.top() > height() / 2)
        y = anchorRect.top() - card->height() - 14;
    if (card == m_docsPopover && m_topBar && !m_docPicked) {
        const int dx = std::clamp(std::max(m_topBar->x(), free.left()), cardGap(), std::max(cardGap(), width() - card->width() - cardGap()));
        const int dy = std::clamp(m_topBar->geometry().bottom() + 10, minY,
                                  std::max(minY, height() - card->height() - cardGap()));
        card->move(dx, dy);
        return;
    }
    for (EditorBar* dock : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
        if (!dock->isVisible() || !dock->geometry().contains(anchorRect.center()))
            continue;
        const auto side = dock == m_toolsBar ? m_dockMode : m_optionsMode;
        if (side == ToolbarDockMode::Left || side == ToolbarDockMode::Right) {
            x = side == ToolbarDockMode::Left ? dock->geometry().right()+10 : dock->x()-card->width()-10;
            y = anchorRect.center().y()-card->height()/2;
        } else {
            y = side == ToolbarDockMode::Float ? dock->y()-card->height()-10 : dock->geometry().bottom()+10;
        }
    }

    if (free.width() >= card->width())
        x = std::clamp(x, free.left(), free.right()-card->width()+1);
    // Las piezas de arriba solo empujan al menú si están justo encima de él.
    for (EditorBar* dock : {static_cast<EditorBar*>(m_toolsBar), static_cast<EditorBar*>(m_optionsBar)}) {
        const bool top = (dock == m_toolsBar ? m_dockMode : m_optionsMode) == ToolbarDockMode::Top;
        if (top && dock->isVisible() && dock->x() < x + card->width() && dock->geometry().right() > x)
            free.setTop(std::max(free.top(), dock->geometry().bottom() + 10));
    }
    if (free.height() >= card->height())
        y = std::clamp(y, free.top(), free.bottom()-card->height()+1);
    x = std::clamp(x, cardGap(), std::max(cardGap(), width() - card->width() - cardGap()));
    y = std::clamp(y, minY, std::max(minY, maxBottom - card->height()));
    card->move(x, y);
}

// Panel lateral a todo el alto que dejan libre las barras y el zoom.
void FloatingToolbar::placeSidePanel(QWidget* panel) {
    int right = width() - cardGap(), top = topBarHeight() + 12;
    int bottom = m_pageCapsule->isVisible() ? m_pageCapsule->y() - 10 : height() - cardGap();
    const QPair<EditorBar*, ToolbarDockMode> bars[] = {{m_toolsBar, m_dockMode}, {m_optionsBar, m_optionsMode}};
    for (const auto& [bar, side] : bars)
        if (bar->isVisible() && side == ToolbarDockMode::Right)
            right = std::min(right, bar->x() - 10);
    const int w = std::min(372, std::max(260, right - cardGap()));
    for (const auto& [bar, side] : bars) {
        if (!bar->isVisible() || bar->geometry().right() + 8 <= right - w || bar->x() - 8 >= right)
            continue;
        if (side == ToolbarDockMode::Top)
            top = std::max(top, bar->geometry().bottom() + 10);
        else if (side == ToolbarDockMode::Float)
            bottom = std::min(bottom, bar->y() - 10);
    }
    panel->setGeometry(std::max(cardGap(), right - w), top, w, std::max(220, bottom - top));
}

void FloatingToolbar::setTopHidden(bool hidden) {
    writeAppSetting(QStringLiteral("toolbar/topHidden"), hidden);
    closeTransientPopovers();
    positionAll();
}

void FloatingToolbar::openMoreMenu(const QRect& anchor) {
    enum { Photo, Audio, Present, Audience, Steps, Stream, Magnifier, Paper, Export, Fit, OneSide, Settings };
    QVector<EditorDropdownItem> items;
    const bool streamOn = m_canvas && m_canvas->streamMode();
    if (tabletUi()) {
#ifdef Q_OS_ANDROID
        items.append({Photo, tr("Tomar foto"), {}, QStringLiteral("camera")});
#endif
        items.append({Audio, tr("Grabar clase"), {}, QStringLiteral("mic")});
        items.append({Steps, tr("Animar"), {}, QStringLiteral("play")});
        items.append({Present, tr("Modo enfoque"), {}, QStringLiteral("expand")});
        items.append({Paper, tr("Papel"), {}, QStringLiteral("paper")});
        items.append({Export, tr("Exportar"), {}, QStringLiteral("export")});
        if (m_splitLeftOffset > 0 || m_splitRightWidth > 0)
            items.append({OneSide, tr("Volver a un solo lado"), {}, QStringLiteral("board")});
        items.append({Settings, tr("Ajustes"), {}, QStringLiteral("gear"), QStringLiteral("ui"), true});
    } else {
        items.append({Audience, m_audience ? tr("Dejar de mostrar a los alumnos") : tr("Mostrar a los alumnos"),
                      {}, QStringLiteral("board")});
        items.append({Steps, tr("Orden de la clase"), {}, QStringLiteral("sort")});
        items.append({Present, tr("Modo enfoque"), {}, QStringLiteral("expand")});
        items.append({Stream, streamOn ? tr("Transmisión fluida (activa)") : tr("Modo transmisión (Meet / Zoom)"),
                      {}, QStringLiteral("refresh")});
        items.append({Magnifier, (m_magnifier && m_magnifier->isOpen()) ? tr("Cerrar lupa") : tr("Lupa para escribir"),
                      {}, QStringLiteral("search")});
        items.append({Audio, tr("Grabar clase"), {}, QStringLiteral("mic")});
        items.append({Fit, tr("Centrar la hoja"), {}, QStringLiteral("expand"), QStringLiteral("ui"), true});
    }
    openMenuAt(anchor, items, [this, anchor](int id) {
        switch (id) {
        case Photo: takePhotoAction(); break;
        case Audio: openAudioPanel(anchor); break;
        case Present: setPresentationMode(true); break;
        case Audience: setAudienceVisible(!m_audience); break;
        case Steps: setStepsPanelOpen(!m_stepsPanel->isVisible()); break;
        case Stream: {
            if (!m_canvas)
                break;
            const bool next = !m_canvas->streamMode();
            m_canvas->setStreamMode(next);
            showToast(next ? tr("Modo transmisión activado (60 Hz)")
                           : tr("Modo transmisión desactivado"));
            break;
        }
        case Magnifier: toggleMagnifier(); break;
        case Paper: openPaperPanel(anchor); break;
        case Export: exportPdfDialog(); break;
        case Fit: m_canvas->resetViewport(); break;
        case OneSide: emit splitViewToggled(); break;
        default: openSettingsModal(QStringLiteral("lapiz")); break;
        }
    });
}

void FloatingToolbar::takePhotoAction() {
#ifdef Q_OS_ANDROID
    closeTransientPopovers();
    QPointer<FloatingToolbar> guard(this);
    finily::android::takePhoto([guard](const QString& path) {
        if (!guard) {
            if (!path.isEmpty())
                QFile::remove(path);
            return;
        }
        if (path.isEmpty()) {
            guard->showToast(tr("No se pudo abrir la cámara"));
            return;
        }
        if (guard->m_canvas)
            guard->m_canvas->importImageFile(path);
        QFile::remove(path);
        guard->refreshFromCanvas();
    });
#endif
}

// Pegadas al borde: cada una con las esquinas de su lado, o las dos sobre una franja si van arriba o apiladas.
void FloatingToolbar::seatBars() {
    m_strips.clear();
    const bool fixed = EditorBar::isFixed(), stacked = m_dockMode == ToolbarDockMode::Float && m_optionsMode == ToolbarDockMode::Float;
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
            if (first <= centered && centered <= last) { // si no cabe centrada, baja a la fila siguiente
                x = centered;
                y = edgeGap() + (tokens::size::Bar - dock->height()) / 2;
            }
        }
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
        const int px = std::max(edgeGap(), W - edgeGap() - m_pageCapsule->width());
        int py = H - edgeGap() - m_pageCapsule->height();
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
    const int capPx = std::max(edgeGap(), W - edgeGap() - m_pageCapsule->width());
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
            if (w == m_settingsModal
                && ((m_openPopover && m_openPopover->isVisible()) || (m_edgeMarkCapsule && m_edgeMarkCapsule->isVisible())))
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
            const QPoint at = pointerPos(event).toPoint();
            const QColor color = m_canvas->grab(QRect(at, QSize(1, 1))).toImage().pixelColor(0, 0);
            m_swallowNextCanvasRelease = true; // ese toque no dibuja
            m_swallowTimer.restart();
            event->accept();
            m_toast->dismiss();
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
            const bool anyPop = (m_openPopover && m_openPopover->isVisible() && !m_openPopover->property("edgeStrip").toBool())
                || (m_edgeMarkCapsule && m_edgeMarkCapsule->isVisible());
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

#ifdef FINILY_DEV_SNAPSHOTS
// Toca cada opción de Ajustes y de Exportar y mira si cambió de verdad lo que dice.
void FloatingToolbar::probeSheets() {
    QFile log(qEnvironmentVariable("FINILY_SNAPSHOT_LOG"));
    if (!log.open(QIODevice::WriteOnly) || !m_canvas)
        return;
    const auto check = [&log](const QString& what, bool ok) {
        log.write((ok ? QStringLiteral("bien  ") : QStringLiteral("MAL   ")).toUtf8() + what.toUtf8() + '\n');
    };
    const auto tap = [](QWidget* w, const QPointF& pos) {
        for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent ev(type, pos, w->mapToGlobal(pos), Qt::LeftButton,
                           type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(w, &ev);
        }
    };
    auto* form = m_settingsModal->findChild<EditorForm*>();
    const auto row = [&](EditorForm* f, const char* id, qreal fromRight = 40.0) {
        QRectF r = f->rowRect(QString::fromLatin1(id));
        f->scrollTo(r.center().y() - f->height() * 0.5, false);
        r.translate(0.0, -f->offset());
        tap(f, QPointF(r.right() - fromRight, r.center().y()));
    };
    const auto flips = [&](const char* id, const std::function<bool()>& state) {
        const bool before = state();
        row(form, id);
        const bool once = state() != before;
        row(form, id);
        check(QStringLiteral("interruptor %1").arg(QString::fromLatin1(id)), once && state() == before);
    };

    openSettingsModal(QStringLiteral("lapiz"));
    flips("hold", [this] { return m_canvas->holdToShapeEnabled(); });
    flips("guides", [this] { return m_canvas->smartGuidesEnabled(); });
    EditorSegControl* seg = nullptr;

    m_settingsModal->openSection(QStringLiteral("lapiz"));
    flips("eraserTip", [this] { return m_canvas->stylusEraserTipEnabled(); });
    flips("palm", [this] { return m_canvas->palmRejectionEnabled(); });
    const TabletAction upper = m_canvas->stylusUpperAction();
    row(form, "upper");
    check("un botón abre su lista de acciones", !form->rowRect(QStringLiteral("act18")).isEmpty());
    closeOpenModal();
    check("Escape vuelve sin cerrar Ajustes", m_settingsModal->isVisible() && !form->rowRect(QStringLiteral("upper")).isEmpty());
    row(form, "upper");
    row(form, "act17");
    check("elegir una acción la guarda y vuelve", m_canvas->stylusUpperAction() == TabletAction::NextPage
          && !form->rowRect(QStringLiteral("upper")).isEmpty());
    m_canvas->setStylusUpperAction(upper);
    row(form, "pad2");
    row(form, "act13");
    check("botón de la tableta", readAppSetting(QStringLiteral("tablet/padButton2")).toInt() == int(TabletAction::Hand));
    m_settingsModal->openSection(QStringLiteral("puntero"));
    const QRectF tiles = form->rowRect(QStringLiteral("cursor"));
    tap(form, QPointF(tiles.left() + tiles.width() * 0.62, tiles.top() + 40.0));
    check("puntero de aro", m_canvas->cursorStyle() == int(PointerStyle::Ring));
    m_canvas->setCursorStyle(0);

    m_settingsModal->openSection(QStringLiteral("calculadora"));
    if (!form->rowRect(QStringLiteral("calc")).isEmpty()) {
        flips("calc", [this] { return m_canvas->smartCalcEnabled(); });
        flips("calc", [this] { return m_canvas->smartCalcEnabled(); });
    }
    m_settingsModal->openSection(QStringLiteral("apariencia"));
    for (EditorSegControl* now : form->findChildren<EditorSegControl*>())
        if (now->isVisible() && (!seg || now->y() > seg->y()))
            seg = now;
    tap(seg, QPointF(seg->width() - 12.0, 17.0));
    check("documentos abiertos: todos", m_openDocsMode == 1);
    tap(seg, QPointF(12.0, 17.0));
    check("documentos abiertos: solo el actual", m_openDocsMode == 0);
    m_settingsModal->openSection(QStringLiteral("atajos"));
    const auto press = [this](int key, const QString& text) {
        QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier, text);
        QCoreApplication::sendEvent(m_settingsModal, &down);
    };
    const QString penKey = shortcuts::toolKey(2);
    const QString eraserKey = shortcuts::toolKey(4);
    row(form, "key2");
    press(eraserKey.at(0).unicode(), eraserKey.toLower());
    check("cambiar la tecla del lápiz intercambia", shortcuts::toolKey(2) == eraserKey && shortcuts::toolKey(4) == penKey);
    row(form, "keysReset");
    check("volver a las teclas de siempre", shortcuts::allDefault());
    m_canvas->setTool(ToolType::Pen);
    m_settingsModal->closeSheet();
    m_canvas->setTool(ToolType::Hand);
    usePen(2);
    check("la tecla 3 pone el tercer lápiz del estuche, el bolígrafo", m_canvas->tool() == ToolType::Pen && m_canvas->penTip() == int(PenTip::Ballpoint));

    exportPdfDialog();
    form = m_exportSheet->findChild<EditorForm*>();
    const int all = m_exportSheet->pagesToExport();
    check("exportar todas", all == m_canvas->pageCount());
    m_exportSheet->choose(EditorExportSheet::Pdf, EditorExportSheet::Current, true, true);
    check("exportar solo esta", m_exportSheet->pagesToExport() == 1);
    m_exportSheet->choose(EditorExportSheet::Pdf, EditorExportSheet::Marked, true, true);
    int marked = 0;
    for (int i = 0; i < m_canvas->pageCount(); ++i)
        marked += m_canvas->pageMarked(i);
    check("exportar solo las marcadas", m_exportSheet->pagesToExport() == (marked ? marked : all));
    check("no pisa el cuaderno abierto", !m_exportSheet->exportTo(m_canvas->currentFilePath()));
    check("con la hoja abierta no actúan los atajos", hasModalOpen());
    closeOpenModal();
    check("Escape la cierra", !m_exportSheet->isVisible() && !hasModalOpen());
}

void FloatingToolbar::applySnapshotScene(const QString& scene) {
    if (scene == QLatin1String("premium-left") || scene == QLatin1String("premium-bottom")) {
        const bool bottom = scene == QLatin1String("premium-bottom");
        setDockMode(bottom ? ToolbarDockMode::Float : ToolbarDockMode::Top);
        m_optionsMode = bottom ? ToolbarDockMode::Float : ToolbarDockMode::Left;
        selectTool(bottom ? ToolType::Shape : ToolType::Eraser);
        if (bottom)
            m_canvas->setShapeKind(ShapeKind::Triangle);
        else
            m_canvas->setEraserMode(EraserMode::Area);
    } else if (scene == QLatin1String("left")) {
        setDockMode(ToolbarDockMode::Left);
    } else if (scene == QLatin1String("float")) {
        setDockMode(ToolbarDockMode::Float);
    } else if (scene == QLatin1String("switch")) {
        selectTool(ToolType::Pen);
        const ToolType order[] = {ToolType::Hand, ToolType::Shape, ToolType::Eraser, ToolType::Pen};
        for (int i = 0; i < 4; ++i)
            QTimer::singleShot(500 + i * 500, this, [this, t = order[i]] { selectTool(t); });
    } else if (scene == QLatin1String("sel") || scene == QLatin1String("lasso-bar") || scene == QLatin1String("eraser-bar")) {
        selectTool(scene == QLatin1String("sel") ? ToolType::Select
                   : scene == QLatin1String("lasso-bar") ? ToolType::Lasso : ToolType::Eraser);
    } else if (scene == QLatin1String("pen") || scene == QLatin1String("hl") || scene == QLatin1String("eraser")
               || scene == QLatin1String("fill") || scene == QLatin1String("lasso") || scene == QLatin1String("text")
               || scene == QLatin1String("shapes")) {
        const ToolType t = scene == QLatin1String("pen") ? ToolType::Pen
            : scene == QLatin1String("hl") ? ToolType::Highlighter
            : scene == QLatin1String("eraser") ? ToolType::Eraser
            : scene == QLatin1String("fill") ? ToolType::Fill
            : scene == QLatin1String("lasso") ? ToolType::Lasso
            : scene == QLatin1String("text") ? ToolType::Text : ToolType::Shape;
        selectTool(t);
        openToolPanel(t, m_optionsBar->geometry());
    } else if (scene.startsWith(QLatin1String("color"))) {
        // color, color1 (paletas), color2 (a tu gusto)
        selectTool(ToolType::Pen);
        openColorPopover(ToolType::Pen, m_optionsBar->colorRect());
        if (auto* seg = m_colorPopover->findChild<EditorSegControl*>(); seg && scene.size() > 5) {
            seg->setCurrentIndex(scene.mid(5).toInt());
            emit seg->currentIndexChanged(seg->currentIndex());
        }
    } else if (scene == QLatin1String("width")) {
        selectTool(ToolType::Pen);
        emit m_optionsBar->newPenRequested(m_optionsBar->itemRect(QStringLiteral("newPen")));
    } else if (scene == QLatin1String("paper")) {
        openPaperPanel(m_topBar->paperButtonRect());
    } else if (scene == QLatin1String("titlemenu")) {
        openDocsPopover(m_topBar->titleButtonRect());
    } else if (scene.startsWith(QLatin1String("elements"))) {
        // elements0 (fórmulas), 1 (stickers), 2 (sellos), 3 (imágenes); «:texto» escribe en el buscador
        openElements(scene.mid(8, 1).toInt());
        if (scene.contains(QLatin1Char(':')))
            m_elementsPanel->search(scene.section(QLatin1Char(':'), 1));
    } else if (scene == QLatin1String("right-pen") || scene == QLatin1String("float-pen")) {
        setDockMode(scene == QLatin1String("right-pen") ? ToolbarDockMode::Right : ToolbarDockMode::Float);
        openPenEditor(m_optionsBar->itemRect(QStringLiteral("newPen")));
    } else if (scene.startsWith(QLatin1String("paginas"))) {
        // paginas0/1/2 (todas, marcadas, índice); «:elegir», «:arrastrar», «:toques» o «:medir»
        const QString extra = scene.section(QLatin1Char(':'), 1);
        const bool many = extra == QLatin1String("medir500");
        if (many) {
            QVector<PageData> more;
            for (int i = m_canvas->pageCount(); i < 500; ++i)
                more.append(*m_canvas->pageDataAt(i % m_canvas->pageCount()));
            for (int i = 0; i < more.size(); ++i)
                if (!more.at(i).images.isEmpty())
                    more[i].images[0].id = freshId(); // que ninguna comparta miniatura
            m_canvas->insertPages(m_canvas->pageCount(), more);
        }
        openPagesViewer();
        m_pagesViewer->setFilter(scene.mid(7, 1).toInt());
        if (extra == QLatin1String("elegir")) {
            m_pagesViewer->selectForSnapshot({2, 7});
        } else if (extra == QLatin1String("arrastrar") || extra == QLatin1String("soltar")) {
            QTimer::singleShot(300, this, [this, extra] {
                m_pagesViewer->dragForSnapshot(1, 7, extra == QLatin1String("soltar"));
            });
        } else if (extra == QLatin1String("toques") || extra.startsWith(QLatin1String("medir"))) {
            QTimer::singleShot(200, this, [this, extra] {
                QStringList lines;
                if (extra == QLatin1String("toques"))
                    m_pagesViewer->probe(lines);
                else
                    m_pagesViewer->measure(lines);
                QFile log(qEnvironmentVariable("FINILY_SNAPSHOT_LOG"));
                if (log.open(QIODevice::WriteOnly))
                    log.write(lines.join(QLatin1Char('\n')).toUtf8() + '\n');
            });
        }
    } else if (scene == QLatin1String("left-width") || scene == QLatin1String("left-elements")) {
        setDockMode(ToolbarDockMode::Left);
        if (scene == QLatin1String("left-width"))
            emit m_optionsBar->newPenRequested(m_optionsBar->itemRect(QStringLiteral("newPen")));
        else
            openElements();
    } else if (scene == QLatin1String("carga")) {
        // Recorre toda la lista de stickers cuadro a cuadro y anota tiempos y memoria.
        openElements(EditorElementsPanel::Stickers);
        EditorScrollView* view = nullptr;
        for (auto* list : m_elementsPanel->findChildren<EditorScrollView*>())
            if (list->isVisible())
                view = list;
        const auto rssKb = [] {
            QFile f(QStringLiteral("/proc/self/statm"));
            return f.open(QIODevice::ReadOnly) ? f.readAll().split(' ').value(1).toLongLong() * 4 : 0;
        };
        QTimer::singleShot(300, this, [this, view, rssKb] {
            QFile log(qEnvironmentVariable("FINILY_SNAPSHOT_LOG"));
            if (!view || !log.open(QIODevice::WriteOnly))
                return;
            const qint64 before = rssKb();
            double total = 0.0, worst = 0.0;
            int n = 0;
            for (qreal y = 0.0; y < view->contentHeight(); y += 30.0, ++n) {
                QElapsedTimer t;
                t.start();
                view->scrollTo(y, false);
                QApplication::processEvents(); // pinta y crea las miniaturas que tocan
                const double ms = t.nsecsElapsed() / 1e6;
                total += ms;
                worst = std::max(worst, ms);
            }
            log.write(QStringLiteral("alto %1 px, %2 cuadros, media %3 ms, peor %4 ms, memoria %5 -> %6 MB\n")
                          .arg(view->contentHeight()).arg(n).arg(total / std::max(1, n), 0, 'f', 2).arg(worst, 0, 'f', 1)
                          .arg(before / 1024).arg(rssKb() / 1024).toUtf8());
        });
    } else if (scene == QLatin1String("hojas")) {
        probeSheets();
    } else if (scene.startsWith(QLatin1String("ajustes"))) {
        openSettingsModal(scene.section(QLatin1Char(':'), 1)); // ajustes:lapiz, ajustes:atajos…
    } else if (scene.startsWith(QLatin1String("exportar"))) {
        // exportar:formato,páginas,cuadrícula,apuntes  (0/1/2, 0/1/2, 0/1, 0/1)
        const QStringList o = scene.section(QLatin1Char(':'), 1).split(QLatin1Char(','));
        exportPdfDialog();
        if (o.size() == 4)
            m_exportSheet->choose(EditorExportSheet::Format(o.at(0).toInt()), EditorExportSheet::Range(o.at(1).toInt()),
                                  o.at(2) == QLatin1String("1"), o.at(3) == QLatin1String("1"));
        const QString out = qEnvironmentVariable("FINILY_SNAPSHOT_EXPORT");
        if (!out.isEmpty())
            m_exportSheet->exportTo(out);
    }
}
#endif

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
