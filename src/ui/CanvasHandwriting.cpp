// Escritura automática («Letra bonita»), conversión a LaTeX y SmartCalc.
// Extraído de CanvasSelection.cpp para mantener cada archivo enfocado en una sola responsabilidad.

#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "core/FontCatalog.h"
#include "core/Utils.h"
#include "engine/HandwritingRefiner.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/MathEvaluator.h"
#include "engine/MathOcrEngine.h"
#include "engine/MathRenderEngine.h"
#include "engine/OcrModelDownloader.h"
#include "engine/SmartCalc.h"
#include "engine/SpanishTextCorrector.h"
#include "engine/TextEngine.h"
#include "engine/TextOcrEngine.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QFontMetricsF>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace finily {
namespace {
std::atomic<bool> s_ocrShuttingDown{false};
} // namespace

bool isOcrShuttingDown() {
    return s_ocrShuttingDown.load(std::memory_order_acquire);
}

QThreadPool& ocrWorkerPool() {
    static QThreadPool* pool = [] {
        auto* p = new QThreadPool;
        p->setMaxThreadCount(2);
        qAddPostRoutine(waitForOcrTasks);
        if (QCoreApplication* app = QCoreApplication::instance()) {
            QObject::connect(app, &QCoreApplication::aboutToQuit, app, [] {
                waitForOcrTasks();
            });
        }
        return p;
    }();
    return *pool;
}

void waitForOcrTasks() {
    s_ocrShuttingDown.store(true, std::memory_order_release);
    ocrWorkerPool().clear();
    ocrWorkerPool().waitForDone();
}

void CanvasWidget::clearPendingHandwriting() {
    if (m_hwAutoTimer)
        m_hwAutoTimer->stop();
    m_hwPendingStrokeIds.clear();
    m_hwPendingBounds = {};
    m_hwPendingEpoch = 0;
    m_hwPendingPage = -1;
}

void CanvasWidget::flushPendingHandwritingParagraph() {
    if (m_hwAutoTimer)
        m_hwAutoTimer->stop();
    if (m_hwPendingStrokeIds.isEmpty())
        return;
    if (m_hwPendingEpoch != m_doc.sessionEpoch() || m_hwPendingPage != m_doc.currentPageIndex()) {
        clearPendingHandwriting();
        return;
    }
    if (m_hwBusy && m_hwConfig.mode == HandwritingMode::Font) {
        if (m_hwAutoTimer)
            m_hwAutoTimer->start(150);
        return;
    }
    QSet<QString> ids;
    ids.reserve(m_hwPendingStrokeIds.size());
    for (const QString& id : std::as_const(m_hwPendingStrokeIds))
        ids.insert(id);
    clearPendingHandwriting();
    runHandwritingBeautify(ids, true);
}

bool CanvasWidget::beautifySelectedStrokes() {
    if (m_mode != InteractionMode::None || m_selectedStrokeIds.isEmpty())
        return false;
    runHandwritingBeautify(m_selectedStrokeIds, false);
    return true;
}

QRect CanvasWidget::hwTransitionScreenRect() const {
    if (m_hwTransition.worldBounds.isEmpty())
        return rect();
    const Viewport& vp = m_doc.viewport();
    const QPointF offset(vp.x, vp.y);
    return QRectF(m_hwTransition.worldBounds.topLeft() * vp.zoom + offset,
                  m_hwTransition.worldBounds.bottomRight() * vp.zoom + offset)
        .adjusted(-32, -32, 32, 32)
        .toAlignedRect()
        .intersected(rect());
}

void CanvasWidget::finishHandwritingTransition(bool applyRepaint) {
    if (m_hwTransitionAnim)
        m_hwTransitionAnim->stop();
    if (!m_hwTransition.active)
        return;
    const QRect dirty = hwTransitionScreenRect();
    m_hwTransition = {};
    invalidateStaticCache();
    if (applyRepaint) {
        if (!dirty.isEmpty())
            update(dirty);
        else
            update();
    }
}

void CanvasWidget::startHandwritingFontTransition(QVector<Stroke> fromStrokes,
                                                    const QSet<QString>& newTextIds,
                                                    const QRectF& worldBounds) {
    if (!m_hwTransitionAnim || (fromStrokes.isEmpty() && newTextIds.isEmpty())) {
        invalidateStaticCache();
        return;
    }
    finishHandwritingTransition(false);
    m_hwTransition.active = true;
    m_hwTransition.isStrokeMorph = false;
    m_hwTransition.progress = 0.0;
    m_hwTransition.fromStrokes = std::move(fromStrokes);
    m_hwTransition.toStrokes.clear();
    m_hwTransition.hiddenTextIds = newTextIds;
    m_hwTransition.hiddenStrokeIds.clear();
    m_hwTransition.worldBounds = worldBounds;
    invalidateStaticCache();
    m_hwTransitionAnim->start();
}

void CanvasWidget::startHandwritingMorphTransition(QVector<Stroke> fromStrokes,
                                                     QVector<Stroke> toStrokes,
                                                     const QRectF& worldBounds) {
    if (!m_hwTransitionAnim || fromStrokes.isEmpty() || toStrokes.isEmpty()) {
        invalidateStaticCache();
        return;
    }
    finishHandwritingTransition(false);
    m_hwTransition.active = true;
    m_hwTransition.isStrokeMorph = true;
    m_hwTransition.progress = 0.0;
    m_hwTransition.fromStrokes = std::move(fromStrokes);
    m_hwTransition.toStrokes = std::move(toStrokes);
    m_hwTransition.hiddenTextIds.clear();
    m_hwTransition.hiddenStrokeIds.clear();
    for (const Stroke& s : m_hwTransition.toStrokes)
        m_hwTransition.hiddenStrokeIds.insert(s.id);
    m_hwTransition.worldBounds = worldBounds;
    invalidateStaticCache();
    m_hwTransitionAnim->start();
}

// Lo escrito tras una pausa sigue la frase anterior si va a su derecha y a la misma altura: se añade a
// ese texto y devuelve true. Si va en otro renglón cercano, solo toma su tamaño de letra.
bool CanvasWidget::continuePreviousHandwriting(TextOcrBlock& block, double inkRight) {
    TextItem& fresh = block.item;
    const auto fontOf = [](const TextItem& item) {
        return QFontMetricsF(makeCatalogFont(item.fontFamilyIndex, item.fontSize));
    };
    const double freshBaseline = fresh.pos.y() + fontOf(fresh).ascent();
    TextItem* neighbour = nullptr;
    double neighbourGap = 1e18;
    for (TextItem& item : m_doc.texts()) {
        if (!m_hwOcrAlternatives.contains(item.id) || item.isLatex || item.locked || item.baseLayer
            || item.rotationDeg != 0.0 || item.wrapWidth > 0.0 || item.layerId != fresh.layerId
            || item.fontFamilyIndex != fresh.fontFamilyIndex || item.color.rgb() != fresh.color.rgb()
            || std::max(item.fontSize, fresh.fontSize) > std::min(item.fontSize, fresh.fontSize) * 1.6)
            continue;
        const double size = item.fontSize;
        const QFontMetricsF metrics = fontOf(item);
        const QStringList lines = item.text.split(QLatin1Char('\n'));
        const double baseline = item.pos.y() + metrics.ascent()
                                + double(lines.size() - 1) * item.lineHeight * size;
        const double textRight = item.pos.x() + metrics.horizontalAdvance(lines.last());
        const double oldInkRight = std::max(textRight, m_hwInkRight.value(item.id, textRight));
        const bool sameLine = std::abs(freshBaseline - baseline) <= size * 0.55
                              && fresh.pos.x() >= textRight - size * 0.3
                              && fresh.pos.x() <= oldInkRight + size * 4.5;
        if (sameLine && !fresh.text.contains(QLatin1Char('\n'))) {
            // "ho" + "la": la pausa cayó a mitad de palabra.
            const QString lastWord = lines.last().section(QLatin1Char(' '), -1);
            const QString firstWord = fresh.text.section(QLatin1Char(' '), 0, 0);
            const bool sameWord = std::abs(fresh.pos.x() - oldInkRight) <= size * 0.3
                                  && spanishLexiconRanks().contains((lastWord + firstWord).toLower());
            const bool punctuation = QStringLiteral(",.;:?!)").contains(fresh.text.front());
            const QString joint = sameWord || punctuation ? QString() : QStringLiteral(" ");
            QStringList alternatives;
            for (const QString& alt : std::as_const(block.alternatives))
                alternatives.append(item.text + joint + alt);
            item.text += joint + fresh.text;
            item.bounds = computeTextWorldBounds(item);
            alternatives.removeAll(item.text);
            alternatives.prepend(item.text);
            m_hwOcrAlternatives.insert(item.id, alternatives);
            m_hwInkRight.insert(item.id, inkRight);
            return true;
        }
        const double gap = std::max({0.0, item.bounds.top() - fresh.bounds.bottom(),
                                     fresh.bounds.top() - item.bounds.bottom()});
        const bool stacked = fresh.bounds.left() <= item.bounds.right()
                             && item.bounds.left() <= fresh.bounds.right();
        if (stacked && gap <= size * 1.5 && gap < neighbourGap) {
            neighbourGap = gap;
            neighbour = &item;
        }
    }
    if (neighbour && m_hwConfig.followWriting) {
        fresh.lineHeight = std::clamp(fresh.lineHeight * fresh.fontSize / neighbour->fontSize, 0.95, 2.2);
        fresh.fontSize = neighbour->fontSize;
        fresh.pos.setY(freshBaseline - fontOf(fresh).ascent());
        fresh.bounds = computeTextWorldBounds(fresh);
    }
    return false;
}

