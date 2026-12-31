#include <QFile>
#include <QDir>
#include "CanvasWidget.h"
#include "GpuCanvasSurface.h"
#include "CanvasWidgetInternal.h"
#include "PointerLibrary.h"
#include "core/Utils.h"
#include "engine/DocumentSerializer.h"
#include "engine/PdfPageCache.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/MathOcrEngine.h"
#include "engine/OcrModelDownloader.h"
#include "engine/TextOcrEngine.h"
#include "ui/editor/EditorTheme.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QHideEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QMovie>
#include <QPointingDevice>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTabletEvent>
#include <QThreadPool>
#include <QUrl>
#include <QWheelEvent>
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniObject>
#include <malloc.h>
#endif

#include <algorithm>
#include <cmath>
#include <limits>

namespace finily {

CanvasWidget::CanvasWidget(QWidget* parent)
    : QWidget(parent)
    , m_stabilizerFilter(std::make_unique<VelocityGaussianStabilizer>()) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_StaticContents);
    setAttribute(Qt::WA_TabletTracking);
    setMouseTracking(true);
    setAcceptDrops(true);
    connect(&PdfPageCache::instance(), &PdfPageCache::pageRendered, this,
            [this](const QString& path, int page) {
                if (m_zooming)
                    return; // al terminar el zoom ya se repinta con el último tile
                for (const auto& im : std::as_const(m_doc).images()) {
                    if (im.isPdfPage && im.pdfSourcePath == path && im.pdfPageIndex == page) {
                        invalidateStaticCache();
                        return;
                    }
                }
            });

    // Descarga automática de modelos ONNX (LaTeX y escritura) tras un periodo sin usar OCR
    // para liberar RAM en sesiones largas; se recargan solos al volver a usarlos.
    m_ocrIdleUnloadTimer = new QTimer(this);
    m_ocrIdleUnloadTimer->setSingleShot(true);
#ifdef Q_OS_ANDROID
    m_ocrIdleUnloadTimer->setInterval(90000);
#else
    m_ocrIdleUnloadTimer->setInterval(5 * 60 * 1000);
#endif
    connect(m_ocrIdleUnloadTimer, &QTimer::timeout, this, [this] {
        if (m_mathOcrBusy || m_hwBusy || !m_pendingSmartCalcs.isEmpty()) {
            m_ocrIdleUnloadTimer->start();
            return;
        }
        ocrWorkerPool().start([] {
            if (isOcrShuttingDown())
                return;
            auto& math = MathOcrEngine::instance();
            auto& text = TextOcrEngine::instance();
#ifdef Q_OS_ANDROID
            const bool hadModel = math.isModelLoaded() || text.isModelLoaded();
#endif
            math.unloadModel();
            text.unloadModel();
#ifdef Q_OS_ANDROID
            // Bionic puede retener las páginas de los tensores tras cerrar la sesión.
            // Devolverlas solo al quedar inactivo y fuera del hilo del lienzo.
            if (hadModel) {
                mallopt(M_PURGE, 0);
                qInfo() << "[ocr] Modelos liberados por inactividad";
            }
#endif
        });
    });

    m_hwAutoTimer = new QTimer(this);
    m_hwAutoTimer->setSingleShot(true);
    m_hwAutoTimer->setInterval(1150);
    connect(m_hwAutoTimer, &QTimer::timeout, this, [this] {
        if (m_tool == ToolType::Eraser || m_tool == ToolType::Hand)
            return;
        if (m_mode != InteractionMode::None) {
            m_hwAutoTimer->start(400);
            return;
        }
        flushPendingHandwritingParagraph();
    });
    m_formulaAutoTimer = new QTimer(this);
    m_formulaAutoTimer->setSingleShot(true);
    m_formulaAutoTimer->setInterval(1250);
    connect(m_formulaAutoTimer, &QTimer::timeout, this, [this] {
        if (m_tool == ToolType::Eraser || m_tool == ToolType::Hand)
            return;
        if (m_mode != InteractionMode::None) {
            m_formulaAutoTimer->start(400);
            return;
        }
        flushPendingFormula();
    });
    setFocusPolicy(Qt::StrongFocus);
    m_inkTraceEnabled = qEnvironmentVariableIntValue("FINILY_INK_TRACE") != 0;
    const QByteArray inkPacingEnv = qgetenv("FINILY_INK_PACING");
    m_inkFramePacing = (inkPacingEnv == "frame" || inkPacingEnv == "1");
    // Lienzo GPU opcional (FINILY_GPU_CANVAS=1 o ajuste render/gpuCanvas). Se crea aquí,
    // antes de mostrar la ventana, para que Qt componga la ventana vía RHI desde el inicio.
    setupGpuCanvas();
    m_stabilizerFilter->setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);

    m_viewportSettleTimer = new QTimer(this);
    m_viewportSettleTimer->setSingleShot(true);
    m_viewportSettleTimer->setInterval(90);
    connect(m_viewportSettleTimer, &QTimer::timeout, this, [this] {
        if (m_zooming || !staticCacheCurrent())
            invalidateStaticCache();
    });

    m_idleMemoryTimer = new QTimer(this);
    m_idleMemoryTimer->setSingleShot(true);
    m_idleMemoryTimer->setInterval(8000); // después del autoguardado, que también deja memoria libre
    connect(m_idleMemoryTimer, &QTimer::timeout, this, &CanvasWidget::releaseIdleMemory);

    m_holdTimer = new QTimer(this);
    m_holdTimer->setSingleShot(true);
    m_holdTimer->setInterval(520);
    connect(m_holdTimer, &QTimer::timeout, this, &CanvasWidget::triggerHoldToShape);

    m_laserTimer = new QTimer(this);
    m_laserTimer->setInterval(16);
    connect(m_laserTimer, &QTimer::timeout, this, &CanvasWidget::tickLaser);

    m_zoomAnimation = new QVariantAnimation(this);
    m_zoomAnimation->setStartValue(0.0);
    m_zoomAnimation->setEndValue(1.0);
    connect(m_zoomAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        const double t = value.toDouble();
        if (m_travel) {
            showTravel(t);
            return;
        }
        m_doc.viewport() = {
            m_zoomStart.x + (m_zoomTarget.x - m_zoomStart.x) * t,
            m_zoomStart.y + (m_zoomTarget.y - m_zoomStart.y) * t,
            m_zoomStart.zoom + (m_zoomTarget.zoom - m_zoomStart.zoom) * t
        };
        emit viewportChanged(m_doc.viewport().zoom);
        showZoomed();
    });
    connect(m_zoomAnimation, &QVariantAnimation::finished, this, &CanvasWidget::invalidateStaticCache);

    m_shapePulseAnimation = new QVariantAnimation(this);
    m_shapePulseAnimation->setDuration(220);
    m_shapePulseAnimation->setStartValue(1.0);
    m_shapePulseAnimation->setEndValue(0.0);
    connect(m_shapePulseAnimation, &QVariantAnimation::valueChanged, this,
            [this](const QVariant& value) {
                m_shapePulseAlpha = value.toDouble();
                update(shapePulseRect());
            });

    m_hwTransitionAnim = new QVariantAnimation(this);
    m_hwTransitionAnim->setDuration(220);
    m_hwTransitionAnim->setEasingCurve(QEasingCurve::OutCubic);
    m_hwTransitionAnim->setStartValue(0.0);
    m_hwTransitionAnim->setEndValue(1.0);
    connect(m_hwTransitionAnim, &QVariantAnimation::valueChanged, this,
            [this](const QVariant& value) {
                m_hwTransition.progress = value.toDouble();
                const QRect dirty = hwTransitionScreenRect();
                if (!dirty.isEmpty())
                    update(dirty);
            });
    connect(m_hwTransitionAnim, &QVariantAnimation::finished, this, [this] {
        finishHandwritingTransition(true);
    });

    // Autoguardado diferido: se agrupan los cambios y se escribe 3.5 s después
    // del último, nunca en mitad de un trazo (evita picos continuos en clase/Meet). Si no hay
    // pausas, a los 30 s se guarda entre dos trazos.
    m_autosaveTimer = new QTimer(this);
    m_autosaveTimer->setSingleShot(true);
    connect(m_autosaveTimer, &QTimer::timeout, this, [this] {
        if (m_mode != InteractionMode::None) {
            m_autosaveTimer->start(m_saveRequested ? 200 : std::max(200, autosaveDelay())); // al acabar el trazo
            return;
        }
        writeAutosaveNow();
    });

    {
        auto settings = appSettings();
        const double startupScale =
            clampTemplateScale(settings->value("ink/templateScale", 1.0).toDouble());
        m_doc.configureBlank(ThemeId::DarkBoard, BackgroundTemplate::Dots, PageFormat::Infinite,
                             startupScale, CoverStyle{}, Viewport{});
    }
    loadToolBanksAndSettings();

    if (qApp)
        qApp->installEventFilter(this);

    loadAutosave();
    refreshActiveColorFromTheme();
    updateCursorShape();

    auto& ocrDownloader = OcrModelDownloader::instance();
    connect(&ocrDownloader, &OcrModelDownloader::downloadStarted, this, [this](OcrModelPack pack) {
        if (pack == OcrModelPack::Math)
#ifdef Q_OS_ANDROID
            emit toastRequested(QStringLiteral("Descargando modelo matemático (114 MB, primera vez)…"));
#else
            emit toastRequested(QStringLiteral("Descargando modelo matemático (304 MB, primera vez)…"));
#endif
        else if (pack == OcrModelPack::TextLatin)
            emit toastRequested(QStringLiteral("Descargando motor de letra bonita (7,5 MB)…"));
    });
    connect(&ocrDownloader, &OcrModelDownloader::downloadProgress, this,
            [this](OcrModelPack pack, int percent, qint64 /*received*/, qint64 /*total*/) {
                if (pack == OcrModelPack::Math)
                    emit toastRequested(QStringLiteral("Descargando modelo matemático (%1%)…").arg(percent));
                else if (pack == OcrModelPack::TextLatin)
                    emit toastRequested(QStringLiteral("Descargando motor de letra bonita (%1%)…").arg(percent));
            });
    connect(&ocrDownloader, &OcrModelDownloader::downloadFinished, this, [this](OcrModelPack pack) {
        if (pack == OcrModelPack::Math) {
            const bool runPending = m_pendingMathOcrAfterDownload;
            m_pendingMathOcrAfterDownload = false;
            const QSet<QString> pendingFormula = std::exchange(m_pendingFormulaIds, {});
            m_smartCalcOcrWarningShown = false;
            emit toastRequested(QStringLiteral("Modelo matemático listo ✓"));
            if (!pendingFormula.isEmpty() && m_mode == InteractionMode::None)
                runFormulaToLatex(pendingFormula, false);
            else if (runPending && m_mode == InteractionMode::None && !m_selectedStrokeIds.isEmpty())
                convertSelectionToLatex();
        } else if (pack == OcrModelPack::TextLatin) {
            const QSet<QString> pending = std::exchange(m_pendingHwManualIds, {});
            emit toastRequested(QStringLiteral("Motor de letra bonita listo ✓"));
            emit stateChanged();
            if (!pending.isEmpty() && m_mode == InteractionMode::None)
                runHandwritingBeautify(pending, false);
        }
    });
    connect(&ocrDownloader, &OcrModelDownloader::downloadFailed, this,
            [this](OcrModelPack pack, const QString& error) {
                if (pack == OcrModelPack::Math) {
                    m_pendingMathOcrAfterDownload = false;
                    m_pendingFormulaIds.clear();
                    emit toastRequested(QStringLiteral("Error al descargar modelo OCR: ") + error);
                } else if (pack == OcrModelPack::TextLatin) {
                    m_pendingHwManualIds.clear();
                    emit toastRequested(QStringLiteral("No se pudo descargar el motor de letra bonita: ") + error);
                    emit stateChanged();
                }
            });
}

CanvasWidget::~CanvasWidget() {
    if (m_ocrIdleUnloadTimer)
        m_ocrIdleUnloadTimer->stop();
    if (m_hwAutoTimer)
        m_hwAutoTimer->stop();
    if (m_formulaAutoTimer)
        m_formulaAutoTimer->stop();
    if (m_hwTransitionAnim)
        m_hwTransitionAnim->stop();
    m_hwTransition = {};
    finishTextEditor(false);
    const bool hadPendingAutosave = m_autosaveTimer && m_autosaveTimer->isActive();
    if (m_autosaveTimer)
        m_autosaveTimer->stop();
    waitForAutosave();
    if (hadPendingAutosave)
        writeAutosaveNow(false);
    waitForCoverThumbnails();
}

