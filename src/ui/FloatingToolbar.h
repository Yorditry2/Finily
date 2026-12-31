#pragma once

#include "core/Types.h"
#include "ui/editor/EditorTheme.h"

#include <QColor>
#include <QElapsedTimer>
#include <QPointer>
#include <QRegion>
#include <QString>
#include <QVector>
#include <QWidget>

#include <array>
#include <functional>

class QShortcut;

class QLineEdit;

namespace finily {

class AudienceView;
class EditorStepsPanel;
class AudioSession;
class CanvasWidget;
class ConfirmDialog;
class Toast;
class EditorAudioPill;
class EditorAudioPopover;
class EditorLayersPopover;
class EditorColorPopover;
class EditorBar;
class EditorDocsPopover;
class EditorDropdownMenu;
class HomeMenu;
class EditorEdgeMarkCapsule;
class EditorElementsPanel;
class EditorExportSheet;
class EditorMagnifier;
class EditorPackSheet;
class EditorPaperSheet;
class EditorSheet;
class MagnifierTargetFrame;
class EditorEraserPanel;
class EditorHandwritingPanel;
class EditorOptionsBar;
class EditorPageCapsule;
class EditorZoomPill;
class EditorPagesViewer;
class EditorPaperPanel;
class EditorPenEditor;
class EditorSettingsModal;
class EditorShapesPanel;
class EditorSliderPopover;
class EditorTextPanel;
class EditorToolsBar;
class EditorTooltipPill;
class EditorTopBar;

enum class ToolbarDockPos { Izquierda, Arriba, Abajo };
enum class PageNavDirection { Horizontal, Vertical };

// Capa superpuesta al CanvasWidget (hermana en MainWindow::m_container).
// Todas las barras, docks, paneles, cápsulas y modales son hijos directos
// pintados con QPainter (cero Qt::Popup / QMenu / QDialog del sistema).
class FloatingToolbar : public QWidget {
    Q_OBJECT

public:
    using DockPos = ToolbarDockPos;
    using PageNavDirection = finily::PageNavDirection;

    struct TabEntry {
        QString title;
        bool dirty = false;
        bool active = false;
        bool isBoard = false;
        bool isPdf = false;
        QString filePath;
        int side = -1; // vista dividida: 0 = izquierda, 1 = derecha
    };

    explicit FloatingToolbar(CanvasWidget* canvas, QWidget* parent = nullptr);

    void refreshFromCanvas();
    void setNotebookTabs(const QVector<TabEntry>& tabs);


    void selectTool(ToolType tool);
    void usePen(int index); // en el orden del estuche
    void linkSettings(EditorSettingsModal* modal); // lo que se cambia en Ajustes llega al editor
    PageNavDirection pageNavDirection() const { return m_pageNavDir; }
    void setPageNavDirection(PageNavDirection dir);
    void openElements(int tab = -1); // EditorElementsPanel::Tab; -1: la última. Si ya está a la vista, la cierra
    void searchElements();
    void closeElements();
    void startInlineRenameActiveTab();
    void setDockMode(ToolbarDockMode mode);    // dónde va la barra de herramientas
    void setOptionsMode(ToolbarDockMode mode); // y la de lápices y opciones
    void openSettingsModal(const QString& section = QStringLiteral("lapiz"));
    bool hasModalOpen() const;
    void closeOpenModal();
    void closeTransientPopovers();
    bool handleEscape();
    void setPresentationMode(bool enabled);
    bool presentationMode() const { return m_presentMode; }
    // La hoja limpia en otra ventana o pantalla, mientras aquí siguen las barras.
    void setAudienceVisible(bool visible);
    bool isAudienceVisible() const { return !m_audience.isNull(); }
    // En la biblioteca los alumnos siguen viendo la última hoja, sin cerrar su ventana. Respeta una pausa del profesor.
    void setAudienceAway(bool away);
    // Muestra u oculta un paso; cuando no quedan, cambia de página. Nada si no hay alumnos mirando.
    void stepAudience(bool forward);
    void setPlaying(bool on); // tableta: la clase, en la misma hoja
    void setStepsPanelOpen(bool open);
    void toggleLayers();

    void importPdfDialog();
    void exportPdfDialog();
    void insertImageDialog();
    void takePhotoAction();

    void newDocumentAction();
    void openNotebookDialog();
    void saveNotebookAction();
    void saveNotebookAsDialog();
    bool confirmDiscardChanges(const QString& action);