void CanvasWidget::runHandwritingBeautify(const QSet<QString>& ids, bool isAuto) {
    if (ids.isEmpty())
        return;

    const double worldPerPx = 1.0 / std::max(0.2, m_doc.viewport().zoom);
    const double paperStep = m_hwConfig.snapToPaperLines ? currentPaperLineStepWorld() : 0.0;
    auto applyPolish = [this, &ids, isAuto, paperStep, worldPerPx]() {
        HandwritingRefinerOptions opts;
        opts.preserveNaturalSlant = true;
        opts.snapToPaperLines = m_hwConfig.snapToPaperLines && paperStep > 0.0;
        opts.paperStepWorld = paperStep;
        opts.skipDrawings = isAuto;
        opts.worldPerScreenPx = worldPerPx;
        QVector<Stroke> updated = m_doc.strokes();
        if (!refineHandwritingStrokes(updated, ids, opts))
            return;
        QVector<Stroke> fromStrokes;
        QVector<Stroke> toStrokes;
        QRectF worldBounds;
        const auto& origStrokes = m_doc.strokes();
        for (qsizetype i = 0; i < origStrokes.size() && i < updated.size(); ++i) {
            if (!ids.contains(origStrokes[i].id))
                continue;
            fromStrokes.append(origStrokes[i]);
            toStrokes.append(updated[i]);
            const QRectF fb = origStrokes[i].bounds;
            const QRectF tb = updated[i].bounds;
            worldBounds = worldBounds.isEmpty() ? fb.united(tb) : worldBounds.united(fb).united(tb);
        }
        pushUndoSnapshot(currentSnapshot());
        m_doc.strokes() = std::move(updated);
        if (!isAuto)
            clearSelection();
        saveAutosave();
        emit stateChanged();
        startHandwritingMorphTransition(std::move(fromStrokes), std::move(toStrokes), worldBounds);
    };

    if (m_hwConfig.mode == HandwritingMode::PolishStrokes) {
        applyPolish();
        return;
    }

    auto& ocr = TextOcrEngine::instance();
    QString rtErr;
    if (!ocr.isRuntimeAvailable(&rtErr)) {
        if (!m_hwOcrUnavailableNotified) {
            m_hwOcrUnavailableNotified = true;
            emit toastRequested(QStringLiteral("Motor de fuentes no disponible: puliendo tus trazos"));
        }
        applyPolish();
        return;
    }

    if (!ocr.isModelReady()) {
        auto& downloader = OcrModelDownloader::instance();
        if (!isAuto)
            m_pendingHwManualIds = ids;
        if (!downloader.isDownloading(OcrModelPack::TextLatin))
            downloader.ensureModelDownloaded(OcrModelPack::TextLatin);
        else if (!isAuto)
            emit toastRequested(QStringLiteral("Descargando motor de letra bonita…"));
        if (isAuto)
            applyPolish();
        return;
    }

    if (m_hwBusy) {
        if (!isAuto)
            emit toastRequested(QStringLiteral("Ya hay una corrección en curso…"));
        return;
    }

    QVector<Stroke> candidateStrokes;
    for (const Stroke& s : m_doc.strokes()) {
        if (ids.contains(s.id))
            candidateStrokes.append(s);
    }
    if (candidateStrokes.isEmpty())
        return;

    const HandwritingBeautifyConfig cfg = m_hwConfig;
    TextOcrOptions opts;
    opts.autoMode = isAuto;
    opts.paperStepWorld = paperStep;
    opts.worldPerScreenPx = worldPerPx;
    opts.skipTrailingEquals = m_smartCalcEnabled;
    const uint64_t expectedEpoch = m_doc.sessionEpoch();
    const int expectedPage = m_doc.currentPageIndex();

    m_hwBusy = true;
    if (!isAuto)
        emit toastRequested(QStringLiteral("Embelleciendo escritura…"));

    QPointer<CanvasWidget> guard(this);
    ocrWorkerPool().start([guard,
                           candidateStrokes = std::move(candidateStrokes),
                           ids,
                           cfg,
                           opts,
                           isAuto,
                           expectedEpoch,
                           expectedPage]() mutable {
        if (isOcrShuttingDown())
            return;
        const TextOcrResult res =
            TextOcrEngine::instance().recognizeParagraph(candidateStrokes, ids, cfg, opts);
        if (isOcrShuttingDown())
            return;
        QCoreApplication* app = QCoreApplication::instance();
        if (!app)
            return;
        QMetaObject::invokeMethod(
            app,
            [guard, res, isAuto, expectedEpoch, expectedPage]() {
                if (!guard)
                    return;
                auto commit = std::make_shared<std::function<void(int)>>();
                std::weak_ptr<std::function<void(int)>> weakCommit = commit;
                *commit = [guard, res, isAuto, expectedEpoch, expectedPage, weakCommit](int retries) {
                    if (!guard)
                        return;
                    if (guard->m_doc.sessionEpoch() != expectedEpoch
                        || guard->m_doc.currentPageIndex() != expectedPage) {
                        guard->m_hwBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    if (guard->m_mode != InteractionMode::None || (isAuto && guard->m_textEditor)) {
                        if (retries < 25) {
                            if (auto strong = weakCommit.lock()) {
                                QTimer::singleShot(80, guard, [strong = std::move(strong), retries] {
                                    (*strong)(retries + 1);
                                });
                            }
                            return;
                        }
                        guard->m_hwBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    guard->m_hwBusy = false;
                    guard->touchOcrIdleTimer();
                    if (!res.ok || res.blocks.isEmpty()) {
                        if (!isAuto && !res.error.isEmpty())
                            emit guard->toastRequested(res.error);
                        else if (!isAuto)
                            emit guard->toastRequested(QStringLiteral("No se reconoció texto en la selección"));
                        return;
                    }

                    QHash<QString, QString> strokeLayerById;
                    strokeLayerById.reserve(guard->m_doc.strokes().size());
                    for (const Stroke& s : guard->m_doc.strokes())
                        strokeLayerById.insert(s.id, s.layerId);

                    QVector<TextOcrBlock> validBlocks;
                    QSet<QString> consumedAll;
                    for (const TextOcrBlock& block : res.blocks) {
                        if (block.consumedStrokeIds.isEmpty())
                            continue;
                        const bool allAlive = std::all_of(
                            block.consumedStrokeIds.cbegin(), block.consumedStrokeIds.cend(),
                            [&](const QString& sid) { return strokeLayerById.contains(sid); });
                        if (allAlive) {
                            validBlocks.append(block);
                            consumedAll.unite(block.consumedStrokeIds);
                        }
                    }
                    if (validBlocks.isEmpty())
                        return;

                    QVector<Stroke> outgoingStrokes;
                    QRectF worldBounds;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (consumedAll.contains(s.id)) {
                            outgoingStrokes.append(s);
                            worldBounds = worldBounds.isEmpty() ? s.bounds : worldBounds.united(s.bounds);
                        }
                    }
                    QSet<QString> newTextIds;

                    if (!isAuto)
                        guard->finishTextEditor(true);
                    guard->pushUndoSnapshot(guard->currentSnapshot());
                    guard->m_doc.strokes().removeIf([&](const Stroke& s) {
                        return consumedAll.contains(s.id);
                    });
                    if (guard->m_hwOcrAltEpoch != guard->m_doc.sessionEpoch()) {
                        guard->m_hwOcrAlternatives.clear();
                        guard->m_hwOcrAltOrder.clear();
                        guard->m_hwInkRight.clear();
                        guard->m_hwOcrAltEpoch = guard->m_doc.sessionEpoch();
                    }
                    for (TextOcrBlock block : validBlocks) {
                        QString sourceLayerId = guard->activeLayerId();
                        if (!block.consumedStrokeIds.isEmpty()) {
                            const auto lit = strokeLayerById.constFind(*block.consumedStrokeIds.cbegin());
                            if (lit != strokeLayerById.cend())
                                sourceLayerId = lit.value();
                        }
                        block.item.layerId = sourceLayerId;
                        double inkRight = block.item.pos.x();
                        for (const Stroke& s : std::as_const(outgoingStrokes)) {
                            if (block.consumedStrokeIds.contains(s.id))
                                inkRight = std::max(inkRight, s.bounds.right());
                        }
                        if (isAuto && guard->continuePreviousHandwriting(block, inkRight))
                            continue;
                        guard->m_hwInkRight.insert(block.item.id, inkRight);
                        newTextIds.insert(block.item.id);
                        worldBounds = worldBounds.united(block.item.bounds);
                        guard->m_doc.texts().append(block.item);
                        QStringList alts = block.alternatives;
                        if (alts.isEmpty())
                            alts.append(block.item.text);
                        else if (alts.first() != block.item.text) {
                            alts.removeAll(block.item.text);
                            alts.prepend(block.item.text);
                        }
                        guard->m_hwOcrAlternatives.insert(block.item.id, alts);
                        guard->m_hwOcrAltOrder.removeAll(block.item.id);
                        guard->m_hwOcrAltOrder.append(block.item.id);
                        while (guard->m_hwOcrAltOrder.size() > 48) {
                            const QString evicted = guard->m_hwOcrAltOrder.takeFirst();
                            guard->m_hwOcrAlternatives.remove(evicted);
                            guard->m_hwInkRight.remove(evicted);
                        }
                    }
                    if (!isAuto) {
                        guard->clearSelection();
                        if (validBlocks.size() == 1)
                            guard->m_selectedTextId = validBlocks.first().item.id;
                    } else if (!guard->m_selectedStrokeIds.isEmpty()) {
                        guard->m_selectedStrokeIds.subtract(consumedAll);
                        guard->m_lassoBounds = guard->hasLassoSelection()
                            ? guard->lassoSelectionBounds()
                            : QRectF();
                    }
                    guard->saveAutosave();
                    emit guard->stateChanged();
                    guard->startHandwritingFontTransition(std::move(outgoingStrokes), newTextIds, worldBounds);
                };
                (*commit)(0);
            },
            Qt::QueuedConnection);
    });
}

QStringList CanvasWidget::selectedTextAlternatives() const {
    if (m_selectedTextId.isEmpty() || m_doc.sessionEpoch() != m_hwOcrAltEpoch)
        return {};
    const auto it = m_hwOcrAlternatives.constFind(m_selectedTextId);
    if (it == m_hwOcrAlternatives.cend() || it.value().size() <= 1)
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? QStringList{} : it.value();
    }
    return {};
}