void CanvasWidget::setTool(ToolType tool) {
    if (tool == ToolType::Ballpoint) {
        setTool(ToolType::Pen);
        setPenTip(int(PenTip::Ballpoint));
        return;
    }
    clearPenCursor();
    clearEraserCursor();
    finishTextEditor(true);
    if (tool != m_tool && m_mode != InteractionMode::None)
        cancelInteraction();
    if (m_polylineActive && tool != m_tool)
        finishActivePolyline();
    // Lo elegido solo sigue elegido con Seleccionar: con otra herramienta ya se va a hacer otra cosa.
    if (tool != m_tool && (tool != ToolType::Select || (m_tool == ToolType::Lasso && hasLassoSelection())))
        clearSelection();
    if (tool != m_tool)
        update(); // los tiradores de lo elegido cambian con la herramienta
    if (tool == ToolType::Pen || tool == ToolType::Ballpoint)
        m_lastWriteTool = tool;
    if (tool != m_tool) {
        m_lastFillId.clear();
        m_markingZoom = false;
        if (m_tool == ToolType::Highlighter && (!m_hlBackground.isNull() || !m_hlInk.isNull())) {
            m_hlBackground = QImage();
            m_hlInk = QImage();
            invalidateStaticCache();
        }
    }
    m_tool = tool;
    if (tool == ToolType::Eraser || tool == ToolType::Hand) {
        if (m_hwAutoTimer)
            m_hwAutoTimer->stop();
        if (m_formulaAutoTimer)
            m_formulaAutoTimer->stop();
    } else if (tool == ToolType::Pen || tool == ToolType::Ballpoint) {
        reconcilePendingAutoInk(nullptr, /*restartTimers=*/true);
    } else {
        clearPendingHandwriting();
        clearPendingFormula();
    }
    restoreInkOwner();
    syncActiveToolFromBank();
    if (tool == ToolType::Polyline && m_linePattern == LinePattern::Dimension)
        m_linePattern = LinePattern::Solid;
    updateCursorShape();
    emit stateChanged();
}

void CanvasWidget::setShapeKind(ShapeKind kind) {
    m_shapeKind = kind;
    emit stateChanged();
}

void CanvasWidget::setPolygonSides(int sides) {
    m_polygonSides = sides == kStarSides ? kStarSides : std::clamp(sides, 3, 12);
    emit stateChanged();
}

void CanvasWidget::setShadePattern(ShadePattern pattern) {
    m_shadePattern = pattern;
    emit stateChanged();
}

void CanvasWidget::setFillSegmentMode(bool segmentMode) {
    if (m_fillSegmentMode == segmentMode)
        return;
    m_fillSegmentMode = segmentMode;
    emit stateChanged();
}

void CanvasWidget::setHoldToShapeEnabled(bool enabled) {
    if (m_holdToShapeEnabled == enabled)
        return;
    m_holdToShapeEnabled = enabled;
    if (!enabled)
        m_holdTimer->stop();
    writeAppSetting(QStringLiteral("autoShape/holdToShape"), enabled);
    emit stateChanged();
}

void CanvasWidget::setSmartGuidesEnabled(bool enabled) {
    m_smartGuidesEnabled = enabled;
    m_smartGuideOptions.enabled = enabled;
    writeAppSetting(QStringLiteral("smartGuide/enabled"), enabled);
    if (!enabled)
        m_activeGuides.clear();
    update();
    emit stateChanged();
}

void CanvasWidget::setCursorStyle(int style) {
    style = std::clamp(style, 0, kPointerCount - 1);
    if (m_cursorStyle == style)
        return;
    m_cursorStyle = style;
    writeAppSetting(QStringLiteral("ink/cursorStyle"), style);
    updateCursorShape();
    emit stateChanged();
}

void CanvasWidget::setCursorSize(int size) {
    size = std::clamp(size, 0, 2);
    if (m_cursorSize == size)
        return;
    m_cursorSize = size;
    writeAppSetting(QStringLiteral("ink/cursorSize"), size);
    updateCursorShape();
    emit stateChanged();
}

void CanvasWidget::setShadeOpacity(double opacity, bool live) {
    if (!isFinite(opacity))
        return;
    const double clamped = std::clamp(opacity, 0.05, 1.0);
    if (std::abs(m_shadeOpacity - clamped) < 1e-6 && !m_styleBefore)
        return;
    m_shadeOpacity = clamped;
    if (!live)
        writeAppSetting(QStringLiteral("fill/opacity"), clamped);
    if (!m_lastFillId.isEmpty() && findShapeById(m_lastFillId)) {
        recordStyleStep(live); // antes de tomarla para editar: si no, el paso de deshacer cambiaría con ella
        findShapeById(m_lastFillId)->opacity = clamped;
        invalidateStaticCache();
        if (!live)
            saveAutosave();
    }
    announceStyle(live);
}

void CanvasWidget::setPenTip(int tip) {
    tip = sanitizeUiPenTip(tip);
    m_penTip = tip;
    if (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint) {
        m_tool = ToolType::Pen;
        m_lastWriteTool = ToolType::Pen;
    }
    restoreInkOwner();
    syncActiveToolFromBank();
    writeAppSetting(QStringLiteral("ink/penTip"), tip);
    emit stateChanged();
}

void CanvasWidget::setHighlighterTip(int tip) {
    tip = std::clamp(tip, 0, 2);
    if (m_highlighterTip == tip)
        return;
    m_highlighterTip = tip;
    writeAppSetting(QStringLiteral("ink/highlighterTip"), tip);
    emit stateChanged();
}

void CanvasWidget::setSwapPenButtons(bool swapped) {
    if (m_swapPenButtons == swapped)
        return;
    m_swapPenButtons = swapped;
    writeAppSetting(QStringLiteral("tablet/swapPenButtons"), swapped);
    emit stateChanged();
}

void CanvasWidget::setLassoRectMode(bool rectMode) {
    if (m_lassoRectMode == rectMode)
        return;
    m_lassoRectMode = rectMode;
    writeAppSetting(QStringLiteral("lasso/rectMode"), rectMode);
    emit stateChanged();
}

void CanvasWidget::setLassoTargetFilter(const LassoTargetFilter& filter) {
    if (m_lassoFilter == filter)
        return;
    m_lassoFilter = filter;
    writeAppSetting(QStringLiteral("lasso/grabInk"), filter.ink);
    writeAppSetting(QStringLiteral("lasso/grabHighlighter"), filter.highlighter);
    writeAppSetting(QStringLiteral("lasso/grabShapes"), filter.shapes);
    writeAppSetting(QStringLiteral("lasso/grabImages"), filter.images);
    emit stateChanged();
}

void CanvasWidget::setEraserMode(EraserMode mode) {
    if (m_eraserMode == mode)
        return;
    m_eraserMode = mode;
    writeAppSetting(QStringLiteral("eraser/mode"), int(mode));
    emit stateChanged();
}

void CanvasWidget::setEraserSize(double size) {
    if (!isFinite(size))
        return;
    const double clamped = std::clamp(size, 1.0, 500.0);
    m_eraserSize = clamped;
    const int slot = std::clamp(m_eraserBank.activeSlot, 0, 2);
    m_eraserBank.widths[size_t(slot)] = clamped;
    saveToolBank(BankKey::Eraser);
    update();
    emit stateChanged();
}

void CanvasWidget::setEraserPreserveShapes(bool preserve) {
    if (m_eraserPreserveShapes == preserve)
        return;
    m_eraserPreserveShapes = preserve;
    if (!m_eraserOnlyHighlight)
        m_eraserTargets.shapes = !preserve;
    writeAppSetting(QStringLiteral("ink/eraserPreserveShapes"), preserve);
    writeAppSetting(QStringLiteral("eraser/targetShapes"), m_eraserTargets.shapes);
    emit stateChanged();
}

void CanvasWidget::setEraserOnlyHighlight(bool onlyHighlight) {
    if (m_eraserOnlyHighlight == onlyHighlight)
        return;
    m_eraserOnlyHighlight = onlyHighlight;
    if (onlyHighlight) {
        m_eraserTargets = {false, true, false};
    } else {
        m_eraserTargets = {true, true, !m_eraserPreserveShapes};
    }
    writeAppSetting(QStringLiteral("ink/eraserOnlyHighlight"), onlyHighlight);
    writeAppSetting(QStringLiteral("eraser/targetInk"), m_eraserTargets.ink);
    writeAppSetting(QStringLiteral("eraser/targetHighlighter"), m_eraserTargets.highlighter);
    writeAppSetting(QStringLiteral("eraser/targetShapes"), m_eraserTargets.shapes);
    emit stateChanged();
}

void CanvasWidget::setEraserTargets(const EraserTargets& targets) {
    if (m_eraserTargets == targets) {
        return;
    }
    m_eraserTargets = targets;
    m_eraserOnlyHighlight = !targets.ink && targets.highlighter && !targets.shapes;
    m_eraserPreserveShapes = !targets.shapes;
    writeAppSetting(QStringLiteral("eraser/targetImages"), targets.images);
    writeAppSetting(QStringLiteral("eraser/targetInk"), targets.ink);
    writeAppSetting(QStringLiteral("eraser/targetHighlighter"), targets.highlighter);
    writeAppSetting(QStringLiteral("eraser/targetShapes"), targets.shapes);
    writeAppSetting(QStringLiteral("ink/eraserOnlyHighlight"), m_eraserOnlyHighlight);
    writeAppSetting(QStringLiteral("ink/eraserPreserveShapes"), m_eraserPreserveShapes);
    emit stateChanged();
}

void CanvasWidget::setInkColor(const QColor& color) {
    if (!color.isValid())
        return;
    clearPenCursor();
    m_color = color;
    const BankKey key = bankKeyForTool(m_tool == ToolType::Eraser ? m_lastWriteTool : m_tool);
    if (key != BankKey::Eraser) {
        auto& bank = bankForKey(key);
        const bool dark = isCurrentSheetDark();
        for (int i = 0; i < bank.palette.size(); ++i) {
            const QColor candidate = (key == BankKey::Pen)
                ? resolveAdaptableInkColor(bank.palette.at(i), dark)
                : bank.palette.at(i);
            if (candidate == color || bank.palette.at(i) == color) {
                bank.activeColorIndex = i;
                keepActiveColorInBar(bank);
                saveToolBank(key);
                break;
            }
        }
        if (key == BankKey::Laser)
            m_laserColor = color;
    }
    // Cambio de color en 1 clic si hay editor de texto inline abierto
    if (m_textEditor) {
        m_textEditor->draft.color = color;
        m_textEditor->applyTextStyle(m_doc.viewport().zoom, color);
        emit stateChanged();
        return;
    }
    // Cambio de color en 1 clic si hay objetos seleccionados (estilo Xournal++ / PDF Annotator)
    if (m_mode == InteractionMode::None && !m_polylineActive && hasSelection()) {
        const uint64_t revBefore = m_doc.revision();
        SelectionStyle edits;
        edits.color = color;
        setSelectionStyle(edits);
        updateCursorShape();
        if (m_doc.revision() == revBefore)
            emit stateChanged();
        return;
    }
    updateCursorShape();
    emit stateChanged();
}

void CanvasWidget::setStrokeSize(double size) {
    if (!isFinite(size))
        return;
    const double width = std::clamp(size, 0.1, 200.0);
    clearPenCursor();
    m_size = width;
    const BankKey key = bankKeyForTool(m_tool);
    if (key == BankKey::Pen || key == BankKey::Highlighter) {
        auto& bank = bankForKey(key);
        const int slot = std::clamp(bank.activeSlot, 0, 2);
        bank.widths[size_t(slot)] = width;
        saveToolBank(key);
    }
    if (m_mode == InteractionMode::None && !m_polylineActive && hasSelection()) {
        const uint64_t revBefore = m_doc.revision();
        SelectionStyle edits;
        edits.width = width;
        setSelectionStyle(edits);
        if (m_doc.revision() == revBefore)
            emit stateChanged();
        return;
    }
    emit stateChanged();
}

void CanvasWidget::setLinePattern(LinePattern pattern) {
    if (m_linePattern == pattern)
        return;
    m_linePattern = pattern;
    emit stateChanged();
}

void CanvasWidget::setLineEnding(LineEnding ending) {
    if (m_lineEnding == ending)
        return;
    m_lineEnding = ending;
    emit stateChanged();
}

void CanvasWidget::setPressureSensitivity(double sensitivity) {
    if (!isFinite(sensitivity))
        return;
    const double clamped = std::clamp(sensitivity, 0.0, 1.0);
    if (std::abs(m_pressureSensitivity - clamped) < 1e-6)
        return;
    m_pressureSensitivity = clamped;
    writeAppSetting(QStringLiteral("ink/pressureSensitivity"), clamped);
    emit stateChanged();
}