    void showToast(const QString& message, bool withUndo = false);
    // Etiqueta flotante propia para controles de otros widgets (anclaje en coords. del contenedor).
    void setUpdateAvailable(const QString& version);
    void setSplitViewOpen(bool open);
    void setSplitBounds(int leftOffsetPx, int rightWidthPx);
    void setImeBottomInset(int px);
    int topBarHeight() const;
    bool isDarkUi() const { return m_darkUi; }
    // Menú o tarjeta de la vista dividida, colgados de una zona del contenedor.
    void openMenuAt(const QRect& anchor, const QVector<EditorDropdownItem>& items, std::function<void(int)> cb);
    void openMenuOver(const QRect& anchor, const QVector<EditorDropdownItem>& items, std::function<void(int)> cb); // sin cerrar la tarjeta abierta
    void placeOpenCard(); // tras cambiar de alto
    void openCardAt(const QRect& anchor, EditorGlassCard* card);
    void openPagesViewer(); // todas las páginas a pantalla completa
    // Elegir un documento de la biblioteca; recibe su ruta, o vacío si se eligió «este mismo».
    void openDocPicker(const QRect& anchor, const QString& title, const QString& sameLabel,
                       const QString& exceptPath, std::function<void(const QString&)> picked, bool canCreate = false);
    QRect splitButtonRect() const;
    // Hasta dónde pueden bajar las cápsulas de los dos lados sin tocar una pieza de abajo, y desde dónde estorba el zoom.
    int bottomFreeY() const;
    int zoomCapsuleLeft() const;

#ifdef FINILY_DEV_SNAPSHOTS
    void applySnapshotScene(const QString& scene);
#endif

signals:
    void toolKeysChanged();
    void selectionToOtherSideRequested();
    void homeRequested();
    void welcomeRequested();
    void recoverRequested();
    void renameRequested(const QString& newName);
    void openNotebookInNewTabRequested(const QString& filePath);
    void newDocumentRequested(finily::DocumentKind kind);
    void switchTabRequested(int index);
    void closeTabRequested(int index);
    void splitViewToggled();
    void topBarHeightChanged();
    void pagesMenuRequested(const QRect& anchor);
    void tabDragged(int index, const QPoint& globalPos, bool dropped);
    void openPageInSplitRequested(int pageIndex);
    void exportPageImageRequested();
    void padActionsChanged();
    void pageNavDirectionChanged(finily::FloatingToolbar::PageNavDirection dir);

public slots:
    void setDocumentTitle(const QString& title, bool unsaved);

protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
    void followPointer(QEvent* event);
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
#ifdef FINILY_DEV_SNAPSHOTS
    void probeSheets();
#endif

    void setOpenDocsMode(int mode);
    void openDocsPopover(const QRect& anchorRect);
    void applyThemeToAll(bool dark);
    void openToolPanel(ToolType tool, const QRect& anchorRect);
    void openPaperPanel(const QRect& anchorRect);
    void openAudioPanel(const QRect& anchorRect);
    void openLayersPopover(const QRect& anchorRect);
    void toggleMagnifier();
    void showSheetMenu(const QPoint& globalPos, const QPointF& world);
    void openColorPopover(ToolType tool, const QRect& anchorRect);
    void openSelectionColor(const QRect& anchorRect);
    void openPenEditor(const QRect& anchorRect);
    enum class ColorFor { Tool, Selection, Paper };
    void applyPickedColor(ColorFor target, ToolType tool, const QColor& color, bool live = false);
    void pickFromSheet(std::function<void(const QColor&)> picked); // gotero: el próximo toque en la hoja
    void openDropdown(QWidget* anchor, const QVector<EditorDropdownItem>& items, std::function<void(int)> cb);
    void showNewTabMenu(const QRect& anchorRect, bool canCreate = true);
    void showTabMenu(int index, const QPoint& globalPos);
    void showEdgeMarkCapsule(const QPointF& screenPos, const QPointF& worldPos);

    // Muestra un panel de la barra (solo uno a la vez) creciendo desde el botón que lo abrió.
    void showToolCard(EditorGlassCard* card, const QRect& anchorRect);
    bool isCardOpen(const QWidget* card) const;
    // Las dos barras se llevan a cualquier borde tirando de su asa.
    void connectBar(EditorBar* bar);
    ToolbarDockMode sideAt(const QPoint& at) const;
    QRect sideHint(ToolbarDockMode side) const;
    void positionAll();
    void seatBars();
    void setTopHidden(bool hidden);
    void openMoreMenu(const QRect& anchor);
    QVector<QRect> m_strips; // fondo de borde a borde bajo las barras pegadas
    QWidget* m_topLine = nullptr;
    void placeSidePanel(QWidget* panel);
    QPointF panelDropPoint(const QWidget* panel, int nth) const;
    void positionFloatingCard(QWidget* card, const QRect& anchorRect);
    void updateOverlayMask();