QString CanvasWidget::selectedPlainText() const {
    if (m_selectedTextId.isEmpty())
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? QString{} : item.text;
    }
    return {};
}

bool CanvasWidget::selectedTextIsHandwriting() const {
    if (m_selectedTextId.isEmpty() || m_doc.sessionEpoch() != m_hwOcrAltEpoch)
        return false;
    if (!m_hwOcrAlternatives.contains(m_selectedTextId))
        return false;
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return !item.isLatex;
    }
    return false;
}

void CanvasWidget::applySelectedTextAlternative(const QString& newText) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    const QString cleaned = newText.trimmed();
    if (cleaned.isEmpty())
        return;
    finishTextEditor(true);
    for (qsizetype idx = 0; idx < m_doc.texts().size(); ++idx) {
        if (m_doc.texts()[idx].id != m_selectedTextId)
            continue;
        if (m_doc.texts()[idx].isLatex)
            return;
        if (m_doc.texts()[idx].locked) {
            emit toastRequested(QStringLiteral("Texto bloqueado · desbloquéalo con el candado"));
            return;
        }
        if (m_doc.texts()[idx].text.trimmed() == cleaned)
            return;

        pushUndoSnapshot(currentSnapshot());
        TextItem& item = m_doc.texts()[idx]; // Re-fetch after snapshot so Qt detaches safely.
        const QRectF oldBounds = item.bounds.isEmpty() ? computeTextWorldBounds(item) : item.bounds;
        const double oldLeft = oldBounds.left();
        const double oldCenterY = oldBounds.center().y();
        item.text = cleaned;
        const QRectF nextBounds = computeTextWorldBounds(item);
        if (!nextBounds.isEmpty())
            item.pos += QPointF(oldLeft - nextBounds.left(), oldCenterY - nextBounds.center().y());
        item.bounds = computeTextWorldBounds(item);

        if (m_hwOcrAltEpoch == m_doc.sessionEpoch()) {
            auto& alts = m_hwOcrAlternatives[item.id];
            if (!alts.contains(cleaned)) {
                if (alts.size() < 4)
                    alts.append(cleaned);
                else if (!alts.isEmpty())
                    alts.last() = cleaned;
            }
            m_hwOcrAltOrder.removeAll(item.id);
            m_hwOcrAltOrder.append(item.id);
        }

        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

void CanvasWidget::applyHandwritingStyleToSelectedText(int fontIndex) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    const int clamped = std::clamp(fontIndex, 0, int(bundledFonts().size()) - 1);
    finishTextEditor(true);
    for (qsizetype idx = 0; idx < m_doc.texts().size(); ++idx) {
        if (m_doc.texts()[idx].id != m_selectedTextId)
            continue;
        if (m_doc.texts()[idx].isLatex)
            return;
        if (m_doc.texts()[idx].locked) {
            emit toastRequested(QStringLiteral("Texto bloqueado · desbloquéalo con el candado"));
            return;
        }
        if (m_doc.texts()[idx].fontFamilyIndex == clamped)
            return;

        pushUndoSnapshot(currentSnapshot());
        TextItem& item = m_doc.texts()[idx]; // Re-fetch after snapshot so Qt detaches safely.
        constexpr double kRefPx = 64.0;
        const QString firstLine = item.text.section(QLatin1Char('\n'), 0, 0);
        const QString sampleText = firstLine.isEmpty() ? QStringLiteral("Hola") : firstLine;

        QFont oldRefFont = makeCatalogFont(item.fontFamilyIndex, kRefPx, item.bold, item.italic);
        oldRefFont.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF oldFm(oldRefFont);
        QPainterPath oldPath;
        oldPath.addText(QPointF(0.0, oldFm.ascent()), oldRefFont, sampleText);
        const QRectF oldRefRect = oldPath.boundingRect();
        const double oldRefH = std::max(8.0, oldRefRect.height());
        const double oldRefBase = oldRefRect.isEmpty() ? oldFm.ascent() : oldRefRect.bottom();
        const double oldInkH = oldRefH * (item.fontSize / kRefPx);
        const double oldLeft = item.pos.x();
        const double oldBaseline = item.pos.y() + oldRefBase * (item.fontSize / kRefPx);

        QFont newRefFont = makeCatalogFont(clamped, kRefPx, item.bold, item.italic);
        newRefFont.setHintingPreference(QFont::PreferNoHinting);
        const QFontMetricsF newFm(newRefFont);
        QPainterPath newPath;
        newPath.addText(QPointF(0.0, newFm.ascent()), newRefFont, sampleText);
        const QRectF newRefRect = newPath.boundingRect();
        const double newRefH = std::max(8.0, newRefRect.height());
        const double newRefBase = newRefRect.isEmpty() ? newFm.ascent() : newRefRect.bottom();

        item.fontFamilyIndex = clamped;
        item.fontSize = std::clamp((oldInkH / newRefH) * kRefPx, 2.0, 200.0);
        item.pos = QPointF(oldLeft, oldBaseline - newRefBase * (item.fontSize / kRefPx));
        item.bounds = computeTextWorldBounds(item);

        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

void CanvasWidget::clearPendingFormula() {
    if (m_formulaAutoTimer)
        m_formulaAutoTimer->stop();
    m_formulaPendingStrokeIds.clear();
    m_formulaPendingBounds = {};
    m_formulaPendingEpoch = 0;
    m_formulaPendingPage = -1;
}

void CanvasWidget::reconcilePendingAutoInk(const QVector<Stroke>* strokesBeforeErase,
                                           bool restartTimers) {
    QHash<QString, QRectF> liveInk;
    for (const Stroke& s : m_doc.strokes()) {
        if (s.tool == ToolType::Pen || s.tool == ToolType::Ballpoint)
            liveInk.insert(s.id, s.bounds);
    }

    QHash<QString, QRectF> beforeMap;
    QVector<const Stroke*> newFragments;
    if (strokesBeforeErase) {
        beforeMap.reserve(strokesBeforeErase->size());
        for (const Stroke& s : *strokesBeforeErase)
            beforeMap.insert(s.id, s.bounds);
        for (const Stroke& s : m_doc.strokes()) {
            if ((s.tool == ToolType::Pen || s.tool == ToolType::Ballpoint)
                && !beforeMap.contains(s.id)) {
                newFragments.append(&s);
            }
        }
    }

    const auto reconcileList = [&](QVector<QString>& ids,
                                   QRectF& bounds,
                                   uint64_t epoch,
                                   int page,
                                   bool autoOn,
                                   QTimer* timer,
                                   int delayMs,
                                   const auto& clearFn) {
        if (ids.isEmpty())
            return;
        if (epoch != m_doc.sessionEpoch() || page != m_doc.currentPageIndex()) {
            clearFn();
            return;
        }
        QVector<QString> kept;
        kept.reserve(ids.size());
        QSet<QString> keptSet;
        QRectF removedPendingBounds;
        for (const QString& id : std::as_const(ids)) {
            if (liveInk.contains(id)) {
                if (!keptSet.contains(id)) {
                    keptSet.insert(id);
                    kept.append(id);
                }
            } else if (strokesBeforeErase) {
                const auto it = beforeMap.constFind(id);
                if (it != beforeMap.cend() && !it.value().isEmpty()) {
                    removedPendingBounds = removedPendingBounds.isEmpty()
                        ? it.value()
                        : removedPendingBounds.united(it.value());
                }
            }
        }
        if (!removedPendingBounds.isEmpty() && !newFragments.isEmpty()) {
            const QRectF hitZone = removedPendingBounds.adjusted(-4.0, -4.0, 4.0, 4.0);
            for (const Stroke* frag : std::as_const(newFragments)) {
                if (!keptSet.contains(frag->id) && frag->bounds.intersects(hitZone)) {
                    keptSet.insert(frag->id);
                    kept.append(frag->id);
                }
            }
        }
        if (kept.isEmpty()) {
            clearFn();
            return;
        }
        ids = std::move(kept);
        QRectF united;
        for (const QString& id : std::as_const(ids)) {
            const QRectF b = liveInk.value(id);
            if (!b.isEmpty())
                united = united.isEmpty() ? b : united.united(b);
        }
        bounds = united;
        if (timer) {
            if (restartTimers && autoOn)
                timer->start(delayMs);
            else
                timer->stop();
        }
    };

    reconcileList(m_hwPendingStrokeIds, m_hwPendingBounds,
                  m_hwPendingEpoch, m_hwPendingPage,
                  m_hwConfig.autoEnabled, m_hwAutoTimer, 1000,
                  [this] { clearPendingHandwriting(); });
    reconcileList(m_formulaPendingStrokeIds, m_formulaPendingBounds,
                  m_formulaPendingEpoch, m_formulaPendingPage,
                  m_formulaAutoEnabled, m_formulaAutoTimer, 1100,
                  [this] { clearPendingFormula(); });
}

void CanvasWidget::flushPendingFormula() {
    if (m_formulaAutoTimer)
        m_formulaAutoTimer->stop();
    if (m_formulaPendingStrokeIds.isEmpty())
        return;
    if (m_formulaPendingEpoch != m_doc.sessionEpoch() || m_formulaPendingPage != m_doc.currentPageIndex()) {
        clearPendingFormula();
        return;
    }
    if (m_mathOcrBusy || !m_pendingSmartCalcs.isEmpty()) {
        if (m_formulaAutoTimer)
            m_formulaAutoTimer->start(180);
        return;
    }
    QSet<QString> ids;
    ids.reserve(m_formulaPendingStrokeIds.size());
    for (const QString& id : std::as_const(m_formulaPendingStrokeIds))
        ids.insert(id);
    clearPendingFormula();
    runFormulaToLatex(ids, true);
}

void CanvasWidget::convertSelectionToLatex() {
    if (m_mode != InteractionMode::None || m_selectedStrokeIds.isEmpty())
        return;
    runFormulaToLatex(m_selectedStrokeIds, false);
}

void CanvasWidget::runFormulaToLatex(const QSet<QString>& ids, bool isAuto) {
    if (ids.isEmpty())
        return;
    if (m_mathOcrBusy) {
        if (!isAuto)
            emit toastRequested(QStringLiteral("Ya hay un reconocimiento en curso…"));
        return;
    }

    QString err;
    auto& ocr = MathOcrEngine::instance();
    if (!ocr.isRuntimeAvailable(&err)) {
        if (!isAuto)
            emit toastRequested(QStringLiteral("Falta runtime ONNX: ") + err);
        return;
    }
    if (!ocr.isModelReady()) {
        if (!isAuto)
            m_pendingFormulaIds = ids;
        m_pendingMathOcrAfterDownload = !isAuto;
        auto& downloader = OcrModelDownloader::instance();
        if (downloader.isDownloading(OcrModelPack::Math)) {
            if (!isAuto)
                emit toastRequested(QStringLiteral("Descargando modelo matemático…"));
        } else {
            downloader.ensureModelDownloaded(OcrModelPack::Math);
        }
        return;
    }

    const double zoom = std::max(0.2, m_doc.viewport().zoom);
    const double worldPerPx = 1.0 / zoom;
    QVector<Stroke> selectedStrokes;
    QColor inkColor = m_color;
    bool gotColor = false;
    for (const Stroke& s : m_doc.strokes()) {
        if (ids.contains(s.id)) {
            selectedStrokes.append(s);
            if (!gotColor && s.tool != ToolType::Highlighter && s.tool != ToolType::Laser) {
                inkColor = s.color;
                gotColor = true;
            }
        }
    }
    if (selectedStrokes.isEmpty())
        return;

    const QRectF bounds = computeSelectionBounds(m_doc.strokes(), m_doc.shapes(), ids, {});
    if (bounds.isEmpty())
        return;

    if (isAuto) {
        const double maxSpan = std::max(bounds.width(), bounds.height());
        if (maxSpan < 6.0 * worldPerPx)
            return;
        if (selectedStrokes.size() == 1) {
            const double w = bounds.width();
            const double h = bounds.height();
            if ((w > h * 8.0 && w > 140.0 * worldPerPx) || (h > w * 8.0 && h > 140.0 * worldPerPx))
                return;
        }
    }

    // Escalar trazos a píxeles de pantalla para que el OCR sea independiente del zoom.
    QVector<Stroke> scaledStrokes;
    scaledStrokes.reserve(selectedStrokes.size());
    for (const Stroke& s : std::as_const(selectedStrokes)) {
        Stroke scaled = s;
        for (StrokePoint& pt : scaled.points) {
            pt.x *= zoom;
            pt.y *= zoom;
        }
        scaled.size *= zoom;
        scaledStrokes.append(std::move(scaled));
    }

    const QSet<QString> idsToReplace = ids;
    const uint64_t expectedEpoch = m_doc.sessionEpoch();
    const int expectedPage = m_doc.currentPageIndex();

    m_mathOcrBusy = true;
    if (!isAuto)
        emit toastRequested(QStringLiteral("Reconociendo fórmula…"));

    QPointer<CanvasWidget> guard(this);
    ocrWorkerPool().start([guard,
                           scaledStrokes = std::move(scaledStrokes),
                           idsToReplace,
                           bounds,
                           inkColor,
                           isAuto,
                           expectedEpoch,
                           expectedPage]() mutable {
        if (isOcrShuttingDown())
            return;
        const MathOcrResult res =
            MathOcrEngine::instance().recognizeStrokes(scaledStrokes, idsToReplace);
        if (isOcrShuttingDown())
            return;
        QCoreApplication* app = QCoreApplication::instance();
        if (!app)
            return;
        QMetaObject::invokeMethod(
            app,
            [guard, res, idsToReplace, bounds, inkColor, isAuto, expectedEpoch, expectedPage]() {
                if (!guard)
                    return;
                auto commit = std::make_shared<std::function<void(int)>>();
                std::weak_ptr<std::function<void(int)>> weakCommit = commit;
                *commit = [guard, res, idsToReplace, bounds, inkColor, isAuto, expectedEpoch, expectedPage, weakCommit](int retries) {
                    if (!guard)
                        return;
                    if (guard->m_doc.sessionEpoch() != expectedEpoch
                        || guard->m_doc.currentPageIndex() != expectedPage) {
                        guard->m_mathOcrBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    if (guard->m_mode != InteractionMode::None || (isAuto && guard->m_textEditor)) {
                        if (retries < 25) {
                            if (auto strong = weakCommit.lock()) {
                                QTimer::singleShot(80, guard, [strong = std::move(strong), retries] {
                                    (*strong)(retries + 1);
                                });
                            }
                            return;
                        }
                        guard->m_mathOcrBusy = false;
                        guard->touchOcrIdleTimer();
                        return;
                    }
                    guard->m_mathOcrBusy = false;
                    guard->touchOcrIdleTimer();
                    if (!res.ok || res.latex.trimmed().isEmpty()) {
                        if (!isAuto) {
                            emit guard->toastRequested(
                                res.error.isEmpty()
                                    ? QStringLiteral("No se pudo reconocer la fórmula")
                                    : res.error);
                        }
                        return;
                    }
                    // Confirmar que TODOS los trazos siguen presentes en la página antes de reemplazar.
                    QVector<Stroke> outgoingStrokes;
                    QRectF worldBounds;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (idsToReplace.contains(s.id)) {
                            outgoingStrokes.append(s);
                            worldBounds = worldBounds.isEmpty() ? s.bounds : worldBounds.united(s.bounds);
                        }
                    }
                    if (outgoingStrokes.isEmpty() || outgoingStrokes.size() != idsToReplace.size())
                        return;

                    if (!isAuto)
                        guard->finishTextEditor(true);
                    const QString sourceLayerId = outgoingStrokes.first().layerId;
                    const QString latex = res.latex.trimmed();
                    const QSizeF refSz = measureLatexFormula(latex, 32.0, true);
                    double fittedFontSize = 32.0;
                    if (refSz.isValid() && refSz.height() > 4.0) {
                        const double byH = 32.0 * (bounds.height() / refSz.height());
                        const double byW = (refSz.width() > 4.0)
                            ? 32.0 * (bounds.width() / refSz.width())
                            : byH;
                        fittedFontSize = std::clamp(std::min(byH, byW * 1.05), 2.0, 140.0);
                    }

                    TextItem formula;
                    formula.id = freshId();
                    formula.text = latex;
                    formula.color = inkColor;
                    formula.fontSize = fittedFontSize;
                    formula.isLatex = true;
                    const QSizeF finalSz = measureLatexFormula(latex, fittedFontSize, true);
                    if (finalSz.isValid() && finalSz.width() > 0.0 && finalSz.height() > 0.0) {
                        formula.pos = QPointF(bounds.center().x() - finalSz.width() * 0.5,
                                              bounds.center().y() - finalSz.height() * 0.5);
                    } else {
                        formula.pos = bounds.topLeft();
                    }
                    formula.bounds = computeTextWorldBounds(formula);
                    worldBounds = worldBounds.isEmpty() ? formula.bounds : worldBounds.united(formula.bounds);

                    guard->pushUndoSnapshot(guard->currentSnapshot());
                    guard->m_doc.strokes().removeIf([&](const Stroke& s) {
                        return idsToReplace.contains(s.id);
                    });
                    formula.layerId = sourceLayerId;
                    guard->m_doc.texts().append(formula);

                    // Guardar alternativas OCR normalizadas (únicas, máximo 4) ligadas al id de la fórmula.
                    QStringList alts;
                    auto appendUnique = [&alts](const QString& raw) {
                        const QString cleaned = raw.trimmed();
                        if (cleaned.isEmpty() || alts.size() >= 4)
                            return;
                        if (!alts.contains(cleaned))
                            alts.append(cleaned);
                    };
                    appendUnique(latex);
                    for (const QString& cand : res.candidates)
                        appendUnique(cand);

                    if (guard->m_latexOcrAltEpoch != guard->m_doc.sessionEpoch()) {
                        guard->m_latexOcrAlternatives.clear();
                        guard->m_latexOcrAltOrder.clear();
                        guard->m_latexOcrAltEpoch = guard->m_doc.sessionEpoch();
                    }
                    if (alts.size() > 1) {
                        guard->m_latexOcrAlternatives.insert(formula.id, alts);
                        guard->m_latexOcrAltOrder.removeAll(formula.id);
                        guard->m_latexOcrAltOrder.append(formula.id);
                        while (guard->m_latexOcrAltOrder.size() > 24) {
                            const QString evicted = guard->m_latexOcrAltOrder.takeFirst();
                            guard->m_latexOcrAlternatives.remove(evicted);
                        }
                    }

                    if (!isAuto) {
                        guard->clearSelection();
                        guard->m_selectedTextId = formula.id;
                        emit guard->toastRequested(
                            QStringLiteral("Fórmula LaTeX lista (%1 ms) ✓").arg(res.elapsedMs));
                    } else if (!guard->m_selectedStrokeIds.isEmpty()) {
                        guard->m_selectedStrokeIds.subtract(idsToReplace);
                        guard->m_lassoBounds = guard->hasLassoSelection()
                            ? guard->lassoSelectionBounds()
                            : QRectF();
                    }
                    guard->saveAutosave();
                    emit guard->stateChanged();
                    guard->startHandwritingFontTransition(std::move(outgoingStrokes), {formula.id}, worldBounds);
                };
                (*commit)(0);
            },
            Qt::QueuedConnection);
    });
}

QStringList CanvasWidget::selectedLatexAlternatives() const {
    if (m_selectedTextId.isEmpty() || m_doc.sessionEpoch() != m_latexOcrAltEpoch)
        return {};
    const auto it = m_latexOcrAlternatives.constFind(m_selectedTextId);
    if (it == m_latexOcrAlternatives.cend() || it.value().size() <= 1)
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId) {
            if (!item.isLatex)
                return {};
            if (!it.value().contains(item.text.trimmed()))
                return {};
            return it.value();
        }
    }
    return {};
}