void CanvasWidget::setPressureProfile(PressureProfile profile) {
    if (int(profile) < int(PressureProfile::Light) || int(profile) > int(PressureProfile::Firm))
        return; // Custom solo entra por setPressureCurve (necesita su curva)
    if (m_pressureProfile == profile)
        return;
    m_pressureProfile = profile;
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::setPressureCurve(const PressureCurve& curve) {
    if (!curve.isValid())
        return;
    if (m_pressureProfile == PressureProfile::Custom && m_pressureCurve == curve)
        return;
    m_pressureProfile = PressureProfile::Custom;
    m_pressureCurve = curve;
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::setStabilizer(double strength) {
    if (!isFinite(strength))
        return;
    const double clamped = std::clamp(strength, 0.0, 1.0);
    if (std::abs(m_stabilizer - clamped) < 1e-6)
        return;
    m_stabilizer = clamped;
    writeAppSetting(QStringLiteral("ink/stabilizer"), clamped);
    saveToolBank(BankKey::Pen);
    emit stateChanged();
}

void CanvasWidget::setRefineStrokeOnRelease(bool enabled) {
    if (m_refineStrokeOnRelease == enabled)
        return;
    m_refineStrokeOnRelease = enabled;
    writeAppSetting(QStringLiteral("ink/refineStrokeOnRelease"), enabled);
    emit stateChanged();
}

void CanvasWidget::setDownstrokeContrast(bool enabled) {
    if (m_downstrokeContrast == enabled)
        return;
    m_downstrokeContrast = enabled;
    writeAppSetting(QStringLiteral("ink/downstrokeContrast"), enabled);
    emit stateChanged();
}

void CanvasWidget::setHighlighterOpacity(double opacity) {
    if (!isFinite(opacity))
        return;
    const double clamped = std::clamp(opacity, 0.15, 0.90);
    if (std::abs(m_highlighterOpacity - clamped) < 1e-6)
        return;
    m_highlighterOpacity = clamped;
    writeAppSetting(QStringLiteral("ink/highlighterOpacity"), clamped);
    emit stateChanged();
}

void CanvasWidget::setLaserMode(LaserMode mode) {
    if (m_laserMode == mode)
        return;
    m_laserMode = mode;
    m_laserLines.clear();
    m_laserTimer->stop();
    updateLaserDirtyRect();
    writeAppSetting(QStringLiteral("laser/mode"), int(mode));
    emit stateChanged();
}

void CanvasWidget::setLaserDurationMs(int ms) {
    const int sanitized = sanitizeLaserDuration(ms);
    if (m_laserDurationMs == sanitized)
        return;
    m_laserDurationMs = sanitized;
    writeAppSetting(QStringLiteral("laser/durationMs"), sanitized);
    emit stateChanged();
}

void CanvasWidget::setLaserColor(const QColor& color) {
    if (!color.isValid())
        return;
    m_laserColor = color;
    for (int i = 0; i < m_laserBank.palette.size(); ++i) {
        if (m_laserBank.palette.at(i) == color) {
            m_laserBank.activeColorIndex = i;
            saveToolBank(BankKey::Laser);
            break;
        }
    }
    if (m_tool == ToolType::Laser)
        m_color = color;
    updateLaserDirtyRect();
    emit stateChanged();
}

void CanvasWidget::setAutoShapeOptions(const AutoShapeOptions& opts) {
    m_autoShapeOptions = opts;
    auto settings = appSettings();
    settings->setValue(QStringLiteral("autoShape/line"), opts.line);
    settings->setValue(QStringLiteral("autoShape/curve"), opts.curve);
    settings->setValue(QStringLiteral("autoShape/circle"), opts.circle);
    settings->setValue(QStringLiteral("autoShape/triangle"), opts.triangle);
    settings->setValue(QStringLiteral("autoShape/rectangle"), opts.rectangle);
    settings->setValue(QStringLiteral("autoShape/quadrilateral"), opts.quadrilateral);
    settings->setValue(QStringLiteral("autoShape/radical"), opts.radical);
    settings->setValue(QStringLiteral("autoShape/rightAngleL"), opts.rightAngleL);
    emit stateChanged();
}

void CanvasWidget::setHoldToShapeDelayMs(int ms) {
    const int clamped = std::clamp(ms, 150, 1000);
    if (m_holdToShapeDelayMs == clamped)
        return;
    m_holdToShapeDelayMs = clamped;
    m_holdTimer->setInterval(clamped);
    writeAppSetting(QStringLiteral("autoShape/holdDelayMs"), clamped);
    emit stateChanged();
}

void CanvasWidget::setGeometryGestureOptions(const GeometryGestureOptions& opts) {
    m_gestureOptions = opts;
    auto settings = appSettings();
    settings->setValue(QStringLiteral("gesture/angleArc"), opts.angleArc);
    settings->setValue(QStringLiteral("gesture/rightAngle"), opts.rightAngle);
    settings->setValue(QStringLiteral("gesture/freehandArrow"), opts.freehandArrow);
    settings->setValue(QStringLiteral("gesture/attachArrowhead"), opts.attachArrowhead);
    settings->setValue(QStringLiteral("gesture/dividerDot"), opts.dividerDot);
    settings->setValue(QStringLiteral("gesture/edgeMarks"), opts.edgeMarks);
    settings->setValue(QStringLiteral("gesture/holdEdgeMenu"), opts.holdEdgeMenu);
    emit stateChanged();
}

void CanvasWidget::setSmartGuideOptions(const SmartGuideOptions& opts) {
    m_smartGuideOptions = opts;
    m_smartGuidesEnabled = opts.enabled;
    auto settings = appSettings();
    settings->setValue(QStringLiteral("smartGuide/enabled"), opts.enabled);
    settings->setValue(QStringLiteral("smartGuide/snapKeyPoints"), opts.snapKeyPoints);
    settings->setValue(QStringLiteral("smartGuide/orthoPerpGuides"), opts.orthoPerpGuides);
    settings->setValue(QStringLiteral("smartGuide/alignXY"), opts.alignXY);
    settings->setValue(QStringLiteral("smartGuide/restOnShapes"), opts.restOnShapes);
    settings->setValue(QStringLiteral("smartGuide/restStrength"), opts.restStrength);
    if (!opts.enabled)
        m_activeGuides.clear();
    update();
    emit stateChanged();
}

void CanvasWidget::setTipPredictionEnabled(bool enabled) {
    if (m_tipPredictionEnabled == enabled)
        return;
    m_tipPredictionEnabled = enabled;
    writeAppSetting(QStringLiteral("ink/tipPrediction"), enabled);
    emit stateChanged();
}

void CanvasWidget::setFountainFlickEnabled(bool enabled) {
    if (m_fountainFlickEnabled == enabled)
        return;
    m_fountainFlickEnabled = enabled;
    writeAppSetting(QStringLiteral("ink/fountainFlick"), enabled);
    emit stateChanged();
}

void CanvasWidget::setSmartCalcEnabled(bool enabled) {
    if (m_smartCalcEnabled == enabled)
        return;
    m_smartCalcEnabled = enabled;
    writeAppSetting(QStringLiteral("ink/smartCalc"), enabled);
    emit stateChanged();
}

void CanvasWidget::setFormulaAutoEnabled(bool enabled) {
    if (m_formulaAutoEnabled == enabled)
        return;
    m_formulaAutoEnabled = enabled;
    writeAppSetting(QStringLiteral("ink/formulaAuto"), enabled);
    if (enabled) {
        if (m_hwConfig.autoEnabled) {
            m_hwConfig.autoEnabled = false;
            clearPendingHandwriting();
            writeAppSetting(QStringLiteral("handwriting/autoEnabled"), false);
        }
        auto& ocr = MathOcrEngine::instance();
        QString err;
        if (ocr.isRuntimeAvailable(&err) && !ocr.isModelReady()) {
            auto& downloader = OcrModelDownloader::instance();
            if (!downloader.isDownloading(OcrModelPack::Math))
                downloader.ensureModelDownloaded(OcrModelPack::Math);
        }
    } else {
        clearPendingFormula();
    }
    emit stateChanged();
}

void CanvasWidget::setHandwritingConfig(const HandwritingBeautifyConfig& config) {
    HandwritingBeautifyConfig sanitized = config;
    sanitized.fontIndex = std::clamp(sanitized.fontIndex, 0, 11);
    sanitized.uniformFontSize = std::clamp(sanitized.uniformFontSize, 12.0, 72.0);
    sanitized.uniformLineHeight = std::clamp(sanitized.uniformLineHeight, 0.95, 2.0);
    if (m_hwConfig == sanitized)
        return;
    m_hwConfig = sanitized;
    if (m_hwConfig.autoEnabled && m_formulaAutoEnabled) {
        m_formulaAutoEnabled = false;
        clearPendingFormula();
        writeAppSetting(QStringLiteral("ink/formulaAuto"), false);
    }
    if (!m_hwConfig.autoEnabled)
        clearPendingHandwriting();
    writeAppSetting(QStringLiteral("handwriting/autoEnabled"), m_hwConfig.autoEnabled);
    writeAppSetting(QStringLiteral("handwriting/mode"), int(m_hwConfig.mode));
    writeAppSetting(QStringLiteral("handwriting/fontIndex"), m_hwConfig.fontIndex);
    writeAppSetting(QStringLiteral("handwriting/followWriting"), m_hwConfig.followWriting);
    writeAppSetting(QStringLiteral("handwriting/uniformFontSize"), m_hwConfig.uniformFontSize);
    writeAppSetting(QStringLiteral("handwriting/uniformLineHeight"), m_hwConfig.uniformLineHeight);
    writeAppSetting(QStringLiteral("handwriting/snapToPaperLines"), m_hwConfig.snapToPaperLines);
    emit stateChanged();
}

double CanvasWidget::currentPaperLineStepWorld() const {
    const BackgroundTemplate tpl = m_doc.currentTemplate();
    if (tpl != BackgroundTemplate::Ruled && tpl != BackgroundTemplate::Grid
        && tpl != BackgroundTemplate::Cornell && tpl != BackgroundTemplate::School) {
        return 0.0;
    }
    return std::clamp(32.0 * m_doc.templateScale(), 12.0, 96.0);
}

void CanvasWidget::touchOcrIdleTimer() {
    if (m_ocrIdleUnloadTimer)
        m_ocrIdleUnloadTimer->start();
}

void CanvasWidget::setHighlighterDrawBehindInk(bool behind) {
    if (m_hlDrawBehindInk == behind)
        return;
    m_hlDrawBehindInk = behind;
    writeAppSetting(QStringLiteral("highlighter/drawBehindInk"), behind);
    m_hlBackground = QImage();
    m_hlInk = QImage();
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::setHighlighterStraightenOnRelease(bool straighten) {
    if (m_hlStraightenOnRelease == straighten)
        return;
    m_hlStraightenOnRelease = straighten;
    writeAppSetting(QStringLiteral("highlighter/straightenOnRelease"), straighten);
    emit stateChanged();
}

void CanvasWidget::setHighlighterRoundTip(bool roundTip) {
    if (m_hlRoundTip == roundTip)
        return;
    m_hlRoundTip = roundTip;
    writeAppSetting(QStringLiteral("highlighter/roundTip"), roundTip);
    emit stateChanged();
}

void CanvasWidget::setHighlighterSnapToText(bool snap) {
    if (m_highlighterSnapToText == snap)
        return;
    m_highlighterSnapToText = snap;
    writeAppSetting(QStringLiteral("ink/highlighterSnapToText"), snap);
    emit stateChanged();
}

void CanvasWidget::setShowAutoMeasurements(bool show) {
    if (m_showAutoMeasurements == show)
        return;
    m_showAutoMeasurements = show;
    writeAppSetting(QStringLiteral("ink/showAutoMeasurements"), show);
    update();
    emit stateChanged();
}

void CanvasWidget::setContactFilterLevel(int level) {
    m_contactFilterLevel = std::clamp(level, 0, 2);
    setCachedContactFilterLevel(m_contactFilterLevel);
    writeAppSetting(QStringLiteral("tablet/contactFilter"), m_contactFilterLevel);
}

void CanvasWidget::setPalmRejectionEnabled(bool enabled) {
    if (m_palmRejectionEnabled == enabled)
        return;
    m_palmRejectionEnabled = enabled;
    writeAppSetting(QStringLiteral("tablet/palmRejection"), enabled);
    emit stateChanged();
}

void CanvasWidget::setPresentationMode(bool enabled) {
    if (m_presentationMode == enabled)
        return;
    m_presentationMode = enabled;
    if (enabled)
        clearSelection();
    else if (!m_tabletPointerVisible)
        clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

void CanvasWidget::setTabletPointerVisible(bool visible) {
    if (m_tabletPointerVisible == visible)
        return;
    m_tabletPointerVisible = visible;
    writeAppSetting(QStringLiteral("tablet/showPointer"), visible);
    if (!visible && !m_presentationMode)
        clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

void CanvasWidget::setDesktopPointerVisible(bool visible) {
    if (m_desktopPointerVisible == visible)
        return;
    m_desktopPointerVisible = visible;
    writeAppSetting(QStringLiteral("cursor/customEnabled"), visible);
    updateCursorShape();
    emit stateChanged();
}

void CanvasWidget::setStreamMode(bool enabled) {
    if (m_streamMode == enabled)
        return;
    m_streamMode = enabled;
    writeAppSetting(QStringLiteral("render/streamMode"), enabled);
    if (qgetenv("FINILY_INK_PACING").isEmpty())
        m_inkFramePacing = tabletUi() || m_streamMode;
    if (m_laserTimer)
        m_laserTimer->setInterval(m_streamMode ? 33 : 16);
    m_animatedSyncRev = 0;
    m_animatedSyncPage = -1;
    syncAnimatedImagePlayers();
#ifdef Q_OS_ANDROID
    if (const QJniObject ctx = QNativeInterface::QAndroidApplication::context(); ctx.isValid())
        ctx.callMethod<void>("setStreamRefreshCap", "(Z)V", jboolean(enabled));
#endif
    emit stateChanged();
    update();
}

void CanvasWidget::setStylusOnlyNavigation(bool enabled) {
    if (m_stylusOnlyNavigation == enabled)
        return;
    m_stylusOnlyNavigation = enabled;
    writeAppSetting(QStringLiteral("tablet/stylusOnly"), enabled);
    emit stateChanged();
}

void CanvasWidget::setStylusLowerAction(TabletAction action) {
    if (m_stylusLowerAction == action)
        return;
    m_stylusLowerAction = action;
    writeAppSetting(QStringLiteral("tablet/lowerAction"), int(action));
    emit stateChanged();
}

void CanvasWidget::setStylusUpperAction(TabletAction action) {
    if (m_stylusUpperAction == action)
        return;
    m_stylusUpperAction = action;
    writeAppSetting(QStringLiteral("tablet/upperAction"), int(action));
    emit stateChanged();
}

void CanvasWidget::setStylusEraserTipEnabled(bool enabled) {
    if (m_stylusEraserTipEnabled == enabled)
        return;
    m_stylusEraserTipEnabled = enabled;
    writeAppSetting(QStringLiteral("tablet/eraserTipEnabled"), enabled);
    emit stateChanged();
}

void CanvasWidget::setUiDarkMode(bool dark) {
    if (m_uiDarkMode == dark)
        return;
    m_uiDarkMode = dark;
    invalidateStaticCache();
    update();
}

void CanvasWidget::setThemeId(ThemeId id) {
    clearPenCursor();
    const bool hadBackdrop = m_doc.currentPage().backdrop.has_value();
    if (hadBackdrop)
        pushPageHistory();
    m_doc.setThemeId(id);
    // Si la página actual tenía un fondo fijo (p. ej. hoja de apuntes blanca), limpiar para aplicar el nuevo color.
    if (hadBackdrop)
        m_doc.currentPage().backdrop.reset();
    refreshActiveColorFromTheme();
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
}

void CanvasWidget::setCustomBackground(const QColor& color) {
    const QColor normalized = color.isValid() ? color : QColor();
    const bool hadBackdrop = m_doc.currentPage().backdrop.has_value();
    if (m_doc.customBackground() == normalized && !hadBackdrop)
        return;
    clearPenCursor();
    if (hadBackdrop)
        pushPageHistory();
    m_doc.setCustomBackground(normalized);
    if (hadBackdrop)
        m_doc.currentPage().backdrop.reset();
    refreshActiveColorFromTheme();
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
}

void CanvasWidget::setBackgroundTemplate(BackgroundTemplate tpl) {
    if (tpl == m_doc.currentTemplate())
        return;
    const bool pageLevel = m_doc.page(m_doc.currentPageIndex()).background.has_value();
    if (pageLevel && !preparePageChange())
        return;
    if (!m_doc.setBackgroundTemplate(tpl))
        return;
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
}

void CanvasWidget::setTemplateScale(double scale) {
    const double clamped = clampTemplateScale(scale);
    if (std::abs(m_doc.templateScale() - clamped) < 1e-4)
        return;
    m_doc.setTemplateScale(clamped);
    writeAppSetting(QStringLiteral("ink/templateScale"), clamped);
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
}

QRectF CanvasWidget::activeFiniteSheetRect() const {
    for (const auto& item : m_doc.images())
        if (item.isPdfPage && !item.rect.isEmpty())
            return item.rect;
    return sheetRectForPageFormat(m_doc.pageFormat());
}

bool CanvasWidget::matchesLastFit(const Viewport& vp) const {
    return m_hasLastFit && std::abs(m_lastFitVp.x - vp.x) < 1.0 && std::abs(m_lastFitVp.y - vp.y) < 1.0
        && std::abs(m_lastFitVp.zoom - vp.zoom) < 0.005;
}

void CanvasWidget::rememberFit() {
    m_lastFitVp = m_doc.viewport();
    m_hasLastFit = true;
}

void CanvasWidget::setBarMargins(double top, double bottom) {
    SheetMargins& margins = tabletSheetMargins();
    if (margins.top == top && margins.bottom == bottom)
        return;
    const QRectF sheet = activeFiniteSheetRect();
    Viewport& vp = m_doc.viewport();
    // Al girar, las barras suelen cambiar de alto después del resize. Su ajuste
    // no debe confundirse con un desplazamiento manual en el próximo giro.
    const bool wasFitted = matchesLastFit(vp);
    // Con la hoja arriba del todo, sigue pegada a la barra.
    const bool atTop = !sheet.isEmpty() && vp.y + sheet.top() * vp.zoom >= margins.top - 1.0;
    margins.top = top;
    margins.bottom = bottom;
    if (sheet.isEmpty())
        return;
    if (atTop)
        vp.y = top - sheet.top() * vp.zoom;
    clampFiniteViewport();
    if (wasFitted)
        rememberFit();
    invalidateStaticCache();
    update();
}

// En la tableta una hoja se aleja hasta verse entera y ahí se para; en PC deja un pequeño aire alrededor.
// La pizarra infinita sigue pudiendo alejarse hasta el 20 %.
double CanvasWidget::minZoom() const {
    constexpr double kFarthest = 0.2;
    const QRectF sheet = activeFiniteSheetRect();
    if (sheet.isEmpty() || width() <= 0 || height() <= 0)
        return kFarthest;
    const auto [side, top, bottom] = sheetMargins();
    const double whole = std::min((width() - side * 2.0) / sheet.width(), (height() - top - bottom) / sheet.height());
    if (tabletUi()) {
        // Nunca más cerca de lo que ya la deja «Ajustar».
        return std::clamp(std::min(whole, wholeViewport().zoom), kFarthest, 20.0);
    }
    // Se aleja hasta ver la hoja entera con un poco de aire; más lejos quedaba como una estampilla.
    return std::clamp(whole * 0.9, kFarthest, 1.0);
}

void CanvasWidget::clampFiniteViewport() {
    if (width() <= 0 || height() <= 0)
        return;
    const QRectF sheet = activeFiniteSheetRect();
    if (sheet.isEmpty())
        return;

    Viewport& vp = m_doc.viewport();
    const auto [marginX, marginTop, marginBottom] = sheetMargins();
    constexpr double centerShiftY = kEditorCenterShiftY;
    vp.zoom = std::clamp(vp.zoom, minZoom(), 20.0);

    const double sheetW = sheet.width() * vp.zoom;
    const double sheetH = sheet.height() * vp.zoom;

    if (sheetW <= width() - marginX * 2.0 + 0.5) {
        vp.x = width() / 2.0 - sheet.center().x() * vp.zoom;
    } else {
        const double maxX = marginX - sheet.left() * vp.zoom;
        const double minX = (width() - marginX) - sheet.right() * vp.zoom;
        vp.x = std::clamp(vp.x, std::min(minX, maxX), std::max(minX, maxX));
    }

    if (sheetH <= height() - (marginTop + marginBottom)) {
        // En la tableta, en medio de lo que dejan libre las barras.
        const double middle = tabletUi() ? (marginTop + height() - marginBottom) / 2.0 : height() / 2.0 + centerShiftY;
        vp.y = middle - sheet.center().y() * vp.zoom;
    } else {
        const double maxY = marginTop - sheet.top() * vp.zoom;
        const double minY = (height() - marginBottom) - sheet.bottom() * vp.zoom;
        vp.y = std::clamp(vp.y, std::min(minY, maxY), std::max(minY, maxY));
    }
}

void CanvasWidget::applyPaperStyle(const QColor& color, BackgroundTemplate tpl, double templateScale,
                                   PageFormat format, bool currentPageOnly) {
    if (!preparePageChange())
        return;
    clearPenCursor();
    if (currentPageOnly) {
        m_doc.setCurrentPageStyle(color.isValid() ? color : effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()).background, tpl);
    } else {
        m_doc.clearPageStyleOverrides();
        if (color.isValid())
            m_doc.setCustomBackground(color);
        m_doc.setBackgroundTemplate(tpl);
    }
    const double clampedScale = clampTemplateScale(templateScale);
    if (std::abs(m_doc.templateScale() - clampedScale) >= 1e-4) {
        m_doc.setTemplateScale(clampedScale);
        writeAppSetting(QStringLiteral("ink/templateScale"), clampedScale);
    }
    bool formatChanged = false;
    if (isValidPageFormat(int(format)) && m_doc.pageFormat() != format) {
        m_doc.setPageFormat(format);
        formatChanged = true;
        m_zoomAnimation->stop();
        if (format != PageFormat::Infinite) {
            m_doc.viewport() = fittedSheetViewport(format, size());
            clampFiniteViewport();
        }
    }
    refreshActiveColorFromTheme();
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
    if (formatChanged)
        emit viewportChanged(m_doc.viewport().zoom);
}

void CanvasWidget::setPageFormat(PageFormat format) {
    if (!isValidPageFormat(int(format)))
        return;
    if (m_doc.pageFormat() == format)
        return;
    m_doc.setPageFormat(format);
    m_zoomAnimation->stop();
    clearPenCursor();
    if (format != PageFormat::Infinite) {
        m_doc.viewport() = fittedSheetViewport(format, size());
        clampFiniteViewport();
    }
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
    emit viewportChanged(m_doc.viewport().zoom);
}

QPointF CanvasWidget::screenToWorld(const QPointF& p) const {
    const Viewport& vp = m_doc.viewport();
    return {(p.x() - vp.x) / vp.zoom, (p.y() - vp.y) / vp.zoom};
}

QPointF CanvasWidget::worldToScreen(const QPointF& world) const {
    const Viewport& vp = m_doc.viewport();
    return {world.x() * vp.zoom + vp.x, world.y() * vp.zoom + vp.y};
}

QRectF CanvasWidget::currentSheetWorldRect() const {
    const QRectF finite = activeFiniteSheetRect();
    if (!finite.isEmpty())
        return finite;
    return QRectF(screenToWorld(QPointF(0.0, 0.0)), screenToWorld(QPointF(double(width()), double(height()))));
}

bool CanvasWidget::isMovingContent() const {
    switch (m_mode) {
    case InteractionMode::None:
    case InteractionMode::Draw:
    case InteractionMode::ShapeCreate:
    case InteractionMode::LassoDraw:
    case InteractionMode::LaserTrail:
    case InteractionMode::Pan:
    case InteractionMode::StepPick:
    case InteractionMode::ZoomMark:
    case InteractionMode::ZoomDrag:
        return false;
    default:
        return true;
    }
}

void CanvasWidget::setMagnifierWatching(bool on) {
    m_magnifierWatching = on;
}

void CanvasWidget::magnifierPress(const QPointF& worldPos, double pressure, double tiltX, double tiltY, quint64 ts,
                                  bool isHardwarePen, bool isEraserTip, Qt::MouseButton button, Qt::KeyboardModifiers mods) {
    m_inputEventTs = ts;
    beginInput(worldToScreen(worldPos), pressure, tiltX, tiltY, isHardwarePen, isEraserTip, button, mods);
    if (m_magnifierWatching || m_audienceWatching)
        emit contentRepainted();
}

void CanvasWidget::magnifierMove(const QPointF& worldPos, double pressure, double tiltX, double tiltY, quint64 ts,
                                 bool isHardwarePen, bool isEraserTip, Qt::KeyboardModifiers mods) {
    m_inputEventTs = ts;
    moveInput(worldToScreen(worldPos), pressure, tiltX, tiltY, isHardwarePen, isEraserTip, mods);
}

void CanvasWidget::magnifierRelease(const QPointF& worldPos, Qt::KeyboardModifiers mods) {
    endInput(worldToScreen(worldPos), mods);
    if (m_magnifierWatching || m_audienceWatching)
        emit contentRepainted();
}

void CanvasWidget::beginPinch() {
    if (m_pinching || m_mode != InteractionMode::None)
        return;
    if (m_textEditor)
        finishTextEditor(true);
    m_zoomAnimation->stop();
    m_viewportSettleTimer->stop();
    if (m_pullBack)
        m_pullBack->stop();
    m_pull = m_pullShown = {};
    clearPenCursor();
    // La caché compuesta ya contiene los resaltados terminados.
    m_hlBackground = {};
    m_hlInk = {};
    seedOverview();
    m_pinchBlocked = false;
    m_pinching = m_zooming = true;
}

void CanvasWidget::pinchViewport(double factor, const QPointF& panDelta, const QPointF& anchor) {
    if (!m_pinching || !isFinite(factor) || factor <= 0.0 || (factor == 1.0 && panDelta.isNull()))
        return;
    // El punto bajo el centro anterior debe acabar bajo el centro actual.
    const QPointF world = screenToWorld(anchor - panDelta);
    Viewport& vp = m_doc.viewport();
    if (!m_zoomLocked)
        vp.zoom = std::clamp(vp.zoom * factor, minZoom(), 20.0);
    else if (factor != 1.0)
        m_pinchBlocked = true;
    vp.x = anchor.x() - world.x() * vp.zoom;
    vp.y = anchor.y() - world.y() * vp.zoom;
    clampFiniteViewport();
    requestInkUpdate(rect());
}

void CanvasWidget::endPinch() {
    if (!m_pinching)
        return;
    m_pinching = false;
    cancelPendingInkPacing();
    // Suele venir otro pellizco detrás: la vista de lejos aún vale si nada cambió.
    Overview overview = hasSelection() ? Overview{} : std::move(m_overview);
    invalidateStaticCache();
    m_overview = std::move(overview);
    // La cápsula, el porcentaje y la lupa se sincronizan una vez al soltar.
    emit viewportChanged(m_doc.viewport().zoom);
    if (m_pinchBlocked)
        emit zoomBlocked();
}

void CanvasWidget::zoomByFactor(double factor, const QPointF& anchor) {
    if (!isFinite(factor) || factor <= 0.0)
        return;
    if (m_zoomLocked) {
        emit zoomBlocked();
        return;
    }
    m_zoomAnimation->stop();
    clearPenCursor();
    const auto world = screenToWorld(anchor);
    Viewport& vp = m_doc.viewport();
    vp.zoom = std::clamp(vp.zoom * factor, minZoom(), 20.0);
    vp.x = anchor.x() - world.x() * vp.zoom;
    vp.y = anchor.y() - world.y() * vp.zoom;
    clampFiniteViewport();
    showZoomed();
    emit viewportChanged(vp.zoom);
}

void CanvasWidget::showZoomed() {
    if (m_pinching) {
        requestInkUpdate(rect());
        return;
    }
    if (!tabletUi() && !m_streamMode) { // el PC dibuja nítido cada paso salvo en modo transmisión
        m_viewportSettleTimer->stop();
        invalidateStaticCache();
        return;
    }
    m_zooming = true;
    m_viewportSettleTimer->start(m_streamMode ? 150 : 90);
    requestInkUpdate(rect());
}

void CanvasWidget::animateViewport(const Viewport& target) {
    clearPenCursor();
    m_zoomAnimation->stop();
    m_zoomStart = m_doc.viewport();
    m_zoomTarget = target;
    m_travel.reset();
    m_zoomAnimation->setDuration(140);
    m_zoomAnimation->setEasingCurve(QEasingCurve::OutCubic);
    m_zoomAnimation->start();
}

void CanvasWidget::animateZoom(double factor) {
    if (m_zoomLocked) {
        emit zoomBlocked();
        return;
    }
    const QPointF anchor = rect().center();
    const Viewport base = m_zoomAnimation->state() == QAbstractAnimation::Running
        ? m_zoomTarget
        : m_doc.viewport();
    const QPointF world((anchor.x() - base.x) / base.zoom, (anchor.y() - base.y) / base.zoom);
    const double zoom = std::clamp(base.zoom * factor, minZoom(), 20.0);
    Viewport target{anchor.x() - world.x() * zoom, anchor.y() - world.y() * zoom, zoom};
    if (!activeFiniteSheetRect().isEmpty()) {
        m_doc.viewport() = target;
        clampFiniteViewport();
        target = m_doc.viewport();
        m_doc.viewport() = base;
    }
    animateViewport(target);
}

void CanvasWidget::setZoomLocked(bool locked) {
    if (m_zoomLocked == locked)
        return;
    m_zoomLocked = locked;
    emit zoomLockChanged(locked);
    emit stateChanged();
}

void CanvasWidget::zoomIn() {
    animateZoom(1.18);
}

void CanvasWidget::zoomOut() {
    animateZoom(1.0 / 1.18);
}

Viewport CanvasWidget::wholeViewport() const {
    const QSize avail = availableViewportSize();
    for (const auto& image : m_doc.images())
        if (image.isPdfPage && !image.rect.isEmpty())
            return fittedPdfViewport(image.rect, avail);
    // En una pizarra, todo lo dibujado; vacía, vuelve al principio.
    return m_doc.pageFormat() != PageFormat::Infinite ? fittedSheetViewport(m_doc.pageFormat(), avail)
                                                      : fittedContentViewport(m_doc.currentPage(), avail);
}

void CanvasWidget::resetViewport() {
    animateViewport(wholeViewport());
    saveAutosave();
}

bool CanvasWidget::isBoardPage() const {
    return m_doc.pageFormat() == PageFormat::Infinite && m_doc.currentPage().notesSheetRect.isEmpty()
        && std::none_of(m_doc.images().cbegin(), m_doc.images().cend(), [](const auto& i) { return i.isPdfPage; });
}

QRectF CanvasWidget::visibleWorldRect() const {
    const Viewport& vp = m_doc.viewport();
    return {-vp.x / vp.zoom, -vp.y / vp.zoom, width() / vp.zoom, height() / vp.zoom};
}

void CanvasWidget::fitDrawing(const QRectF& world) {
    const Viewport target = fittedContentViewport(m_doc.currentPage(), availableViewportSize(), world);
    if (isBoardPage() && target.zoom < m_doc.viewport().zoom)
        animateViewport(target);
}

void CanvasWidget::keepViewportCenterOnResize(const QSize& oldAvail, const QSize& newAvail) {
    Viewport& vp = m_doc.viewport();
    vp.x += (newAvail.width() - oldAvail.width()) / 2.0;
    vp.y += (newAvail.height() - oldAvail.height()) / 2.0;
}

void CanvasWidget::resizeEvent(QResizeEvent* event) {
    settlePageSwipe();
    QWidget::resizeEvent(event);
#if FINILY_HAS_GPU_CANVAS
    if (m_gpuSurface)
        m_gpuSurface->setGeometry(rect());
#endif
    m_zoomAnimation->stop();
    const auto& imgs = m_doc.images();
    const auto pdf = std::find_if(imgs.cbegin(), imgs.cend(), [](const auto& image) {
        return image.isPdfPage && !image.rect.isEmpty();
    });
    const QSize oldAvail(std::max(240, event->oldSize().width()), event->oldSize().height());
    const QSize curAvail = availableViewportSize();
    if (pdf != imgs.cend() && !size().isEmpty()) {
        const auto previous = fittedPdfViewport(pdf->rect, oldAvail);
        const Viewport& vp = m_doc.viewport();
        const bool wasFitted = (std::abs(previous.x - vp.x) < 1.0
            && std::abs(previous.y - vp.y) < 1.0
            && std::abs(previous.zoom - vp.zoom) < 0.005) || matchesLastFit(vp);
        if (!isInlineTextEditing() && (wasFitted || event->oldSize().isEmpty())) {
            m_doc.viewport() = fittedPdfViewport(pdf->rect, curAvail);
            clampFiniteViewport();
            rememberFit();
            emit viewportChanged(m_doc.viewport().zoom);
        } else if (!event->oldSize().isEmpty()) {
            // Zoom manual: se conserva el punto que estaba en el centro (al cerrar la vista
            // dividida la hoja no se queda pegada a la izquierda).
            keepViewportCenterOnResize(oldAvail, curAvail);
        }
    } else if (m_doc.pageFormat() != PageFormat::Infinite && !size().isEmpty()) {
        const auto previous = fittedSheetViewport(m_doc.pageFormat(), oldAvail);
        const Viewport& vp = m_doc.viewport();
        const bool wasFitted = (std::abs(previous.x - vp.x) < 1.0
            && std::abs(previous.y - vp.y) < 1.0
            && std::abs(previous.zoom - vp.zoom) < 0.005) || matchesLastFit(vp);
        const bool refit = !isInlineTextEditing() && (wasFitted || event->oldSize().isEmpty());
        if (refit)
            m_doc.viewport() = fittedSheetViewport(m_doc.pageFormat(), curAvail);
        else if (!event->oldSize().isEmpty())
            keepViewportCenterOnResize(oldAvail, curAvail);
        clampFiniteViewport();
        if (refit)
            rememberFit();
        emit viewportChanged(m_doc.viewport().zoom);
    }
    invalidateStaticCache();
}

bool CanvasWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == qApp && event) {
        if (event->type() == QEvent::TabletEnterProximity) {
            m_inTabletProximity = true;
        } else if (event->type() == QEvent::TabletLeaveProximity
                   || event->type() == QEvent::ApplicationDeactivate) {
            const bool isLeaveProximity = (event->type() == QEvent::TabletLeaveProximity);
            if (isLeaveProximity)
                m_inTabletProximity = false;
            m_tabletPendingPress = false;
            m_tabletPendingSamples.clear();
            const bool shouldEnd = isLeaveProximity
                ? ((m_tabletActive || m_tabletTipDown) && m_mode != InteractionMode::None)
                : (m_mode != InteractionMode::None);
            if (shouldEnd) {
                endInput(m_hasHoverScreenPos ? m_lastHoverScreenPos : QPointF(rect().center()),
                         Qt::NoModifier);
            }
            m_tabletTipDown = false;
            m_tabletActive = false;
            m_holdEraseUpper = false;
            m_holdEraseLower = false;
            m_lastTabletButtons = Qt::NoButton;
            clearPenCursor();
            clearEraserCursor();
            updateCursorShape();
        }
    }
    return QWidget::eventFilter(watched, event);
}

namespace {
// Diagnóstico: FINILY_TABLET_LOG=1 finily  -> ~/.cache/finily/tablet-events.log
QFile* tabletLogFile() {
    static QFile* f = [] () -> QFile* {
        if (qEnvironmentVariableIsEmpty("FINILY_TABLET_LOG"))
            return nullptr;
        const QString dir = QDir::homePath() + QStringLiteral("/.cache/finily");
        QDir().mkpath(dir);
        auto* file = new QFile(dir + QStringLiteral("/tablet-events.log"));
        if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            delete file;
            return nullptr;
        }
        return file;
    }();
    return f;
}
} // namespace

void CanvasWidget::tabletEvent(QTabletEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    m_inTabletProximity = true;
    m_lastHoverScreenPos = event->position();
    m_hasHoverScreenPos = true;

    const bool eraserTip = m_stylusEraserTipEnabled
        && (event->pointerType() == QPointingDevice::PointerType::Eraser);
    const Qt::MouseButtons btns = event->buttons();
    const Qt::MouseButton btn = event->button();

    // Lower barrel button (near nib): MiddleButton (RightButton if swapped)
    // Upper barrel button (away from nib): RightButton (MiddleButton if swapped)
    const Qt::MouseButton lowerBtn = m_swapPenButtons ? Qt::RightButton : Qt::MiddleButton;
    const Qt::MouseButton upperBtn = m_swapPenButtons ? Qt::MiddleButton : Qt::RightButton;

    Qt::MouseButtons effectiveBtns = btns;
    if (event->type() == QEvent::TabletPress && btn != Qt::NoButton)
        effectiveBtns |= btn;
    else if (event->type() == QEvent::TabletRelease && btn != Qt::NoButton)
        effectiveBtns &= ~btn;

    const bool wasUpperDown = m_lastTabletButtons.testFlag(upperBtn);
    const bool wasLowerDown = m_lastTabletButtons.testFlag(lowerBtn);
    const bool isUpperDown = effectiveBtns.testFlag(upperBtn);
    const bool isLowerDown = effectiveBtns.testFlag(lowerBtn);
    const bool newlyPressedUpper = isUpperDown && !wasUpperDown;
    const bool newlyPressedLower = isLowerDown && !wasLowerDown;
    m_lastTabletButtons = effectiveBtns;

    const bool prevTip = m_tabletTipDown;
    if (!prevTip)
        m_tabletResumeFrom.reset();
    const bool isPressEvt = (event->type() == QEvent::TabletPress);
    const bool isReleaseEvt = (event->type() == QEvent::TabletRelease);
    // Nunca iniciar un trazo nuevo en hover solo por ruido residual de presión del sensor Wacom:
    // para empezar (!prevTip) se exige TabletPress o LeftButton real; una vez apoyado (prevTip)
    // se mantiene mientras haya LeftButton o presión > 0.01 hasta TabletRelease.
    const bool reportsPressure = event->pointingDevice()
        && event->pointingDevice()->capabilities().testFlag(QInputDevice::Capability::Pressure);
    // Wacom Intuos BT S en Wayland (medido con FINILY_TABLET_LOG): tras levantar el lápiz, libinput
    // sigue marcando la punta "apoyada" (LeftButton) 100-200 ms con presión residual 0.005-0.04 y el
    // lápiz arrastrándose en el aire: eso dibujaba colas largas y rayas finas. La tinta real va de
    // ~0.1 a 0.7. Histéresis: se considera aire por debajo de kTipLift y solo se re-apoya sin
    // TabletPress por encima de kTipRetouch.
    // Umbrales según Ajustes → "Filtro de toques fantasma" (Suave / Normal / Estricto).
    const auto filterLevel = size_t(std::clamp(m_contactFilterLevel, 0, 2));
    const double kTipLift = kPenLift[filterLevel];
    const double kTipRetouch = kPenTouch[filterLevel];
    const bool hoverButtonIsReal = !reportsPressure || event->pressure() >= kTipRetouch;
    // La misma tableta emite TabletPress falsos con presión de aire (0.055-0.067) mientras el lápiz
    // planea, y luego arrastra cientos de px con presión <0.07: un trazo fantasma completo. Con
    // herramientas de tinta/figura/borrador el trazo no arranca hasta presión de tinta real (los
    // toques reales empiezan en 0.10-0.5); si nunca llega, no se dibuja nada.
    const bool inkTool = eraserTip || m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
        || m_tool == ToolType::Highlighter || m_tool == ToolType::Shape || m_tool == ToolType::Eraser
        || m_tool == ToolType::Show; // un toque fantasma mostraría algo antes de tiempo
    const bool pressIsReal = !reportsPressure || !inkTool || event->pressure() >= kTipRetouch;
    const bool curTip = !isReleaseEvt
        && (prevTip
                ? (effectiveBtns.testFlag(Qt::LeftButton) || event->pressure() > 0.01)
                : ((isPressEvt && (btn == Qt::LeftButton || btn == Qt::NoButton) && pressIsReal)
                   || (effectiveBtns.testFlag(Qt::LeftButton) && hoverButtonIsReal)));

    auto handleButtonTrigger = [&](TabletAction action) -> bool {
        if (action == TabletAction::None || action == TabletAction::HoldEraser)
            return false;
        executeTabletAction(action, event->position());
        return true;
    };

    if (QFile* log = tabletLogFile()) {
        const char* tn = event->type() == QEvent::TabletPress ? "PRESS"
            : event->type() == QEvent::TabletRelease ? "RELEASE" : "move";
        log->write(QStringLiteral("%1 %2 x=%3 y=%4 p=%5 btns=%6 btn=%7 prev=%8 cur=%9 run=%10 mode=%11\n")
                       .arg(event->timestamp()).arg(QLatin1String(tn))
                       .arg(event->position().x(), 0, 'f', 1).arg(event->position().y(), 0, 'f', 1)
                       .arg(event->pressure(), 0, 'f', 4).arg(int(btns)).arg(int(btn))
                       .arg(int(prevTip)).arg(int(curTip)).arg(m_tabletLiftRun).arg(int(m_mode))
                       .toLatin1());
        log->flush();
    }

    if (!prevTip && !curTip) {
        if (event->type() != QEvent::TabletRelease) {
            if (newlyPressedUpper && handleButtonTrigger(m_stylusUpperAction))
                return;
            if (newlyPressedLower && handleButtonTrigger(m_stylusLowerAction))
                return;
        }
        if (inkTool && reportsPressure) {
            if (isPressEvt && (btn == Qt::LeftButton || btn == Qt::NoButton)) {
                m_tabletPendingPress = true;
                m_tabletPendingEraser = eraserTip || m_holdEraseUpper || m_holdEraseLower;
                m_tabletPendingSamples.clear();
                m_tabletPendingSamples.append({event->position(), event->pressure(),
                                               event->xTilt(), event->yTilt(),
                                               event->timestamp(), event->modifiers()});
                return;
            }
            if (m_tabletPendingPress && event->type() == QEvent::TabletMove
                && effectiveBtns.testFlag(Qt::LeftButton) && !m_tabletPendingSamples.isEmpty()) {
                const auto& first = m_tabletPendingSamples.front();
                const double travel = pointDistance(first.screenPos, event->position());
                const bool timestampWentBack = (event->timestamp() < first.timestamp);
                const qint64 elapsed = timestampWentBack ? 0 : qint64(event->timestamp() - first.timestamp);
                if (!timestampWentBack && travel <= 20.0 && m_tabletPendingSamples.size() < 12 && elapsed <= 80) {
                    m_tabletPendingSamples.append({event->position(), event->pressure(),
                                                   event->xTilt(), event->yTilt(),
                                                   event->timestamp(), event->modifiers()});
                    return;
                }
                m_tabletPendingPress = false;
                m_tabletPendingSamples.clear();
            } else if (m_tabletPendingPress && isReleaseEvt) {
                const auto buffered = std::move(m_tabletPendingSamples);
                const bool pendEraser = m_tabletPendingEraser;
                m_tabletPendingPress = false;
                m_tabletPendingSamples.clear();
                if (!buffered.isEmpty()) {
                    const auto& first = buffered.front();
                    const QPointF p0 = first.screenPos;
                    double maxTravel = pointDistance(p0, event->position());
                    double maxP = first.pressure;
                    for (const auto& s : buffered) {
                        maxTravel = std::max(maxTravel, pointDistance(p0, s.screenPos));
                        maxP = std::max(maxP, s.pressure);
                    }
                    const qint64 duration = (event->timestamp() >= first.timestamp)
                        ? qint64(event->timestamp() - first.timestamp)
                        : (std::numeric_limits<qint64>::max() / 2);
                    if (maxTravel <= 18.0 && maxP >= kTipLift && duration <= 90) {
                        const bool eraser = pendEraser || eraserTip || m_holdEraseUpper || m_holdEraseLower;
                        m_tabletTipDown = true;
                        m_tabletActive = true;
                        m_inputEventTs = first.timestamp;
                        beginInput(first.screenPos, first.pressure, first.tiltX, first.tiltY,
                                   true, eraser, Qt::LeftButton, first.mods);
                        for (qsizetype i = 1; i < buffered.size(); ++i) {
                            const auto& s = buffered[i];
                            m_inputEventTs = s.timestamp;
                            moveInput(s.screenPos, s.pressure, s.tiltX, s.tiltY,
                                      true, eraser, s.mods);
                        }
                        m_inputEventTs = event->timestamp();
                        endInput(event->position(), event->modifiers());
                        m_tabletTipDown = false;
                        m_tabletActive = false;
                        updateHoverCursors(screenToWorld(event->position()), eraser);
                        updateCursorShape();
                    }
                }
                return;
            } else if (m_tabletPendingPress && !effectiveBtns.testFlag(Qt::LeftButton)) {
                m_tabletPendingPress = false;
                m_tabletPendingSamples.clear();
            }
        } else if (m_tabletPendingPress) {
            m_tabletPendingPress = false;
            m_tabletPendingSamples.clear();
        }
    }

    m_holdEraseUpper = (m_stylusUpperAction == TabletAction::HoldEraser) && isUpperDown;
    m_holdEraseLower = (m_stylusLowerAction == TabletAction::HoldEraser) && isLowerDown;
    const bool useEraser = eraserTip || m_holdEraseUpper || m_holdEraseLower;

    if (!prevTip && curTip) {
        if (m_tabletPendingPress && !m_tabletPendingSamples.isEmpty()) {
            const auto buffered = std::move(m_tabletPendingSamples);
            const bool pendEraser = m_tabletPendingEraser;
            m_tabletPendingPress = false;
            m_tabletPendingSamples.clear();
            m_tabletTipDown = true;
            m_tabletActive = true;
            m_tabletLiftRun = 0;
            m_tabletPeakPressure = event->pressure();
            for (const auto& s : buffered)
                m_tabletPeakPressure = std::max(m_tabletPeakPressure, s.pressure);
            m_lastTipScreenPos = event->position();
            const auto& s0 = buffered[0];
            m_penLift.press(s0.screenPos, s0.pressure, s0.timestamp);
            m_inputEventTs = s0.timestamp;
            beginInput(s0.screenPos, s0.pressure, s0.tiltX, s0.tiltY,
                       true, pendEraser || useEraser, Qt::LeftButton, s0.mods);
            for (qsizetype i = 1; i < buffered.size(); ++i) {
                const auto& si = buffered[i];
                m_inputEventTs = si.timestamp;
                moveInput(si.screenPos, si.pressure, si.tiltX, si.tiltY,
                          true, pendEraser || useEraser, si.mods);
            }
            m_inputEventTs = event->timestamp();
            moveInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                      true, useEraser, event->modifiers());
            updateCursorShape();
            return;
        }
        m_tabletPendingPress = false;
        m_tabletPendingSamples.clear();
        const QPointF world = screenToWorld(event->position());
        const qint64 now = nowMs();
        const bool doubleTap = !useEraser && m_lastTabletTapMs > 0
            && (now - m_lastTabletTapMs <= 340)
            && pointDistance(world, m_lastTabletTapWorld) * m_doc.viewport().zoom <= 14.0;
        m_lastTabletTapMs = now;
        m_lastTabletTapWorld = world;
        if (doubleTap
            && (m_tool == ToolType::Text || m_tool == ToolType::Select
                || (m_tool == ToolType::Lasso && m_lassoFilter.ink))
            && std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(), [&](const TextItem& item) {
                   return isLayerEditable(item.layerId) && isLayerVisible(item.layerId)
                       && item.bounds.adjusted(-4.0, -4.0, 4.0, 4.0).contains(world);
               })) {
            m_mode = InteractionMode::None;
            m_tabletTipDown = true;
            m_tabletActive = true;
            beginTextEditAt(event->position(), world);
            return;
        }
        m_tabletTipDown = true;
        m_tabletActive = true;
        m_tabletLiftRun = 0;
        m_tabletPeakPressure = event->pressure();
        m_lastTipScreenPos = event->position();
        m_penLift.press(event->position(), event->pressure(), event->timestamp());
        beginInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                   true, useEraser, Qt::LeftButton, event->modifiers());
        updateCursorShape();
        return;
    }

    // Anti-rayas fantasma: con la punta "apoyada" pero presión de aire (ver kTipLift), los puntos no
    // se añaden; tras 2 muestras seguidas se cierra el trazo/figura/borrado en el último punto con
    // contacto real. Solo cuando el trazo ya tuvo presión de tinta real (trazos muy suaves intactos)
    // y no al arrastrar objetos: esos esperan quietos (ver PenLift) a que se levante del todo.
    const bool liftSensitiveMode = m_mode == InteractionMode::Draw
        || m_mode == InteractionMode::ShapeCreate || m_mode == InteractionMode::Erase;
    if (prevTip && curTip)
        m_tabletPeakPressure = std::max(m_tabletPeakPressure, event->pressure());
    if (prevTip && curTip && reportsPressure && liftSensitiveMode
        && event->type() == QEvent::TabletMove && m_tabletPeakPressure >= 2.0 * kTipLift) {
        if (event->pressure() < kTipLift) {
            if (++m_tabletLiftRun < 3) // 3 muestras (~15 ms): tolera caídas sueltas de presión del driver
                return;
            m_tabletLiftRun = 0;
            endInput(m_lastTipScreenPos, event->modifiers());
            m_tabletTipDown = false;
            m_tabletActive = false;
            updateHoverCursors(screenToWorld(event->position()), useEraser);
            updateCursorShape();
            return;
        }
        m_tabletLiftRun = 0;
    }
    const bool dragging = m_mode != InteractionMode::None && m_mode != InteractionMode::Draw
        && m_mode != InteractionMode::Erase && m_mode != InteractionMode::LaserTrail;
    if (prevTip && curTip && reportsPressure
        && m_penLift.holds(event->position(), event->pressure(), event->timestamp(), kTipLift) && dragging)
        return;
    if (curTip && (!reportsPressure || event->pressure() >= kTipLift || !liftSensitiveMode))
        m_lastTipScreenPos = event->position();

    if (prevTip && curTip) {
        // El botón del lápiz también vale sin levantar la punta: apretarlo borra y soltarlo vuelve a escribir.
        const bool erasing = m_mode == InteractionMode::Erase && m_tool != ToolType::Eraser;
        if ((erasing && !useEraser) || (useEraser && m_mode == InteractionMode::Draw)) {
            endInput(event->position(), event->modifiers());
            updateHoverCursors(screenToWorld(event->position()), useEraser);
            updateCursorShape();
            m_tabletResumeFrom = event->position();
            return;
        }
        if (m_tabletResumeFrom) {
            // Quien ya iba a levantar el lápiz no deja una rayita: se sigue cuando la punta avanza un poco.
            if (QLineF(*m_tabletResumeFrom, event->position()).length() < 7.0)
                return;
            m_tabletResumeFrom.reset();
            beginInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                       true, useEraser, Qt::LeftButton, event->modifiers());
            updateCursorShape();
            return;
        }
        if (tabletUi() && !useEraser) {
            const bool showPen = (m_tabletPointerVisible || m_presentationMode) && !m_spaceHeld
                && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
                    || m_tool == ToolType::Highlighter || m_tool == ToolType::Laser
                    || m_tool == ToolType::Shape || m_tool == ToolType::Polyline
                    || m_tool == ToolType::Text || m_presentationMode);
            updatePenCursor(screenToWorld(event->position()), showPen);
        }
        moveInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                  true, useEraser, event->modifiers());
        return;
    }

    if (prevTip && !curTip) {
        // El TabletRelease llega al final de la cola en el aire: cerrar en el último contacto real.
        const QPointF endPos = reportsPressure ? m_lastTipScreenPos : event->position();
        if (!reportsPressure)
            moveInput(endPos, event->pressure(), event->xTilt(), event->yTilt(),
                      true, useEraser, event->modifiers());
        endInput(endPos, event->modifiers());
        m_tabletTipDown = false;
        m_tabletActive = false;
        updateHoverCursors(screenToWorld(event->position()), useEraser);
        updateCursorShape();
        return;
    }

    // Hover puro (!prevTip && !curTip): nunca borra ni inicia trazo al pulsar el botón del lápiz en el aire.
    m_tabletActive = false;
    if (m_mode == InteractionMode::None) {
        updateHoverCursors(screenToWorld(event->position()), useEraser);
        updateCursorShape();
    }
    // Al volver de una barra, Qt solo cambia el puntero de la ventana si le llega un ratón:
    // sin aceptar este, lo crea él (mouseMoveEvent lo descarta) y deja de verse la flecha de la barra.
    if (!tabletUi() && !underMouse())
        event->ignore();
}

