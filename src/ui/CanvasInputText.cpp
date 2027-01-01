#include "CanvasWidget.h"
#include "CanvasInputInternal.h"
#include "CanvasWidgetInternal.h"
#include "ui/editor/EditorTheme.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/LiveStroke.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/SmartGuides.h"
#include "engine/TextEngine.h"

#include <QDateTime>
#include <QDebug>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QInputMethod>
#ifdef Q_OS_ANDROID
#include <QCoreApplication>
#include <QJniObject>
#endif
#include <QLineEdit>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QTimer>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <utility>

namespace finily {
#ifdef Q_OS_ANDROID
namespace {
int androidImeBottomLogicalPx(const QWidget* w) {
    const QJniObject activity = QNativeInterface::QAndroidApplication::context();
    if (!activity.isValid())
        return 0;
    const jint px = activity.callMethod<jint>("imeBottomInsetPx", "()I");
    if (px <= 0)
        return 0;
    const double dpr = w ? std::max(1.0, w->devicePixelRatioF()) : 1.0;
    return int(std::ceil(px / dpr));
}
} // namespace
#endif

bool CanvasWidget::hitTestTextBody(const TextItem& item, const QPointF& world,
                                   double tolerance) const {
    return hitTextBody(item, world, tolerance);
}

int CanvasWidget::hitTestTextHandle(const TextItem& item, const QPointF& world) const {
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const QPolygonF quad = textOrientedQuad(item);
    if (quad.size() != 4)
        return -1;
    // Dentro de la letra manda la letra: ahí los tiradores se quedan con una franja, más fina cuanto más corta sea.
    double tol = (tabletUi() ? 14.0 : 9.0) / zoom;
    if (hitTextBody(item, world, 0.0))
        tol = std::min(tol, 0.16 * std::min(vecLength(quad[1] - quad[0]), vecLength(quad[3] - quad[0])));
    for (int i = 0; i < 4; ++i) {
        if (pointDistance(quad[i], world) <= tol)
            return i;
    }
    if (!item.isLatex) {
        const QPointF leftMid = (quad[0] + quad[3]) * 0.5;
        const QPointF rightMid = (quad[1] + quad[2]) * 0.5;
        if (pointDistance(leftMid, world) <= tol * 1.4)
            return 4;
        if (pointDistance(rightMid, world) <= tol * 1.4)
            return 5;
    }
    // Tirador de rotación: 22 px por encima del borde superior (screen space).
    const QPointF edge = quad[1] - quad[0];
    const double edgeLen = vecLength(edge);
    QPointF normal = edgeLen > 1e-6 ? QPointF(edge.y(), -edge.x()) / edgeLen : QPointF(0.0, -1.0);
    if (normal.y() > 0.0)
        normal = -normal;
    const QPointF rotationHandle = (quad[0] + quad[1]) * 0.5 + normal * (22.0 / zoom);
    if (pointDistance(rotationHandle, world) <= tol * 1.7)
        return 6;
    return -1;
}

bool CanvasWidget::commitTextEditor() {
    if (!m_textEditor)
        return false;
    finishTextEditor(true);
    return true;
}

void CanvasWidget::openInlineTextEditor(const TextItem& draft,
                                        const QPointF& anchorScreen,
                                        const QString& existingTextId) {
    if (m_textEditor) {
        m_textEditor->finish(true, /*hideIme=*/false);
    }
    auto* editor = new InlineTextEditor(this);
    m_textEditor = editor;
    editor->draft = draft;
    editor->origText = draft.text;
    editor->editingId = existingTextId;
    editor->origFontSize = draft.fontSize;
    editor->origFamilyIndex = draft.fontFamilyIndex;
    editor->origBold = draft.bold;
    editor->origItalic = draft.italic;
    editor->origColor = draft.color;
    editor->origWrapWidth = draft.wrapWidth;
    editor->origAlign = draft.align;
    editor->origListKind = draft.listKind;
    editor->origEffect = draft.effect;
    editor->origEffectColor = draft.effectColor;
    editor->origLineHeight = draft.lineHeight;
    editor->origLetterSpacing = draft.letterSpacing;
    editor->setText(draft.text);
    const double zoom = m_doc.viewport().zoom;
    editor->zoomFactor = std::max(0.1, zoom);
    if (draft.isLatex) {
        editor->setFont(textFont(15.0, 2, false, false)); // JetBrains Mono para editar LaTeX
        editor->setPlaceholderText(QStringLiteral(R"(Ej: \frac{-b \pm \sqrt{b^2-4ac}}{2a})"));
        editor->setInputMethodHints(Qt::ImhMultiLine | Qt::ImhNoAutoUppercase
                                    | Qt::ImhNoPredictiveText | Qt::ImhPreferLatin);
    } else {
        editor->setFont(textFont(draft.fontSize * zoom, draft.fontFamilyIndex, draft.bold, draft.italic));
        editor->setInputMethodHints(Qt::ImhMultiLine);
    }
    editor->applyColors(draft.color);

    const int minW = draft.isLatex ? 260 : 180;
    editor->minEditorWidth = minW;
    editor->applyWrapMode();
    // Las letras se quedan donde estaban: se descuentan borde (1,5), relleno (6 y 3) y margen del documento (4).
    editor->move(anchorScreen.toPoint() - QPoint(12, 8));
    editor->adjustSizeToText(minW);
    connect(editor, &QPlainTextEdit::textChanged, editor, [this, editor, minW]() {
        editor->adjustSizeToText(minW);
        keepTextEditorInView();
        // Solo repintar el lienzo mientras se escribe si hay vista previa LaTeX activa.
        if (editor->draft.isLatex || editor->text().contains(QLatin1Char('$'))
            || editor->text().contains(QStringLiteral("\\["))) {
            update();
        }
    });
    editor->onStyleChanged = [this, editor] {
        keepTextEditorInView();
        emit stateChanged();
        update();
    };
    editor->onGeometryChanged = [this, editor] {
        if (m_textEditor == editor && editor->isVisible())
            keepTextEditorInView();
    };

    editor->commit = [this, editor, existingTextId](const QString& rawText) {
        const TextItem draft = editor->draft;
        QString text = rawText;
        bool isLatex = draft.isLatex;
        const QString trimmed = rawText.trimmed();
        if (trimmed.startsWith(QStringLiteral("$$")) && trimmed.endsWith(QStringLiteral("$$"))
            && trimmed.size() >= 5) {
            text = trimmed.mid(2, trimmed.size() - 4).trimmed();
            isLatex = true;
        } else if (trimmed.startsWith(QStringLiteral("\\[")) && trimmed.endsWith(QStringLiteral("\\]"))
                   && trimmed.size() >= 5) {
            text = trimmed.mid(2, trimmed.size() - 4).trimmed();
            isLatex = true;
        } else if (trimmed.startsWith(QLatin1Char('$')) && trimmed.endsWith(QLatin1Char('$'))
                   && trimmed.size() >= 3) {
            text = trimmed.mid(1, trimmed.size() - 2).trimmed();
            isLatex = true;
        } else if (isLatex) {
            text = trimmed;
        }
        if (existingTextId.isEmpty()) {
            if (text.trimmed().isEmpty()) {
                return;
            }
            pushUndoSnapshot(currentSnapshot());
            TextItem updated = draft;
            updated.text = text;
            updated.isLatex = isLatex;
            if (isLatex)
                updated.wrapWidth = 0.0;
            updated.bounds = textBounds(updated);
            m_doc.texts().append(updated);
            m_selectedTextId = updated.id;
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            return;
        }
        const bool unchanged = (text == editor->origText
            && isLatex == draft.isLatex
            && draft.fontFamilyIndex == editor->origFamilyIndex
            && std::abs(draft.fontSize - editor->origFontSize) < 1e-4
            && draft.bold == editor->origBold
            && draft.italic == editor->origItalic
            && draft.color == editor->origColor
            && std::abs(draft.wrapWidth - editor->origWrapWidth) < 1e-4
            && draft.align == editor->origAlign
            && draft.listKind == editor->origListKind
            && draft.effect == editor->origEffect
            && draft.effectColor == editor->origEffectColor
            && std::abs(draft.lineHeight - editor->origLineHeight) < 1e-4
            && std::abs(draft.letterSpacing - editor->origLetterSpacing) < 1e-4);
        if (text.trimmed().isEmpty() || unchanged) {
            return;
        }
        auto& texts = m_doc.texts();
        qsizetype foundIdx = -1;
        for (qsizetype i = 0; i < texts.size(); ++i) {
            if (texts.at(i).id == existingTextId) {
                foundIdx = i;
                break;
            }
        }
        if (foundIdx < 0) {
            return;
        }
        pushUndoSnapshot(currentSnapshot());
        TextItem updated = draft;
        updated.id = existingTextId;
        updated.text = text;
        updated.isLatex = isLatex;
        if (isLatex)
            updated.wrapWidth = 0.0;
        updated.bounds = textBounds(updated);
        m_doc.texts()[foundIdx] = updated;
        m_selectedTextId = existingTextId;
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
    };
    editor->onClosed = [this] {
        m_textEditor.clear(); // ya no se escribe, aunque el campo se borre después: su cápsula no debe quedarse
        m_textEditorClosedMs = nowMs();
#ifdef Q_OS_ANDROID
        // Al confirmar antes de que baje el teclado ya no llegará otro ajuste del editor.
        const Viewport before = m_doc.viewport();
        clampFiniteViewport();
        if (m_doc.viewport() != before)
            invalidateStaticCache();
#endif
        emit inlineTextEditorChanged(false, QRect());
        update();
    };

    editor->show();
    keepTextEditorInView();
    editor->moveCursor(QTextCursor::End);
    editor->setFocus(Qt::MouseFocusReason);
    if (QInputMethod* im = QGuiApplication::inputMethod()) {
        QPointer<CanvasWidget> self(this);
        connect(im, &QInputMethod::keyboardRectangleChanged, editor, [self, editor, im] {
            if (self && self->m_textEditor == editor && editor->isVisible() && im->isVisible())
                self->keepTextEditorInView();
        });
        connect(im, &QInputMethod::visibleChanged, editor, [self, editor, im] {
            if (self && self->m_textEditor == editor && editor->isVisible() && im->isVisible()) {
                self->keepTextEditorInView();
                QTimer::singleShot(180, editor, [self, editor, im] {
                    if (self && self->m_textEditor == editor && editor->isVisible() && im->isVisible())
                        self->keepTextEditorInView();
                });
                QTimer::singleShot(360, editor, [self, editor, im] {
                    if (self && self->m_textEditor == editor && editor->isVisible() && im->isVisible())
                        self->keepTextEditorInView();
                });
            }
        });
    }
#ifdef Q_OS_ANDROID
    {
        QPointer<CanvasWidget> self(this);
        QTimer::singleShot(250, editor, [self, editor] {
            if (self && self->m_textEditor == editor && editor->isVisible())
                self->keepTextEditorInView();
        });
    }
#endif
    invalidateStaticCache();
    update();
}

// Lo que se escribe nunca queda fuera de la pantalla: la hoja sube (o se corre) lo justo, con sitio para sus opciones.
void CanvasWidget::keepTextEditorInView() {
    if (!m_textEditor)
        return;
    constexpr int kTop = 72, kSide = 24;
    int bottomMargin = 96;
    if (QInputMethod* im = QGuiApplication::inputMethod(); im && im->isVisible()) {
        const QRectF kbRect = im->keyboardRectangle();
        if (!kbRect.isEmpty() && window()) {
            const int kbTopWin = mapFrom(window(), kbRect.topLeft().toPoint()).y();
            const int kbTopGlobal = mapFromGlobal(kbRect.topLeft().toPoint()).y();
            if (kbTopWin > 0 && kbTopWin < height())
                bottomMargin = std::max(bottomMargin, height() - kbTopWin + 16);
            else if (kbTopGlobal > 0 && kbTopGlobal < height())
                bottomMargin = std::max(bottomMargin, height() - kbTopGlobal + 16);
        }
    }
#ifdef Q_OS_ANDROID
    // El rectángulo de Qt puede ir un cuadro por detrás de los insets de Android.
    bottomMargin = std::max(bottomMargin, androidImeBottomLogicalPx(this) + 16);
#endif
    const int maxBottom = height() - kTop - 48;
    if (maxBottom > 0)
        bottomMargin = std::min(bottomMargin, maxBottom);
    const QRect box = m_textEditor->geometry();
    const QPoint shift(-std::clamp(box.right() - (width() - kSide), 0, std::max(0, box.left() - kSide)),
                       -std::clamp(box.bottom() - (height() - bottomMargin), 0, std::max(0, box.top() - kTop)));
    Viewport& vp = m_doc.viewport();
    const QPointF before(vp.x, vp.y);
    vp.x += shift.x();
    vp.y += shift.y();
#ifdef Q_OS_ANDROID
    // Una hoja que cabe entera se centra normalmente. Mientras el teclado ocupa la
    // parte inferior debe poder subir junto con el editor, sin mover el texto en el PDF.
    const double shiftedY = vp.y;
    clampFiniteViewport();
    if (bottomMargin > 96)
        vp.y = std::min(vp.y, shiftedY);
#else
    if (!shift.isNull())
        clampFiniteViewport();
#endif
    if (before != QPointF(vp.x, vp.y)) {
        m_textEditor->move(box.topLeft() + (QPointF(vp.x, vp.y) - before).toPoint());
        if (!scrollStaticCacheToViewport())
            invalidateStaticCache();
        if (auto* im = QGuiApplication::inputMethod())
            im->update(Qt::ImCursorRectangle);
        update();
    }
    emit inlineTextEditorChanged(true, m_textEditor->geometry());
}

void CanvasWidget::beginTextEditAt(const QPointF& screen, const QPointF& world) {
    const auto& texts = m_doc.texts();
    qsizetype hitIdx = -1;
    const double tol = 6.0 / std::max(0.05, m_doc.viewport().zoom);
    for (qsizetype i = texts.size(); i-- > 0;) {
        if (isLayerEditable(texts.at(i).layerId) && isLayerVisible(texts.at(i).layerId)
            && hitTextBody(texts.at(i), world, tol)) {
            hitIdx = i;
            break;
        }
    }
    if (hitIdx < 0) {
        finishTextEditor(true);
        return;
    }
    const TextItem existing = texts.at(hitIdx);
    if (m_textEditor)
        m_textEditor->finish(true, /*hideIme=*/existing.locked);
    clearSelection();
    m_selectedTextId = existing.id;
    if (existing.locked) {
        invalidateStaticCache();
        emit stateChanged();
        return;
    }
    const Viewport& vp = m_doc.viewport();
    const QPointF anchorScreen = existing.pos * vp.zoom + QPointF(vp.x, vp.y);
    openInlineTextEditor(existing, anchorScreen, existing.id);
    // El cursor queda donde se tocó.
    m_textEditor->setTextCursor(m_textEditor->cursorForPosition(m_textEditor->viewport()->mapFrom(this, screen.toPoint())));
}

bool CanvasWidget::tryBeginTextInput(const QPointF& screen, const QPointF& world, bool forceEdit) {
    if (m_tool != ToolType::Text && m_tool != ToolType::Lasso && m_tool != ToolType::Select) {
        return false;
    }
    const double zoom = m_doc.viewport().zoom;
    const auto& texts = m_doc.texts();
    if (!forceEdit && !m_selectedTextId.isEmpty()) {
        for (const auto& t : texts) {
            if (t.id == m_selectedTextId && !t.locked) {
                const int handle = hitTestTextHandle(t, world);
                if (handle >= 0) {
                    m_snapshotBeforeTextEdit = currentSnapshot();
                    m_textOriginalPos = t.pos;
                    m_textOriginalFontSize = t.fontSize;
                    m_textOriginalRotation = t.rotationDeg;
                    m_textOriginalWrapWidth = t.wrapWidth;
                    m_textOriginalBounds = t.bounds;
                    m_textOriginalQuad = textOrientedQuad(t);
                    m_textStartAngle = std::atan2(world.y() - m_textOriginalQuad.boundingRect().center().y(),
                                                  world.x() - m_textOriginalQuad.boundingRect().center().x());
                    m_textDragStartWorld = world;
                    m_textTapEdits = false;
                    m_textHandleIndex = handle;
                    m_mode = InteractionMode::TextMove;
                    return true;
                }
            }
        }
    }
    const TextItem* hitItem = nullptr;
    for (qsizetype i = texts.size(); i-- > 0;) {
        if (isLayerEditable(texts.at(i).layerId) && hitTextBody(texts.at(i), world, 8.0 / zoom)) {
            hitItem = &texts.at(i);
            break;
        }
    }
    // El lazo nunca captura ni mueve la capa base protegida de la diapositiva.
    if (m_tool == ToolType::Lasso && hitItem && hitItem->baseLayer)
        return false;
    if (hitItem && !forceEdit) {
        if ((m_tool == ToolType::Select || m_tool == ToolType::Lasso) && !hitItem->groupId.isEmpty()) {
            selectTogether(hitItem->id, world);
            return true;
        }
        const QString hitId = hitItem->id;
        const bool locked = hitItem->locked;
        const QPointF origPos = hitItem->pos;
        // Un toque sin arrastrar entra a escribir: con Texto siempre; con Seleccionar, si ya estaba elegido.
        m_textTapEdits = m_tool == ToolType::Text || (m_tool == ToolType::Select && m_selectedTextId == hitId);
        clearSelection();
        m_selectedTextId = hitId;
        if (locked) {
            invalidateStaticCache();
            emit stateChanged();
            return true;
        }
        m_snapshotBeforeTextEdit = currentSnapshot();
        m_textOriginalPos = origPos;
        m_textOriginalFontSize = hitItem->fontSize;
        m_textOriginalRotation = hitItem->rotationDeg;
        m_textOriginalWrapWidth = hitItem->wrapWidth;
        m_textOriginalBounds = hitItem->bounds;
        m_textOriginalQuad = textOrientedQuad(*hitItem);
        m_textHandleIndex = -1;
        m_textDragStartWorld = world;
        m_mode = InteractionMode::TextMove;
        invalidateStaticCache();
        emit stateChanged();
        return true;
    }
    if (m_tool == ToolType::Text || (hitItem && forceEdit)) {
        if (hitItem) {
            beginTextEditAt(screen, world);
            return true;
        }
        if (!isActiveLayerEditable()) {
            emit toastRequested(tr("La capa activa está oculta o bloqueada"));
            return true;
        }
        clearSelection();
        const InlineTextState remembered = inlineTextState();
        TextItem draft;
        draft.id = freshId();
        draft.layerId = activeLayerId();
        draft.pos = world;
        draft.fontSize = remembered.fontSize;
        draft.fontFamilyIndex = remembered.fontFamilyIndex;
        draft.bold = remembered.bold;
        draft.italic = remembered.italic;
        draft.align = remembered.align;
        draft.listKind = remembered.listKind;
        draft.effect = remembered.effect;
        draft.effectColor = remembered.effectColor;
        draft.color = textColor();
        openInlineTextEditor(draft, screen, {});
        return true;
    }
    return false;
}

void CanvasWidget::moveText(const QPointF& world, Qt::KeyboardModifiers mods) {
    m_activeGuides.clear();
    const bool bypass = mods.testFlag(Qt::AltModifier);
    for (auto& item : m_doc.texts()) {
        if (item.id != m_selectedTextId)
            continue;
        const int handle = m_textHandleIndex;
        if (handle >= 0 && handle < 4) {
            // Esquinas: escala proporcional de fontSize y del ancho fijo.
            const QPointF anchor = m_textOriginalQuad.at((handle + 2) % 4);
            const QPointF diagonal = m_textOriginalQuad.at(handle) - anchor;
            const QPointF target = diagonal + world - m_textDragStartWorld;
            const double denom = diagonal.x() * diagonal.x() + diagonal.y() * diagonal.y();
            const double scale = std::clamp(
                denom > 1e-8 ? (diagonal.x() * target.x() + diagonal.y() * target.y()) / denom : 1.0,
                0.35, 5.0);
            item.fontSize = std::clamp(m_textOriginalFontSize * scale, 10.0, 180.0);
            const double appliedScale = m_textOriginalFontSize > 1e-6
                ? item.fontSize / m_textOriginalFontSize
                : scale;
            if (m_textOriginalWrapWidth > 0.0)
                item.wrapWidth = std::max(20.0, m_textOriginalWrapWidth * appliedScale);
            item.pos = anchor + (m_textOriginalPos - anchor) * appliedScale;
            m_lastTextFontSize = item.fontSize;
        } else if (handle == 4 || handle == 5) {
            // Tiradores laterales: cambian wrapWidth en vivo sin tocar fontSize.
            const QPointF edge = m_textOriginalQuad.at(1) - m_textOriginalQuad.at(0);
            const double len = vecLength(edge);
            const QPointF axis = len > 1e-6 ? edge / len : QPointF(1.0, 0.0);
            const QPointF deltaVec = world - m_textDragStartWorld;
            const double rawDelta = deltaVec.x() * axis.x() + deltaVec.y() * axis.y();
            const double baseWidth = m_textOriginalWrapWidth > 0.0 ? m_textOriginalWrapWidth : len;
            const double clampedWidth = std::clamp(baseWidth + (handle == 5 ? rawDelta : -rawDelta), 40.0, 20000.0);
            item.wrapWidth = clampedWidth;
            if (handle == 4)
                item.pos = m_textOriginalPos + axis * (baseWidth - clampedWidth);
        } else if (handle == 6) {
            // Tirador de rotación con imantado suave a 15°/45° (±3°).
            const QPointF center = m_textOriginalQuad.boundingRect().center();
            const double angle = std::atan2(world.y() - center.y(), world.x() - center.x());
            double degrees = m_textOriginalRotation + qRadiansToDegrees(angle - m_textStartAngle);
            while (degrees > 180.0)
                degrees -= 360.0;
            while (degrees < -180.0)
                degrees += 360.0;
            if (m_smartGuidesEnabled && m_smartGuideOptions.orthoPerpGuides && !bypass) {
                constexpr double step = 15.0; // incluye los múltiplos de 45°
                const double snapped = std::round(degrees / step) * step;
                if (std::abs(degrees - snapped) <= 3.0) {
                    degrees = snapped;
                    const double rad = qDegreesToRadians(degrees);
                    const double arm = std::max(45.0, m_textOriginalQuad.boundingRect().width() * 0.55);
                    m_activeGuides = {{
                        center - QPointF(std::cos(rad), std::sin(rad)) * arm,
                        center + QPointF(std::cos(rad), std::sin(rad)) * arm,
                        QStringLiteral("%1°").arg(qRound(degrees)),
                        true,
                        SmartGuideKind::Angle,
                    }};
                }
            }
            item.rotationDeg = degrees;
        } else {
            const QPointF rawDelta = world - m_textDragStartWorld;
            const QRectF proposedBox = m_textOriginalBounds.translated(rawDelta);
            const auto snap = snapMovingBoxWithGuides(
                proposedBox, buildBoxSnapContext({}, {item.id}, {}, bypass));
            item.pos = m_textOriginalPos + rawDelta + snap.delta;
            m_activeGuides = snap.guides;
        }
        item.bounds = computeTextWorldBounds(item);
    }
    update();
}

} // namespace finily