QString CanvasWidget::selectedLatexText() const {
    if (m_selectedTextId.isEmpty())
        return {};
    for (const TextItem& item : m_doc.texts()) {
        if (item.id == m_selectedTextId)
            return item.isLatex ? item.text : QString();
    }
    return {};
}

void CanvasWidget::applySelectedLatexAlternative(const QString& newLatex) {
    if (m_mode != InteractionMode::None || m_polylineActive || m_selectedTextId.isEmpty())
        return;
    const QString cleaned = newLatex.trimmed();
    if (cleaned.isEmpty())
        return;
    finishTextEditor(true);
    for (qsizetype idx = 0; idx < m_doc.texts().size(); ++idx) {
        if (m_doc.texts()[idx].id != m_selectedTextId)
            continue;
        if (!m_doc.texts()[idx].isLatex)
            return;
        if (m_doc.texts()[idx].locked) {
            emit toastRequested(QStringLiteral("Fórmula bloqueada · desbloquéala con el candado"));
            return;
        }
        if (m_doc.texts()[idx].text.trimmed() == cleaned)
            return;

        MathOcrEngine::recordUserCorrection(m_doc.texts()[idx].text, cleaned);

        pushUndoSnapshot(currentSnapshot());
        TextItem& item = m_doc.texts()[idx]; // Re-fetch after snapshot so Qt detaches safely.
        const QRectF oldBounds = item.bounds.isEmpty() ? computeTextWorldBounds(item) : item.bounds;
        const QPointF oldCenter = oldBounds.center();
        item.text = cleaned;
        const QRectF nextBounds = computeTextWorldBounds(item);
        if (!nextBounds.isEmpty())
            item.pos += (oldCenter - nextBounds.center());
        item.bounds = computeTextWorldBounds(item);

        if (m_latexOcrAltEpoch != m_doc.sessionEpoch()) {
            m_latexOcrAlternatives.clear();
            m_latexOcrAltOrder.clear();
            m_latexOcrAltEpoch = m_doc.sessionEpoch();
        }
        auto& alts = m_latexOcrAlternatives[item.id];
        if (!alts.contains(cleaned)) {
            if (alts.size() < 4)
                alts.append(cleaned);
            else if (!alts.isEmpty())
                alts.last() = cleaned;
        }
        m_latexOcrAltOrder.removeAll(item.id);
        m_latexOcrAltOrder.append(item.id);
        while (m_latexOcrAltOrder.size() > 24) {
            const QString evicted = m_latexOcrAltOrder.takeFirst();
            m_latexOcrAlternatives.remove(evicted);
        }

        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return;
    }
}