CanvasWidget::HoveredPdfLink CanvasWidget::pdfLinkAtWorld(const QPointF& world) const {
    for (const auto& img : m_doc.images()) {
        if (!img.isPdfPage || img.pdfPageIndex < 0 || img.pdfSourcePath.isEmpty()
            || !img.rect.contains(world) || img.rect.width() <= 0.0 || img.rect.height() <= 0.0) {
            continue;
        }
        if (m_cachedLinksPath != img.pdfSourcePath || m_cachedLinksPdfPage != img.pdfPageIndex) {
            m_cachedLinksPath = img.pdfSourcePath;
            m_cachedLinksPdfPage = img.pdfPageIndex;
            m_cachedLinks = PdfPageCache::linksForPage(img.pdfSourcePath, img.pdfPageIndex);
        }
        if (m_cachedLinks.isEmpty())
            continue;
        const double nx = (world.x() - img.rect.left()) / img.rect.width();
        const double ny = (world.y() - img.rect.top()) / img.rect.height();
        for (const auto& link : std::as_const(m_cachedLinks)) {
            if (!link.rectNorm.contains(QPointF(nx, ny)))
                continue;
            HoveredPdfLink hit;
            hit.worldRect = QRectF(
                img.rect.left() + link.rectNorm.left() * img.rect.width(),
                img.rect.top() + link.rectNorm.top() * img.rect.height(),
                link.rectNorm.width() * img.rect.width(),
                link.rectNorm.height() * img.rect.height());
            if (link.targetPage >= 0) {
                hit.notebookPageIndex = notebookPageIndexForPdfPage(img.pdfSourcePath, link.targetPage);
                hit.targetLocationNorm = link.targetLocationNorm;
            }
            hit.url = link.url;
            if (hit.valid())
                return hit;
        }
    }
    return {};
}

