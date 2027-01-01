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
#include "ui/editor/EditorExportSheet.h"
#include "ui/editor/EditorHandwritingPanel.h"
#include "ui/editor/EditorMagnifier.h"
#include "ui/editor/EditorPackSheet.h"
#include "ui/editor/EditorPaperSheet.h"
#include "ui/editor/EditorModals.h"
#include "ui/editor/EditorOptionsBar.h"
#include "ui/editor/EditorOverlayPills.h"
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
        openSettingsModal(QStringLiteral("apariencia"));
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
    if (m_openPopover || m_dropper) {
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

    if (m_canvas->lastStateChangeWasPlainStroke() && !m_presentMode
        && m_optionsBar->tool() == m_canvas->tool()) {
        if (m_stepsPanel && m_stepsPanel->isVisible())
            m_stepsPanel->syncFromCanvas();
        if (m_pagesViewer && m_pagesViewer->isVisible())
            m_pagesViewer->syncActivePageOnly();
        return;
    }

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

void FloatingToolbar::closeTransientPopovers() {
    m_sheetMenu->closeMenu();
    if (std::exchange(m_dropper, {})) // se dejó sin elegir color
        m_toast->dismiss();
    QList<QWidget*> pops = {
        m_eraserPanel, m_handwritingPanel, m_penEditor,
        m_textPanel, m_shapesPanel, m_paperPanel, m_audioPopover, m_layersPopover,
        m_colorPopover, m_sliderPopover, m_dropdownMenu, m_docsPopover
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
    enum { Photo, Audio, Calc, Present, Audience, Steps, Paper, Export, OneSide, Settings };
    QVector<EditorDropdownItem> items;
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
        items.append({Audio, tr("Grabar clase"), {}, QStringLiteral("mic")});
    }
    if (m_canvas && (calculatorInstalled() || m_canvas->smartCalcEnabled())) {
        EditorDropdownItem calc{Calc, tr("Calculadora"), {}, QStringLiteral("calc"), QStringLiteral("folder")};
        calc.checked = m_canvas->smartCalcEnabled();
        items.insert(tabletUi() ? items.size() - 1 : items.size(), calc);
    }
    openMenuAt(anchor, items, [this, anchor](int id) {
        switch (id) {
        case Photo: takePhotoAction(); break;
        case Audio: openAudioPanel(anchor); break;
        case Present: setPresentationMode(true); break;
        case Audience: setAudienceVisible(!m_audience); break;
        case Steps: setStepsPanelOpen(!m_stepsPanel->isVisible()); break;
        case Paper: openPaperPanel(anchor); break;
        case Export: exportPdfDialog(); break;
        case OneSide: emit splitViewToggled(); break;
        case Calc:
            m_canvas->setSmartCalcEnabled(!m_canvas->smartCalcEnabled());
            if (m_canvas->smartCalcEnabled())
                showToast(tr("Escribe una operación y termina con ="));
            break;
        default: openSettingsModal(QStringLiteral("apariencia")); break;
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

} // namespace finily
