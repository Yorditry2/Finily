#pragma once

#include "core/CameraTravel.h"
#include "core/PenLift.h"
#include "core/Types.h"
#include "engine/OcrModelDownloader.h"
#include "engine/InkEngine.h"
#include "engine/LiveStroke.h"
#include "engine/NotebookDocument.h"
#include "engine/PdfPageCache.h"
#include "engine/SmartGuides.h"
#include "engine/Watermark.h"

#include <functional>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QMap>
#include <QPointer>
#include <QPolygonF>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

class QBuffer;
class QMovie;

namespace finily {
struct TextOcrBlock;

class GpuCanvasSurface;
class InlineTextEditor;
class VelocityGaussianStabilizer;

struct ToolStrokeBank {
    std::array<double, 3> widths{1.2, 2.4, 4.5};
    int activeSlot = 1;
    QVector<QColor> palette;
    int activeColorIndex = 0;
};

// Un lápiz o un resaltador: todo lo que hace falta para volver a escribir igual.
struct InkPreset {
    bool marker = false;
    int tip = 0; // PenTip; los resaltadores no lo usan
    QColor color;
    std::array<double, 3> widths{1.2, 2.4, 4.5};
    int slot = 1;
    double opacity = 1.0;  // solo resaltador
    bool straight = false; // resaltador recto, sigue el renglón
    bool operator==(const InkPreset&) const = default;
};

struct InlineTextState {
    bool active = false;
    int fontFamilyIndex = 0;
    double fontSize = 16.0;
    bool bold = false;
    bool italic = false;
    QRect screenRect;

    // Propiedades estilo Canva compartidas con la cápsula C3 (contrato Worker 4).
    TextAlign align = TextAlign::Left;
    TextListKind listKind = TextListKind::None;
    TextEffect effect = TextEffect::None;
    QColor effectColor;
    bool baseLayer = false;
    bool isLatex = false;
};

struct SelectionStyle {
    std::optional<QColor> color;
    std::optional<double> width;
    std::optional<LinePattern> pattern;
    std::optional<LineEnding> ending;
    std::optional<QString> label;
    std::optional<QColor> fillColor;
    std::optional<ShadePattern> fillPattern;
    std::optional<double> opacity; // solo si lo elegido son resaltados
};

// Dónde va un apunte nuevo: en su hoja salvo que quepa holgado en otra, siempre en la suya o con los demás.
enum class NotePlacement { Auto = 0, OwnPage, Together };

struct ShapeRest;

class PageSwipe;
class CanvasWidget : public QWidget {
    Q_OBJECT

public:
    // Marcadores de apunte (① / ↩) de la página actual.
    int noteSourcePage(int page) const; // la página de donde salió esa hoja de apuntes, o -1
    void returnFromNote();
    static NotePlacement notePlacement();
    static void setNotePlacement(NotePlacement placement);
    bool goToNoteAnchorTarget(const QString& anchorId);
    int noteAnchorTargetPage(const QString& anchorId) const;
    bool noteAnchorIsReturn(const QString& anchorId) const;
    void deleteNoteAnchorPair(const QString& anchorId);
    // Si devuelve true, la hoja de apuntes recién creada ya se mostró en la vista dividida
    // y el lienzo se queda en la página que se estaba leyendo.
    void setNotesPageInSplitHandler(std::function<bool(int)> handler) { m_notesPageInSplit = std::move(handler); }
    enum class BankKey { Pen = 0, Highlighter = 1, Eraser = 2, Laser = 3 };

    explicit CanvasWidget(QWidget* parent = nullptr);
    ~CanvasWidget() override;

    // Ocultan (no virtual) QWidget::update: con el lienzo GPU activo el área sucia se
    // redirige a la superficie OpenGL; en raster equivalen exactamente a QWidget::update.
    void update();
    void update(const QRect& rect);
    void update(const QRegion& region);
    void update(int x, int y, int w, int h) { update(QRect(x, y, w, h)); }
    // "gpu" o "raster" (para trazas y pruebas).
    QString renderBackendName() const;

    // State getters
    ToolType tool() const { return m_tool; }
    ShapeKind shapeKind() const { return m_shapeKind; }
    int polygonSides() const { return m_polygonSides; }
    int triangleVariant() const { return m_triangleVariant; }
    void setTriangleVariant(int variant) {
        m_triangleVariant = std::clamp(variant, 0, 3);
        emit stateChanged();
    }
    static constexpr int kStarSides = 0; // la estrella de cinco puntas
    void setPolygonSides(int sides);
    int quadVariant() const { return m_quadVariant; }
    void setQuadVariant(int variant) { m_quadVariant = std::clamp(variant, 0, 7); emit stateChanged(); }
    int solidKind() const { return m_solidKind; }
    void setSolidKind(int kind) { m_solidKind = std::clamp(kind, 0, kLastSolidKind); emit stateChanged(); }
    void setCongruenceMarkSpec(const QString& spec) { m_congruenceMarkSpec = spec; emit stateChanged(); }
    bool isSelectionLocked() const;
    void toggleLockSelection();
    SelectionStyle selectionStyle() const;
    void setSelectionStyle(const SelectionStyle& style, bool live = false); // live: a medio arrastrar
    bool holdToShapeEnabled() const { return m_holdToShapeEnabled; }
    bool smartGuidesEnabled() const { return m_smartGuidesEnabled; }
    int cursorStyle() const { return m_cursorStyle; } // un PointerStyle
    // Puntero propio de una herramienta: un PointerStyle, o uno de estos dos.
    enum class PointerUse { Mark, Shape, Erase };
    static constexpr std::array kOwnToolPointer{8, 9, 10}; // por PointerUse: Marker, Drafting y Rubber
    static constexpr int kPointerAsWriting = -1, kPointerPlain = -2; // el de escribir; cruz fina o solo el círculo
    int toolPointer(PointerUse use) const { return m_toolPointers[size_t(use)]; }
    int cursorSize() const { return m_cursorSize; }   // en %, 100 = normal
    static constexpr int kCursorMinPercent = 50, kCursorMaxPercent = 300;
    bool swapPenButtons() const { return m_swapPenButtons; }
    bool hasSelectedShape() const { return !m_selectedShapeId.isEmpty(); }
    bool hasAnySelectedShape() const { return !m_selectedShapeId.isEmpty() || !m_selectedShapeIds.isEmpty(); }
    bool hasLassoSelection() const {
        return !m_selectedStrokeIds.isEmpty() || !m_selectedShapeIds.isEmpty()
            || !m_selectedTextIds.isEmpty() || !m_selectedImageIds.isEmpty();
    }
    bool hasSelectedStrokes() const { return !m_selectedStrokeIds.isEmpty(); }
    int selectedElementCount() const; // un grupo cuenta como uno
    bool canGroupSelection() const;
    bool canUngroupSelection() const;
    bool hasSelectedImage() const { return !m_selectedImageId.isEmpty(); }
    bool hasAnySelectedImage() const { return !m_selectedImageId.isEmpty() || !m_selectedImageIds.isEmpty(); }
    bool hasExtractableImage() const { return selectedImage().has_value(); }
    std::optional<ImageItem> selectedImage() const;
    bool hasSelectedText() const { return !m_selectedTextId.isEmpty(); }
    bool hasPdfRegionSelection() const { return !m_pdfRegionSelection.isEmpty(); }
    // Lo elegido se rodeó sobre un PDF: de ese trozo también se puede sacar un apunte.
    bool hasPdfRegionUnderSelection() const { return !m_lastPdfLassoRegion.isEmpty(); }
    bool currentPageHasPdf() const;
    void createNoteFromPdfRegion();
    void copyPdfRegionCrop();
    void clearPdfRegionSelection();
    bool hasSelection() const;
    bool hasLockableSelection() const;
    bool isDrawingPolyline() const { return m_polylineActive; }
    int pdfPageCount() const { return m_doc.pdfPageCount(); }
    int documentPdfPageCount() const { return m_doc.documentPdfPageCount(); }
    bool hasPdfPages() const { return m_doc.documentPdfPageCount() > 0; }
    int currentPageIndex() const { return m_doc.currentPageIndex(); }
    uint64_t documentSessionEpoch() const { return m_doc.sessionEpoch(); }
    QString pageTitle(int index) const { return m_doc.pageTitle(index); }
    void setPageTitle(int index, const QString& title);
    bool pageMarked(int index) const { return m_doc.pageMarked(index); }
    void setPageMarked(int index, bool marked);
    void insertBlankPages(int index, int count);
    QVector<PdfBookmarkItem> pdfBookmarks() const;
    int notebookPageIndexForPdfPage(const QString& pdfPath, int pdfPageIndex) const;
    void jumpToPageFromLink(int notebookPageIndex, std::optional<QPointF> targetLocNorm = std::nullopt);
    struct PdfPageRef {
        QString path;
        int pdfPageIndex = -1;
        double aspectRatio = 0.0; // ancho / alto real de la página (> 1.0 = horizontal)
        bool valid() const { return !path.isEmpty() && pdfPageIndex >= 0; }
    };
    PdfPageRef pdfPageRef(int notebookPageIndex) const;
    const PageData* pageDataAt(int index) const;
    int notesPageIndexForPage(int sourceIndex) const;
    QImage pageThumbnail(int index, const QSize& size) const;
    int pageCount() const { return m_doc.pageCount(); }
    QString currentFilePath() const { return m_doc.filePath(); }
    void setCurrentFilePath(const QString& path) { m_doc.setFilePath(path); emit stateChanged(); }