void CanvasWidget::updateHoveredPdfLink(const QPointF& world, Qt::KeyboardModifiers mods) {
    const bool allowLinks = (m_tool == ToolType::Hand || m_tool == ToolType::Select)
        || (mods & Qt::ControlModifier);
    const HoveredPdfLink next = allowLinks ? pdfLinkAtWorld(world) : HoveredPdfLink{};
    if (next == m_hoveredPdfLink)
        return;
    m_hoveredPdfLink = next;
    if (m_hoveredPdfLink.valid()) {
        const CursorKey linkKey{6, -1, 0, false};
        if (m_lastCursorKey != linkKey) {
            m_lastCursorKey = linkKey;
            setCursor(Qt::PointingHandCursor);
        }
    } else {
        updateCursorShape();
    }
    update();
}

bool CanvasWidget::activatePdfLink(const HoveredPdfLink& link) {
    if (!link.valid())
        return false;
    if (link.notebookPageIndex >= 0) {
        jumpToPageFromLink(link.notebookPageIndex, link.targetLocationNorm);
        return true;
    }
    const QString scheme = link.url.scheme().toLower();
    if (link.url.isValid() && (scheme == QLatin1String("http") || scheme == QLatin1String("https"))) {
        QDesktopServices::openUrl(link.url);
        return true;
    }
    return false;
}