namespace {

double colorLuminance(const QColor& c) {
    return 0.299 * c.red() + 0.587 * c.green() + 0.114 * c.blue();
}

double colorDistance(const QColor& a, const QColor& b) {
    const double dr = a.red() - b.red();
    const double dg = a.green() - b.green();
    const double db = a.blue() - b.blue();
    return std::sqrt(2.0 * dr * dr + 4.0 * dg * dg + 3.0 * db * db);
}

// Elige un color de acento claramente distinto al de la tinta del usuario y con
// buen contraste sobre el fondo del lienzo (claro u oscuro).
QColor smartCalcResultColor(const QColor& inkColor, const QColor& bgColor) {
    const bool isDark = colorLuminance(bgColor) < 140.0;
    const QVector<QColor> candidates = isDark
        ? QVector<QColor>{QColor(QStringLiteral("#38bdf8")), // Celeste luminoso
                          QColor(QStringLiteral("#fde047")), // Amarillo academia
                          QColor(QStringLiteral("#4ade80")), // Verde menta
                          QColor(QStringLiteral("#f472b6"))} // Rosa coral
        : QVector<QColor>{QColor(QStringLiteral("#0f766e")), // Teal académico
                          QColor(QStringLiteral("#2563eb")), // Azul vivo
                          QColor(QStringLiteral("#7c3aed")), // Violeta
                          QColor(QStringLiteral("#be123c"))}; // Carmesí

    const double bgLum = colorLuminance(bgColor);
    for (const QColor& c : candidates) {
        const double distInk = inkColor.isValid() ? colorDistance(c, inkColor) : 999.0;
        const double contrastBg = std::abs(colorLuminance(c) - bgLum);
        if (distInk >= 135.0 && contrastBg >= 65.0)
            return c;
    }

    QColor best = candidates.front();
    double bestScore = -1.0;
    for (const QColor& c : candidates) {
        const double distInk = inkColor.isValid() ? colorDistance(c, inkColor) : 999.0;
        const double contrastBg = std::abs(colorLuminance(c) - bgLum);
        const double score = std::min(distInk, contrastBg * 2.5);
        if (score > bestScore) {
            bestScore = score;
            best = c;
        }
    }
    return best;
}

} // namespace