    bool isInlineTextEditing() const;
    void focusInlineTextEditor();
    void keepTextEditorInView();
    QPointF lastHoverScreenPos() const {
        return m_hasHoverScreenPos ? m_lastHoverScreenPos : QPointF(rect().center());
    }
    ToolType lastWriteTool() const { return m_lastWriteTool; }
    bool eventFilter(QObject* watched, QEvent* event) override;
    QRectF selectionScreenRect() const;
    bool isActivelyDragging() const { return m_mode != InteractionMode::None; }
    bool lassoRectMode() const { return m_lassoRectMode; }
    void setLassoRectMode(bool rectMode);
    LassoTargetFilter lassoTargetFilter() const { return m_lassoFilter; }
    void setLassoTargetFilter(const LassoTargetFilter& filter);

    int penTip() const { return m_penTip; }
    int highlighterTip() const { return m_highlighterTip; }
    EraserMode eraserMode() const { return m_eraserMode; }
    double eraserSize() const { return m_eraserSize; }
    bool eraserPreserveShapes() const { return m_eraserPreserveShapes; }
    bool eraserOnlyHighlight() const { return m_eraserOnlyHighlight; }
    void setEraserPreserveShapes(bool preserve);
    void setEraserOnlyHighlight(bool onlyHighlight);
    EraserTargets eraserTargets() const { return m_eraserTargets; }
    void setEraserTargets(const EraserTargets& targets);

    std::array<double, 3> toolWidths(ToolType tool) const;
    int activeWidthSlot(ToolType tool) const;
    void setToolWidthSlot(ToolType tool, int slot);
    // live: a medio arrastrar; se ve pero no se escribe en disco.
    void setToolFineWidth(ToolType tool, double mm, bool live = false);
    QVector<QColor> toolPalette(ToolType tool) const;
    int activeColorIndex(ToolType tool) const;
    void setToolColorIndex(ToolType tool, int idx);
    // Con el dedo: al llegar al final la hoja cede un poco y vuelve sola al soltar.
    void beginPinch();
    void pinchViewport(double factor, const QPointF& panDelta, const QPointF& anchor);
    void endPinch();
    void touchScroll(const QPointF& delta) { scrollBy(delta, true); }
    void panByScreenDelta(const QPointF& delta) { scrollBy(delta, false); }
    bool canFingerManipulateSelectionAt(const QPointF& canvasPos) const;
    bool touchTapAt(const QPointF& canvasPos);
    void setTouchSelectionActive(bool active);
    bool presentationMode() const { return m_presentationMode; }
    void setPresentationMode(bool enabled);
    bool tabletPointerVisible() const { return m_tabletPointerVisible; }
    void setTabletPointerVisible(bool visible);
    bool streamMode() const { return m_streamMode; }
    void setStreamMode(bool enabled);

    // Capas por página (retrocompatible: vacío = una sola capa implícita).
    QVector<PageLayer> currentLayers() const;
    QString activeLayerId() const;
    void setActiveLayer(const QString& layerId);
    QString addLayer(const QString& name = {});
    bool removeLayer(const QString& layerId);
    bool renameLayer(const QString& layerId, const QString& name);
    bool setLayerVisible(const QString& layerId, bool visible);
    bool setLayerLocked(const QString& layerId, bool locked);
    bool setLayerOpacity(const QString& layerId, double opacity, bool live = false);
    bool moveLayer(int fromIndex, int toIndex);
    bool mergeLayerDown(const QString& layerId);
    int layerItemCount(const QString& layerId) const;
    QPixmap layerThumb(const QString& layerId, const QSize& size, double dpr) const;
    void releasePull();
    // Pasar de página arrastrando la hoja de lado (tableta). false: aquí el dedo solo la desplaza.
    bool beginPageSwipe(double dx);
    void movePageSwipe(double dx);
    void releasePageSwipe(double speed); // px/ms
    void settlePageSwipe();              // termina ya lo que esté a medio pasar
    void cancelPageSwipe();
    bool isPulled() const { return !m_pullShown.isNull(); }
    void setCustomSwatchColor(ToolType tool, const QColor& color, bool live = false);
    void setToolPalette(ToolType tool, const QVector<QColor>& palette);

    LaserMode laserMode() const { return m_laserMode; }
    void setLaserMode(LaserMode mode);
    int laserDurationMs() const { return m_laserDurationMs; }
    void setLaserDurationMs(int ms);
    QColor laserColor() const { return m_laserColor; }
    void setLaserColor(const QColor& color);

    AutoShapeOptions autoShapeOptions() const { return m_autoShapeOptions; }
    void setAutoShapeOptions(const AutoShapeOptions& opts);
    int holdToShapeDelayMs() const { return m_holdToShapeDelayMs; }
    void setHoldToShapeDelayMs(int ms);
    GeometryGestureOptions geometryGestureOptions() const { return m_gestureOptions; }
    void setGeometryGestureOptions(const GeometryGestureOptions& opts);
    SmartGuideOptions smartGuideOptions() const { return m_smartGuideOptions; }
    void setSmartGuideOptions(const SmartGuideOptions& opts);
    bool tipPredictionEnabled() const { return m_tipPredictionEnabled; }
    void setTipPredictionEnabled(bool enabled);
    bool fountainFlickEnabled() const { return m_fountainFlickEnabled; }
    void setFountainFlickEnabled(bool enabled);
    bool smartCalcEnabled() const { return m_smartCalcEnabled; }
    void setSmartCalcEnabled(bool enabled);
    // Hace `then` si ya puede leer, o si la descarga va en camino. Si falta descargar, pregunta primero.
    bool whenReaderReady(OcrModelPack pack, const std::function<void()>& then);
    bool formulaAutoEnabled() const { return m_formulaAutoEnabled; }
    void setFormulaAutoEnabled(bool enabled);
    void clearPendingFormula();
    void flushPendingFormula();
    qsizetype pendingFormulaStrokeCount() const { return m_formulaPendingStrokeIds.size(); }
    HandwritingBeautifyConfig handwritingConfig() const { return m_hwConfig; }
    void setHandwritingConfig(const HandwritingBeautifyConfig& config);
    bool beautifySelectedStrokes();
    void clearPendingHandwriting();
    void flushPendingHandwritingParagraph();
    qsizetype pendingHandwritingStrokeCount() const { return m_hwPendingStrokeIds.size(); }
    double currentPaperLineStepWorld() const;
    bool highlighterDrawBehindInk() const { return m_hlDrawBehindInk; }
    void setHighlighterDrawBehindInk(bool behind);
    bool highlighterStraightenOnRelease() const { return m_hlStraightenOnRelease; }
    void setHighlighterStraightenOnRelease(bool straighten);
    bool highlighterRoundTip() const { return m_hlRoundTip; }
    void setHighlighterRoundTip(bool roundTip);
    bool highlighterSnapToText() const { return m_highlighterSnapToText; }
    void setHighlighterSnapToText(bool snap);
    bool showAutoMeasurements() const { return m_showAutoMeasurements; }
    void setShowAutoMeasurements(bool show);
    bool palmRejectionEnabled() const { return m_palmRejectionEnabled; }
    void setPalmRejectionEnabled(bool enabled);
    void setContactFilterLevel(int level);
    bool stylusOnlyNavigation() const { return m_stylusOnlyNavigation; }
    void setStylusOnlyNavigation(bool enabled);

    TabletAction stylusLowerAction() const { return m_stylusLowerAction; }
    void setStylusLowerAction(TabletAction action);
    // Un botón acaba de cambiar de herramienta: si se mantiene apretado o se usa así, al soltarlo vuelve la de antes.
    void beginHeldTool(ToolType before);
    void endHeldTool();
    TabletAction stylusUpperAction() const { return m_stylusUpperAction; }
    void setStylusUpperAction(TabletAction action);
    bool stylusEraserTipEnabled() const { return m_stylusEraserTipEnabled; }
    void setStylusEraserTipEnabled(bool enabled);