void CanvasWidget::mousePressEvent(QMouseEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    beginInput(event->position(), 0.5, 0.0, 0.0, false, false, event->button(), event->modifiers());
}

void CanvasWidget::mouseMoveEvent(QMouseEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    // Si se perdió un mouseRelease fuera de la ventana, jamás seguir trazando/arrastrando sin botón pulsado.
    if (!event->buttons().testFlag(Qt::LeftButton)
        && m_mode != InteractionMode::None && m_mode != InteractionMode::Pan) {
        endInput(event->position(), event->modifiers());
        return;
    }
    m_lastHoverScreenPos = event->position();
    m_hasHoverScreenPos = true;
    if (m_mode == InteractionMode::None) {
        const auto world = screenToWorld(event->position());
        updateHoveredPdfLink(world, event->modifiers());
        const bool showPen = !m_spaceHeld && !m_hoveredPdfLink.valid()
            && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
                || m_tool == ToolType::Highlighter || m_tool == ToolType::Laser);
        updatePenCursor(world, showPen);
        updateEraserCursor(world, m_tool == ToolType::Eraser && !m_hoveredPdfLink.valid());
    }
    moveInput(event->position(), 0.5, 0.0, 0.0, false, false, event->modifiers());
}

void CanvasWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    event->accept();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    if ((m_tool == ToolType::Text || m_tool == ToolType::Lasso || m_tool == ToolType::Select)
        && event->button() == Qt::LeftButton) {
        const auto world = screenToWorld(event->position());
        const double tol = 6.0 / std::max(0.05, m_doc.viewport().zoom);
        // Doble clic en un tirador lateral: restaura el ancho automático.
        const auto& constTexts = std::as_const(m_doc).texts();
        qsizetype targetIdx = -1;
        for (qsizetype i = 0; i < constTexts.size(); ++i) {
            const auto& item = constTexts.at(i);
            if (item.id != m_selectedTextId || item.locked)
                continue;
            const int handle = hitTestTextHandle(item, world);
            if (handle == 4 || handle == 5) {
                targetIdx = i;
                break;
            }
        }
        if (targetIdx >= 0) {
            const DocumentSnapshot before = currentSnapshot();
            auto& text = m_doc.texts()[targetIdx];
            text.wrapWidth = 0.0;
            text.bounds = computeTextWorldBounds(text);
            pushUndoSnapshot(before);
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            return;
        }
        if (std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(), [&](const TextItem& item) {
                // Un doble clic directo abre el editor incluso en texto de la
                // capa base: permite corregir erratas sin desarmar la diapo.
                return isLayerEditable(item.layerId) && isLayerVisible(item.layerId)
                    && hitTestTextBody(item, world, tol);
            })) {
            m_mode = InteractionMode::None;
            beginTextEditAt(event->position(), world);
            return;
        }
    }
    if (m_tool == ToolType::Polyline && m_polylineActive && event->button() == Qt::LeftButton) {
        const auto world = screenToWorld(event->position());
        if (m_polylineVertices.size() >= 3
            && pointDistance(world, m_polylineVertices.front()) * m_doc.viewport().zoom <= 14.0) {
            finishActivePolyline(true);
        } else {
            if (pointDistance(world, m_polylineVertices.back()) * m_doc.viewport().zoom > 2.0)
                beginInput(event->position(), 0.5, 0.0, 0.0, false, false, Qt::LeftButton,
                           event->modifiers());
            finishActivePolyline();
        }
    }
}