void CanvasWidget::runSmartCalcIfEquals() {
    if (!m_smartCalcEnabled)
        return;

    QVector<Stroke> strokes;
    strokes.reserve(m_doc.strokes().size());
    for (const Stroke& s : m_doc.strokes()) {
        if (isLayerVisible(s.layerId))
            strokes.append(s);
    }
    // Los umbrales del detector están en px de pantalla: con zoom alto la tinta
    // mide muy poco en unidades del documento.
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const double worldPerPx = 1.0 / zoom;
    const EqualsSignMatch eq = detectEqualsSign(strokes, worldPerPx);
    if (!eq.found) {
        // Solo logueamos si el último trazo parece una raya horizontal, para no inundar.
        if (!strokes.isEmpty() && strokes.last().points.size() >= 2) {
            const auto& pts = strokes.last().points;
            const double dx = pts.last().x - pts.first().x;
            const double dy = pts.last().y - pts.first().y;
            const double chord = std::hypot(dx, dy);
            const double angleDeg = chord > 0.0
                ? std::atan2(std::abs(dy), std::abs(dx)) * 180.0 / 3.14159265358979323846
                : 180.0;
            if (chord >= 6.0 * worldPerPx && angleDeg <= 28.0)
                qInfo() << "SmartCalc: '=' rechazado:" << eq.rejectReason;
        }
        return;
    }

    // Excluir trazos de operaciones ya resueltas para que dos cálculos en la misma
    // fila horizontal no se mezclen al escribir uno junto a otro.
    QSet<QString> alreadySolvedIds;
    for (const TextItem& item : m_doc.texts()) {
        if (!item.isCalcResult)
            continue;
        for (const QString& sid : item.calcSourceStrokeIds)
            alreadySolvedIds.insert(sid);
    }
    const CalcExpressionGroup group = groupExpressionLeftOf(strokes, eq, alreadySolvedIds, worldPerPx);
    if (!group.found) {
        qInfo() << "SmartCalc: no hay expresión a la izquierda del '=' (bounds" << eq.bounds << ")";
        return;
    }
    qInfo() << "SmartCalc: grupo" << group.strokeIds.size() << "trazos, bounds" << group.bounds
            << "lineHeight" << group.lineHeight;

    auto& ocr = MathOcrEngine::instance();
    QString err;
    if (!ocr.isRuntimeAvailable(&err)) {
        qInfo() << "SmartCalc: runtime ONNX no disponible:" << err;
        if (!m_smartCalcOcrWarningShown) {
            m_smartCalcOcrWarningShown = true;
            emit toastRequested(QStringLiteral("Calculadora: falta runtime ONNX: ") + err);
        }
        return;
    }
    if (!ocr.isModelReady()) {
        auto& downloader = OcrModelDownloader::instance();
        if (!downloader.isDownloading(OcrModelPack::Math)) {
            downloader.ensureModelDownloaded(OcrModelPack::Math);
        } else if (!m_smartCalcOcrWarningShown) {
            m_smartCalcOcrWarningShown = true;
            emit toastRequested(QStringLiteral("Descargando modelo matemático para la calculadora…"));
        }
        return;
    }

    // Tinta del usuario (trazo inferior del "="), usada para elegir un color distinto.
    QColor inkColor = m_color;
    for (const Stroke& s : m_doc.strokes()) {
        if (s.id == eq.bottomStrokeId) {
            inkColor = s.color;
            break;
        }
    }

    QVector<Stroke> exprStrokes;
    for (const Stroke& s : m_doc.strokes()) {
        if (!group.strokeIds.contains(s.id))
            continue;
        // El OCR está calibrado en px de pantalla: se le pasa la tinta tal como se ve.
        Stroke scaled = s;
        for (StrokePoint& p : scaled.points) {
            p.x *= zoom;
            p.y *= zoom;
        }
        scaled.size *= zoom;
        exprStrokes.append(scaled);
    }
    if (exprStrokes.isEmpty())
        return;

    PendingSmartCalc job;
    job.exprStrokes = std::move(exprStrokes);
    job.groupIds = group.strokeIds;
    job.topId = eq.topStrokeId;
    job.bottomId = eq.bottomStrokeId;
    job.eqBounds = eq.bounds;
    job.lineHeight = group.lineHeight;
    job.inkColor = inkColor;
    job.worldPerPx = worldPerPx;
    job.expectedEpoch = m_doc.sessionEpoch();
    job.expectedPage = m_doc.currentPageIndex();

    if (m_pendingSmartCalcs.size() >= 4)
        m_pendingSmartCalcs.removeFirst();
    m_pendingSmartCalcs.append(std::move(job));
    if (!m_mathOcrBusy)
        startNextPendingSmartCalc();
}