    ShapeFamily selectedShapeFamily(int* outVariant = nullptr) const;
    bool selectedShapeIsDimension() const;
    void setSelectedLineEnding(LineEnding ending, bool dimension); // línea, flecha, flecha doble o cota
    bool applySelectedShapeVariant(ShapeFamily family, int variant);
    double selectedCircleSweepDegrees() const;
    bool setSelectedCircleSweepDegrees(double degrees);
    bool selectedShapeHasAngles() const;
    bool toggleSelectedShapeAngles();
    void syncAutoAnglesAfterShapeChange(const ShapeItem& oldShape, const ShapeItem& newShape);
    bool insertStickerFile(const QString& filePath);
    bool selectedImageIsSticker() const;
    bool selectedImageIsAnimated() const;
    bool selectedImageAnimatedPaused() const;
    void toggleSelectedImageAnimatedPaused();
    bool selectedImageRounded() const;
    bool hasSelectedHighlighter() const;
    void toggleSelectedImageRounded();
    // Recortar: se tira de los bordes del marco y «Listo» se queda con lo de dentro.
    void startImageCrop();
    void finishImageCrop(bool apply);
    bool isCroppingImage() const { return !m_cropImageId.isEmpty(); }
    QPointF worldToScreen(const QPointF& world) const;
    QPointF screenToWorld(const QPointF& screen) const;
    QRectF currentSheetWorldRect() const;
    quint64 overviewBuilds() const { return m_overviewBuilds; }
    uint64_t contentRevision() const { return m_doc.revision(); }
    void setMagnifierWatching(bool on);
    void setAudienceWatching(bool on);
    // En pausa los alumnos siguen viendo lo de antes, y tocar lo que falta vuelve a ser editar.
    void setAudienceFrozen(bool on);
    // Acercar solo para los alumnos: se marca una zona y ese marco, que luego se mueve y se agranda, llena su ventana.
    void toggleAudienceZoom();
    bool isAudienceZoomOn() const { return m_markingZoom || !m_audienceZoom.isEmpty(); }
    bool isDraggingAudienceZoom() const { return m_mode == InteractionMode::ZoomDrag; }
    QRectF audienceZoom() const; // con la forma de su ventana y sin salirse de la hoja; vacío si ven todo
    void setAudienceAspect(double aspect) { m_audienceAspect = aspect; }
    // En la tableta la clase se ve en la misma hoja: lo que falta no se ve, ni tenue.
    void setPlayingHere(bool on);
    bool isPlayingHere() const { return m_playingHere; }
    // Escenas de la página: por dónde va la clase (CanvasScenes.cpp).
    const QVector<QRectF>& scenes() const { return m_doc.currentPage().scenes; }
    int currentScene() const { return m_scene; } // la que ven los alumnos; -1, la hoja entera o la lupa
    bool goToScene(int index); // -1: la hoja entera. Sin alumnos solo mueve la vista del profesor
    void addSceneFromView();   // lo que está viendo el profesor
    void removeScene(int index);
    void moveScene(int from, int to);
    // Preparando, encerrar una parte de la hoja la añade; tocar una escena la elige para moverla o agrandarla.
    void setPreparingScenes(bool on);
    bool isPickingScenes() const;
    int focusedScene() const;
    QRectF settledSheetWorldRect() const; // como currentSheetWorldRect, pero adonde va a llegar la vista
    // Pasos de la página: lo marcado aparece a los alumnos cuando el profesor quiere (CanvasSteps.cpp).
    bool selectionHasStep() const;
    void toggleSelectionStep();
    struct StepInfo {
        int step = 0;
        QRectF bounds;
    };
    QVector<StepInfo> steps() const; // en su orden
    void moveStep(int from, int to);
    void joinStep(int index); // con el anterior
    bool canOrderSteps() const; // hay cosas en la página y ninguna con paso
    void orderStepsAsMade();
    void removeStep(int step);
    // Preparando, tocar o encerrar algo con la selección lo pone de siguiente en vez de elegirlo.
    void setPreparingSteps(bool on);
    bool isPickingSteps() const;
    bool isAudienceWatching() const { return m_audienceWatching; }
    void focusStep(int step); // lo señala en la hoja
    int focusedStep() const { return m_focusStep; }
    // El brillo del paso señalado; en clase también lo ven los alumnos.
    void renderFocusedStep(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const;
    bool isStepPending(int step) const;
    void showStep(int step);
    bool canRepeatStep(int step) const; // ya lo vieron y la clase no está en pausa
    void repeatStep(int step);          // se vuelve a escribir delante de ellos
    bool showNextStep();
    bool hideLastStep();
    void hideAllSteps();
    bool renderStep(QPainter& p, const QRectF& worldRect, const QRectF& targetRect, int step, qint64 elapsedMs) const;
    bool hasFiniteSheet() const { return !activeFiniteSheetRect().isEmpty(); }
    bool isMovingContent() const; // se arrastra o borra algo ya dibujado, aún sin cambiar la revisión
    void renderWorldRegion(QPainter& p, const QRectF& worldRect, const QRectF& targetRect,
                           bool includeActive = true,
                           const std::function<bool(QPainter&, const ImageItem&)>& pdfPainter = {},
                           const std::function<bool(int step)>& hidden = {}) const;
    void renderWorldLaser(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const;
    void renderWorldActiveOverlay(QPainter& p, const QRectF& worldRect, const QRectF& targetRect) const;
    void magnifierPress(const QPointF& worldPos, double pressure, double tiltX, double tiltY, quint64 ts,
                        bool isHardwarePen, bool isEraserTip, Qt::MouseButton button, Qt::KeyboardModifiers mods);
    void magnifierMove(const QPointF& worldPos, double pressure, double tiltX, double tiltY, quint64 ts,
                       bool isHardwarePen, bool isEraserTip, Qt::KeyboardModifiers mods);
    void magnifierRelease(const QPointF& worldPos, Qt::KeyboardModifiers mods);
    InlineTextState inlineTextState() const;
    bool setInlineTextStyle(int familyIdx, double fontSize, bool bold, bool italic);
    bool isPresentationDocument() const;
    bool isCurrentSheetDark() const;
    bool hasSelectedAxes() const;
    QString selectedAxesFunction() const;
    void setSelectedAxesFunction(const QString& expr);
    void createTableShape(int rows, int cols);
    QString saveSelection();                  // en Elementos, tal como está; devuelve su ruta
    bool insertElement(const QString& path);  // una pieza de Elementos
    QColor inkColor() const { return m_color; }
    double strokeSize() const { return m_size; }
    LinePattern linePattern() const { return m_linePattern; }
    LineEnding lineEnding() const { return m_lineEnding; }
    double stabilizer() const { return m_stabilizer; }
    bool refineStrokeOnRelease() const { return m_refineStrokeOnRelease; }
    bool lastStateChangeWasPlainStroke() const { return m_lastStateChangeWasPlainStroke; }
    bool downstrokeContrast() const { return m_downstrokeContrast; }
    double highlighterOpacity() const { return m_highlighterOpacity; }
    double pressureSensitivity() const { return m_pressureSensitivity; }
    PressureProfile pressureProfile() const { return m_pressureProfile; }
    PressureCurve pressureCurve() const { return m_pressureCurve; }
    ThemeId themeId() const { return m_doc.themeId(); }
    QColor customBackground() const { return m_doc.customBackground(); }
    QColor paperColor() const {
        if (const auto& b = m_doc.currentPage().backdrop; b && b->isValid())
            return b->solidColor;
        return effectiveThemeConfig(themeId(), customBackground()).background;
    }
    bool currentPageHasCustomStyle() const {
        const auto& page = m_doc.currentPage();
        return (page.backdrop && page.backdrop->isValid()) || page.background.has_value();
    }
    BackgroundTemplate backgroundTemplate() const { return m_doc.currentTemplate(); }
    BackgroundTemplate defaultBackgroundTemplate() const { return m_doc.defaultTemplate(); }
    double templateScale() const { return m_doc.templateScale(); }
    CoverStyle coverStyle() const { return m_doc.coverStyle(); }
    PageFormat pageFormat() const { return m_doc.pageFormat(); }
    Viewport viewport() const { return m_doc.viewport(); }
    bool canUndo() const { return m_doc.canUndo(); }
    bool canRedo() const { return m_doc.canRedo(); }
    // Hay trabajo que no está en ningún .finily (el autoguardado no cuenta).
    bool hasUnsavedChanges() const { return m_doc.hasUnsavedChanges(); }
    bool currentPageHasContent() const { return m_doc.currentPageHasContent(); }
    bool hasAnyContent() const { return m_doc.hasAnyContent(); }

    // State setters
    void setTool(ToolType tool);
    void setShapeKind(ShapeKind kind);
    ShadePattern shadePattern() const { return m_shadePattern; }
    void setShadePattern(ShadePattern pattern);
    double shadeOpacity() const { return m_shadeOpacity; }
    void setShadeOpacity(double opacity, bool live = false); // también a la zona recién pintada
    bool fillSegmentMode() const { return m_fillSegmentMode; }
    void setFillSegmentMode(bool segmentMode);
    void setHoldToShapeEnabled(bool enabled);
    void setSmartGuidesEnabled(bool enabled);
    void setCursorStyle(int style);
    void setToolPointer(PointerUse use, int style);
    void ownPointersChanged(); // se editó o quitó uno: se vuelve a dibujar, o al de siempre si era el elegido
    void setCursorSize(int size);
    void setPenTip(int tip);
    void setPenColor(const QColor& color);
    InkPreset inkPreset(ToolType tool) const;
    QColor toolColor(ToolType tool) const; // con el que escribe en esta hoja
    QColor textColor() const;              // el del próximo texto
    void setTextOrSelectionColor(const QColor& color, bool live = false);
    void useInkPreset(const InkPreset& preset);
    void setHighlighterTip(int tip);
    void setSwapPenButtons(bool swapped);
    void setEraserMode(EraserMode mode);
    void setEraserSize(double size);
    void setInkColor(const QColor& color);
    void setStrokeSize(double size);
    void setLinePattern(LinePattern pattern);
    void setLineEnding(LineEnding ending);
    void setStabilizer(double strength);            // [0.0, 1.0]
    void setRefineStrokeOnRelease(bool enabled);
    void setDownstrokeContrast(bool enabled);
    void setHighlighterOpacity(double opacity);     // [0.10, 0.70]
    void setPressureProfile(PressureProfile profile);
    // Aplica la curva de la calibración guiada y fija el perfil a Custom.
    void setPressureCurve(const PressureCurve& curve);
    void setThemeId(ThemeId themeId);
    void setUiDarkMode(bool dark);
    bool isUiDarkMode() const { return m_uiDarkMode; }
    void setCustomBackground(const QColor& color);
    void setBackgroundTemplate(BackgroundTemplate tpl);
    void setTemplateScale(double scale);
    void setPageFormat(PageFormat format);
    void applyPaperStyle(const QColor& color, BackgroundTemplate tpl, double templateScale,
                         PageFormat format, bool currentPageOnly);

    // Shape, polyline, lasso, image & PDF actions
    void stampCongruenceMarkAt(const QPointF& worldPos, const QString& markSpec);
    void highlightSegmentAt(const QPointF& worldPos,
                            const QColor& color = QColor(),
                            int style = 0);
    void finishActivePolyline(bool closeShape = false);
    void cancelActivePolyline();
    void deleteSelection();
    void duplicateSelection();
    bool copySelection();
    PageData selectedItems() const;
    bool placeItems(const PageData& items, const QPointF& center);
    void cutSelection();
    void groupSelection();
    void ungroupSelection();
    void flipSelectionHorizontal();
    void flipSelectionVertical();
    void bringSelectionToFront();
    void sendSelectionToBack();
    void insertLatexFormulaAtCenter();
    void convertSelectionToLatex();
    QStringList selectedLatexAlternatives() const;
    QString selectedLatexText() const;
    void applySelectedLatexAlternative(const QString& newLatex);
    QStringList selectedTextAlternatives() const;
    QString selectedPlainText() const;
    void applySelectedTextAlternative(const QString& newText);
    bool selectedTextIsHandwriting() const;
    void applyHandwritingStyleToSelectedText(int fontIndex);
    void runSmartCalcIfEquals();
    void startNextPendingSmartCalc();
    void clearSelection();
    void cancelInteraction();
    bool pasteFromClipboard(std::optional<QPointF> at = {}); // sin sitio: al centro de lo que se ve
    static bool canPaste();
    void selectAll();
    // Menú de lo elegido o, si ahí no hay nada, de la hoja. Lo que hay debajo queda elegido.
    void openContextMenu(const QPointF& screenPos);
    bool importImageFile(const QString& filePath);
    bool importPdfFile(const QString& filePath, bool newNotebook = false);

    // Viewport controls
    void zoomByFactor(double factor, const QPointF& anchorScreenPos);
    void zoomIn();
    void zoomOut();
    void resetViewport();
    bool isZoomLocked() const { return m_zoomLocked; }
    void setZoomLocked(bool locked);
    void setBarMargins(double top, double bottom); // tableta: lo que ocupan las barras
    bool isBoardPage() const; // sin hoja: pizarra infinita
    QRectF visibleWorldRect() const;
    void fitDrawing(const QRectF& world); // en una pizarra, encuadra lo dibujado en esa zona
    Viewport currentViewport() const { return m_doc.viewport(); }
    void setViewport(const Viewport& vp);
    // Cuántas veces se ha redibujado el lienzo entero (para pruebas: es lo caro).
    quint64 staticCacheRebuilds() const { return m_staticRebuilds; }
    // Veces que se ha dibujado la selección para poder desplazarla (para pruebas).
    quint64 moveLayerBuilds() const { return m_moveLayerBuilds; }
#ifdef FINILY_DEV_SNAPSHOTS
    void invalidateStaticCacheForBench() { invalidateStaticCache(); }
    const QVector<Stroke>& strokesForBench() const { return m_doc.strokes(); }
    qint64 canvasLayerBytes() const {
        return m_staticCache.sizeInBytes() + m_staticCacheScratch.sizeInBytes() + m_hlBackground.sizeInBytes()
            + m_hlInk.sizeInBytes() + m_liveInkLayer.sizeInBytes() + m_moveLayer.ink.sizeInBytes();
    }
#endif

    // Multi-page notebook navigation
    void addPage();
    void insertPage(int index, std::optional<BackgroundTemplate> background = {});
    void insertPages(int index, const QVector<PageData>& pages);
    bool movePages(QVector<int> indices, int destination);
    void duplicatePages(QVector<int> indices);
    bool copyPages(QVector<int> indices);
    void deletePages(QVector<int> indices);
    void nextPage();
    void prevPage();
    void goToPage(int index);

    // History & persistence (.finily notebooks + autosave)
    void undo();
    void redo();
    void clearBoard();
    void newDocument();
    bool commitTextEditor(); // cierra el texto que se esté escribiendo, conservándolo; false si no había
    bool createNotebook(const QString& path, ThemeId theme, BackgroundTemplate background,
                        PageFormat format, double templateScale = 1.0, CoverStyle cover = {},
                        const QColor& customBackground = {});
    void startEphemeralDocument(ThemeId theme, BackgroundTemplate background,
                                PageFormat format, double templateScale = 1.0,
                                CoverStyle cover = {},
                                const QColor& customBackground = {});
    // Creación de presentaciones a partir de NewDocumentSpec (6 layouts + backdrop).
    // Devuelve true solo cuando el archivo ya está en disco.
    bool saveToFile(const QString& filePath, bool newFile = false, bool silent = false);
    // Guarda el cuaderno abierto sin congelar la interfaz; avisa al terminar (o si falla).
    bool saveInBackground();
    void waitForAutosave(); // termina lo que se esté guardando y lo pedido sin empezar
    bool loadFromFile(const QString& filePath);
    NotebookSession exportSession() const;
    void importSession(const NotebookSession& session);
    void saveAutosave();   // programa un autoguardado diferido (1.5 s)
    void flushAutosave();  // escribe ya el autoguardado pendiente
    void cancelPendingAutosave();
    void loadAutosave();

    // Vista dividida (CanvasNotes.cpp).
    bool prepareToLeave();          // termina el texto o la figura a medias; false con un trazo en curso
    NotebookSession leaveSession(); // como exportSession, pero se lleva también el historial
    struct PdfCrop {
        QImage image;
        QRectF world; // de dónde salió, en la hoja
    };
    PdfCrop pdfRegionCrop() const;
    bool insertPdfCrop(const QImage& image, const QRectF& world);
    void setCropToOtherSideHandler(std::function<void()> handler) { m_cropToOtherSide = std::move(handler); }
    bool canSendCropToOtherSide() const { return bool(m_cropToOtherSide); }
    void sendCropToOtherSide() { if (m_cropToOtherSide) m_cropToOtherSide(); }

signals:
    void stateChanged();
    void styleSliding(); // a medio arrastrar un deslizador: solo cambia su barra
    void autosaveCompleted();
    void pageStructureChanged();
    void contextMenuRequested(const QPoint& globalPosition, const QPointF& world);
    // Clic derecho sobre un marcador de apunte (① / ↩).
    void noteAnchorMenuRequested(const QPoint& globalPosition, const QString& anchorId);
    void viewportChanged(double zoom);
    void zoomLockChanged(bool locked);
    void zoomBlocked();
    void toastRequested(const QString& message);
    void readerNeeded(finily::OcrModelPack pack, const std::function<void()>& then); // hay que preguntar antes de descargar
    void pdfLinkJumped(int fromPageIndex, int toPageIndex);
    void inlineTextEditorChanged(bool active, const QRect& screenRect);
    void contentRepainted();
    void stepShown(int step);
    void stepsChanged();
    void scenesChanged();
    void audienceZoomChanged();
    void stepFocused();

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void tabletEvent(QTabletEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    enum class InteractionMode {
        None,
        Draw,
        ShapeCreate,
        ShapeDragHandle,
        ShapeMove,
        ShapeScale,
        ShapeTurn,
        LassoDraw,
        LassoMove,
        LassoScale,
        LassoRotate,
        ImageMove,
        ImageResize,
        ImageCrop,
        TextMove,
        LaserTrail,
        Erase,
        Pan,
        StepPick,  // preparando: tocar o encerrar lo siguiente
        ZoomMark,  // marcando qué parte se acerca a los alumnos
        ZoomDrag,  // el marco de lo que se acerca a los alumnos
    };

    QSize availableViewportSize() const {
        return QSize(std::max(240, width()), height());
    }
    void paintStaticCacheRegion(QPainter& p, const QRectF& logicalRegion, const Viewport& vp, double dpr);
    bool scrollStaticCacheToViewport();
    void rebuildStaticCache();
    void invalidateStaticCache();
    // Solo cambió lo que hay en `world`: se repinta ese trozo de la caché, no el lienzo entero.
    void invalidateStaticRegion(const QRectF& world);
    bool staticCacheCurrent() const;
    void repaintStaleStaticRegion();
    void prepareVisibleInk(const Viewport& vp);
    int m_preparedInkDetail = -1;
    int m_preparedInkPage = -1;
    void resetSelectionState();
    bool straightHighlight() const;
    StrokePoint straightHighlightEnd(StrokePoint end) const;
    void dropInteractionSnapshots();
    void releaseIdleMemory();
    QTimer* m_idleMemoryTimer = nullptr;
    void finishTextEditor(bool accept);
    NotebookDocument::DocumentToolSettings toolSettingsForDocument() const;
    void applyDocumentToolSettings(const NotebookDocument::DocumentToolSettings& settings);
    bool preparePageChange();
    void afterPageLoaded(bool structureChanged);
    Viewport openingViewport(const PageData& page) const; // la guardada o, sin estrenar, la hoja encajada
    void writeAutosaveNow(bool async = true);
    void reportSave(const std::optional<BackgroundSave::Result>& result);
    void pushUndoSnapshot(const DocumentSnapshot& snapshot);
    void pushPageHistory();
    DocumentSnapshot currentSnapshot() const { return m_doc.currentSnapshot(); }

    // Selection helpers (CanvasSelection.cpp)
    struct HoveredPdfLink {
        QRectF worldRect;
        int notebookPageIndex = -1;
        QPointF targetLocationNorm;
        QUrl url;
        bool valid() const { return !worldRect.isEmpty() && (notebookPageIndex >= 0 || url.isValid()); }
        bool operator==(const HoveredPdfLink& o) const {
            return worldRect == o.worldRect && notebookPageIndex == o.notebookPageIndex && url == o.url;
        }
    };
    HoveredPdfLink pdfLinkAtWorld(const QPointF& world) const;
    void updateHoveredPdfLink(const QPointF& world, Qt::KeyboardModifiers mods);
    bool activatePdfLink(const HoveredPdfLink& link);
    void updateCursorShape();
    bool pointerHidesWriting() const;
    QSet<QString> selectedItemIds() const;
    void cloneObjects(const DocumentSnapshot& source, const QSet<QString>& selection,
                      const QPointF& offset, bool multiple, bool toActiveLayer = false);
    void expandLassoSelection(const QString& seed = {});
    QRectF lassoSelectionBounds() const;
    void changeSelectionGroup(bool group);
    void flipSelectionAxis(bool horizontal);
    void openInlineTextEditor(const TextItem& draft, const QPointF& anchorScreen,
                              const QString& existingTextId);

    // Input state machine helpers (CanvasInput.cpp)
    void beginInput(const QPointF& screenPos, double pressure, double tiltX, double tiltY,
                    bool isHardwarePen, bool isEraserTip, Qt::MouseButton button,
                    Qt::KeyboardModifiers mods);
    void moveInput(const QPointF& screenPos, double pressure, double tiltX, double tiltY,
                   bool isHardwarePen, bool isEraserTip, Qt::KeyboardModifiers mods);
    void endInput(const QPointF& screenPos, Qt::KeyboardModifiers mods);
    void startShapeEdit(const ShapeItem& shape, InteractionMode mode, int handle = -1);
    void startImageEdit(const ImageItem& image, int handle = -1);
    void startSelectionTransform(int handle, const QPointF& world);
    void selectTogether(const QString& id, const QPointF& world);
    void beginFillAt(const QPointF& world);
    bool tryBeginSelectTool(const QPointF& world);
    bool tryBeginLassoTool(const QPointF& world);
    bool selectAt(const QPointF& world, double tolerance);
    void showSelection();
    bool isPointInsideSelectionHandlesOrBounds(const QPointF& screenPos) const;
    bool tryBeginTextInput(const QPointF& screen, const QPointF& world, bool forceEdit);
    void beginTextEditAt(const QPointF& screen, const QPointF& world);
    // Tiradores del texto seleccionado: 0..3 esquinas, 4/5 laterales (wrap),
    // 6 rotación. Devuelve -1 si el punto no toca ningún tirador.
    int hitTestTextHandle(const TextItem& item, const QPointF& world) const;
    bool hitTestTextBody(const TextItem& item, const QPointF& world, double tolerance) const;
    void beginPolylineTap(const QPointF& screen, const QPointF& world);
    void beginShapeInput(const QPointF& world);
    void beginFreehandStroke(const QPointF& world, double pressure, double tiltX, double tiltY,
                             bool hardware, Qt::KeyboardModifiers mods);
    BoxSnapContext buildBoxSnapContext(const QSet<QString>& excludeShapeIds,
                                       const QSet<QString>& excludeTextIds,
                                       const QSet<QString>& excludeImageIds,
                                       bool bypassSnap) const;
    void moveText(const QPointF& world, Qt::KeyboardModifiers mods = Qt::NoModifier);
    void movePan(const QPointF& screen);
    void moveErase(const QPointF& world, Qt::KeyboardModifiers mods);
    void moveLassoDraw(const QPointF& world);
    void moveLassoTransform(const QPointF& world, bool committing = false);
    void moveImageTransform(const QPointF& world, Qt::KeyboardModifiers mods = Qt::NoModifier);
    void resizeAutoAngles(const ShapeItem& dragged, const QPointF& world);
    bool eraseAngleAt(const QPointF& worldPos, bool starting);
    const ShapeItem* autoAngleAt(const QPointF& world) const;
    void moveShapeEdit(const QPointF& world, Qt::KeyboardModifiers mods = Qt::NoModifier);
    void moveShapeCreate(const QPointF& world, Qt::KeyboardModifiers mods);
    void moveFreehandStroke(const QPointF& world, double pressure, double tiltX, double tiltY,
                            Qt::KeyboardModifiers mods);
    void updateHoverCursors(const QPointF& world, bool eraser, Qt::KeyboardModifiers mods = Qt::NoModifier);
    StrokePoint makeInputPoint(const QPointF& p, double pressure, double tiltX = 0.0, double tiltY = 0.0);
    bool tryCommitFreehandGeometry(Qt::KeyboardModifiers mods);
    void finishAutoGeometry(const ShapeItem& pulseShape);
    void eraseArea();
    void eraseMedia(const QPointF& world, bool area);
    void trimHighlights(const QPointF& from, const QPointF& to);
    void applyEraseAt(const QPointF& worldPos, bool trimToIntersections = false);
    bool removeCalcResultsForStrokes(const QSet<QString>& removedStrokeIds,
                                     QRectF* erasedArea = nullptr);
    void reconcilePendingAutoInk(const QVector<Stroke>* strokesBeforeErase, bool restartTimers);
    std::optional<ShapeRest> restWhenMoved(const ShapeItem& shape, const QPointF& delta) const;
    void updateLinkedPreview(const QVector<ShapeItem>& original, const QSet<QString>& edited);
    void triggerHoldToShape();
    ShapeItem* findShapeById(const QString& id);
    const ShapeItem* findShapeById(const QString& id) const;

    // Viewport & overlays
    void animateViewport(const Viewport& target);
    void animateZoom(double factor);
    double minZoom() const;
    void clampFiniteViewport();
    void scrollBy(const QPointF& delta, bool elastic);
    void showPull();      // mueve la hoja a donde toca según m_pull
    void showZoomed();    // mientras cambia el zoom; al parar se dibuja nítido
    bool canStretchCache() const;
    QRectF stretchedCacheRect() const; // dónde cae lo guardado con el zoom de ahora
    void paintStretchedCache(QPainter& p);
    // Tableta: la página de lejos. Al pellizcar rellena lo que no cubre la caché, que tras acercar mucho es un trocito.
    struct Overview {
        QImage image;
        Viewport vp;
        uint64_t revision = 0;
        int page = -1;
    };
    Overview m_overview;
    quint64 m_overviewBuilds = 0;
    void seedOverview(); // si la caché ya muestra la hoja entera, sirve tal cual
    void ensureOverview();
    void showScrolled();  // pinta lo desplazado aprovechando la caché
    QPointF m_pull;       // cuánto tira el dedo más allá del tope
    QPointF m_pullShown;  // lo que cede la hoja
    Viewport m_pullView;  // la vista con ese tirón: si cambió por otro lado, el tirón ya no cuenta
    QVariantAnimation* m_pullBack = nullptr;
    PageSwipe* m_swipe = nullptr;
    int m_swipeTarget = -1; // la página a la que va al soltar
    bool matchesLastFit(const Viewport& vp) const;
    void rememberFit();
    void keepViewportCenterOnResize(const QSize& oldAvail, const QSize& newAvail);
    Viewport m_lastFitVp;
    bool m_hasLastFit = false;
    QRectF activeFiniteSheetRect() const;
    void clearPenCursor();
    void updatePenCursor(const QPointF& world, bool visible);
    void clearEraserCursor();
    void updateEraserCursor(const QPointF& world, bool visible);
    QRect laserTrailScreenRect() const;
    QRect shapeScreenDirtyRect(const ShapeItem& shape) const;
    void updateLaserDirtyRect();
    bool appendStrokeToStaticCache(const Stroke& stroke);
    QRect shapePulseRect() const;
    void stopShapePulse();
    void switchTabletTool(ToolType tool);
    void executeTabletAction(TabletAction action, const QPointF& screenPos);

    static BankKey bankKeyForTool(ToolType tool);
    const ToolStrokeBank& bankForKey(BankKey key) const;
    ToolStrokeBank& bankForKey(BankKey key);
    static int colorInBank(ToolStrokeBank& bank, const QColor& color); // si no está, lo agrega
    void loadToolBanksAndSettings();
    void saveToolBank(BankKey key) const;
    int inkOwner() const;
    void restoreInkOwner();
    void seedInkOwners();
    QColor resolvedColorForBank(BankKey key) const;
    void refreshActiveColorFromTheme();
    void syncActiveToolFromBank();

    QVariantAnimation* m_zoomAnimation = nullptr;
    Viewport m_zoomStart;
    Viewport m_zoomTarget;
    std::optional<CameraTravel> m_travel; // la animación va de una parte de la hoja a otra
    QVariantAnimation* m_shapePulseAnimation = nullptr;
    double m_shapePulseAlpha = 0.0;
    ShapeItem m_shapePulseShape;
    QPointF m_hoverWorldPos;
    HoveredPdfLink m_hoveredPdfLink;
    mutable QString m_cachedLinksPath;
    mutable int m_cachedLinksPdfPage = -1;
    mutable QVector<PdfLinkItem> m_cachedLinks;
    bool m_showPenCursor = false;
    QRect m_penCursorRect;

    // Document & history (single source of truth)
    NotebookDocument m_doc;
    QVector<PageData> m_copiedPages;
    QTimer* m_autosaveTimer = nullptr;
    QElapsedTimer m_unsavedSince; // primer cambio que aún espera al autoguardado
    int autosaveDelay() const;
    BackgroundSave m_backgroundSave;
    bool m_saveRequested = false; // Ctrl+S llegó con otro guardado en marcha: va justo después
    void syncAnimatedImagePlayers();
    QImage animatedFrameFor(const ImageItem& image) const;

    struct AnimatedPlayer {
        QByteArray data;
        QBuffer* buffer = nullptr;
        QMovie* movie = nullptr;
    };
    QHash<QString, AnimatedPlayer> m_animatedPlayers;
    uint64_t m_animatedSyncRev = 0;
    int m_animatedSyncPage = -1;

    QPointer<InlineTextEditor> m_textEditor;
    qint64 m_textEditorClosedMs = 0;
    struct PendingSmartCalc {
        QVector<Stroke> exprStrokes;
        QSet<QString> groupIds;
        QString topId;
        QString bottomId;
        QRectF eqBounds;
        double lineHeight = 0.0;
        QColor inkColor;
        double worldPerPx = 1.0;
        uint64_t expectedEpoch = 0;
        int expectedPage = 0;
    };
    bool m_mathOcrBusy = false;
    bool m_pendingMathOcrAfterDownload = false;
    QVector<PendingSmartCalc> m_pendingSmartCalcs;
    uint64_t m_latexOcrAltEpoch = 0;
    QHash<QString, QStringList> m_latexOcrAlternatives;
    QStringList m_latexOcrAltOrder;
    uint64_t m_hwOcrAltEpoch = 0;
    QHash<QString, QStringList> m_hwOcrAlternatives;
    QStringList m_hwOcrAltOrder;
    QHash<QString, double> m_hwInkRight; // hasta dónde llegaba la tinta de cada texto convertido
    bool continuePreviousHandwriting(TextOcrBlock& block, double inkRight);
    QTimer* m_ocrIdleUnloadTimer = nullptr;
    void touchOcrIdleTimer();
    void runHandwritingBeautify(const QSet<QString>& ids, bool isAuto);
    void runFormulaToLatex(const QSet<QString>& ids, bool isAuto);

    bool m_formulaAutoEnabled = false;
    QVector<QString> m_formulaPendingStrokeIds;
    QRectF m_formulaPendingBounds;
    uint64_t m_formulaPendingEpoch = 0;
    int m_formulaPendingPage = -1;
    QTimer* m_formulaAutoTimer = nullptr;
    QSet<QString> m_pendingFormulaIds;

    HandwritingBeautifyConfig m_hwConfig;
    QVector<QString> m_hwPendingStrokeIds;
    QRectF m_hwPendingBounds;
    uint64_t m_hwPendingEpoch = 0;
    int m_hwPendingPage = -1;
    QTimer* m_hwAutoTimer = nullptr;
    bool m_hwBusy = false;
    bool m_hwOcrUnavailableNotified = false;
    QSet<QString> m_pendingHwManualIds;

    struct HandwritingTransition {
        bool active = false;
        bool isStrokeMorph = false;
        double progress = 0.0;
        QVector<Stroke> fromStrokes;
        QVector<Stroke> toStrokes;
        QSet<QString> hiddenTextIds;
        QSet<QString> hiddenStrokeIds;
        QRectF worldBounds;
    };
    HandwritingTransition m_hwTransition;
    QVariantAnimation* m_hwTransitionAnim = nullptr;
    void startHandwritingFontTransition(QVector<Stroke> fromStrokes,
                                        const QSet<QString>& newTextIds,
                                        const QRectF& worldBounds);
    void startHandwritingMorphTransition(QVector<Stroke> fromStrokes,
                                         QVector<Stroke> toStrokes,
                                         const QRectF& worldBounds);
    void finishHandwritingTransition(bool applyRepaint);
    QRect hwTransitionScreenRect() const;

    // Active tool & styling
    ToolType m_tool = ToolType::Pen;
    ToolType m_lastWriteTool = ToolType::Pen;
    bool m_swapPenButtons = false;
    Qt::MouseButtons m_lastTabletButtons = Qt::NoButton;
    struct HeldTool {
        ToolType before;
        ToolType now;
        QElapsedTimer since;
        bool used = false;
        Qt::MouseButton penButton = Qt::NoButton; // ninguno: es de la tableta
    };
    std::optional<HeldTool> m_heldTool;
    ShapeKind m_shapeKind = ShapeKind::Triangle;
    int m_triangleVariant = 0; // 0 libre, 1 isósceles, 2 rectángulo, 3 equilátero
    int m_polygonSides = 6;    // lados del polígono regular (herramienta Figuras > Polígono)
    // 0 polígono regular, 1 paralelogramo, 2 trapecio isósceles, 3 trapecio rectángulo, 4 trapezoide
    int m_quadVariant = 0;
    int m_solidKind = 0;       // 0..kLastSolidKind
    QString m_congruenceMarkSpec;
    ShadePattern m_shadePattern = ShadePattern::Solid;
    bool m_fillSegmentMode = false;
    bool m_holdToShapeEnabled = true;
    int m_holdToShapeDelayMs = 420;
    AutoShapeOptions m_autoShapeOptions;
    GeometryGestureOptions m_gestureOptions;
    SmartGuideOptions m_smartGuideOptions;
    bool m_smartGuidesEnabled = true;
    bool m_showAutoMeasurements = false;
    int m_cursorStyle = 0;      // un PointerStyle
    std::array<int, 3> m_toolPointers{}; // por PointerUse
    int m_cursorSize = 100;
    int m_penTip = 1;           // 0 = Bolígrafo, 1 = Pluma, 2 = Lápiz, 3 = Tiza, 4 = Caligrafía
    double m_shadeOpacity = 0.70;
    QString m_lastFillId; // la última zona pintada, mientras se siga con el bote
    double m_lastTextFontSize = 22.0;
    int m_textHandleIndex = -1;
    double m_textOriginalFontSize = 22.0;
    QRectF m_textOriginalBounds;
    QPolygonF m_textOriginalQuad;
    double m_textOriginalRotation = 0.0;
    double m_textOriginalWrapWidth = 0.0;
    double m_textStartAngle = 0.0;
    bool m_tipPredictionEnabled = true;
    bool m_fountainFlickEnabled = true;
    bool m_smartCalcEnabled = false; // calculadora inteligente ("ink/smartCalc")
    int m_highlighterTip = 1;   // 0 = Biselado, 1 = Redondo, 2 = Recto
    bool m_highlighterSnapToText = true;
    bool m_pdfHighlightLatched = false;
    QVector<QRectF> m_activePdfHighlightRects;
    qint64 m_lastPdfHlQueryMs = 0;
    void updatePdfHighlightSnap(const QPointF& world, bool force);
    bool m_hlDrawBehindInk = true;
    bool m_hlStraightenOnRelease = false;
    bool m_hlRoundTip = false;
    EraserMode m_eraserMode = EraserMode::Stroke;
    double m_eraserSize = 18.0;
    bool m_eraserPreserveShapes = false;
    bool m_uiDarkMode = false;
    bool m_eraserOnlyHighlight = false;
    EraserTargets m_eraserTargets;
    std::optional<QPointF> m_eraseAngleFrom; // el gesto del borrador empezó en un ángulo
    LassoTargetFilter m_lassoFilter;
    ToolStrokeBank m_penBank;
    int m_inkOwner = -1; // de quién son ahora los tamaños y el color de m_penBank
    ToolStrokeBank m_highlighterBank;
    ToolStrokeBank m_eraserBank;
    ToolStrokeBank m_laserBank;
    TabletAction m_stylusLowerAction = TabletAction::LastWriteTool;
    TabletAction m_stylusUpperAction = TabletAction::Eraser;
    bool m_stylusEraserTipEnabled = true;
    bool m_palmRejectionEnabled = true;
    int m_contactFilterLevel = 1;     // 0 suave, 1 normal, 2 estricto (toques fantasma del lápiz)
    bool m_stylusOnlyNavigation = false;
    std::optional<QPointF> m_tabletResumeFrom; // punta apoyada tras cambiar entre escribir y borrar
    bool m_holdEraseUpper = false;
    bool m_holdEraseLower = false;
    QColor m_color = QColor("#18181B");
    double m_size = 2.4;
    LinePattern m_linePattern = LinePattern::Solid;
    LineEnding m_lineEnding = LineEnding::None;
    double m_stabilizer = kStabilizerPresetValues[1];
    bool m_refineStrokeOnRelease = true;
    bool m_downstrokeContrast = true;
    double m_highlighterOpacity = 0.25;
    double m_pressureSensitivity = kPressurePresetValues[1];
    PressureProfile m_pressureProfile = PressureProfile::Light;
    PressureCurve m_pressureCurve;

    // Live interaction state
    InteractionMode m_mode = InteractionMode::None;
    bool m_tabletActive = false;
    bool m_tabletTipDown = false;
    struct PendingTabletSample {
        QPointF screenPos;
        double pressure = 0.0;
        double tiltX = 0.0;
        double tiltY = 0.0;
        quint64 timestamp = 0;
        Qt::KeyboardModifiers mods = Qt::NoModifier;
    };
    bool m_tabletPendingPress = false;
    bool m_tabletPendingEraser = false;
    QVector<PendingTabletSample> m_tabletPendingSamples;
    QVector<PendingTabletSample> m_tabletLiftSamples; // Pluma: avisos sin presión que aún pueden ser parte de la letra
    int m_tabletLiftRun = 0;          // muestras seguidas sin presión con la punta "apoyada"
    enum class TabletLatch { None, AfterEarlyLift, UntilRelease };
    TabletLatch m_tabletLatch = TabletLatch::None;
    QPointF m_lastTipScreenPos;       // última posición con contacto real
    PenLift m_penLift;
    double m_tabletPeakPressure = 0.0; // presión máxima del trazo en curso
    quint64 m_tabletPressTs = 0;       // instante (ms) del inicio real del trazo activo
    bool m_inTabletProximity = false;
    bool m_hasHoverScreenPos = false;
    QPointF m_lastHoverScreenPos;
    static constexpr int kWritingPauseMs = 900; // más pausa que esta: ya no se está escribiendo
    qint64 m_lastPenInkMs = 0;
    qint64 m_lastTabletTapMs = 0;
    QPointF m_lastTabletTapWorld;
    bool m_spaceHeld = false;
    bool m_hasActiveStroke = false;
    Stroke m_activeStroke;
    QRectF m_liveStrokeBounds;
    QRect m_lastLiveDirtyRect;
    // Timestamp del evento de hardware en curso (0 = desconocido) y su offset a la base nowMs().
    quint64 m_inputEventTs = 0;
    quint64 m_prevEventTs = 0;
    qint64 m_eventClockOffset = 0;
    qint64 m_lastPointTimeMs = 0;
    bool m_eventClockValid = false;
    bool m_liveInkPending = false;

    // Traza de latencia de tinta (FINILY_INK_TRACE=1). Coste cero si está desactivada:
    // todos los puntos de entrada comprueban m_inkTrace antes de tocar nada.
    struct InkTrace {
        QVector<double> eventGapMs;    // intervalo entre puntos del lápiz
        QVector<double> paintGapMs;    // intervalo entre inicios de paintEvent
        QVector<double> paintCostMs;   // duración de paintEvent
        QVector<double> latencyMs;     // evento más reciente -> fin de paint
        qint64 lastEventMs = 0;
        qint64 lastPaintStartMs = 0;
        qint64 newestUnpaintedEventMs = 0;
        int events = 0;
        int paints = 0;
        int coalesced = 0;             // puntos descartados por duplicados
        QElapsedTimer paintTimer;
        // Solo backend GPU: subida de textura y evento -> cuadro presentado (frameSwapped).
        QVector<double> uploadMs;
        QVector<double> swapLatencyMs;
        qint64 pendingSwapEventMs = 0;
    };
    std::unique_ptr<InkTrace> m_inkTrace;  // null = desactivada
    bool m_inkTraceEnabled = false;
    void inkTraceBegin();
    void inkTraceEvent(qint64 eventMs);
    void inkTracePaintBegin();
    void inkTracePaintEnd();
    void inkTraceEnd();

    // Ritmo de cuadros durante el trazo ("immediate" por defecto; FINILY_INK_PACING=frame lo activa).
    bool m_inkFramePacing = false;
    qint64 m_inkLastPaintStartUs = 0;
    QRect m_inkPendingDirty;
    QTimer* m_inkPacingTimer = nullptr;
    void requestInkUpdate(const QRect& dirty);
    void cancelPendingInkPacing();

    // Debounce de reconstrucción de caché estática al hacer scroll/zoom con rueda o paneo.
    QTimer* m_viewportSettleTimer = nullptr;

    // Clave del último cursor aplicado para evitar recrear QPixmap/setCursor() a 200 Hz en hover.
    struct CursorKey {
        int kind = -1;
        int tool = -1;
        QRgb color = 0;
        bool darkSheet = false;
        int size = 0;
        int style = 0;
        bool operator==(const CursorKey&) const = default;
    };
    CursorKey m_lastCursorKey;

    StrokePoint m_rawStartPoint;
    std::unique_ptr<VelocityGaussianStabilizer> m_stabilizerFilter;

    // Hold-to-shape state
    QTimer* m_holdTimer = nullptr;
    QPointF m_holdAnchorWorld;
    QPointF m_holdLastWorld;
    bool m_holdSnappedToShape = false;

    // Shape creation / editing / polyline / smart guides state
    bool m_hasActiveShape = false;
    ShapeItem m_activeShape;
    QPointF m_shapeCreateOrigin;
    QString m_selectedShapeId;
    int m_activeHandleIndex = -1;
    QPointF m_shapeDragStartWorld;
    QVector<QPointF> m_shapeDragOriginalVertices;
    ShapeKind m_shapeDragOriginalKind = ShapeKind::Line;
    double m_shapeDragOriginalDimensionGap = -1.0;
    DocumentSnapshot m_snapshotBeforeShapeEdit;
    bool m_polylineActive = false;
    qint64 m_lastPolylineTapMs = -1;
    QPointF m_lastPolylineTapScreen;
    QVector<QPointF> m_polylineVertices;
    QPointF m_polylineHoverWorld;
    bool m_polylineSnapClose = false;
    QVector<SmartGuide> m_activeGuides;
    bool m_linkedPreview = false;

    // Lasso & pasted-image selection state
    bool m_lassoRectMode = false;
    QPointF m_lassoRectOrigin;
    QPolygonF m_lassoPolygon;
    QRectF m_pdfRegionSelection;
    QRectF m_lastPdfLassoRegion;
    QString m_hoveredNoteAnchorId;
    int noteAnchorIndexAtWorld(const QPointF& world) const;
    bool activateNoteAnchor(const NoteAnchor& anchor);
    const NoteAnchor* noteAnchorById(const QString& id) const;
    QSet<QString> m_selectedStrokeIds;
    QSet<QString> m_selectedShapeIds;
    QSet<QString> m_selectedTextIds;
    QSet<QString> m_selectedImageIds;
    QRectF m_lassoBounds;
    QPointF m_lassoDragStartWorld;
    QPointF m_lassoPreviewDelta;
    QPointF m_lassoCommittedDelta;
    bool m_lassoHasPartialLinks = false;
    QPointF m_lassoTransformCenter;
    double m_lassoStartAngle = 0.0;
    int m_lassoHandleIndex = -1;
    QElapsedTimer m_lassoTransformClock;
    DocumentSnapshot m_snapshotBeforeLassoTransform;
    QString m_selectedImageId;
    int m_imageHandleIndex = -1;
    const ImageItem* croppingImage() const;
    void beginCropDrag(const QPointF& world);
    void moveCropDrag(const QPointF& world);
    void drawImageCrop(QPainter& p, double zoom) const;
    QString m_cropImageId;
    QRectF m_cropRect;      // sin girar, en las medidas de la hoja
    QRectF m_cropRectStart; // al empezar a tirar
    QPointF m_cropGrab;
    int m_cropEdges = 0;    // qué lados se mueven; todos: el marco entero
    QRectF m_imageOriginalRect;
    double m_imageOriginalRotation = 0.0;
    double m_imageStartAngle = 0.0;
    QPointF m_imageDragStartWorld;
    DocumentSnapshot m_snapshotBeforeImageEdit;
    void recordStyleStep(bool live);
    void announceStyle(bool live);
    std::optional<DocumentSnapshot> m_styleBefore; // cómo estaba antes de arrastrar un deslizador

    // Text & temporary Laser pointer state
    QString m_selectedTextId;
    QPointF m_textDragStartWorld;
    bool m_textTapEdits = false; // si no se arrastra, el toque era para escribir
    QPointF m_textOriginalPos;
    DocumentSnapshot m_snapshotBeforeTextEdit;
    // Cada pasada del láser se apaga por su cuenta: empezar otra no borra las anteriores.
    struct LaserLine {
        QVector<QPointF> points;
        qint64 releasedMs = 0; // 0: sigue pulsado
    };
    LaserMode m_laserMode = LaserMode::Trail;
    QColor m_laserColor = QColor("#EF4444");
    int m_laserDurationMs = 1000;
    QVector<LaserLine> m_laserLines;
    double laserScale() const; // el tamaño elegido, respecto al del dibujo base
    double laserFade(const LaserLine& line, qint64 now) const;
    void tickLaser();
    void drawLaser(QPainter& p, double zoom) const;
    QRect m_lastLaserRect;
    QTimer* m_laserTimer = nullptr;

    // Eraser sweep state (1 Undo per sweep)
    DocumentSnapshot m_snapshotBeforeErase;
    bool m_erasedAnything = false;
    bool m_showEraserCursor = false;
    QPointF m_eraserWorldPos;
    QRect m_eraserCursorRect;

    // Pan state
    QPointF m_panStartScreen;
    QPointF m_panStartViewport;
    bool m_rightClickPending = false; // clic derecho sin mover: menú; si se mueve, desplaza la hoja
    QString m_rightClickAnchorId;
    std::function<bool(int)> m_notesPageInSplit;
    std::function<void()> m_cropToOtherSide;
    bool m_touchSelectionActive = false;
    bool m_presentationMode = false;
    bool m_tabletPointerVisible = false;
    bool m_streamMode = false;
    bool m_lastStateChangeWasPlainStroke = false;
    QRect m_lastShapeDirtyRect;
    QRect m_lastLassoDirtyRect;

    // Composición de un cuadro (área `dirty`, lógica) sobre `p`: la comparten el camino raster
    // (paintEvent) y el GPU (GpuCanvasSurface compone en su espejo CPU y sube el rect sucio).
    struct PaintTraceScope;
    void composeFrame(QPainter& p, const QRect& dirty);
    bool m_magnifierWatching = false;
    bool m_audienceWatching = false;
    bool m_playingHere = false;
    bool m_audienceFrozen = false;
    enum class ZoomGrip { None, Move, TopLeft, TopRight, BottomRight, BottomLeft };
    QRectF m_audienceZoom;
    double m_lastZoomWidth = 0.0; // volver a acercar en la misma clase respeta el tamaño
    bool m_markingZoom = false; // la lupa está puesta y falta marcar la zona
    ZoomGrip m_zoomGrip = ZoomGrip::None; // el que se arrastra o está bajo el puntero
    QPointF m_zoomGripFrom;
    QRectF m_zoomBefore;
    double m_audienceAspect = 16.0 / 9.0;
    QPointF zoomGripSpot(ZoomGrip grip) const; // en pantalla
    ZoomGrip zoomGripAt(const QPointF& screen) const;
    void finishZoomMark(const QPointF& world);
    QRectF markedArea(const QPointF& world) const;
    QRectF framed(QRectF area) const; // con la forma de la ventana de los alumnos y sin salirse de la hoja
    QRectF gripFrame() const;         // el marco con asas
    int m_scene = -1, m_sceneNext = 0, m_sceneFocus = -1;
    int m_stagePage = -1; // de qué página son el acercamiento y la escena de ahora
    bool m_preparingScenes = false;
    QRectF freeArea() const; // en pantalla
    QRectF freeAreaIn(const Viewport& vp) const;
    Viewport viewportShowing(const QRectF& world) const;
    Viewport wholeViewport() const;
    void travelTo(const Viewport& wanted);
    void showTravel(double t);
    void changeScenes(const QVector<QRectF>& to, int focus);
    void finishSceneMark(const QPointF& world);
    void finishSceneDrag(int index);
    int sceneOf(const QRectF& bounds) const;
    bool hasPendingIn(int scene) const;
    bool nextInScenes();
    bool previousInScenes();
    bool hideLastShown();
    void drawScenes(QPainter& p) const;
    void dragAudienceZoom(const QPointF& world);
    void drawAudienceZoom(QPainter& p) const;
    void drawMarquee(QPainter& p) const;
    int m_audienceRun = 0;
    template <class Visit>
    void forEachItem(Visit visit) const;
    QMap<int, QRectF> pageSteps() const; // cada paso y lo que ocupa
    struct Picked {
        QString id, group;
        int step = 0;
    };
    Picked itemUnder(const QPointF& world, const std::function<bool(int step)>& accept) const;
    QVector<QSet<QString>> madeInOrder() const;
    template <class StepOf>
    void assignSteps(StepOf stepOf);
    void renumberSteps(const QHash<int, int>& to);
    void finishStepPick(const QPointF& world);
    int pendingStepAt(const QPointF& world) const;
    // Lo recién mostrado se dibuja también delante del profesor, encima de lo tenue.
    struct Appearing { int step; QElapsedTimer since; qint64 waitMs = 0; bool done = false; };
    QVector<Appearing> m_appearing;
    int m_appearingPage = -1;
    QTimer m_appearFrames;
    bool isAppearing(int step) const {
        return m_appearingPage == currentPageIndex()
            && std::any_of(m_appearing.cbegin(), m_appearing.cend(), [step](const Appearing& a) { return a.step == step; });
    }
    void startAppearing(int step);
    void tickAppearing();
    void drawAppearing(QPainter& p);
    void drawMark(QPainter& p, const QRect& dirty); // la marca de agua sobre la hoja del profesor
    bool m_preparingSteps = false;
    int m_focusStep = 0;
    QPointF m_pickFrom, m_pickTo; // en la hoja
    void drawStepBadges(QPainter& p) const;
    // El profesor ve tenue lo que a los alumnos aún no les ha salido, y al preparar pasos
    // atenúa lo no animado para que el orden salte a la vista.
    template <class Draw>
    void drawByStep(QPainter& p, int step, const Draw& draw) const {
        const double before = p.opacity();
        if (isStepPending(step) || isAppearing(step)) {
            if (m_playingHere)
                return;
            p.setOpacity(before * 0.3);
        } else if (m_preparingSteps && !m_audienceWatching && !isPickingScenes()) {
            if (step <= 0)
                p.setOpacity(before * 0.25);
            else if (m_focusStep > 0 && step != m_focusStep)
                p.setOpacity(before * 0.45);
        }
        draw();
        p.setOpacity(before);
    }
    void setupGpuCanvas();
    void fallbackToRaster(const QString& reason);
    GpuCanvasSurface* m_gpuSurface = nullptr; // null = raster

    void ensureLayersMaterialized();
    QString itemLayerKey(const QString& layerId) const;
    bool isLayerVisible(const QString& layerId) const;
    bool isLayerEditable(const QString& layerId) const;
    // Lo que aún no se ve tampoco se borra sin querer.
    template <class Item>
    bool isErasable(const Item& item) const {
        return isLayerEditable(item.layerId) && !(m_playingHere && isStepPending(item.step));
    }
    double layerOpacity(const QString& layerId) const;
    bool isActiveLayerEditable() const;
    void tellOtherLayer(const QPointF& world);
    template <class Visit>
    void forEachItemLayer(Visit visit) const {
        for (const auto& i : m_doc.images()) visit(i.id, i.layerId);
        for (const auto& s : m_doc.shapes()) visit(s.id, s.layerId);
        for (const auto& s : m_doc.strokes()) visit(s.id, s.layerId);
        for (const auto& t : m_doc.texts()) visit(t.id, t.layerId);
    }
    void pruneSelectionForHiddenOrLockedLayers();

    // Dual-layer backing cache for <0.5ms live drawing latency
    QImage m_staticCache;
    QImage m_staticCacheScratch;
    Viewport m_cacheViewport;
    QImage m_hlBackground;
    QImage m_hlInk;
    LiveInkRenderer m_liveInk;
    InkSmoother m_inkSmoother;
    FluidPen m_fluidPen; // la Pluma
    QImage m_liveInkLayer;
    bool m_staticCacheDirty = true;
    // Al arrastrar una selección su tinta no cambia: se dibuja una vez en esta capa y luego
    // solo se desplaza (píxeles enteros). Existe únicamente mientras dura el arrastre.
    struct MoveLayer {
        QImage ink;
        bool hasBox = false; // el marco va dentro (se mueve igual)
        QRect rect;      // zona cubierta, en píxeles físicos y sin desplazar
        QRect content;   // donde hay algo que mover (nulo = sin acotar)
        Viewport vp;
        uint64_t revision = 0;
        bool covers = false;
    };
    MoveLayer m_moveLayer;
    struct MarkLayer {
        Watermark mark;
        QRectF area; // la hoja, en pantalla
        bool dark = false;
        QSize pixels;
        QRect rect;   // lo que cubre `image`; nulo mientras la vista se mueve
        QImage image;
    };
    MarkLayer m_markLayer;
    quint64 m_moveLayerBuilds = 0;
    bool canUseMoveLayer() const;
    QRect movingSelectionRect(const QPointF& delta) const;
    void ensureMoveLayer(const QPoint& shift, const QSize& pixels, double dpr);
    QRect m_staticStaleRect; // trozo de m_staticCache por repintar, en píxeles físicos
    quint64 m_staticRebuilds = 0;
    double m_staticRebuildMs = 0.0; // lo que tardó la última vez en este equipo
    bool m_zooming = false;
    bool m_pinching = false;
    bool m_pinchBlocked = false;
    bool m_zoomLocked = false;
};

} // namespace finily