void CanvasWidget::mouseReleaseEvent(QMouseEvent* event) {
    event->accept();
    m_inputEventTs = event->timestamp();
    if (m_tabletActive
        || ((m_inTabletProximity || m_palmRejectionEnabled) && event->source() != Qt::MouseEventNotSynthesized))
        return;
    if (m_mode == InteractionMode::Pan
        && (event->buttons() & (Qt::LeftButton | Qt::MiddleButton | Qt::RightButton))) {
        return;
    }
    if (m_mode == InteractionMode::Draw && event->button() != Qt::LeftButton)
        return;
    const auto delta = event->position() - m_panStartScreen;
    const bool rightClick = m_mode == InteractionMode::Pan && event->button() == Qt::RightButton
        && std::hypot(delta.x(), delta.y()) < 4.0;
    const QString anchorId = rightClick ? m_rightClickAnchorId : QString();
    m_rightClickPending = false;
    m_rightClickAnchorId.clear();
    if (!anchorId.isEmpty()) {
        m_mode = InteractionMode::None;
        updateCursorShape();
        emit noteAnchorMenuRequested(event->globalPosition().toPoint(), anchorId);
        return;
    }
    if (rightClick) {
        m_mode = InteractionMode::None;
        updateCursorShape();
        openContextMenu(event->position());
        return;
    }
    endInput(event->position(), event->modifiers());
}

void CanvasWidget::wheelEvent(QWheelEvent* event) {
    event->accept();
    if (m_textEditor)
        finishTextEditor(true);
    if (m_zoomAnimation->state() == QAbstractAnimation::Running) {
        m_zoomAnimation->stop();
        invalidateStaticCache();
    }
    if (m_mode != InteractionMode::None)
        return;
    const auto mods = event->modifiers();
    if (mods.testFlag(Qt::ControlModifier)) {
        const double delta = event->pixelDelta().isNull()
            ? event->angleDelta().y()
            : event->pixelDelta().y() * 2.0;
        zoomByFactor(std::exp(delta * 0.0015), event->position());
        return;
    }
    QPointF scrollDelta;
    if (!event->pixelDelta().isNull()) {
        scrollDelta = QPointF(event->pixelDelta());
    } else {
        const QPoint angle = event->angleDelta();
        if (mods.testFlag(Qt::ShiftModifier) && angle.x() == 0)
            scrollDelta = QPointF(angle.y() * 1.2, 0.0);
        else
            scrollDelta = QPointF(angle.x() * 1.2, angle.y() * 1.2);
    }
    scrollBy(scrollDelta, false);
}

void CanvasWidget::scrollBy(const QPointF& delta, bool elastic) {
    if (delta.isNull() || m_mode != InteractionMode::None)
        return;
    if (m_textEditor)
        finishTextEditor(true);
    if (m_zoomAnimation->state() == QAbstractAnimation::Running) {
        m_zoomAnimation->stop();
        invalidateStaticCache();
    }
    if (m_pullBack)
        m_pullBack->stop();
    clearPenCursor();
    Viewport& vp = m_doc.viewport();
    if (vp != m_pullView)
        m_pull = m_pullShown = {};
    // Dónde estaría la hoja sin tope, y cuánto se pasa.
    const QPointF free = QPointF(vp.x, vp.y) - m_pullShown + m_pull + delta;
    vp.x = free.x();
    vp.y = free.y();
    clampFiniteViewport();
    m_pullShown = {};
    m_pull = elastic ? free - QPointF(vp.x, vp.y) : QPointF();
    if (activeFiniteSheetRect().width() * vp.zoom <= width() - sheetMargins().side * 2.0 + 0.5)
        m_pull.setX(0.0); // si cabe de ancho, no baila de lado
    showPull();
    showScrolled();
}

