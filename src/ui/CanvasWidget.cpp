#include <QFile>
#include <QDir>
#include "CanvasWidget.h"
#include "GpuCanvasSurface.h"
#include "CanvasWidgetInternal.h"
#include "core/Utils.h"
#include "engine/PdfPageCache.h"
#include "engine/GeometryEngine.h"
#include "engine/HandwritingOcrEngine.h"
#include "engine/InkEngine.h"
#include "engine/MathOcrEngine.h"
#include "engine/OcrModelDownloader.h"
#include "ui/editor/EditorTheme.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFocusEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointingDevice>
#include <QResizeEvent>
#include <QTabletEvent>
#include <QUrl>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <thread>

namespace finily {

namespace {

using BankKey = CanvasWidget::BankKey;

QString bankSettingsPrefix(BankKey key) {
    switch (key) {
    case BankKey::Pen:
        return QStringLiteral("bank/pen");
    case BankKey::Highlighter:
        return QStringLiteral("bank/highlighter");
    case BankKey::Eraser:
        return QStringLiteral("bank/eraser");
    case BankKey::Laser:
        return QStringLiteral("bank/laser");
    }
    return QStringLiteral("bank/pen");
}

ToolStrokeBank defaultToolBank(BankKey key) {
    ToolStrokeBank bank;
    switch (key) {
    case BankKey::Pen:
        bank.widths = {1.2, 2.4, 4.5};
        bank.activeSlot = 1;
        bank.palette = {
            QColor(QStringLiteral("#18181B")),
            QColor(QStringLiteral("#2563EB")),
            QColor(QStringLiteral("#DC2626")),
            QColor(QStringLiteral("#16A34A")),
            QColor(QStringLiteral("#D97706")),
            QColor(QStringLiteral("#7C3AED")),
            QColor(QStringLiteral("#0EA5E9")),
            QColor(QStringLiteral("#EC4899")),
            QColor(QStringLiteral("#14B8A6")),
            QColor(QStringLiteral("#78716C")),
        };
        break;
    case BankKey::Highlighter:
        bank.widths = {6.0, 10.0, 16.0};
        bank.activeSlot = 1;
        bank.palette = {
            QColor(QStringLiteral("#FACC15")),
            QColor(QStringLiteral("#86EFAC")),
            QColor(QStringLiteral("#93C5FD")),
            QColor(QStringLiteral("#F9A8D4")),
            QColor(QStringLiteral("#FDBA74")),
            QColor(QStringLiteral("#C4B5FD")),
            QColor(QStringLiteral("#67E8F9")),
            QColor(QStringLiteral("#BEF264")),
            QColor(QStringLiteral("#FDA4AF")),
            QColor(QStringLiteral("#CBD5E1")),
        };
        break;
    case BankKey::Eraser:
        bank.widths = {8.0, 16.0, 28.0};
        bank.activeSlot = 1;
        break;
    case BankKey::Laser:
        bank.widths = {3.0, 4.0, 6.0};
        bank.activeSlot = 1;
        bank.palette = {
            QColor(QStringLiteral("#EF4444")),
            QColor(QStringLiteral("#22C55E")),
            QColor(QStringLiteral("#3B82F6")),
            QColor(QStringLiteral("#F59E0B")),
            QColor(QStringLiteral("#EC4899")),
            QColor(QStringLiteral("#8B5CF6")),
            QColor(QStringLiteral("#06B6D4")),
            QColor(QStringLiteral("#F97316")),
        };
        break;
    }
    return bank;
}

ToolStrokeBank loadBankFromSettings(QSettings& settings, BankKey key) {
    ToolStrokeBank bank = defaultToolBank(key);
    const QString prefix = bankSettingsPrefix(key);
    const QVariantList rawWidths = settings.value(prefix + QStringLiteral("/widths")).toList();
    if (rawWidths.size() == 3) {
        for (int i = 0; i < 3; ++i) {
            bool ok = false;
            const double val = rawWidths.at(i).toDouble(&ok);
            if (ok && isFinite(val))
                bank.widths[size_t(i)] = std::clamp(val, 0.15, 200.0);
        }
    }
    bank.activeSlot = std::clamp(settings.value(prefix + QStringLiteral("/activeSlot"), bank.activeSlot).toInt(), 0, 2);
    const QStringList rawPalette = settings.value(prefix + QStringLiteral("/palette")).toStringList();
    if (!rawPalette.isEmpty()) {
        QVector<QColor> loaded;
        loaded.reserve(rawPalette.size());
        for (const QString& hex : rawPalette) {
            const QColor c(hex);
            if (c.isValid())
                loaded.append(c);
        }
        if (!loaded.isEmpty()) {
            for (const QColor& defCol : std::as_const(bank.palette)) {
                if (loaded.size() >= bank.palette.size())
                    break;
                if (!loaded.contains(defCol))
                    loaded.append(defCol);
            }
            bank.palette = std::move(loaded);
        }
    }
    if (!bank.palette.isEmpty()) {
        bank.activeColorIndex = std::clamp(
            settings.value(prefix + QStringLiteral("/activeColorIndex"), bank.activeColorIndex).toInt(),
            0, int(bank.palette.size()) - 1);
    } else {
        bank.activeColorIndex = 0;
    }
    return bank;
}

void writeBankToSettings(QSettings& settings, BankKey key, const ToolStrokeBank& bank) {
    const QString prefix = bankSettingsPrefix(key);
    QVariantList widthList;
    widthList.reserve(3);
    for (double w : bank.widths)
        widthList.append(w);
    settings.setValue(prefix + QStringLiteral("/widths"), widthList);
    settings.setValue(prefix + QStringLiteral("/activeSlot"), std::clamp(bank.activeSlot, 0, 2));
    QStringList hexList;
    hexList.reserve(bank.palette.size());
    for (const QColor& c : bank.palette)
        hexList.append(c.name(QColor::HexRgb));
    settings.setValue(prefix + QStringLiteral("/palette"), hexList);
    settings.setValue(prefix + QStringLiteral("/activeColorIndex"), bank.activeColorIndex);
}

int sanitizeLaserDuration(int ms) {
    if (ms >= 3000)
        return 4000;
    if (ms >= 1500)
        return 2000;
    return 1000;
}

} // namespace

CanvasWidget::CanvasWidget(QWidget* parent)
    : QWidget(parent)
    , m_stabilizerFilter(std::make_unique<VelocityGaussianStabilizer>()) {
    setAttribute(Qt::WA_OpaquePaintEvent);
    setAttribute(Qt::WA_StaticContents);
    setAttribute(Qt::WA_TabletTracking);
    setMouseTracking(true);
    setAcceptDrops(true);
    connect(&PdfPageCache::instance(), &PdfPageCache::pageRendered, this,
            [this](const QString& path, int) {
                for (const auto& im : m_doc.images()) {
                    if (im.isPdfPage && im.pdfSourcePath == path) {
                        invalidateStaticCache();
                        return;
                    }
                }
            });

    // Descarga automática de modelos ONNX (LaTeX / Letra) tras 8 min sin usar OCR
    // para liberar >1 GB de RAM en sesiones largas; se recargan solos al volver a usarlos.
    m_ocrIdleUnloadTimer = new QTimer(this);
    m_ocrIdleUnloadTimer->setSingleShot(true);
    m_ocrIdleUnloadTimer->setInterval(8 * 60 * 1000);
    connect(m_ocrIdleUnloadTimer, &QTimer::timeout, this, [this] {
        if (m_mathOcrBusy || m_textOcrBusy || !m_pendingSmartCalcs.isEmpty()) {
            m_ocrIdleUnloadTimer->start();
            return;
        }
        std::thread([] {
            MathOcrEngine::instance().unloadModel();
            HandwritingOcrEngine::instance().unloadModel();
        }).detach();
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
    connect(m_viewportSettleTimer, &QTimer::timeout, this, &CanvasWidget::invalidateStaticCache);

    m_holdTimer = new QTimer(this);
    m_holdTimer->setSingleShot(true);
    m_holdTimer->setInterval(380);
    connect(m_holdTimer, &QTimer::timeout, this, &CanvasWidget::triggerHoldToShape);

    m_laserTimer = new QTimer(this);
    m_laserTimer->setInterval(25);
    connect(m_laserTimer, &QTimer::timeout, this, [this] {
        const auto now = nowMs();
        if (m_mode == InteractionMode::LaserTrail) {
            updateLaserDirtyRect();
            return;
        }
        const int maxAge = (m_laserMode == LaserMode::Dot) ? 180 : std::max(100, m_laserDurationMs);
        if (m_laserDotFading && now - m_laserDotReleaseMs >= maxAge) {
            m_laserTrail.clear();
            m_laserDotFading = false;
            m_laserTimer->stop();
        }
        updateLaserDirtyRect();
    });

    m_zoomAnimation = new QVariantAnimation(this);
    m_zoomAnimation->setDuration(140);
    m_zoomAnimation->setEasingCurve(QEasingCurve::OutCubic);
    m_zoomAnimation->setStartValue(0.0);
    m_zoomAnimation->setEndValue(1.0);
    connect(m_zoomAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        const double t = value.toDouble();
        m_doc.viewport() = {
            m_zoomStart.x + (m_zoomTarget.x - m_zoomStart.x) * t,
            m_zoomStart.y + (m_zoomTarget.y - m_zoomStart.y) * t,
            m_zoomStart.zoom + (m_zoomTarget.zoom - m_zoomStart.zoom) * t
        };
        emit viewportChanged(m_doc.viewport().zoom);
        update();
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

    // Autoguardado diferido: se agrupan los cambios y se escribe 3.5 s después
    // del último, nunca en mitad de un trazo (evita picos continuos en clase/Meet).
    m_autosaveTimer = new QTimer(this);
    m_autosaveTimer->setSingleShot(true);
    m_autosaveTimer->setInterval(3500);
    connect(m_autosaveTimer, &QTimer::timeout, this, [this] {
        if (m_mode != InteractionMode::None) {
            m_autosaveTimer->start(3500);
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
        emit toastRequested(pack == OcrModelPack::Math
                                ? QStringLiteral("Descargando modelo matemático (primera vez)…")
                                : QStringLiteral("Descargando modelo de escritura (primera vez)…"));
    });
    connect(&ocrDownloader, &OcrModelDownloader::downloadProgress, this,
            [this](OcrModelPack pack, int percent, qint64 /*received*/, qint64 /*total*/) {
                emit toastRequested(pack == OcrModelPack::Math
                                        ? QStringLiteral("Descargando modelo matemático (%1%)…").arg(percent)
                                        : QStringLiteral("Descargando modelo de escritura (%1%)…").arg(percent));
            });
    connect(&ocrDownloader, &OcrModelDownloader::downloadFinished, this, [this](OcrModelPack pack) {
        if (pack == OcrModelPack::Math) {
            const bool runPending = m_pendingMathOcrAfterDownload;
            m_pendingMathOcrAfterDownload = false;
            m_smartCalcOcrWarningShown = false;
            emit toastRequested(QStringLiteral("Modelo matemático listo ✓"));
            if (runPending && m_mode == InteractionMode::None && !m_selectedStrokeIds.isEmpty())
                convertSelectionToLatex();
        } else {
            const bool runPending = m_pendingTextOcrAfterDownload;
            m_pendingTextOcrAfterDownload = false;
            emit toastRequested(QStringLiteral("Modelo de escritura listo ✓"));
            if (runPending && m_mode == InteractionMode::None && !m_selectedStrokeIds.isEmpty())
                convertSelectionToText();
        }
    });
    connect(&ocrDownloader, &OcrModelDownloader::downloadFailed, this,
            [this](OcrModelPack pack, const QString& error) {
                if (pack == OcrModelPack::Math)
                    m_pendingMathOcrAfterDownload = false;
                else
                    m_pendingTextOcrAfterDownload = false;
                emit toastRequested(QStringLiteral("Error al descargar modelo OCR: ") + error);
            });
}

CanvasWidget::~CanvasWidget() {
    finishTextEditor(false);
    m_autosaveTimer->stop();
    waitForAutosave();
    writeAutosaveNow(false);
}

void CanvasWidget::setTool(ToolType tool) {
    if (tool == ToolType::Ballpoint) {
        setTool(ToolType::Pen);
        setPenTip(int(PenTip::Ballpoint));
        return;
    }
    clearPenCursor();
    clearEraserCursor();
    const bool hadRadial = m_radialOpen;
    m_radialOpen = false;
    finishTextEditor(true);
    if (m_tool == ToolType::Select && tool != m_tool && m_mode != InteractionMode::None)
        cancelInteraction();
    if (m_polylineActive && tool != m_tool)
        finishActivePolyline();
    if ((hasLassoSelection() || hasSelectedImage()) && tool != ToolType::Lasso && tool != ToolType::Select)
        clearSelection();
    if (tool == ToolType::Lasso && m_tool != ToolType::Lasso)
        clearSelection();
    if (tool == ToolType::Select && m_tool == ToolType::Lasso && hasLassoSelection())
        clearSelection();
    if (tool == ToolType::Pen || tool == ToolType::Ballpoint)
        m_lastWriteTool = tool;
    m_tool = tool;
    syncActiveToolFromBank();
    if (tool == ToolType::Polyline && m_linePattern == LinePattern::Dimension)
        m_linePattern = LinePattern::Solid;
    if (tool != ToolType::Text && tool != ToolType::Lasso && tool != ToolType::Select
        && tool != ToolType::Shape && tool != ToolType::Polyline
        && tool != ToolType::Pen && tool != ToolType::Ballpoint) {
        clearSelection();
    }
    updateCursorShape();
    if (hadRadial)
        update(radialMenuRect());
    emit stateChanged();
}

void CanvasWidget::setShapeKind(ShapeKind kind) {
    m_shapeKind = kind;
    emit stateChanged();
}

void CanvasWidget::setPolygonSides(int sides) {
    m_polygonSides = std::clamp(sides, 3, 12);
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
    style = std::clamp(style, 0, 2);
    if (m_cursorStyle == style)
        return;
    m_cursorStyle = style;
    writeAppSetting(QStringLiteral("ink/cursorStyle"), style);
    clearPenCursor();
    emit stateChanged();
}

void CanvasWidget::setShadeOpacity(double opacity) {
    if (!isFinite(opacity))
        return;
    const double clamped = std::clamp(opacity, 0.10, 1.0);
    if (std::abs(m_shadeOpacity - clamped) < 1e-6)
        return;
    m_shadeOpacity = clamped;
    writeAppSetting(QStringLiteral("fill/opacity"), clamped);
    emit stateChanged();
}

void CanvasWidget::setPenTip(int tip) {
    tip = std::clamp(tip, 0, int(PenTip::Count) - 1);
    m_penTip = tip;
    if (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint) {
        m_tool = ToolType::Pen;
        m_lastWriteTool = ToolType::Pen;
        syncActiveToolFromBank();
    }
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
    if (m_lassoFilter.ink == filter.ink
        && m_lassoFilter.shapes == filter.shapes
        && m_lassoFilter.media == filter.media) {
        return;
    }
    m_lassoFilter = filter;
    writeAppSetting(QStringLiteral("lasso/grabInk"), filter.ink);
    writeAppSetting(QStringLiteral("lasso/grabShapes"), filter.shapes);
    writeAppSetting(QStringLiteral("lasso/grabMedia"), filter.media);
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
    if (m_eraserTargets.ink == targets.ink
        && m_eraserTargets.highlighter == targets.highlighter
        && m_eraserTargets.shapes == targets.shapes) {
        return;
    }
    m_eraserTargets = targets;
    m_eraserOnlyHighlight = !targets.ink && targets.highlighter && !targets.shapes;
    m_eraserPreserveShapes = !targets.shapes;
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
        const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
        m_textEditor->applyTextStyle(m_doc.viewport().zoom, color, theme.accent);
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
        if (key == BankKey::Pen) {
            m_penTipWidths[size_t(std::clamp(m_penTip, 0, int(PenTip::Count) - 1))] = width;
            writeAppSetting(QStringLiteral("ink/penTipWidth%1").arg(m_penTip), width);
        }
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
    m_stabilizerFilter->setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);
    writeAppSetting(QStringLiteral("ink/stabilizer"), clamped);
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

bool CanvasWidget::isCurrentSheetDark() const {
    return effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground()).isDark;
}

CanvasWidget::BankKey CanvasWidget::bankKeyForTool(ToolType tool) {
    switch (tool) {
    case ToolType::Highlighter:
        return BankKey::Highlighter;
    case ToolType::Eraser:
        return BankKey::Eraser;
    case ToolType::Laser:
        return BankKey::Laser;
    default:
        return BankKey::Pen;
    }
}

const ToolStrokeBank& CanvasWidget::bankForKey(BankKey key) const {
    switch (key) {
    case BankKey::Pen:
        return m_penBank;
    case BankKey::Highlighter:
        return m_highlighterBank;
    case BankKey::Eraser:
        return m_eraserBank;
    case BankKey::Laser:
        return m_laserBank;
    }
    return m_penBank;
}

ToolStrokeBank& CanvasWidget::bankForKey(BankKey key) {
    switch (key) {
    case BankKey::Pen:
        return m_penBank;
    case BankKey::Highlighter:
        return m_highlighterBank;
    case BankKey::Eraser:
        return m_eraserBank;
    case BankKey::Laser:
        return m_laserBank;
    }
    return m_penBank;
}

void CanvasWidget::saveToolBank(BankKey key) const {
    auto settings = appSettings();
    writeBankToSettings(*settings, key, bankForKey(key));
}

QColor CanvasWidget::resolvedColorForBank(BankKey key) const {
    const auto& bank = bankForKey(key);
    if (bank.palette.isEmpty())
        return m_color;
    const int idx = std::clamp(bank.activeColorIndex, 0, int(bank.palette.size()) - 1);
    const QColor& stored = bank.palette.at(idx);
    if (key == BankKey::Pen)
        return resolveAdaptableInkColor(stored, isCurrentSheetDark());
    return stored;
}

void CanvasWidget::refreshActiveColorFromTheme() {
    m_laserColor = resolvedColorForBank(BankKey::Laser);
    const BankKey key = bankKeyForTool(m_tool);
    if (key == BankKey::Eraser)
        m_color = resolvedColorForBank(BankKey::Pen);
    else
        m_color = resolvedColorForBank(key);
}

void CanvasWidget::syncActiveToolFromBank() {
    const BankKey key = bankKeyForTool(m_tool);
    const auto& bank = bankForKey(key);
    const int slot = std::clamp(bank.activeSlot, 0, 2);
    if (key == BankKey::Eraser) {
        m_eraserSize = bank.widths[size_t(slot)];
    } else if (key == BankKey::Laser) {
        m_laserColor = resolvedColorForBank(BankKey::Laser);
        m_color = m_laserColor;
    } else {
        m_size = bank.widths[size_t(slot)];
        m_color = resolvedColorForBank(key);
    }
}

void CanvasWidget::loadToolBanksAndSettings() {
    auto settings = appSettings();
    m_penBank = loadBankFromSettings(*settings, BankKey::Pen);
    m_highlighterBank = loadBankFromSettings(*settings, BankKey::Highlighter);
    m_eraserBank = loadBankFromSettings(*settings, BankKey::Eraser);
    m_laserBank = loadBankFromSettings(*settings, BankKey::Laser);

    m_showAutoMeasurements = settings->value(QStringLiteral("ink/showAutoMeasurements"), false).toBool();
    m_cursorStyle = std::clamp(settings->value(QStringLiteral("ink/cursorStyle"), 0).toInt(), 0, 2);
    m_penTip = std::clamp(settings->value(QStringLiteral("ink/penTip"), 1).toInt(), 0, int(PenTip::Count) - 1);
    const std::array<double, 5> defaultTipWidths{1.4, 2.4, 2.2, 4.6, 3.2};
    for (int i = 0; i < int(PenTip::Count); ++i) {
        m_penTipWidths[size_t(i)] = std::clamp(
            settings->value(QStringLiteral("ink/penTipWidth%1").arg(i), defaultTipWidths[size_t(i)]).toDouble(),
            0.3, 20.0);
    }
    m_shadeOpacity = std::clamp(settings->value(QStringLiteral("fill/opacity"), 0.70).toDouble(), 0.10, 1.0);
    if (const QString savedRectFill = settings->value(QStringLiteral("shape/rectFillColor")).toString(); !savedRectFill.isEmpty()) {
        const QColor c(savedRectFill);
        if (c.isValid())
            m_rectFillColor = c;
    }
    m_rectFillOpacity = std::clamp(settings->value(QStringLiteral("shape/rectFillOpacity"), 0.22).toDouble(), 0.08, 1.0);
    m_lastTextFontSize = std::clamp(settings->value(QStringLiteral("text/fontSize"), 22.0).toDouble(), 10.0, 96.0);
    m_tipPredictionEnabled = true;
    m_fountainFlickEnabled = true;
    m_smartCalcEnabled = settings->value(QStringLiteral("ink/smartCalc"), false).toBool();
    m_highlighterTip = std::clamp(settings->value(QStringLiteral("ink/highlighterTip"), 0).toInt(), 0, 2);
    m_highlighterSnapToText = settings->value(QStringLiteral("ink/highlighterSnapToText"), true).toBool();
    m_hlDrawBehindInk = true;
    m_hlStraightenOnRelease = false;
    m_hlRoundTip = false;
    m_stabilizer =
        std::clamp(settings->value(QStringLiteral("ink/stabilizer"), kStabilizerPresetValues[1]).toDouble(), 0.0, 1.0);
    m_stabilizerFilter->setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);
    if (const auto custom = readCustomPressureCurve()) {
        m_pressureProfile = PressureProfile::Custom;
        m_pressureCurve = *custom;
    }
    double loadedPressure =
        settings->value(QStringLiteral("ink/pressureSensitivity"), kPressurePresetValues[1]).toDouble();
    if (!isFinite(loadedPressure) || loadedPressure < kPressurePresetValues[0] - 1e-3) {
        // Migración de versiones anteriores donde "Trazo uniforme" guardaba 0.0:
        // el selector actual (Suave/Normal/Firme) ya no permite 0.0 y mostraba "Suave" con presión desactivada.
        loadedPressure = kPressurePresetValues[1];
        settings->setValue(QStringLiteral("ink/pressureSensitivity"), loadedPressure);
    }
    m_pressureSensitivity = std::clamp(loadedPressure, 0.0, 1.0);
    m_highlighterOpacity =
        std::clamp(settings->value(QStringLiteral("ink/highlighterOpacity"), 0.35).toDouble(), 0.15, 0.90);

    m_eraserPreserveShapes = settings->value(QStringLiteral("ink/eraserPreserveShapes"), false).toBool();
    m_eraserOnlyHighlight = settings->value(QStringLiteral("ink/eraserOnlyHighlight"), false).toBool();
    const int savedEraserMode = settings->value(QStringLiteral("eraser/mode"), int(EraserMode::Stroke)).toInt();
    m_eraserMode = (savedEraserMode == int(EraserMode::Partial)) ? EraserMode::Partial : EraserMode::Stroke;
    if (settings->contains(QStringLiteral("eraser/targetInk"))
        || settings->contains(QStringLiteral("eraser/targetHighlighter"))
        || settings->contains(QStringLiteral("eraser/targetShapes"))) {
        m_eraserTargets.ink = settings->value(QStringLiteral("eraser/targetInk"), true).toBool();
        m_eraserTargets.highlighter = settings->value(QStringLiteral("eraser/targetHighlighter"), true).toBool();
        m_eraserTargets.shapes = settings->value(QStringLiteral("eraser/targetShapes"), true).toBool();
        m_eraserOnlyHighlight = !m_eraserTargets.ink && m_eraserTargets.highlighter && !m_eraserTargets.shapes;
        m_eraserPreserveShapes = !m_eraserTargets.shapes;
    } else {
        m_eraserTargets.ink = !m_eraserOnlyHighlight;
        m_eraserTargets.highlighter = true;
        m_eraserTargets.shapes = !m_eraserOnlyHighlight && !m_eraserPreserveShapes;
    }

    m_lassoFilter.ink = settings->value(QStringLiteral("lasso/grabInk"), true).toBool();
    m_lassoFilter.shapes = settings->value(QStringLiteral("lasso/grabShapes"), true).toBool();
    m_lassoFilter.media = settings->value(QStringLiteral("lasso/grabMedia"), true).toBool();
    m_lassoRectMode = false;

    m_laserMode = LaserMode::Trail;
    m_laserDurationMs = sanitizeLaserDuration(settings->value(QStringLiteral("laser/durationMs"), 1000).toInt());

    m_autoShapeOptions.line = settings->value(QStringLiteral("autoShape/line"), true).toBool();
    m_autoShapeOptions.curve = settings->value(QStringLiteral("autoShape/curve"), true).toBool();
    m_autoShapeOptions.circle = settings->value(QStringLiteral("autoShape/circle"), true).toBool();
    m_autoShapeOptions.triangle = settings->value(QStringLiteral("autoShape/triangle"), true).toBool();
    m_autoShapeOptions.rectangle = settings->value(QStringLiteral("autoShape/rectangle"), true).toBool();
    m_autoShapeOptions.quadrilateral = settings->value(QStringLiteral("autoShape/quadrilateral"), true).toBool();
    m_autoShapeOptions.polygon = settings->value(QStringLiteral("autoShape/polygon"), true).toBool();
    m_autoShapeOptions.radical = settings->value(QStringLiteral("autoShape/radical"), true).toBool();
    m_autoShapeOptions.rightAngleL = settings->value(QStringLiteral("autoShape/rightAngleL"), true).toBool();
    m_holdToShapeEnabled = settings->value(QStringLiteral("autoShape/holdToShape"), true).toBool();
    m_holdToShapeDelayMs = std::clamp(settings->value(QStringLiteral("autoShape/holdDelayMs"), 380).toInt(), 150, 1000);

    m_gestureOptions.angleArc = settings->value(QStringLiteral("gesture/angleArc"), true).toBool();
    m_gestureOptions.rightAngle = settings->value(QStringLiteral("gesture/rightAngle"), true).toBool();
    m_gestureOptions.freehandArrow = false;
    m_gestureOptions.attachArrowhead = false;
    m_gestureOptions.dividerDot = false;
    m_gestureOptions.edgeMarks = false;
    m_gestureOptions.holdEdgeMenu = false;

    m_smartGuideOptions.enabled = settings->value(QStringLiteral("smartGuide/enabled"), true).toBool();
    m_smartGuideOptions.snapKeyPoints = settings->value(QStringLiteral("smartGuide/snapKeyPoints"), true).toBool();
    m_smartGuideOptions.orthoPerpGuides = settings->value(QStringLiteral("smartGuide/orthoPerpGuides"), true).toBool();
    m_smartGuideOptions.alignXY = settings->value(QStringLiteral("smartGuide/alignXY"), true).toBool();
    m_smartGuidesEnabled = m_smartGuideOptions.enabled;

    auto readTabletAction = [&](const QString& key, TabletAction def) {
        const int raw = settings->value(key, int(def)).toInt();
        if (raw >= int(TabletAction::None) && raw <= int(TabletAction::PrevPage))
            return static_cast<TabletAction>(raw);
        return def;
    };
    m_stylusLowerAction = readTabletAction(QStringLiteral("tablet/lowerAction"), TabletAction::LastWriteTool);
    m_stylusUpperAction = readTabletAction(QStringLiteral("tablet/upperAction"), TabletAction::Eraser);
    m_stylusEraserTipEnabled = settings->value(QStringLiteral("tablet/eraserTipEnabled"), true).toBool();
    m_swapPenButtons = settings->value(QStringLiteral("tablet/swapPenButtons"), false).toBool();
    m_radialMenuEnabled = settings->value(QStringLiteral("tablet/radialMenuEnabled"), true).toBool();
    m_stylusOnlyNavigation = false;
    const bool palmDef = settings->contains(QStringLiteral("tablet/palmRejection"))
        ? settings->value(QStringLiteral("tablet/palmRejection"), true).toBool()
        : settings->value(QStringLiteral("ink/palmRejection"), true).toBool();
    m_palmRejectionEnabled = palmDef;
    m_contactFilterLevel =
        std::clamp(settings->value(QStringLiteral("tablet/contactFilter"), 1).toInt(), 0, 2);

    m_holdTimer->setInterval(m_holdToShapeDelayMs);
    m_eraserSize = m_eraserBank.widths[std::clamp(m_eraserBank.activeSlot, 0, 2)];
    syncActiveToolFromBank();
    refreshActiveColorFromTheme();
}

std::array<double, 3> CanvasWidget::toolWidths(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).widths;
}

int CanvasWidget::activeWidthSlot(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).activeSlot;
}

void CanvasWidget::setToolWidthSlot(ToolType tool, int slot) {
    slot = std::clamp(slot, 0, 2);
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    bank.activeSlot = slot;
    saveToolBank(key);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

void CanvasWidget::setToolFineWidth(ToolType tool, double mm) {
    if (!isFinite(mm))
        return;
    const double clamped = std::clamp(mm, 0.15, 200.0);
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    const int slot = std::clamp(bank.activeSlot, 0, 2);
    bank.widths[size_t(slot)] = clamped;
    saveToolBank(key);
    if (key == BankKey::Pen) {
        m_penTipWidths[size_t(std::clamp(m_penTip, 0, int(PenTip::Count) - 1))] = clamped;
        writeAppSetting(QStringLiteral("ink/penTipWidth%1").arg(m_penTip), clamped);
    }
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

QVector<QColor> CanvasWidget::toolPalette(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).palette;
}

int CanvasWidget::activeColorIndex(ToolType tool) const {
    return bankForKey(bankKeyForTool(tool)).activeColorIndex;
}

void CanvasWidget::setToolColorIndex(ToolType tool, int idx) {
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    if (bank.palette.isEmpty())
        return;
    idx = std::clamp(idx, 0, int(bank.palette.size()) - 1);
    bank.activeColorIndex = idx;
    saveToolBank(key);
    if (key == BankKey::Laser)
        m_laserColor = resolvedColorForBank(BankKey::Laser);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

void CanvasWidget::setCustomSwatchColor(ToolType tool, const QColor& color) {
    if (!color.isValid())
        return;
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    if (bank.palette.isEmpty()) {
        bank.palette.append(color);
        bank.activeColorIndex = 0;
    } else {
        const int idx = std::clamp(bank.activeColorIndex, 0, int(bank.palette.size()) - 1);
        bank.palette[idx] = color;
        bank.activeColorIndex = idx;
    }
    saveToolBank(key);
    if (key == BankKey::Laser)
        m_laserColor = resolvedColorForBank(BankKey::Laser);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    clearPenCursor();
    updateCursorShape();
    update();
    emit stateChanged();
}

void CanvasWidget::setToolPalette(ToolType tool, const QVector<QColor>& palette) {
    QVector<QColor> cleaned;
    cleaned.reserve(palette.size());
    for (const QColor& c : palette) {
        if (c.isValid())
            cleaned.append(c);
    }
    if (cleaned.isEmpty())
        return;
    const BankKey key = bankKeyForTool(tool);
    auto& bank = bankForKey(key);
    bank.palette = std::move(cleaned);
    bank.activeColorIndex = std::clamp(bank.activeColorIndex, 0, int(bank.palette.size()) - 1);
    saveToolBank(key);
    if (key == BankKey::Laser)
        m_laserColor = resolvedColorForBank(BankKey::Laser);
    if (bankKeyForTool(m_tool) == key)
        syncActiveToolFromBank();
    emit stateChanged();
}

void CanvasWidget::setLaserMode(LaserMode mode) {
    if (m_laserMode == mode)
        return;
    m_laserMode = mode;
    m_laserDotFading = false;
    m_laserTrail.clear();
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
    settings->setValue(QStringLiteral("autoShape/polygon"), opts.polygon);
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

void CanvasWidget::setHighlighterDrawBehindInk(bool behind) {
    if (m_hlDrawBehindInk == behind)
        return;
    m_hlDrawBehindInk = behind;
    writeAppSetting(QStringLiteral("highlighter/drawBehindInk"), behind);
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
    writeAppSetting(QStringLiteral("tablet/contactFilter"), m_contactFilterLevel);
}

void CanvasWidget::setPalmRejectionEnabled(bool enabled) {
    if (m_palmRejectionEnabled == enabled)
        return;
    m_palmRejectionEnabled = enabled;
    writeAppSetting(QStringLiteral("tablet/palmRejection"), enabled);
    emit stateChanged();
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

void CanvasWidget::setRadialMenuEnabled(bool enabled) {
    if (m_radialMenuEnabled == enabled)
        return;
    m_radialMenuEnabled = enabled;
    writeAppSetting(QStringLiteral("tablet/radialMenuEnabled"), enabled);
    if (!enabled && m_radialOpen) {
        m_radialOpen = false;
        updateCursorShape();
        update(radialMenuRect());
    }
    emit stateChanged();
}

void CanvasWidget::setThemeId(ThemeId id) {
    clearPenCursor();
    if (m_doc.customBackground().isValid()) {
        NotebookSession session = m_doc.exportSession();
        session.themeId = id;
        session.customBackground = QColor();
        session.dirty = true;
        m_doc.importSession(session);
    } else {
        m_doc.setThemeId(id);
    }
    // Si la página actual tenía un fondo fijo (p. ej. hoja de apuntes blanca), limpiar para aplicar el nuevo color.
    if (m_doc.currentPage().backdrop.has_value())
        m_doc.currentPage().backdrop.reset();
    refreshActiveColorFromTheme();
    invalidateStaticCache();
    saveAutosave();
    emit pageStructureChanged();
    emit stateChanged();
}

void CanvasWidget::setCustomBackground(const QColor& color) {
    const QColor normalized = color.isValid() ? color : QColor();
    if (m_doc.customBackground() == normalized && !m_doc.currentPage().backdrop.has_value())
        return;
    clearPenCursor();
    NotebookSession session = m_doc.exportSession();
    session.customBackground = normalized;
    session.dirty = true;
    m_doc.importSession(session);
    if (m_doc.currentPage().backdrop.has_value())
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

void CanvasWidget::clampFiniteViewport() {
    if (width() <= 0 || height() <= 0)
        return;
    const QRectF sheet = activeFiniteSheetRect();
    if (sheet.isEmpty())
        return;

    Viewport& vp = m_doc.viewport();
    constexpr double marginX = 72.0;
    constexpr double marginTop = 108.0;    // Deja el borde superior libre bajo la barra (84 px)
    constexpr double marginBottom = 72.0;
    constexpr double centerShiftY = kEditorCenterShiftY;
    const double availW = std::max(240.0, width() - marginX * 2.0 - 12.0);
    const double availH = std::max(200.0, height() - (marginTop + marginBottom));
    Q_UNUSED(availW);
    Q_UNUSED(availH);
    // Se puede alejar libremente (la hoja queda centrada); antes el mínimo era "ajustar a pantalla".
    vp.zoom = std::clamp(vp.zoom, 0.2, 20.0);

    const double sheetW = sheet.width() * vp.zoom;
    const double sheetH = sheet.height() * vp.zoom;

    if (sheetW <= width() - marginX * 2.0) {
        vp.x = width() / 2.0 - sheet.center().x() * vp.zoom;
    } else {
        const double maxX = marginX - sheet.left() * vp.zoom;
        const double minX = (width() - marginX) - sheet.right() * vp.zoom;
        vp.x = std::clamp(vp.x, std::min(minX, maxX), std::max(minX, maxX));
    }

    if (sheetH <= height() - (marginTop + marginBottom)) {
        vp.y = height() / 2.0 + centerShiftY - sheet.center().y() * vp.zoom;
    } else {
        const double maxY = marginTop - sheet.top() * vp.zoom;
        const double minY = (height() - marginBottom) - sheet.bottom() * vp.zoom;
        vp.y = std::clamp(vp.y, std::min(minY, maxY), std::max(minY, maxY));
    }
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

void CanvasWidget::zoomByFactor(double factor, const QPointF& anchor) {
    if (!isFinite(factor) || factor <= 0.0)
        return;
    m_zoomAnimation->stop();
    clearPenCursor();
    const auto world = screenToWorld(anchor);
    Viewport& vp = m_doc.viewport();
    vp.zoom = std::clamp(vp.zoom * factor, 0.2, 20.0);
    vp.x = anchor.x() - world.x() * vp.zoom;
    vp.y = anchor.y() - world.y() * vp.zoom;
    clampFiniteViewport();
    if (!m_staticCacheDirty && !m_staticCache.isNull() && m_cacheViewport.zoom > 0.0
        && !hasSelection() && !m_hasActiveStroke && !m_hasActiveShape && m_viewportSettleTimer) {
        m_viewportSettleTimer->start(90);
        update();
    } else {
        if (m_viewportSettleTimer)
            m_viewportSettleTimer->stop();
        invalidateStaticCache();
    }
    emit viewportChanged(vp.zoom);
}

void CanvasWidget::animateViewport(const Viewport& target) {
    clearPenCursor();
    m_zoomAnimation->stop();
    m_zoomStart = m_doc.viewport();
    m_zoomTarget = target;
    m_zoomAnimation->start();
}

void CanvasWidget::animateZoom(double factor) {
    const QPointF anchor = rect().center();
    const Viewport base = m_zoomAnimation->state() == QAbstractAnimation::Running
        ? m_zoomTarget
        : m_doc.viewport();
    const QPointF world((anchor.x() - base.x) / base.zoom, (anchor.y() - base.y) / base.zoom);
    const double zoom = std::clamp(base.zoom * factor, 0.2, 20.0);
    Viewport target{anchor.x() - world.x() * zoom, anchor.y() - world.y() * zoom, zoom};
    if (!activeFiniteSheetRect().isEmpty()) {
        m_doc.viewport() = target;
        clampFiniteViewport();
        target = m_doc.viewport();
        m_doc.viewport() = base;
    }
    animateViewport(target);
}

void CanvasWidget::zoomIn() {
    animateZoom(1.18);
}

void CanvasWidget::zoomOut() {
    animateZoom(1.0 / 1.18);
}

void CanvasWidget::resetViewport() {
    Viewport target;
    const QSize avail = availableViewportSize();
    for (const auto& image : m_doc.images()) {
        if (image.isPdfPage && !image.rect.isEmpty()) {
            target = fittedPdfViewport(image.rect, avail);
            animateViewport(target);
            saveAutosave();
            return;
        }
    }
    if (m_doc.pageFormat() != PageFormat::Infinite)
        target = fittedSheetViewport(m_doc.pageFormat(), avail);
    animateViewport(target);
    saveAutosave();
}

void CanvasWidget::setRightPanelInset(int px) {
    px = std::max(0, px);
    if (m_rightPanelInset == px)
        return;
    const QSize prevAvail(std::max(240, width() - m_rightPanelInset), height());
    const int delta = px - m_rightPanelInset;
    m_rightPanelInset = px;
    if (size().isEmpty())
        return;
    const QSize nextAvail = availableViewportSize();

    const auto& imgs = m_doc.images();
    const auto pdf = std::find_if(imgs.cbegin(), imgs.cend(), [](const auto& image) {
        return image.isPdfPage && !image.rect.isEmpty();
    });
    if (pdf != imgs.cend()) {
        const Viewport prevFit = fittedPdfViewport(pdf->rect, prevAvail);
        const Viewport& vp = m_doc.viewport();
        const bool wasFitted = (std::abs(prevFit.x - vp.x) < 2.0
            && std::abs(prevFit.y - vp.y) < 2.0
            && std::abs(prevFit.zoom - vp.zoom) < 0.01) || matchesLastFit(vp);
        if (wasFitted) {
            const Viewport nextFit = fittedPdfViewport(pdf->rect, nextAvail);
            animateViewport(nextFit);
            return;
        }
        // Si el usuario estaba con zoom manual, desplazar suavemente el centro hacia el espacio libre
        Viewport shifted = vp;
        shifted.x -= delta * 0.5;
        animateViewport(shifted);
        return;
    }
    if (m_doc.pageFormat() != PageFormat::Infinite) {
        const Viewport prevFit = fittedSheetViewport(m_doc.pageFormat(), prevAvail);
        const Viewport& vp = m_doc.viewport();
        const bool wasFitted = (std::abs(prevFit.x - vp.x) < 2.0
            && std::abs(prevFit.y - vp.y) < 2.0
            && std::abs(prevFit.zoom - vp.zoom) < 0.01) || matchesLastFit(vp);
        if (wasFitted)
            animateViewport(fittedSheetViewport(m_doc.pageFormat(), nextAvail));
    }
}

void CanvasWidget::resizeEvent(QResizeEvent* event) {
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
    const QSize oldAvail(std::max(240, event->oldSize().width() - m_rightPanelInset), event->oldSize().height());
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
        clampFiniteViewport();
        if (refit)
            rememberFit();
        emit viewportChanged(m_doc.viewport().zoom);
    }
    invalidateStaticCache();
}

void CanvasWidget::openRadialMenu(const QPointF& centerScreen) {
    clearPenCursor();
    clearEraserCursor();
    m_radialOpen = true;
    m_radialHoveredColor = -1;
    QPointF c = centerScreen;
    c.setX(std::clamp(c.x(), 90.0, std::max(90.0, width() - 90.0)));
    c.setY(std::clamp(c.y(), 90.0, std::max(90.0, height() - 90.0)));
    m_radialCenter = c;
    m_radialCursorPos = c;
    updateCursorShape();
    update(radialMenuRect());
}

void CanvasWidget::closeRadialMenu() {
    if (!m_radialOpen)
        return;
    const QRect dirty = radialMenuRect();
    m_radialOpen = false;
    m_radialHoveredColor = -1;
    m_radialHoveredTool = -1;
    updateCursorShape();
    if (!dirty.isEmpty())
        update(dirty);
}

void CanvasWidget::triggerPenOrRadialShortcut() {
    if (m_radialOpen) {
        closeRadialMenu();
        return;
    }
    const qint64 now = nowMs();
    const qint64 dt = now - m_lastPenTriggerMs;
    if (m_radialMenuEnabled && m_mode == InteractionMode::None
        && m_lastPenTriggerMs > 0 && dt >= 70 && dt <= 420) {
        m_lastPenTriggerMs = 0;
        QPointF c;
        if (m_hasHoverScreenPos && rect().contains(m_lastHoverScreenPos.toPoint())) {
            c = m_lastHoverScreenPos;
        } else {
            c = QPointF(mapFromGlobal(QCursor::pos()));
            if (!rect().contains(c.toPoint()))
                c = QPointF(width() / 2.0, height() / 2.0);
        }
        openRadialMenu(c);
    } else {
        m_lastPenTriggerMs = now;
        const ToolType targetPen = (m_lastWriteTool == ToolType::Ballpoint) ? ToolType::Ballpoint : ToolType::Pen;
        setTool(targetPen);
    }
}

bool CanvasWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == qApp && event) {
        if (event->type() == QEvent::TabletEnterProximity) {
            m_inTabletProximity = true;
        } else if (event->type() == QEvent::TabletLeaveProximity
                   || event->type() == QEvent::ApplicationDeactivate) {
            if (event->type() == QEvent::TabletLeaveProximity)
                m_inTabletProximity = false;
            if ((m_tabletTipDown || m_mode != InteractionMode::None) && m_mode != InteractionMode::None) {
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
    static constexpr double kLiftByLevel[3] = {0.025, 0.045, 0.075};
    static constexpr double kRetouchByLevel[3] = {0.05, 0.09, 0.15};
    const double kTipLift = kLiftByLevel[std::clamp(m_contactFilterLevel, 0, 2)];
    const double kTipRetouch = kRetouchByLevel[std::clamp(m_contactFilterLevel, 0, 2)];
    const bool hoverButtonIsReal = !reportsPressure || event->pressure() >= kTipRetouch;
    // La misma tableta emite TabletPress falsos con presión de aire (0.055-0.067) mientras el lápiz
    // planea, y luego arrastra cientos de px con presión <0.07: un trazo fantasma completo. Con
    // herramientas de tinta/figura/borrador el trazo no arranca hasta presión de tinta real (los
    // toques reales empiezan en 0.10-0.5); si nunca llega, no se dibuja nada.
    const bool inkTool = eraserTip || m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
        || m_tool == ToolType::Highlighter || m_tool == ToolType::Shape || m_tool == ToolType::Eraser;
    const bool pressIsReal = !reportsPressure || !inkTool || event->pressure() >= kTipRetouch;
    const bool curTip = !isReleaseEvt
        && (prevTip
                ? (effectiveBtns.testFlag(Qt::LeftButton) || event->pressure() > 0.01)
                : ((isPressEvt && (btn == Qt::LeftButton || btn == Qt::NoButton) && pressIsReal)
                   || (effectiveBtns.testFlag(Qt::LeftButton) && hoverButtonIsReal)));

    auto handleButtonTrigger = [&](TabletAction action) -> bool {
        if (action == TabletAction::None || action == TabletAction::HoldEraser)
            return false;
        if (action == TabletAction::RadialMenu) {
            if (m_radialOpen)
                closeRadialMenu();
            else if (m_radialMenuEnabled)
                openRadialMenu(event->position());
            return true;
        }
        if (action == TabletAction::LastWriteTool) {
            const qint64 now = nowMs();
            if (m_radialOpen) {
                closeRadialMenu();
                return true;
            }
            const qint64 dt = now - m_lastPenTriggerMs;
            if (m_radialMenuEnabled && m_mode == InteractionMode::None
                && m_lastPenTriggerMs > 0 && dt >= 70 && dt <= 420) {
                m_lastPenTriggerMs = 0;
                openRadialMenu(event->position());
            } else {
                m_lastPenTriggerMs = now;
                switchTabletTool(m_lastWriteTool == ToolType::Ballpoint ? ToolType::Ballpoint : ToolType::Pen);
            }
            return true;
        }
        if (m_radialOpen)
            closeRadialMenu();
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

    if (!prevTip && !curTip && event->type() != QEvent::TabletRelease) {
        if (newlyPressedUpper && handleButtonTrigger(m_stylusUpperAction))
            return;
        if (newlyPressedLower && handleButtonTrigger(m_stylusLowerAction))
            return;
    }

    if (m_radialOpen && !curTip) {
        updateRadialHover(event->position());
        return;
    }

    m_holdEraseUpper = (m_stylusUpperAction == TabletAction::HoldEraser) && isUpperDown;
    m_holdEraseLower = (m_stylusLowerAction == TabletAction::HoldEraser) && isLowerDown;
    const bool useEraser = eraserTip || m_holdEraseUpper || m_holdEraseLower;

    if (!prevTip && curTip) {
        const QPointF world = screenToWorld(event->position());
        const qint64 now = nowMs();
        const bool doubleTap = !useEraser && m_lastTabletTapMs > 0
            && (now - m_lastTabletTapMs <= 340)
            && pointDistance(world, m_lastTabletTapWorld) * m_doc.viewport().zoom <= 14.0;
        m_lastTabletTapMs = now;
        m_lastTabletTapWorld = world;
        if (doubleTap
            && (m_tool == ToolType::Text || m_tool == ToolType::Select
                || (m_tool == ToolType::Lasso && m_lassoFilter.media))
            && std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(), [&](const TextItem& item) {
                   return item.bounds.adjusted(-4.0, -4.0, 4.0, 4.0).contains(world);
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
        beginInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                   true, useEraser, Qt::LeftButton, event->modifiers());
        updateCursorShape();
        return;
    }

    // Anti-rayas fantasma: con la punta "apoyada" pero presión de aire (ver kTipLift), los puntos no
    // se añaden; tras 2 muestras seguidas se cierra el trazo/figura/borrado en el último punto con
    // contacto real. Solo cuando el trazo ya tuvo presión de tinta real (trazos muy suaves intactos)
    // y no al arrastrar objetos (mover/escalar con poca presión sigue funcionando).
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
    if (curTip && (!reportsPressure || event->pressure() >= kTipLift || !liftSensitiveMode))
        m_lastTipScreenPos = event->position();

    if (prevTip && curTip) {
        if (m_mode == InteractionMode::Erase && m_tool != ToolType::Eraser && !useEraser) {
            endInput(event->position(), event->modifiers());
            updateHoverCursors(screenToWorld(event->position()), false);
            updateCursorShape();
            return;
        }
        moveInput(event->position(), event->pressure(), event->xTilt(), event->yTilt(),
                  true, useEraser, event->modifiers());
        return;
    }

    if (prevTip && !curTip) {
        // El TabletRelease llega al final de la cola en el aire: cerrar en el último contacto real.
        const bool airRelease = reportsPressure && liftSensitiveMode;
        const QPointF endPos = airRelease ? m_lastTipScreenPos : event->position();
        if (!airRelease)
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
}

void CanvasWidget::touchOcrIdleTimer() {
    if (m_ocrIdleUnloadTimer)
        m_ocrIdleUnloadTimer->start();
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
    if (link.url.isValid() && (link.url.scheme() == QLatin1String("http") || link.url.scheme() == QLatin1String("https"))) {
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
        if (m_radialOpen) {
            updateRadialHover(event->position());
            return;
        }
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
        for (const auto& item : m_doc.texts()) {
            if (item.id != m_selectedTextId || item.locked)
                continue;
            const int handle = hitTestTextHandle(item, world);
            if (handle != 4 && handle != 5)
                continue;
            const DocumentSnapshot before = currentSnapshot();
            for (auto& text : m_doc.texts()) {
                if (text.id == item.id) {
                    text.wrapWidth = 0.0;
                    text.bounds = computeTextWorldBounds(text);
                    break;
                }
            }
            pushUndoSnapshot(before);
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            return;
        }
        if (std::any_of(m_doc.texts().cbegin(), m_doc.texts().cend(), [&](const TextItem& item) {
                // Un doble clic directo abre el editor incluso en texto de la
                // capa base: permite corregir erratas sin desarmar la diapo.
                return hitTestTextBody(item, world, tol);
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
    const bool showMenu = m_mode == InteractionMode::Pan && m_rightClickOnSelection
        && event->button() == Qt::RightButton && std::hypot(delta.x(), delta.y()) < 4.0;
    m_rightClickOnSelection = false;
    if (showMenu) {
        m_mode = InteractionMode::None;
        updateCursorShape();
        emit selectionMenuRequested(event->globalPosition().toPoint());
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
    clearPenCursor();
    QPointF scrollDelta;
    if (!event->pixelDelta().isNull()) {
        scrollDelta = QPointF(event->pixelDelta());
    } else {
        const QPoint angle = event->angleDelta();
        if (mods.testFlag(Qt::ShiftModifier) && angle.x() == 0)
            scrollDelta = QPointF(angle.y() * 0.65, 0.0);
        else
            scrollDelta = QPointF(angle.x() * 0.65, angle.y() * 0.65);
    }
    if (scrollDelta.isNull())
        return;
    Viewport& vp = m_doc.viewport();
    vp.x += scrollDelta.x();
    vp.y += scrollDelta.y();
    clampFiniteViewport();
    if (scrollStaticCacheToViewport()) {
        if (m_viewportSettleTimer) {
            const bool hasFractionalRemainder =
                std::abs(vp.x - m_cacheViewport.x) > 1e-3
                || std::abs(vp.y - m_cacheViewport.y) > 1e-3;
            if (hasFractionalRemainder)
                m_viewportSettleTimer->start(90);
            else
                m_viewportSettleTimer->stop();
        }
        update();
    } else {
        if (m_viewportSettleTimer)
            m_viewportSettleTimer->stop();
        invalidateStaticCache();
    }
    saveAutosave();
}

void CanvasWidget::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_0 && event->modifiers().testFlag(Qt::ControlModifier)) {
        resetViewport();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_P && !event->isAutoRepeat() && event->modifiers() == Qt::NoModifier) {
        triggerPenOrRadialShortcut();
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
    m_spaceHeld = false;
    m_tabletActive = false;
    m_tabletTipDown = false;
    m_holdEraseUpper = false;
    m_holdEraseLower = false;
    m_lastTabletButtons = Qt::NoButton;
    clearPenCursor();
    clearEraserCursor();
    closeRadialMenu();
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
    case TabletAction::RadialMenu:
        if (m_radialOpen) {
            m_radialOpen = false;
            updateCursorShape();
            update(radialMenuRect());
        } else if (m_radialMenuEnabled) {
            openRadialMenu(screenPos);
        }
        return;
    case TabletAction::RightClickMenu:
        if (m_polylineActive) {
            finishActivePolyline();
            return;
        }
        if (hasSelection()) {
            emit selectionMenuRequested(mapToGlobal(screenPos.toPoint()));
        } else if (m_radialMenuEnabled) {
            if (m_radialOpen)
                closeRadialMenu();
            else
                openRadialMenu(screenPos);
        }
        return;
    case TabletAction::ToggleCleanUi:
        emit tabletActionTriggered(TabletAction::ToggleCleanUi, screenPos);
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

namespace {
QCursor makeNativeToolCursor(ToolType tool, const QColor& ink, bool darkSheet) {
    constexpr int kSz = 32;
    QPixmap pm(kSz, kSz);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QColor outline = darkSheet ? QColor("#0f172a") : QColor("#18181b");
    const QColor bodyCol = darkSheet ? QColor("#f8fafc") : QColor("#ffffff");

    if (tool == ToolType::Laser) {
        QColor glow = ink;
        glow.setAlpha(80);
        p.setPen(Qt::NoPen);
        p.setBrush(glow);
        p.drawEllipse(QPointF(16, 16), 11.0, 11.0);
        p.setBrush(ink);
        p.drawEllipse(QPointF(16, 16), 5.0, 5.0);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(16, 16), 2.0, 2.0);
        return QCursor(pm, 16, 16);
    }

    if (tool == ToolType::Highlighter) {
        p.translate(3, 28);
        p.rotate(-45.0);
        QPainterPath tip;
        tip.moveTo(0, 0);
        tip.lineTo(7, -4.5);
        tip.lineTo(7, 4.5);
        tip.closeSubpath();
        p.setPen(QPen(outline, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(ink);
        p.drawPath(tip);
        p.setBrush(bodyCol);
        p.drawRoundedRect(QRectF(7, -5.0, 18, 10.0), 2.2, 2.2);
        p.setPen(Qt::NoPen);
        p.setBrush(ink);
        p.drawRect(QRectF(10, -4.2, 4.5, 8.4));
        return QCursor(pm, 3, 28);
    }

    if (tool == ToolType::Fill) {
        QPainterPath drop;
        drop.moveTo(6, 20);
        drop.cubicTo(2, 25, 2, 29, 6, 29);
        drop.cubicTo(10, 29, 10, 25, 6, 20);
        p.setPen(QPen(outline, 1.1));
        p.setBrush(ink);
        p.drawPath(drop);

        p.save();
        p.translate(17, 15);
        p.rotate(-40.0);
        p.setPen(QPen(outline, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(bodyCol);
        p.drawRoundedRect(QRectF(-7, -7, 14, 14), 2.5, 2.5);
        p.setBrush(ink);
        p.drawRect(QRectF(-6.5, -1, 13, 7.5));
        p.restore();
        return QCursor(pm, 6, 27);
    }

    // Pinceles: lápiz bonito y proporcionado con punta exacta en (2, 2)
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawEllipse(QPointF(2.5, 2.5), 2.0, 2.0);
    p.translate(2.5, 2.5);
    p.rotate(45.0);
    QPainterPath tip;
    tip.moveTo(0.0, 0.0);
    tip.lineTo(8.5, -3.8);
    tip.lineTo(8.5, 3.8);
    tip.closeSubpath();
    p.setPen(QPen(outline, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(QColor("#e2e8f0"));
    p.drawPath(tip);
    QPainterPath nib;
    nib.moveTo(0.0, 0.0);
    nib.lineTo(3.8, -1.7);
    nib.lineTo(3.8, 1.7);
    nib.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(ink);
    p.drawPath(nib);
    p.setPen(QPen(outline, 1.2));
    p.setBrush(ink);
    p.drawRect(QRectF(8.5, -3.8, 5.0, 7.6));
    p.setBrush(bodyCol);
    p.drawRoundedRect(QRectF(13.5, -3.8, 14.5, 7.6), 2.0, 2.0);
    return QCursor(pm, 2, 2);
}
QCursor cachedNativeToolCursor(ToolType tool, const QColor& ink, bool darkSheet) {
    struct CacheEntry {
        int tool;
        QRgb rgba;
        bool dark;
        QCursor cursor;
    };
    static QVector<CacheEntry> cache;
    const int t = int(tool);
    const QRgb rgba = ink.rgba();
    for (const auto& entry : cache) {
        if (entry.tool == t && entry.rgba == rgba && entry.dark == darkSheet)
            return entry.cursor;
    }
    QCursor created = makeNativeToolCursor(tool, ink, darkSheet);
    if (cache.size() >= 32)
        cache.removeFirst();
    cache.append(CacheEntry{t, rgba, darkSheet, created});
    return created;
}
} // namespace

void CanvasWidget::updateCursorShape() {
    CursorKey key;
    if (m_radialOpen) {
        key.kind = 0;
    } else if (m_mode == InteractionMode::Pan) {
        key.kind = 1;
    } else if (m_spaceHeld || m_tool == ToolType::Hand) {
        key.kind = 2;
    } else if (m_mode == InteractionMode::Draw && m_hasActiveStroke && m_tabletActive) {
        key.kind = 3;
    } else if (m_tool == ToolType::Eraser || m_mode == InteractionMode::Erase
               || m_holdEraseUpper || m_holdEraseLower) {
        key.kind = 3;
    } else if (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
               || m_tool == ToolType::Highlighter || m_tool == ToolType::Fill
               || m_tool == ToolType::Laser) {
        const QColor col = (m_tool == ToolType::Laser) ? m_laserColor : m_color;
        key.kind = 7;
        key.tool = int(m_tool);
        key.color = col.rgba();
        key.darkSheet = isCurrentSheetDark();
    } else if (m_tool == ToolType::Select) {
        key.kind = 0;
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
    case 4:
        setCursor(Qt::IBeamCursor);
        break;
    case 7:
        setCursor(cachedNativeToolCursor(ToolType(key.tool), QColor::fromRgba(key.color), key.darkSheet));
        break;
    default:
        setCursor(Qt::CrossCursor);
        break;
    }
}

} // namespace finily