namespace {

bool looksLikeTwoDimFraction(const QVector<Stroke>& strokes) {
    struct Box {
        double minX = 0.0, maxX = 0.0, minY = 0.0, maxY = 0.0;
        double width() const { return maxX - minX; }
        double height() const { return maxY - minY; }
        double centerY() const { return 0.5 * (minY + maxY); }
    };
    QVector<Box> boxes;
    boxes.reserve(strokes.size());
    for (const Stroke& s : strokes) {
        if (s.points.isEmpty())
            continue;
        Box b{s.points.front().x, s.points.front().x, s.points.front().y, s.points.front().y};
        for (const StrokePoint& p : s.points) {
            b.minX = std::min(b.minX, p.x);
            b.maxX = std::max(b.maxX, p.x);
            b.minY = std::min(b.minY, p.y);
            b.maxY = std::max(b.maxY, p.y);
        }
        boxes.append(b);
    }
    for (qsizetype i = 0; i < boxes.size(); ++i) {
        const Box& bar = boxes[i];
        if (bar.width() < 12.0 || bar.width() < 2.2 * bar.height())
            continue;
        const double barCenterY = bar.centerY();
        const double padMinX = bar.minX - 6.0;
        const double padMaxX = bar.maxX + 6.0;
        bool hasAbove = false;
        bool hasBelow = false;
        for (qsizetype j = 0; j < boxes.size(); ++j) {
            if (j == i)
                continue;
            const Box& o = boxes[j];
            if (o.maxX < padMinX || o.minX > padMaxX)
                continue;
            if (o.centerY() < barCenterY - 2.0)
                hasAbove = true;
            else if (o.centerY() > barCenterY + 2.0)
                hasBelow = true;
            if (hasAbove && hasBelow)
                return true;
        }
    }
    return false;
}

bool hasExplicitMathOpOrFunc(const QString& text) {
    static const QString kOps = QStringLiteral("+-−–—*×·/÷:^%!√²³");
    for (const QChar ch : text) {
        if (kOps.contains(ch))
            return true;
    }
    static const QRegularExpression funcRe(
        QStringLiteral(R"((?<![A-Za-z])(?:sen|sin|cos|tan|tg|sec|csc|cosec|cot|ctg|arcsin|arccos|arctan|asin|acos|atan|log|ln)(?![A-Za-z]))"),
        QRegularExpression::CaseInsensitiveOption);
    return funcRe.match(text).hasMatch();
}

} // namespace