    QPointer<CanvasWidget> m_canvas;
    ToolbarDockMode m_dockMode = ToolbarDockMode::Left;     // herramientas
    ToolbarDockMode m_optionsMode = ToolbarDockMode::Float; // opciones
    int m_openDocsMode = 0; // 0 = Solo el actual, 1 = Todos
    PageNavDirection m_pageNavDir = PageNavDirection::Horizontal;
    bool m_darkUi = false;
    ColorFor m_colorFor = ColorFor::Tool; // de quién es el color que se está eligiendo
    bool m_writing = false; // hay un texto a medio escribir
    bool m_swallowNextCanvasRelease = false;
    bool m_closingTap = false; // el toque que cerró un menú, mientras no se mueva
    QPointF m_closingTapAt;
    QElapsedTimer m_swallowTimer;
    ToolType m_colorTargetTool = ToolType::Pen;
    std::function<void(const QColor&)> m_dropper;
    QString m_availableUpdateVersion;
    QVector<TabEntry> m_openTabs;
    QStringList m_openTabPaths;

    EditorTopBar* m_topBar = nullptr;
    EditorToolsBar* m_toolsBar = nullptr;
    EditorOptionsBar* m_optionsBar = nullptr;
    QWidget* m_dockHint = nullptr; // dónde quedaría la barra que se está llevando
    EditorPageCapsule* m_pageCapsule = nullptr;
    EditorZoomPill* m_zoomPill = nullptr;
    double m_lastTabletZoom = -1.0;
    void syncPageCapsule(bool split);
    int m_linkReturnPage = -1; // de dónde se vino al seguir un enlace

    EditorColorPopover* m_colorPopover = nullptr;
    EditorSliderPopover* m_sliderPopover = nullptr;
    EditorPenEditor* m_penEditor = nullptr;
    EditorEraserPanel* m_eraserPanel = nullptr;
    EditorHandwritingPanel* m_handwritingPanel = nullptr;
    EditorTextPanel* m_textPanel = nullptr;
    EditorShapesPanel* m_shapesPanel = nullptr;
    EditorPaperPanel* m_paperPanel = nullptr;

    EditorElementsPanel* m_elementsPanel = nullptr;
    EditorPagesViewer* m_pagesViewer = nullptr;

    EditorEdgeMarkCapsule* m_edgeMarkCapsule = nullptr;

    EditorDropdownMenu* m_dropdownMenu = nullptr;
    HomeMenu* m_sheetMenu = nullptr; // clic derecho sobre la hoja
    EditorDocsPopover* m_docsPopover = nullptr;
    std::function<void(const QString&)> m_docPicked;
    Toast* m_toast = nullptr;
    EditorTooltipPill* m_tooltipPill = nullptr;
    ConfirmDialog* m_confirm = nullptr;
    EditorSettingsModal* m_settingsModal = nullptr;
    EditorExportSheet* m_exportSheet = nullptr;
    EditorPackSheet* m_packSheet = nullptr;
    EditorPaperSheet* m_paperSheet = nullptr;
    EditorMagnifier* m_magnifier = nullptr;
    MagnifierTargetFrame* m_magnifierFrame = nullptr;
    AudioSession* m_audioSession = nullptr;
    EditorAudioPill* m_audioPill = nullptr;
    EditorAudioPopover* m_audioPopover = nullptr;
    EditorLayersPopover* m_layersPopover = nullptr;
    QWidget* m_presentPill = nullptr;
    bool m_presentMode = false;
    QPointer<AudienceView> m_audience;
    bool m_audienceAway = false; // en pausa por estar en la biblioteca
    QWidget* m_audiencePill = nullptr;
    bool m_playing = false;
    EditorStepsPanel* m_stepsPanel = nullptr;
    void placeStepsPanel();
    void placeAudiencePill(int right, int top);
    std::array<EditorSheet*, 4> sheets() const;
    bool sheetOpen() const;

    QWidget* m_openPopover = nullptr;
    QRect m_openPopoverAnchor;
    int m_imeBottomPx = 0;
    QRegion m_lastOverlayMask;
    QVector<QPointer<EditorGlassCard>> m_glassCards;
    QElapsedTimer m_themeSettingTimer;
    int m_cachedThemeMode = -1;
    bool m_updatingMask = false;
    int m_splitLeftOffset = 0;
    int m_splitRightWidth = 0;
    int m_lastTopBarHeight = 0;
};

} // namespace finily