void CanvasWidget::showPull() {
    // Cuanto más se tira, menos cede: nunca pasa de la mitad de la pantalla.
    const auto give = [](double pull, double size) {
        const double soft = (1.0 - 1.0 / (std::abs(pull) * 0.55 / std::max(1.0, size) + 1.0)) * size;
        return std::round(std::copysign(soft, pull)); // píxeles enteros: la caché se desplaza sin redibujar
    };
    const QPointF next(give(m_pull.x(), width()), give(m_pull.y(), height()));
    Viewport& vp = m_doc.viewport();
    vp.x += next.x() - m_pullShown.x();
    vp.y += next.y() - m_pullShown.y();
    m_pullShown = next;
    m_pullView = vp;
}

void CanvasWidget::releasePull() {
    if (m_pullShown.isNull() || (m_pullBack && m_pullBack->state() == QAbstractAnimation::Running))
        return;
    if (!m_pullBack) {
        m_pullBack = new QVariantAnimation(this);
        m_pullBack->setDuration(420);
        m_pullBack->setEasingCurve(QEasingCurve::OutCubic);
        connect(m_pullBack, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
            if (m_doc.viewport() != m_pullView) { // otro mandó en la vista: no estorbar
                m_pull = m_pullShown = {};
                m_pullBack->stop();
                return;
            }
            m_pull = v.toPointF();
            showPull();
            showScrolled();
        });
    }
    m_pullBack->setStartValue(m_pull);
    m_pullBack->setEndValue(QPointF());
    m_pullBack->start();
}

void CanvasWidget::showScrolled() {
    if (m_zooming) { // al pellizcar también se arrastra
        showZoomed();
        return;
    }
    const double dpr = devicePixelRatioF();
    const QSize pixels(qCeil(width() * dpr), qCeil(height() * dpr));
    const Viewport& vp = m_doc.viewport();
    const bool canShift = !m_staticCacheDirty && !m_staticCache.isNull()
        && m_staticCache.size() == pixels && m_staticCache.devicePixelRatio() == dpr
        && m_cacheViewport.zoom > 0.0 && std::abs(vp.zoom - m_cacheViewport.zoom) < 1e-9
        && m_hlBackground.isNull() && m_hlInk.isNull()
        && !m_hasActiveStroke && !m_hasActiveShape;
    if (canShift) {
        if (m_viewportSettleTimer) {
            const double dx = (vp.x - m_cacheViewport.x) * dpr;
            const double dy = (vp.y - m_cacheViewport.y) * dpr;
            const bool hasFractional = std::abs(dx - std::round(dx)) > 1e-3
                                    || std::abs(dy - std::round(dy)) > 1e-3;
            if (hasFractional)
                m_viewportSettleTimer->start(m_streamMode ? 150 : 90);
            else
                m_viewportSettleTimer->stop();
        }
        if (m_streamMode)
            requestInkUpdate(rect());
        else
            update();
    } else {
        if (m_viewportSettleTimer)
            m_viewportSettleTimer->stop();
        invalidateStaticCache();
    }
}

void CanvasWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_0 && event->modifiers().testFlag(Qt::ControlModifier)) {
        resetViewport();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_P && !event->isAutoRepeat() && event->modifiers() == Qt::NoModifier) {
        setTool(m_lastWriteTool);
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Space) {
        clearPenCursor();
        m_spaceHeld = true;
        updateCursorShape();
        event->accept();
        return;
    }
    if (m_polylineActive && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        finishActivePolyline();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        cancelInteraction();
        if (m_markingZoom)
            toggleAudienceZoom();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Delete || event->key() == Qt::Key_Backspace) {
        deleteSelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Cut)) {
        cutSelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        pasteFromClipboard();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_D && event->modifiers().testFlag(Qt::ControlModifier)) {
        duplicateSelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Undo)) {
        undo();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Redo)) {
        redo();
        event->accept();
        return;
    }
    if (pageCount() > 1 && !hasLassoSelection() && !hasSelectedShape()
        && !hasSelectedText() && !hasSelectedImage()) {
        if (event->key() == Qt::Key_Left) {
            prevPage();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Right) {
            nextPage();
            event->accept();
            return;
        }
    }
    QWidget::keyPressEvent(event);
}

void CanvasWidget::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Space && !event->isAutoRepeat()) {
        m_spaceHeld = false;
        updateCursorShape();
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void CanvasWidget::focusOutEvent(QFocusEvent* event) {
    if (m_textEditor && m_textEditor->hasFocus()) {
        QWidget::focusOutEvent(event);
        return;
    }
    if (m_mode != InteractionMode::None) {
        if (m_mode == InteractionMode::Draw || m_mode == InteractionMode::Pan
            || m_mode == InteractionMode::LaserTrail) {
            endInput(lastHoverScreenPos(), Qt::NoModifier);
        }
        if (m_mode != InteractionMode::None)
            cancelInteraction();
    }
    m_spaceHeld = false;
    m_tabletActive = false;
    m_tabletTipDown = false;
    m_tabletPendingPress = false;
    m_tabletPendingSamples.clear();
    m_holdEraseUpper = false;
    m_holdEraseLower = false;
    m_lastTabletButtons = Qt::NoButton;
    clearPenCursor();
    clearEraserCursor();
    updateCursorShape();
    QWidget::focusOutEvent(event);
}

void CanvasWidget::switchTabletTool(ToolType tool) {
    if (m_tool == tool)
        return;
    setTool(tool);
}

void CanvasWidget::executeTabletAction(TabletAction action, const QPointF& screenPos) {
    switch (action) {
    case TabletAction::None:
    case TabletAction::HoldEraser:
        return;
    case TabletAction::Undo:
        undo();
        return;
    case TabletAction::Redo:
        redo();
        return;
    case TabletAction::Pen:
        switchTabletTool(ToolType::Pen);
        return;
    case TabletAction::Highlighter:
        switchTabletTool(ToolType::Highlighter);
        return;
    case TabletAction::Eraser:
        switchTabletTool(ToolType::Eraser);
        return;
    case TabletAction::LastWriteTool:
        switchTabletTool(m_lastWriteTool == ToolType::Ballpoint ? ToolType::Ballpoint : ToolType::Pen);
        return;
    case TabletAction::Lasso:
        switchTabletTool(ToolType::Lasso);
        return;
    case TabletAction::Select:
        switchTabletTool(ToolType::Select);
        return;
    case TabletAction::Shapes:
        switchTabletTool(ToolType::Shape);
        return;
    case TabletAction::Polyline:
        switchTabletTool(ToolType::Polyline);
        return;
    case TabletAction::Hand:
        switchTabletTool(ToolType::Hand);
        return;
    case TabletAction::Laser:
        switchTabletTool(ToolType::Laser);
        return;
    case TabletAction::NextPage:
        nextPage();
        return;
    case TabletAction::PrevPage:
        prevPage();
        return;
    case TabletAction::RightClickMenu:
        if (m_polylineActive) {
            finishActivePolyline();
            return;
        }
        if (const int naIdx = noteAnchorIndexAtWorld(screenToWorld(screenPos)); naIdx >= 0) {
            emit noteAnchorMenuRequested(mapToGlobal(screenPos.toPoint()), m_doc.noteAnchors().at(naIdx).id);
        } else {
            openContextMenu(screenPos);
        }
        return;
    }
}

void CanvasWidget::setViewport(const Viewport& vp) {
    m_zoomAnimation->stop();
    if (m_viewportSettleTimer)
        m_viewportSettleTimer->stop();
    m_doc.viewport() = vp;
    invalidateStaticCache();
    emit viewportChanged(vp.zoom);
    update();
}

void CanvasWidget::enterEvent(QEnterEvent* event) {
    QWidget::enterEvent(event);
    m_lastCursorKey = {};
    unsetCursor();
    updateCursorShape();
}

void CanvasWidget::leaveEvent(QEvent* event) {
    m_holdEraseUpper = false;
    m_holdEraseLower = false;
    m_lastTabletButtons = Qt::NoButton;
    clearPenCursor();
    clearEraserCursor();
    QWidget::leaveEvent(event);
}

void CanvasWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    for (auto it = m_animatedPlayers.begin(); it != m_animatedPlayers.end(); ++it) {
        if (!it->movie)
            continue;
        bool wantPaused = m_streamMode;
        if (!wantPaused) {
            for (const ImageItem& img : m_doc.images()) {
                if (img.id == it.key()) {
                    wantPaused = img.animatedPaused;
                    break;
                }
            }
        }
        if (!wantPaused && it->movie->state() != QMovie::Running)
            it->movie->setPaused(false);
    }
}

void CanvasWidget::hideEvent(QHideEvent* event) {
    for (auto it = m_animatedPlayers.begin(); it != m_animatedPlayers.end(); ++it) {
        if (it->movie && it->movie->state() == QMovie::Running)
            it->movie->setPaused(true);
    }
    QWidget::hideEvent(event);
}

void CanvasWidget::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData() && (event->mimeData()->hasImage() || event->mimeData()->hasUrls()))
        event->acceptProposedAction();
}

void CanvasWidget::dropEvent(QDropEvent* event) {
    const QMimeData* mime = event->mimeData();
    if (!mime)
        return;
    if (mime->hasUrls()) {
        for (const QUrl& url : mime->urls()) {
            const QString local = url.toLocalFile();
            if (local.isEmpty())
                continue;
            if (local.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
                importPdfFile(local);
            else
                importImageFile(local);
        }
        event->acceptProposedAction();
    } else if (mime->hasImage()) {
        const QImage img = qvariant_cast<QImage>(mime->imageData());
        if (!img.isNull()) {
            QGuiApplication::clipboard()->setImage(img);
            pasteFromClipboard();
            event->acceptProposedAction();
        }
    }
}

void CanvasWidget::updateCursorShape() {
    CursorKey key;
    if (m_mode == InteractionMode::Pan) {
        key.kind = 1;
    } else if (m_markingZoom && !m_spaceHeld) {
        key.kind = 5;
    } else if (m_zoomGrip != ZoomGrip::None && !m_spaceHeld) {
        key.kind = 9;
        key.style = int(m_zoomGrip);
    } else if (m_spaceHeld || m_tool == ToolType::Hand) {
        key.kind = 2;
    } else if (m_mode == InteractionMode::Draw && m_hasActiveStroke && m_tabletActive
               && m_cursorStyle == int(PointerStyle::Pencil)) { // el dibujo del lápiz taparía lo que se escribe
        key.kind = 8;
        key.color = m_color.rgba();
        key.darkSheet = isCurrentSheetDark();
    } else if (m_tool == ToolType::Eraser || m_mode == InteractionMode::Erase
               || m_holdEraseUpper || m_holdEraseLower) {
        key.kind = 3;
    } else if (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
               || m_tool == ToolType::Highlighter || m_tool == ToolType::Fill
               || m_tool == ToolType::Laser) {
        if (!tabletUi() && !m_desktopPointerVisible && !m_presentationMode && m_tool != ToolType::Laser) {
            key.kind = 5;
        } else {
            const QColor col = (m_tool == ToolType::Laser) ? m_laserColor : m_color;
            key.kind = 7;
            key.tool = int(m_tool);
            key.color = col.rgba();
            key.darkSheet = isCurrentSheetDark();
            key.size = m_tool == ToolType::Laser ? std::clamp(int(std::lround(5.0 * laserScale())), 3, 24) : m_cursorSize;
            key.style = m_cursorStyle;
        }
    } else if (m_tool == ToolType::Select) {
        key.kind = 0;
    } else if (m_tool == ToolType::Show) {
        key.kind = 10;
    } else if (m_tool == ToolType::Text) {
        key.kind = 4;
    } else {
        key.kind = 5;
    }

    if (key == m_lastCursorKey)
        return;
    m_lastCursorKey = key;

    switch (key.kind) {
    case 0:
        setCursor(Qt::ArrowCursor);
        break;
    case 1:
        setCursor(Qt::ClosedHandCursor);
        break;
    case 2:
        setCursor(Qt::OpenHandCursor);
        break;
    case 3:
        setCursor(Qt::BlankCursor);
        break;
    case 10:
        setCursor(Qt::PointingHandCursor);
        break;
    case 4:
        setCursor(Qt::IBeamCursor);
        break;
    case 7:
        setCursor(toolCursor(ToolType(key.tool), PointerStyle(key.style), QColor::fromRgba(key.color), key.darkSheet, key.size));
        break;
    case 8:
        setCursor(drawingDotCursor(QColor::fromRgba(key.color), key.darkSheet));
        break;
    case 9:
        setCursor(m_zoomGrip == ZoomGrip::Move ? Qt::SizeAllCursor
                  : m_zoomGrip == ZoomGrip::TopLeft || m_zoomGrip == ZoomGrip::BottomRight ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
        break;
    default:
        setCursor(Qt::CrossCursor);
        break;
    }
}

} // namespace finily