void CanvasWidget::startNextPendingSmartCalc() {
    if (m_mathOcrBusy || m_pendingSmartCalcs.isEmpty())
        return;

    PendingSmartCalc job = m_pendingSmartCalcs.takeFirst();
    if (m_doc.sessionEpoch() != job.expectedEpoch
        || m_doc.currentPageIndex() != job.expectedPage) {
        startNextPendingSmartCalc();
        return;
    }

    m_mathOcrBusy = true;
    QPointer<CanvasWidget> guard(this);
    ocrWorkerPool().start([guard, job = std::move(job)]() mutable {
        if (isOcrShuttingDown())
            return;
        auto& ocr = MathOcrEngine::instance();
        const MathOcrResult res = ocr.recognizeStrokesFast(job.exprStrokes, job.groupIds);

        static const QRegularExpression secLatexRe(
            QStringLiteral(R"((?:\\sec|(?<![\\A-Za-z])sec)(?![A-Za-z]))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression senOrSinRe(
            QStringLiteral(R"((?<![A-Za-z])(?:sen|sin))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression secPlainRe(
            QStringLiteral(R"((?<![A-Za-z])sec)"),
            QRegularExpression::CaseInsensitiveOption);

        MathEvalResult firstTry;
        bool firstTryOk = false;
        if (res.ok && !res.latex.trimmed().isEmpty()) {
            firstTry = evaluateLatex(res.latex);
            firstTryOk = firstTry.ok;
        }

        QString textFallbackLatex;
        bool preferTextOverride = false;
        bool triedTextFallback = false;

        // 2) Desambiguación rápida de "Sen" leído como "\sec" (~20 ms) con TextOcrEngine (sin corrección española).
        if (res.ok && firstTryOk && secLatexRe.match(res.latex).hasMatch()
            && TextOcrEngine::instance().isModelReady()) {
            const QImage lineImg = TextOcrEngine::rasterizeLineForOcr(job.exprStrokes, job.groupIds);
            QString textLine;
            double textConf = 0.0;
            if (!lineImg.isNull()
                && TextOcrEngine::instance().recognizeLineImage(lineImg, textLine, textConf, nullptr, false)
                && textConf >= 0.50
                && senOrSinRe.match(textLine).hasMatch()
                && !secPlainRe.match(textLine).hasMatch()
                && evaluateLatex(textLine).ok) {
                textFallbackLatex = textLine;
                preferTextOverride = true;
            }
        }

        // 2b) Si falló la pasada 1 y no es una fracción 2D, probar TextOcrEngine rápido (~25 ms)
        // antes de lanzar la pasada 2 pesada (lectura completa con alternativas).
        const bool isFraction2D = !firstTryOk && looksLikeTwoDimFraction(job.exprStrokes);
        if (!firstTryOk && !isFraction2D && TextOcrEngine::instance().isModelReady()) {
            triedTextFallback = true;
            const QImage lineImg = TextOcrEngine::rasterizeLineForOcr(job.exprStrokes, job.groupIds);
            QString textLine;
            double textConf = 0.0;
            if (!lineImg.isNull()
                && TextOcrEngine::instance().recognizeLineImage(lineImg, textLine, textConf, nullptr, false)
                && textConf >= 0.50
                && hasExplicitMathOpOrFunc(textLine)
                && evaluateLatex(textLine).ok) {
                textFallbackLatex = textLine;
                preferTextOverride = true;
            }
        }

        // 3) Pasada 2 (solo si falló la pasada 1 y no resolvió TextOcrEngine): reintento con encuadre nativo del modelo.
        MathOcrResult altRes;
        if (!firstTryOk && !preferTextOverride && !ocr.isLineMode()) {
            const QImage boldImg =
                MathOcrEngine::rasterizeStrokesForOcrBold(job.exprStrokes, job.groupIds);
            if (!boldImg.isNull())
                altRes = ocr.recognizeImage(boldImg);
        }

        // 4) Pasada 3 (solo si ni pasada 1 ni candidatos de pasada 2 evalúan): respaldo 1 línea con TextOcrEngine.
        bool anyMathEvaluates = firstTryOk || preferTextOverride;
        if (!anyMathEvaluates && altRes.ok) {
            if (!altRes.latex.trimmed().isEmpty() && evaluateLatex(altRes.latex).ok)
                anyMathEvaluates = true;
            for (const QString& cand : altRes.candidates) {
                if (anyMathEvaluates)
                    break;
                if (cand != altRes.latex && !cand.trimmed().isEmpty() && evaluateLatex(cand).ok)
                    anyMathEvaluates = true;
            }
        }
        if (!anyMathEvaluates && res.ok) {
            for (const QString& cand : res.candidates) {
                if (cand != res.latex && !cand.trimmed().isEmpty() && evaluateLatex(cand).ok) {
                    anyMathEvaluates = true;
                    break;
                }
            }
        }
        if (!anyMathEvaluates && !triedTextFallback && TextOcrEngine::instance().isModelReady()
            && !isFraction2D) {
            const QImage lineImg = TextOcrEngine::rasterizeLineForOcr(job.exprStrokes, job.groupIds);
            QString textLine;
            double textConf = 0.0;
            if (!lineImg.isNull()
                && TextOcrEngine::instance().recognizeLineImage(lineImg, textLine, textConf, nullptr, false)
                && textConf >= 0.55
                && hasExplicitMathOpOrFunc(textLine)
                && evaluateLatex(textLine).ok) {
                textFallbackLatex = textLine;
            }
        }

        if (isOcrShuttingDown())
            return;
        QCoreApplication* app = QCoreApplication::instance();
        if (!app)
            return;
        QMetaObject::invokeMethod(
            app,
            [guard, res, altRes, textFallbackLatex, preferTextOverride, job = std::move(job)]() mutable {
                if (!guard)
                    return;
                auto commit = std::make_shared<std::function<void(int)>>();
                std::weak_ptr<std::function<void(int)>> weakCommit = commit;
                *commit = [guard, res, altRes, textFallbackLatex, preferTextOverride,
                           job = std::move(job), weakCommit](int retries) {
                    if (!guard)
                        return;
                    auto finish = [&]() {
                        guard->m_mathOcrBusy = false;
                        guard->touchOcrIdleTimer();
                        guard->startNextPendingSmartCalc();
                    };
                    if (guard->m_doc.sessionEpoch() != job.expectedEpoch
                        || guard->m_doc.currentPageIndex() != job.expectedPage) {
                        finish();
                        return;
                    }
                    if (guard->m_mode != InteractionMode::None || guard->m_textEditor) {
                        if (retries < 25) {
                            if (auto strong = weakCommit.lock()) {
                                QTimer::singleShot(80, guard, [strong = std::move(strong), retries] {
                                    (*strong)(retries + 1);
                                });
                            }
                            return;
                        }
                        finish();
                        return;
                    }

                    QString chosenLatex;
                    MathEvalResult eval;
                    auto tryCandidate = [&](const QString& cand) -> bool {
                        if (cand.trimmed().isEmpty())
                            return false;
                        const MathEvalResult r = evaluateLatex(cand);
                        if (r.ok) {
                            chosenLatex = cand;
                            eval = r;
                            return true;
                        }
                        return false;
                    };

                    if (preferTextOverride && tryCandidate(textFallbackLatex)) {
                        qInfo() << "SmartCalc: TextOcr corrigió '\\sec' ->" << textFallbackLatex;
                    } else {
                        // 1) Primer candidato de la pasada estándar
                        if (res.ok && !tryCandidate(res.latex)) {
                            // 2) Candidatos de la pasada 2 (trazo lleno 1:1 + beam search)
                            if (altRes.ok) {
                                if (!tryCandidate(altRes.latex)) {
                                    for (const QString& cand : altRes.candidates) {
                                        if (cand != altRes.latex && tryCandidate(cand))
                                            break;
                                    }
                                }
                            }
                            // 3) Resto de candidatos del beam search de la pasada estándar
                            if (!eval.ok) {
                                for (const QString& cand : res.candidates) {
                                    if (cand != res.latex && tryCandidate(cand))
                                        break;
                                }
                            }
                        } else if (!res.ok && altRes.ok) {
                            if (!tryCandidate(altRes.latex)) {
                                for (const QString& cand : altRes.candidates) {
                                    if (cand != altRes.latex && tryCandidate(cand))
                                        break;
                                }
                            }
                        }
                        // 4) Respaldo de una línea con TextOcrEngine
                        if (!eval.ok && !textFallbackLatex.isEmpty())
                            tryCandidate(textFallbackLatex);
                    }

                    if (!eval.ok) {
                        qInfo() << "SmartCalc: no evaluable. pass1:" << res.latex
                                << "pass2:" << altRes.latex
                                << "textFallback:" << textFallbackLatex
                                << "err:" << eval.error;
                        finish();
                        return; // silencio para el usuario
                    }
                    qInfo() << "SmartCalc: evaluación" << chosenLatex << "->" << eval.value;

                    // El "=" y TODOS los trazos de la expresión deben seguir ahí.
                    bool topPresent = false, bottomPresent = false;
                    int foundGroupStrokes = 0;
                    QString sourceLayerId;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (s.id == job.topId) {
                            topPresent = true;
                            if (sourceLayerId.isEmpty())
                                sourceLayerId = s.layerId;
                        }
                        if (s.id == job.bottomId)
                            bottomPresent = true;
                        if (job.groupIds.contains(s.id)) {
                            ++foundGroupStrokes;
                            if (sourceLayerId.isEmpty())
                                sourceLayerId = s.layerId;
                        }
                    }
                    if (!topPresent || !bottomPresent || foundGroupStrokes != job.groupIds.size()) {
                        finish();
                        return;
                    }

                    // Si ya hay trazos a la derecha del "=" en la misma línea, se trata de una ecuación
                    // (p. ej. "α + β = ω" o "2 + 3 = x"), no de una operación esperando resultado.
                    const double rhsMinX = job.eqBounds.center().x();
                    const double rhsMaxX = job.eqBounds.right()
                        + std::max(2.5 * job.lineHeight, 36.0 * job.worldPerPx);
                    const double rhsMinY = job.eqBounds.top() - 1.5 * job.lineHeight;
                    const double rhsMaxY = job.eqBounds.bottom() + 1.5 * job.lineHeight;
                    for (const Stroke& s : guard->m_doc.strokes()) {
                        if (s.tool != ToolType::Pen && s.tool != ToolType::Ballpoint)
                            continue;
                        if (s.id == job.topId || s.id == job.bottomId || job.groupIds.contains(s.id))
                            continue;
                        if (!s.bounds.isEmpty()
                            && s.bounds.left() >= rhsMinX && s.bounds.left() <= rhsMaxX
                            && s.bounds.bottom() >= rhsMinY && s.bounds.top() <= rhsMaxY) {
                            finish();
                            return;
                        }
                    }

                    const ThemeConfig theme =
                        effectiveThemeConfig(guard->m_doc.themeId(), guard->m_doc.customBackground());
                    QColor canvasBg = theme.background;
                    if (const auto& backdrop = guard->m_doc.currentPage().backdrop;
                        backdrop && backdrop->isValid()) {
                        canvasBg = backdrop->solidColor;
                    }

                    TextItem result;
                    result.id = freshId();
                    result.text = readAppSetting(QStringLiteral("ink/smartCalcFraction"), false).toBool()
                        ? formatMathResultAsFraction(eval.value)
                        : formatMathResult(eval.value);
                    result.color = smartCalcResultColor(job.inkColor, canvasBg);
                    result.fontFamilyIndex = 8; // Kalam (Plumón de pizarra, legible y de grosor equilibrado)
                    result.isLatex = false;
                    result.isCalcResult = true;
                    result.calcSourceStrokeIds.reserve(job.groupIds.size() + 2);
                    result.calcSourceStrokeIds.append(job.topId);
                    result.calcSourceStrokeIds.append(job.bottomId);
                    for (const QString& sid : job.groupIds)
                        result.calcSourceStrokeIds.append(sid);

                    // Calibrar el fontSize midiendo la altura real de tinta de dígitos ("08")
                    // para que la respuesta tenga el mismo tamaño visual que la escritura a mano.
                    constexpr double kRefPx = 100.0;
                    QFont refFont = makeCatalogFont(result.fontFamilyIndex, kRefPx, result.bold, result.italic);
                    refFont.setHintingPreference(QFont::PreferNoHinting);
                    const QFontMetricsF refMetrics(refFont);
                    const double refAscent = refMetrics.ascent();

                    QPainterPath digitRefPath;
                    digitRefPath.addText(QPointF(0.0, refAscent), refFont, QStringLiteral("08"));
                    const double refDigitH = std::max(20.0, digitRefPath.boundingRect().height());

                    const double targetVisualH =
                        std::clamp(job.lineHeight * 1.0, 12.0 * job.worldPerPx, 140.0 * job.worldPerPx);
                    result.fontSize = std::clamp(targetVisualH * (kRefPx / refDigitH),
                                                 6.0 * job.worldPerPx, 260.0 * job.worldPerPx);

                    QPainterPath textRefPath;
                    textRefPath.addText(QPointF(0.0, refAscent), refFont, result.text);
                    const QRectF refInk = textRefPath.boundingRect();
                    const double s = result.fontSize / kRefPx;
                    const double localInkLeft = refInk.isEmpty() ? 0.0 : refInk.left() * s;
                    const double localInkCenterY = refInk.isEmpty()
                        ? computeTextWorldBounds(result).center().y()
                        : refInk.center().y() * s;
                    result.pos = QPointF(job.eqBounds.right() + 0.35 * job.lineHeight - localInkLeft,
                                         job.eqBounds.center().y() - localInkCenterY);
                    result.bounds = computeTextWorldBounds(result);

                    guard->pushUndoSnapshot(guard->currentSnapshot());
                    guard->m_doc.texts().removeIf([&](const TextItem& existing) {
                        return existing.isCalcResult
                            && (existing.calcSourceStrokeIds.contains(job.topId)
                                || existing.calcSourceStrokeIds.contains(job.bottomId));
                    });
                    result.layerId = sourceLayerId;
                    guard->m_doc.texts().append(result);
                    if (!guard->m_formulaPendingStrokeIds.isEmpty()
                        && guard->m_formulaPendingEpoch == job.expectedEpoch
                        && guard->m_formulaPendingPage == job.expectedPage) {
                        QSet<QString> solved = job.groupIds;
                        solved.insert(job.topId);
                        solved.insert(job.bottomId);
                        guard->m_formulaPendingStrokeIds.removeIf([&](const QString& id) {
                            return solved.contains(id);
                        });
                        if (guard->m_formulaPendingStrokeIds.isEmpty()) {
                            guard->clearPendingFormula();
                        } else {
                            QRectF nextBounds;
                            for (const Stroke& s : guard->m_doc.strokes()) {
                                if (guard->m_formulaPendingStrokeIds.contains(s.id)) {
                                    nextBounds = nextBounds.isEmpty()
                                        ? s.bounds
                                        : nextBounds.united(s.bounds);
                                }
                            }
                            guard->m_formulaPendingBounds = nextBounds;
                        }
                    }
                    guard->invalidateStaticCache();
                    guard->saveAutosave();
                    guard->update();
                    emit guard->stateChanged();
                    finish();
                };
                (*commit)(0);
            },
            Qt::QueuedConnection);
    });
}

} // namespace finily
