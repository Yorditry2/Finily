#include "CanvasWidget.h"
#include "CanvasWidgetInternal.h"
#include "core/ShapeProtocols.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/HandwritingOcrEngine.h"
#include "engine/InkEngine.h"
#include "engine/LassoEngine.h"
#include "engine/LiveStroke.h"
#include "engine/PdfEngine.h"
#include "engine/PdfPageCache.h"
#include "engine/SmartCalc.h"
#include "engine/SmartGuides.h"
#include "engine/TextEngine.h"

#include <QDateTime>
#include <QDebug>
#include <QFontMetricsF>
#include <QGuiApplication>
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
namespace {

constexpr std::array<double, 3> kSteadinessSigmaWorld = {0.6, 1.6, 3.0};

StrokePoint inputPoint(QPointF p, double pressure, double tiltX, double tiltY, qint64 timestampMs) {
    return {
        p.x(),
        p.y(),
        std::clamp(pressure, 0.0, 1.0),
        timestampMs,
        std::clamp(tiltX, -60.0, 60.0),
        std::clamp(tiltY, -60.0, 60.0),
    };
}

StrokePoint snappedPoint(const StrokePoint& origin, StrokePoint point) {
    const double dx = point.x - origin.x;
    const double dy = point.y - origin.y;
    const double step = std::numbers::pi / 12.0;
    const double angle = std::round(std::atan2(dy, dx) / step) * step;
    const double dist = std::hypot(dx, dy);
    point.x = origin.x + dist * std::cos(angle);
    point.y = origin.y + dist * std::sin(angle);
    return point;
}

// Polígono regular inscrito: centro en `center`, radio hasta `end`; el primer vértice apunta al arrastre.
QVector<QPointF> regularPolygon(QPointF center, QPointF end, int sides) {
    const QPointF d = end - center;
    const double radius = std::hypot(d.x(), d.y());
    const double start = radius < 1e-6 ? -std::numbers::pi / 2.0 : std::atan2(d.y(), d.x());
    QVector<QPointF> out;
    out.reserve(sides);
    for (int i = 0; i < sides; ++i) {
        const double a = start + 2.0 * std::numbers::pi * i / sides;
        out.append(center + QPointF(std::cos(a), std::sin(a)) * radius);
    }
    return out;
}

void createShapeVertices(ShapeItem& shape,
                         QPointF origin,
                         QPointF end,
                         int polygonSides = 6,
                         int quadVariant = 0) {
    const QRectF r = QRectF(origin, end).normalized();
    switch (shape.kind) {
    case ShapeKind::Polyline:
        if (quadVariant == 1) {
            shape.vertices = {
                {r.left() + r.width() * 0.22, r.top()},
                r.topRight(),
                {r.right() - r.width() * 0.22, r.bottom()},
                r.bottomLeft(),
            };
        } else if (quadVariant == 2) {
            shape.vertices = {
                {r.left() + r.width() * 0.20, r.top()},
                {r.right() - r.width() * 0.20, r.top()},
                r.bottomRight(),
                r.bottomLeft(),
            };
        } else if (quadVariant == 3) {
            shape.vertices = {
                r.topLeft(),
                {r.right() - r.width() * 0.28, r.top()},
                r.bottomRight(),
                r.bottomLeft(),
            };
        } else if (quadVariant == 4) {
            shape.vertices = {
                {r.left() + r.width() * 0.18, r.top()},
                {r.right() - r.width() * 0.08, r.top() + r.height() * 0.22},
                r.bottomRight(),
                {r.left(), r.bottom() - r.height() * 0.08},
            };
        } else {
            shape.vertices = regularPolygon(origin, end, polygonSides);
        }
        break;
    case ShapeKind::Line:
    case ShapeKind::Circle:
    case ShapeKind::Brace:
        shape.vertices = {origin, end};
        break;
    case ShapeKind::Ellipse:
    case ShapeKind::Rectangle:
    case ShapeKind::Axes:
    case ShapeKind::Solid3D:
        shape.vertices = {r.topLeft(), r.bottomRight()};
        break;
    case ShapeKind::Triangle:
        shape.vertices = {{r.center().x(), r.top()}, r.bottomRight(), r.bottomLeft()};
        break;
    case ShapeKind::Radical:
        shape.vertices = {
            {r.left() + r.width() * 0.22, r.bottom()},
            {r.left() + r.width() * 0.42, r.top()},
            r.topRight(),
        };
        break;
    case ShapeKind::RightAngle:
        shape.vertices = {{end.x(), origin.y()}, origin, {origin.x(), end.y()}};
        break;
    case ShapeKind::Curve: {
        const double lift = std::max(24.0, pointDistance(origin, end) * 0.25);
        shape.vertices = {origin, (origin + end) * 0.5 + QPointF(0.0, -lift), end};
        break;
    }
    case ShapeKind::Arc:
    case ShapeKind::Sector:
    case ShapeKind::AngleMarker: {
        const QPointF ray = end - origin;
        const double angle =
            (shape.kind == ShapeKind::AngleMarker) ? (std::numbers::pi / 4.0) : (std::numbers::pi / 2.0);
        const QPointF second(ray.x() * std::cos(angle) + ray.y() * std::sin(angle),
                             ray.y() * std::cos(angle) - ray.x() * std::sin(angle));
        shape.vertices = {origin, end, origin + second};
        break;
    }
    case ShapeKind::ShadedRegion:
        break;
    }
    shape.closed = shape.kind == ShapeKind::Circle || shape.kind == ShapeKind::Ellipse
        || shape.kind == ShapeKind::Rectangle || shape.kind == ShapeKind::Triangle
        || shape.kind == ShapeKind::Polyline || shape.kind == ShapeKind::Sector;
    shape.bounds = computeShapeBounds(shape);
}

bool drawsFromEndpoints(ShapeKind kind) {
    return kind == ShapeKind::Line || kind == ShapeKind::Curve || kind == ShapeKind::Brace;
}

std::optional<QPointF> handleAnchor(const ShapeItem& shape, int index) {
    const auto handles = getShapeHandles(shape);
    if (handles.size() == 4 && index >= 0 && index < 4
        && (shape.kind == ShapeKind::Rectangle || shape.kind == ShapeKind::Ellipse
            || shape.kind == ShapeKind::Axes || shape.kind == ShapeKind::Solid3D)) {
        return handles[(index + 2) % 4];
    }
    if (shape.kind == ShapeKind::Circle && index == 1 && !shape.vertices.isEmpty()) {
        return shape.vertices[0];
    }
    if (shape.kind == ShapeKind::Line && index >= 0 && index < 2 && shape.vertices.size() >= 2) {
        return shape.vertices[1 - index];
    }
    if (shape.kind == ShapeKind::Polyline && index > 0 && index < shape.vertices.size()) {
        return shape.vertices[index - 1];
    }
    if (shape.kind == ShapeKind::Radical && index == 2 && shape.vertices.size() >= 2) {
        return shape.vertices[1];
    }
    return std::nullopt;
}

// hitTestTextItem del motor ya resuelve posición + rotación en espacio mundo.
bool hitTextBody(const TextItem& item, const QPointF& world, double tolerance) {
    return hitTestTextItem(item, world, tolerance);
}

QPointF unrotateImagePoint(const ImageItem& img, const QPointF& world) {
    if (std::abs(img.rotationDeg) <= 1e-3)
        return world;
    const QPointF c = img.rect.center();
    const double rad = qDegreesToRadians(-img.rotationDeg);
    const QPointF d = world - c;
    return QPointF(c.x() + d.x() * std::cos(rad) - d.y() * std::sin(rad),
                   c.y() + d.x() * std::sin(rad) + d.y() * std::cos(rad));
}

int hitTestImageHandle(const ImageItem& img, const QPointF& world, double zoom) {
    const QPointF local = unrotateImagePoint(img, world);
    const int h = hitTestLassoHandle(img.rect, local, zoom);
    if (h >= 0 && h < 4)
        return h;
    if (img.isSticker && !img.locked) {
        const QPointF rotPt(img.rect.center().x(), img.rect.top() - 28.0 / std::max(0.05, zoom));
        if (pointDistance(local, rotPt) <= 12.0 / std::max(0.05, zoom))
            return 4;
    }
    return -1;
}

bool sameHighlightGeometry(const ShapeItem& a, const ShapeItem& b) {
    if (a.kind != b.kind || a.vertices.size() != b.vertices.size()) {
        return false;
    }
    auto closePts = [](const QPointF& p, const QPointF& q) {
        return pointDistance(p, q) <= 0.5;
    };
    bool forwardMatch = true;
    for (qsizetype i = 0; i < a.vertices.size(); ++i) {
        if (!closePts(a.vertices.at(i), b.vertices.at(i))) {
            forwardMatch = false;
            break;
        }
    }
    if (forwardMatch) {
        return true;
    }
    if (a.kind == ShapeKind::Line && a.vertices.size() == 2) {
        return closePts(a.vertices.at(0), b.vertices.at(1))
            && closePts(a.vertices.at(1), b.vertices.at(0));
    }
    return false;
}

} // namespace

StrokePoint CanvasWidget::makeInputPoint(const QPointF& p, double pressure, double tiltX, double tiltY) {
    const qint64 now = nowMs();
    qint64 t = now;
    const quint64 ts = m_inputEventTs;
    if (ts != 0) {
        const bool jumped = m_eventClockValid
            && (ts < m_prevEventTs || ts - m_prevEventTs > 1000);
        if (!m_eventClockValid || jumped) {
            // Reancla el reloj del hardware a la base nowMs().
            m_eventClockOffset = now - qint64(ts);
            m_eventClockValid = true;
        } else {
            t = qint64(ts) + m_eventClockOffset;
        }
        m_prevEventTs = ts;
    }
    t = std::max(t, m_lastPointTimeMs);
    m_lastPointTimeMs = t;
    return inputPoint(p, pressure, tiltX, tiltY, t);
}

bool CanvasWidget::hitTestTextBody(const TextItem& item, const QPointF& world,
                                   double tolerance) const {
    return hitTextBody(item, world, tolerance);
}

int CanvasWidget::hitTestTextHandle(const TextItem& item, const QPointF& world) const {
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const double tol = 9.0 / zoom;
    const QPolygonF quad = textOrientedQuad(item);
    if (quad.size() != 4)
        return -1;
    for (int i = 0; i < 4; ++i) {
        if (pointDistance(quad[i], world) <= tol)
            return i;
    }
    if (!item.isLatex) {
        const QPointF leftMid = (quad[0] + quad[3]) * 0.5;
        const QPointF rightMid = (quad[1] + quad[2]) * 0.5;
        if (pointDistance(leftMid, world) <= tol * 1.5)
            return 4;
        if (pointDistance(rightMid, world) <= tol * 1.5)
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

ShapeItem* CanvasWidget::findShapeById(const QString& id) {
    if (id.isEmpty()) {
        return nullptr;
    }
    if (m_hasActiveShape && m_activeShape.id == id) {
        return &m_activeShape;
    }
    for (auto& shape : m_doc.shapes()) {
        if (shape.id == id) {
            return &shape;
        }
    }
    return nullptr;
}

const ShapeItem* CanvasWidget::findShapeById(const QString& id) const {
    if (id.isEmpty()) {
        return nullptr;
    }
    if (m_hasActiveShape && m_activeShape.id == id) {
        return &m_activeShape;
    }
    for (const auto& shape : m_doc.shapes()) {
        if (shape.id == id) {
            return &shape;
        }
    }
    return nullptr;
}

void CanvasWidget::cancelInteraction() {
    cancelPendingInkPacing();
    if (m_polylineActive) {
        cancelActivePolyline();
        return;
    }
    finishTextEditor(false);
    const DocumentSnapshot* snapshot = nullptr;
    switch (m_mode) {
    case InteractionMode::Erase:
        snapshot = &m_snapshotBeforeErase;
        break;
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeScale:
        snapshot = &m_snapshotBeforeShapeEdit;
        break;
    case InteractionMode::LassoMove:
    case InteractionMode::LassoScale:
    case InteractionMode::LassoRotate:
        snapshot = &m_snapshotBeforeLassoTransform;
        break;
    case InteractionMode::TextMove:
        snapshot = &m_snapshotBeforeTextEdit;
        break;
    case InteractionMode::ImageMove:
    case InteractionMode::ImageResize:
        snapshot = &m_snapshotBeforeImageEdit;
        break;
    default:
        break;
    }
    if (snapshot) {
        m_doc.restoreSnapshot(*snapshot);
    }
    const bool wasRadial = m_radialOpen;
    m_holdTimer->stop();
    m_radialOpen = false;
    m_holdEraseUpper = false;
    m_holdEraseLower = false;
    clearEraserCursor();
    m_liveInk.reset(m_liveInkLayer);
    m_lastLiveDirtyRect = {};
    m_hasActiveStroke = false;
    m_hasActiveShape = false;
    m_holdSnappedToShape = false;
    m_lassoPreviewDelta = QPointF();
    m_mode = InteractionMode::None;
    m_erasedAnything = false;
    m_activeHandleIndex = -1;
    m_rightClickOnSelection = false;
    m_activeGuides.clear();
    clearSelection();
    updateCursorShape();
    if (wasRadial)
        update(radialMenuRect());
}

void CanvasWidget::cancelActivePolyline() {
    m_polylineActive = false;
    m_lastPolylineTapMs = -1;
    m_polylineVertices.clear();
    m_polylineSnapClose = false;
    m_hasActiveShape = false;
    m_activeGuides.clear();
    m_selectedShapeId.clear();
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::finishActivePolyline(bool closeShape) {
    if (!m_polylineActive) {
        return;
    }
    if (m_polylineVertices.size() < (closeShape ? 3 : 2)) {
        cancelActivePolyline();
        return;
    }
    ShapeItem shape = m_activeShape;
    shape.vertices = m_polylineVertices;
    shape.closed = closeShape;
    if (shape.vertices.size() > 2
        && pointDistance(shape.vertices.front(), shape.vertices.back()) < 0.001) {
        shape.vertices.removeLast();
    }
    shape.bounds = computeShapeBounds(shape);
    pushUndoSnapshot(currentSnapshot());
    m_doc.shapes().append(shape);
    attachNewShape(m_doc.shapes());
    m_polylineActive = false;
    m_lastPolylineTapMs = -1;
    m_polylineVertices.clear();
    m_polylineSnapClose = false;
    m_hasActiveShape = false;
    m_activeGuides.clear();
    m_selectedShapeId = shape.id;
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

void CanvasWidget::updateLinkedPreview(const QVector<ShapeItem>& original, const QSet<QString>& edited) {
    const bool linked = updateShapeLinks(m_doc.shapes(), original, edited);
    if (linked || m_linkedPreview) {
        invalidateStaticCache();
    }
    m_linkedPreview = linked;
}

void CanvasWidget::openInlineTextEditor(const TextItem& draft,
                                        const QPointF& anchorScreen,
                                        const QString& existingTextId) {
    if (m_textEditor) {
        finishTextEditor(true);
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
    editor->setText(draft.text);
    const double zoom = m_doc.viewport().zoom;
    editor->zoomFactor = std::max(0.1, zoom);
    if (draft.isLatex) {
        editor->setFont(textFont(15.0, 2, false, false)); // JetBrains Mono para editar LaTeX
        editor->setPlaceholderText(QStringLiteral(R"(Ej: \frac{-b \pm \sqrt{b^2-4ac}}{2a})"));
    } else {
        editor->setFont(textFont(draft.fontSize * zoom, draft.fontFamilyIndex, draft.bold, draft.italic));
    }
    const ThemeConfig theme = effectiveThemeConfig(m_doc.themeId(), m_doc.customBackground());
    const QString bgCss = theme.isDark
        ? QStringLiteral("rgba(12,18,32,0.88)")
        : QStringLiteral("rgba(255,255,255,0.92)");
    const QString style = QStringLiteral(
        "QPlainTextEdit { background: %1; color: %2; border: 1.5px solid %3; "
        "border-radius: 6px; padding: 3px 6px; }");
    editor->setStyleSheet(style.arg(bgCss, draft.color.name(), theme.accent.name()));

    const int minW = draft.isLatex ? 260 : 180;
    editor->applyWrapMode();
    editor->move(anchorScreen.toPoint());
    editor->adjustSizeToText(minW);
    connect(editor, &QPlainTextEdit::textChanged, editor, [this, editor, minW]() {
        editor->adjustSizeToText(minW);
        // Solo repintar el lienzo mientras se escribe si hay vista previa LaTeX activa.
        if (editor->draft.isLatex || editor->text().contains(QLatin1Char('$'))
            || editor->text().contains(QStringLiteral("\\["))) {
            update();
        }
    });
    editor->onStyleChanged = [this, editor] {
        emit inlineTextEditorChanged(true, editor->geometry());
        emit stateChanged();
        update();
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
            && std::abs(draft.wrapWidth - editor->origWrapWidth) < 1e-4);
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
        if (!isLatex && m_textOcrAltEpoch == m_doc.sessionEpoch()
            && m_textOcrOriginals.contains(existingTextId)) {
            const QString prevText = m_textOcrOriginals.value(existingTextId);
            const QString cleanedNew = text.trimmed();
            if (prevText.trimmed() != cleanedNew) {
                HandwritingOcrEngine::recordUserCorrection(prevText, cleanedNew);
                m_textOcrOriginals.insert(existingTextId, cleanedNew);
                if (m_textOcrAlternatives.contains(existingTextId)) {
                    auto& alts = m_textOcrAlternatives[existingTextId];
                    const qsizetype oldIdx = alts.indexOf(prevText.trimmed());
                    if (oldIdx >= 0) {
                        if (!alts.contains(cleanedNew))
                            alts[oldIdx] = cleanedNew;
                    } else if (!alts.contains(cleanedNew)) {
                        if (alts.size() < 4)
                            alts.append(cleanedNew);
                        else if (!alts.isEmpty())
                            alts.last() = cleanedNew;
                    }
                }
            }
        }
        m_selectedTextId = existingTextId;
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
    };
    editor->onClosed = [this] {
        m_textEditorClosedMs = nowMs();
        emit inlineTextEditorChanged(false, QRect());
        update();
    };

    editor->show();
    editor->setFocus(Qt::MouseFocusReason);
    editor->selectAll();
    emit inlineTextEditorChanged(true, editor->geometry());
    invalidateStaticCache();
    update();
}

void CanvasWidget::beginTextEditAt(const QPointF& screen, const QPointF& world) {
    Q_UNUSED(screen);
    finishTextEditor(true);
    const auto& texts = m_doc.texts();
    qsizetype hitIdx = -1;
    const double tol = 6.0 / std::max(0.05, m_doc.viewport().zoom);
    for (qsizetype i = texts.size(); i-- > 0;) {
        if (hitTextBody(texts.at(i), world, tol)) {
            hitIdx = i;
            break;
        }
    }
    if (hitIdx < 0) {
        return;
    }
    const TextItem existing = texts.at(hitIdx);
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
}

void CanvasWidget::startShapeEdit(const ShapeItem& shape, InteractionMode mode, int handle) {
    m_selectedShapeId = shape.id;
    if (shape.locked) {
        m_mode = InteractionMode::None;
        invalidateStaticCache();
        emit stateChanged();
        return;
    }
    m_snapshotBeforeShapeEdit = currentSnapshot();
    m_activeHandleIndex = handle;
    m_shapeDragOriginalVertices = shape.vertices;
    m_shapeDragOriginalKind = shape.kind;
    m_shapeDragOriginalDimensionGap = shape.dimensionGap;
    m_mode = mode;
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::startImageEdit(const ImageItem& image, int handle) {
    m_selectedImageId = image.id;
    if (image.locked) {
        m_mode = InteractionMode::None;
        invalidateStaticCache();
        emit stateChanged();
        return;
    }
    m_mode = (handle >= 0) ? InteractionMode::ImageResize : InteractionMode::ImageMove;
    m_imageHandleIndex = handle;
    m_imageOriginalRect = image.rect;
    m_imageOriginalRotation = image.rotationDeg;
    const QPointF c = image.rect.center();
    m_imageStartAngle = std::atan2(m_imageDragStartWorld.y() - c.y(), m_imageDragStartWorld.x() - c.x());
    m_snapshotBeforeImageEdit = currentSnapshot();
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::startSelectionTransform(int handle, const QPointF& world) {
    m_lassoHandleIndex = handle;
    m_lassoPreviewDelta = QPointF();
    m_snapshotBeforeLassoTransform = currentSnapshot();
    m_lassoDragStartWorld = world;
    m_mode = (handle == 4)  ? InteractionMode::LassoRotate
           : (handle >= 0)  ? InteractionMode::LassoScale
                            : InteractionMode::LassoMove;
    const QVector<QPointF> corners{
        m_lassoBounds.topLeft(),
        m_lassoBounds.topRight(),
        m_lassoBounds.bottomRight(),
        m_lassoBounds.bottomLeft(),
    };
    m_lassoTransformCenter =
        (handle >= 0 && handle < 4) ? corners.at((handle + 2) % 4) : m_lassoBounds.center();
    m_lassoStartAngle =
        std::atan2(world.y() - m_lassoTransformCenter.y(), world.x() - m_lassoTransformCenter.x());
}

void CanvasWidget::selectTogether(const QString& id, const QPointF& world) {
    if (!hasLassoSelection() || !selectedItemIds().contains(id)) {
        clearSelection();
        expandLassoSelection(id);
        invalidateStaticCache();
        emit stateChanged();
    }
    startSelectionTransform(-1, world);
}

void CanvasWidget::beginFillAt(const QPointF& world) {
    auto region = shadedRegionAt(world, m_doc.shapes(), m_color, m_shadePattern);
    if (!region) {
        emit toastRequested(tr("No hay una región cerrada en ese punto"));
        return;
    }
    auto& shapes = m_doc.shapes();
    int sameRegionCount = 0;
    qsizetype lastSameRegionIdx = -1;
    qsizetype exactMatchIdx = -1;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        const auto& shape = shapes.at(i);
        if (shape.kind == ShapeKind::ShadedRegion && shape.vertices == region->vertices
            && shape.shadeContourStarts == region->shadeContourStarts) {
            ++sameRegionCount;
            lastSameRegionIdx = i;
            if (shape.color == region->color && shape.shadePattern == m_shadePattern) {
                exactMatchIdx = i;
            }
        }
    }
    pushUndoSnapshot(currentSnapshot());
    if (exactMatchIdx >= 0) {
        // Tocar de nuevo con el mismo color y trama quita esa capa (toggle) y renumera las restantes.
        shapes.removeAt(exactMatchIdx);
        int nextLayer = 0;
        for (auto& shape : shapes) {
            if (shape.kind == ShapeKind::ShadedRegion && shape.vertices == region->vertices
                && shape.shadeContourStarts == region->shadeContourStarts) {
                shape.shadeLayer = nextLayer++;
            }
        }
    } else if (sameRegionCount >= 3 && lastSameRegionIdx >= 0) {
        // Máximo 3 capas superpuestas en una misma región.
        shapes[lastSameRegionIdx].color = region->color;
        shapes[lastSameRegionIdx].shadePattern = m_shadePattern;
        shapes[lastSameRegionIdx].opacity = m_shadeOpacity;
    } else {
        // Añadir nueva capa encima desplazada/alternada para distinguir ambos colores.
        region->id = freshId();
        region->shadeLayer = sameRegionCount;
        region->opacity = m_shadeOpacity;
        shapes.append(*region);
    }
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
}

bool CanvasWidget::tryBeginSelectTool(const QPointF& world) {
    if (m_tool != ToolType::Select && !m_touchSelectionActive) {
        return false;
    }
    const double zoom = m_doc.viewport().zoom;
    if (const auto* selected = std::as_const(*this).findShapeById(m_selectedShapeId)) {
        const int vertex = hitTestHandle(*selected, world, 8.0 / zoom);
        if (vertex >= 0) {
            m_shapeDragStartWorld = world;
            startShapeEdit(*selected, InteractionMode::ShapeDragHandle, vertex);
            return true;
        }
        const int side = hitTestResizeHandle(*selected, world, zoom);
        if (side >= 0) {
            m_shapeDragStartWorld = world;
            startShapeEdit(*selected, InteractionMode::ShapeScale, side);
            return true;
        }
    }
    const auto& images = m_doc.images();
    for (const auto& image : images) {
        if (image.id != m_selectedImageId || image.isPdfPage) {
            continue;
        }
        const int handle = hitTestImageHandle(image, world, zoom);
        if (handle >= 0) {
            m_imageDragStartWorld = world;
            startImageEdit(image, handle);
            return true;
        }
    }
    if (hasLassoSelection()) {
        const int handle = hitTestLassoHandle(m_lassoBounds, world, zoom);
        if (handle >= 0) {
            startSelectionTransform(handle, world);
            return true;
        }
        // Si ya hay una selección múltiple/lazo (p. ej. fórmula LaTeX + figura) y se
        // arrastra desde dentro de su marco, mover todo junto sin deshacer la selección.
        if (m_lassoBounds.contains(world)) {
            startSelectionTransform(-1, world);
            return true;
        }
    }

    // Textos por encima de formas, trazos e imágenes (salvo los tiradores ya activos).
    const auto& texts = m_doc.texts();
    for (qsizetype i = texts.size(); i-- > 0;) {
        const auto& t = texts.at(i);
        const int textHandle = (t.id == m_selectedTextId && !t.locked)
            ? hitTestTextHandle(t, world) : -1;
        if (textHandle >= 0) {
            m_snapshotBeforeTextEdit = currentSnapshot();
            m_textOriginalPos = t.pos;
            m_textOriginalFontSize = t.fontSize;
            m_textOriginalRotation = t.rotationDeg;
            m_textOriginalWrapWidth = t.wrapWidth;
            m_textOriginalBounds = t.bounds;
            m_textOriginalQuad = textOrientedQuad(t);
            const QPointF quadCenter = m_textOriginalQuad.boundingRect().center();
            m_textStartAngle = std::atan2(world.y() - quadCenter.y(), world.x() - quadCenter.x());
            m_textDragStartWorld = world;
            m_textHandleIndex = textHandle;
            m_mode = InteractionMode::TextMove;
            invalidateStaticCache();
            emit stateChanged();
            return true;
        }
        if (hitTextBody(t, world, 8.0 / zoom)) {
            if (!m_touchSelectionActive)
                return false;
            clearSelection();
            m_selectedTextId = t.id;
            m_snapshotBeforeTextEdit = currentSnapshot();
            m_textOriginalPos = t.pos;
            m_textOriginalFontSize = t.fontSize;
            m_textOriginalRotation = t.rotationDeg;
            m_textOriginalWrapWidth = t.wrapWidth;
            m_textOriginalBounds = t.bounds;
            m_textOriginalQuad = textOrientedQuad(t);
            m_textStartAngle = 0.0;
            m_textDragStartWorld = world;
            m_textHandleIndex = -1;
            m_mode = InteractionMode::TextMove;
            invalidateStaticCache();
            emit stateChanged();
            return true;
        }
    }

    const double tolerance = 8.0 / zoom;
    const auto& shapes = m_doc.shapes();
    const auto& strokes = m_doc.strokes();
    auto selectShape = [&](const ShapeItem& shape) {
        if (!shape.groupId.isEmpty() || !shape.shadeBoundary.isEmpty()) {
            selectTogether(shape.id, world);
            return;
        }
        if (m_selectedShapeId != shape.id) {
            clearSelection();
        }
        m_shapeDragStartWorld = world;
        startShapeEdit(shape, InteractionMode::ShapeMove);
    };

    for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
        if (it->kind != ShapeKind::ShadedRegion && hitTestShape(*it, world, tolerance)) {
            selectShape(*it);
            return true;
        }
    }
    for (auto it = strokes.crbegin(); it != strokes.crend(); ++it) {
        if (!hitTestStroke(*it, world, tolerance)) {
            continue;
        }
        if (!it->groupId.isEmpty()) {
            selectTogether(it->id, world);
            return true;
        }
        if (!m_selectedStrokeIds.contains(it->id)) {
            clearSelection();
            m_selectedStrokeIds.insert(it->id);
            m_lassoBounds = computeSelectionBounds(strokes, shapes, m_selectedStrokeIds, {});
            invalidateStaticCache();
            emit stateChanged();
        }
        startSelectionTransform(-1, world);
        return true;
    }
    // Interior taps pick the topmost outline before shaded underlays.
    for (const bool shading : {false, true}) {
        for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
            if ((it->kind == ShapeKind::ShadedRegion) == shading && containsShapeInterior(*it, world)) {
                selectShape(*it);
                return true;
            }
        }
    }
    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        if (!it->isPdfPage && it->rect.contains(unrotateImagePoint(*it, world))) {
            if (!it->groupId.isEmpty()) {
                selectTogether(it->id, world);
                return true;
            }
            clearSelection();
            m_imageDragStartWorld = world;
            startImageEdit(*it);
            return true;
        }
    }
    if (hasLassoSelection() && m_lassoBounds.contains(world)) {
        startSelectionTransform(-1, world);
        return true;
    }

    clearSelection();
    m_mode = InteractionMode::LassoDraw;
    m_lassoRectOrigin = world;
    m_lassoPolygon.append(world);
    update();
    return true;
}

bool CanvasWidget::isPointInsideSelectionHandlesOrBounds(const QPointF& screenPos) const {
    if (!hasSelection())
        return false;
    if (selectionScreenRect().adjusted(-18.0, -18.0, 18.0, 18.0).contains(screenPos))
        return true;
    const QPointF world = screenToWorld(screenPos);
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    if (const auto* shape = findShapeById(m_selectedShapeId)) {
        if (hitTestHandle(*shape, world, 16.0 / zoom) >= 0 || hitTestResizeHandle(*shape, world, zoom) >= 0)
            return true;
    }
    if (hasLassoSelection() && hitTestLassoHandle(m_lassoBounds, world, zoom) >= 0)
        return true;
    for (const auto& image : m_doc.images()) {
        if (image.id == m_selectedImageId && !image.isPdfPage
            && hitTestImageHandle(image, world, zoom) >= 0) {
            return true;
        }
    }
    return false;
}

bool CanvasWidget::trySelectAtScreenPos(const QPointF& screenPos) {
    const QPointF world = screenToWorld(screenPos);
    const double zoom = std::max(0.05, m_doc.viewport().zoom);
    const double tol = 14.0 / zoom;
    const auto& shapes = m_doc.shapes();
    const auto& strokes = m_doc.strokes();
    const auto& images = m_doc.images();

    auto pickShape = [&](const ShapeItem& s) {
        if (!s.groupId.isEmpty() || !s.shadeBoundary.isEmpty()) {
            selectTogether(s.id, world);
            return true;
        }
        clearSelection();
        m_selectedShapeId = s.id;
        invalidateStaticCache();
        emit stateChanged();
        update();
        return true;
    };

    for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
        if (it->kind != ShapeKind::ShadedRegion
            && (hitTestShape(*it, world, tol) || containsShapeInterior(*it, world))) {
            return pickShape(*it);
        }
    }

    if (m_tool == ToolType::Lasso || m_tool == ToolType::Select) {
        for (auto it = strokes.crbegin(); it != strokes.crend(); ++it) {
            if (!hitTestStroke(*it, world, tol))
                continue;
            if (!it->groupId.isEmpty()) {
                selectTogether(it->id, world);
                return true;
            }
            clearSelection();
            m_selectedStrokeIds.insert(it->id);
            m_lassoBounds = computeSelectionBounds(strokes, shapes, m_selectedStrokeIds, {});
            invalidateStaticCache();
            emit stateChanged();
            update();
            return true;
        }
    }

    for (auto it = images.crbegin(); it != images.crend(); ++it) {
        if (!it->isPdfPage && it->rect.contains(unrotateImagePoint(*it, world))) {
            if (!it->groupId.isEmpty()) {
                selectTogether(it->id, world);
                return true;
            }
            clearSelection();
            m_selectedImageId = it->id;
            invalidateStaticCache();
            emit stateChanged();
            update();
            return true;
        }
    }
    return false;
}

bool CanvasWidget::tryBeginLassoTool(const QPointF& world) {
    if (m_tool != ToolType::Lasso) {
        return false;
    }
    const double zoom = m_doc.viewport().zoom;
    if (hasLassoSelection()) {
        const int handle = hitTestLassoHandle(m_lassoBounds, world, zoom);
        if (handle >= 0) {
            startSelectionTransform(handle, world);
            return true;
        }
        // Si ya hay una selección múltiple/lazo (p. ej. fórmula LaTeX + figura) y se
        // arrastra desde dentro de su marco, mover todo junto sin deshacer la selección.
        if (m_lassoBounds.contains(world)) {
            startSelectionTransform(-1, world);
            return true;
        }
    }
    if (m_lassoFilter.media) {
        const auto& texts = m_doc.texts();
        for (qsizetype i = texts.size(); i-- > 0;) {
            // La capa base de la diapositiva nunca es arrastrada por el lazo.
            if (!texts.at(i).baseLayer && hitTextBody(texts.at(i), world, 8.0 / zoom)) {
                return false;
            }
        }
        for (const auto& image : m_doc.images()) {
            if (image.id == m_selectedImageId && !image.isPdfPage) {
                const int handle = hitTestLassoHandle(image.rect, world, zoom);
                if ((handle >= 0 && handle < 4) || image.rect.contains(world)) {
                    m_imageDragStartWorld = world;
                    startImageEdit(image, (handle >= 0 && handle < 4) ? handle : -1);
                    return true;
                }
            }
        }
    }
    if (hasLassoSelection() && m_lassoBounds.contains(world)) {
        startSelectionTransform(-1, world);
        return true;
    }
    clearSelection();
    m_mode = InteractionMode::LassoDraw;
    m_lassoRectOrigin = world;
    m_lassoPolygon.append(world);
    update();
    return true;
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
                    m_textHandleIndex = handle;
                    m_mode = InteractionMode::TextMove;
                    return true;
                }
            }
        }
    }
    const TextItem* hitItem = nullptr;
    for (qsizetype i = texts.size(); i-- > 0;) {
        if (hitTextBody(texts.at(i), world, 8.0 / zoom)) {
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
        clearSelection();
        const InlineTextState remembered = inlineTextState();
        TextItem draft;
        draft.id = freshId();
        draft.pos = world;
        draft.fontSize = remembered.fontSize;
        draft.fontFamilyIndex = remembered.fontFamilyIndex;
        draft.bold = remembered.bold;
        draft.italic = remembered.italic;
        draft.align = remembered.align;
        draft.listKind = remembered.listKind;
        draft.effect = remembered.effect;
        draft.effectColor = remembered.effectColor;
        draft.color = m_color;
        openInlineTextEditor(draft, screen, {});
        return true;
    }
    return false;
}

void CanvasWidget::beginPolylineTap(const QPointF& screen, const QPointF& world) {
    const double zoom = m_doc.viewport().zoom;
    const qint64 tapMs = nowMs();
    if (m_polylineActive && m_polylineVertices.size() >= 3
        && pointDistance(world, m_polylineVertices.front()) * zoom <= 14.0) {
        finishActivePolyline(true);
        return;
    }
    if (m_polylineActive && m_polylineVertices.size() >= 2 && m_lastPolylineTapMs >= 0
        && tapMs - m_lastPolylineTapMs <= 340
        && pointDistance(screen, m_lastPolylineTapScreen) <= 12.0
        && pointDistance(world, m_polylineVertices.back()) * zoom <= 12.0) {
        // Native accepted tablet events never produce mouseDoubleClickEvent.
        finishActivePolyline(false);
        return;
    }
    const auto anchor = m_polylineVertices.isEmpty()
        ? std::nullopt
        : std::optional<QPointF>(m_polylineVertices.back());
    const Qt::KeyboardModifiers mods = QGuiApplication::keyboardModifiers();
    SmartGuideOptions opts = m_smartGuideOptions;
    if (mods.testFlag(Qt::AltModifier))
        opts.enabled = false;
    const auto snap = snapPointWithGuides(world, anchor, m_doc.shapes(), {}, zoom, opts,
                                          mods.testFlag(Qt::ShiftModifier));
    if (!m_polylineActive) {
        clearSelection();
        m_polylineActive = true;
        m_polylineVertices.clear();
        m_activeShape = {};
        m_activeShape.id = freshId();
        m_activeShape.kind = ShapeKind::Polyline;
        m_activeShape.color = m_color;
        m_activeShape.size = m_size;
        m_activeShape.linePattern = m_linePattern;
        m_activeShape.lineEnding = m_lineEnding;
    }
    if (m_polylineVertices.isEmpty() || pointDistance(snap.point, m_polylineVertices.back()) > 0.1 / zoom) {
        m_polylineVertices.append(snap.point);
    }
    m_lastPolylineTapMs = tapMs;
    m_lastPolylineTapScreen = screen;
    m_polylineHoverWorld = snap.point;
    m_activeGuides = snap.guides;
    m_polylineSnapClose = false;
    m_activeShape.vertices = m_polylineVertices;
    m_activeShape.closed = false;
    m_activeShape.bounds = computeShapeBounds(m_activeShape);
    m_hasActiveShape = true;
    update();
    emit stateChanged();
}

void CanvasWidget::beginShapeInput(const QPointF& world) {
    const bool spring = isPhysicsSpringSpec(m_congruenceMarkSpec);
    if (!m_congruenceMarkSpec.isEmpty() && !spring) {
        auto candidate = m_doc.shapes();
        QString markId;
        if (stampOrCycleCongruenceMark(candidate, world, m_congruenceMarkSpec, m_color, m_size,
                                       m_doc.viewport().zoom, &markId)) {
            pushUndoSnapshot(currentSnapshot());
            m_doc.shapes() = std::move(candidate);
            clearSelection();
            if (!markId.isEmpty()) {
                if (const auto* placed = findShapeById(markId)) {
                    m_shapePulseAnimation->stop();
                    m_shapePulseShape = *placed;
                    m_shapePulseAlpha = 1.0;
                    m_shapePulseAnimation->start();
                }
            }
            invalidateStaticCache();
            saveAutosave();
            emit stateChanged();
            update();
        } else {
            emit toastRequested(QStringLiteral("Toca sobre el lado de una figura para imantar la marca"));
        }
        return;
    }

    clearSelection();
    m_snapshotBeforeShapeEdit = currentSnapshot();
    m_mode = InteractionMode::ShapeCreate;
    m_holdSnappedToShape = false;
    const ShapeKind activeKind = spring ? ShapeKind::Line : m_shapeKind;
    // Solo las líneas imantan su punto inicial a vértices cercanos; las figuras cerradas empiezan en el clic.
    const bool snapOrigin = (activeKind == ShapeKind::Line);
    const auto snap = snapOrigin
        ? snapPointWithGuides(world, std::nullopt, m_doc.shapes(), {}, m_doc.viewport().zoom,
                              QGuiApplication::keyboardModifiers().testFlag(Qt::AltModifier)
                                  ? SmartGuideOptions{false, false, false, false}
                                  : m_smartGuideOptions)
        : SnapResult{world, {}, false};
    m_shapeDragStartWorld = world;
    m_shapeCreateOrigin = snap.point;
    m_activeGuides = snap.guides;
    m_activeShape = {};
    m_activeShape.id = freshId();
    m_activeShape.kind = activeKind;
    m_activeShape.color = m_color;
    m_activeShape.size = m_size;
    m_activeShape.linePattern = spring ? LinePattern::Solid : m_linePattern;
    m_activeShape.lineEnding = spring ? LineEnding::None : m_lineEnding;
    m_activeShape.solidKind = m_solidKind;
    if (!spring && activeKind == ShapeKind::Rectangle) {
        m_activeShape.fromShapeTool = true;
        if (m_rectFillColor.isValid()) {
            m_activeShape.fillColor = m_rectFillColor;
            m_activeShape.fillOpacity = m_rectFillOpacity;
        }
    }
    if (spring) {
        m_activeShape.label = physicsSpringLabel();
    }
    createShapeVertices(m_activeShape, snap.point, snap.point, m_polygonSides, m_quadVariant);
    m_hasActiveShape = true;
    m_selectedShapeId = m_activeShape.id;
    update();
}

void CanvasWidget::beginFreehandStroke(const QPointF& world,
                                       double pressure,
                                       double tiltX,
                                       double tiltY,
                                       bool hardware,
                                       Qt::KeyboardModifiers mods) {
    Q_UNUSED(mods);
    clearSelection();
    m_mode = InteractionMode::Draw;
    m_lastLiveDirtyRect = {};
    m_inkPendingDirty = {};
    m_holdSnappedToShape = false;
    m_stabilizerFilter->reset();
    m_stabilizerFilter->setStrength(VelocityGaussianStabilizer::kNoiseOnlyStrength);
    m_liveInk.reset(m_liveInkLayer);
    m_lastLiveDirtyRect = {};
    const double zoom = m_doc.viewport().zoom;
    const double sigmaWorld = kSteadinessSigmaWorld[size_t(stabilizerPresetIndex(m_stabilizer))];
    const double minStepPx = InkSmoother::kMinStepPx;
    m_inkSmoother.reset(sigmaWorld / zoom, 3 + qRound(5.0 * m_stabilizer),
                        minStepPx / zoom);
    m_activeStroke = {};
    m_activeStroke.id = freshId();
    m_activeStroke.tool = m_tool;
    m_activeStroke.color = m_color;
    m_activeStroke.size = m_size;
    m_activeStroke.linePattern = LinePattern::Solid;
    m_activeStroke.pressureProfile = m_pressureProfile;
    m_activeStroke.pressureCurve = m_pressureCurve;
    m_activeStroke.pressureSensitivity = m_pressureSensitivity;
    m_activeStroke.hasHardwarePressure = hardware;
    m_activeStroke.tipStyle = (m_tool == ToolType::Highlighter) ? m_highlighterTip : m_penTip;
    if (m_tool == ToolType::Highlighter) {
        m_activeStroke.opacity = m_highlighterOpacity;
    }
    m_activePdfHighlightRects.clear();
    m_lastPdfHlQueryMs = 0;
    m_eventClockValid = false;
    m_lastPointTimeMs = 0;
    m_rawStartPoint = makeInputPoint(world, pressure, tiltX, tiltY);
    m_activeStroke.points.append(m_stabilizerFilter->filter(m_rawStartPoint));
    m_inkSmoother.push(m_activeStroke);
    m_liveStrokeBounds =
        QRectF(m_activeStroke.points.front().x, m_activeStroke.points.front().y, 0.0, 0.0);
    m_liveInkPending = false;
    m_hasActiveStroke = true;
    m_showEraserCursor = false;
    // Con lápiz en contacto la propia tinta marca la punta: sin cursor de sistema (iría con retraso).
    updateCursorShape();
    if (m_inkTraceEnabled) {
        inkTraceBegin();
        inkTraceEvent(m_activeStroke.points.front().timestampMs);
    }
    m_holdAnchorWorld = world;
    m_holdLastWorld = world;
    if (m_holdToShapeEnabled
        && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
            || m_tool == ToolType::Highlighter)) {
        m_holdTimer->start();
    }
    if (m_activeStroke.tool == ToolType::Highlighter) {
        invalidateStaticCache();
    } else if (!m_staticCacheDirty) {
        const QPointF ptScreen = QPointF(m_activeStroke.points.front().x, m_activeStroke.points.front().y) * zoom
            + QPointF(m_doc.viewport().x, m_doc.viewport().y);
        const double pad = m_activeStroke.size * zoom + 16.0;
        const QRect dirty = QRectF(ptScreen.x() - pad, ptScreen.y() - pad, pad * 2.0, pad * 2.0)
                                .toAlignedRect()
                                .intersected(rect());
        m_lastLiveDirtyRect = dirty;
        if (!dirty.isEmpty())
            requestInkUpdate(dirty);
    } else {
        update();
    }
}

void CanvasWidget::beginInput(const QPointF& screenPos,
                              double pressure,
                              double tiltX,
                              double tiltY,
                              bool isHardwarePen,
                              bool isEraserTip,
                              Qt::MouseButton button,
                              Qt::KeyboardModifiers mods) {
    if (m_radialOpen) {
        updateRadialHover(screenPos);
        commitRadialSelection(false);
        return;
    }
    if (m_mode != InteractionMode::None) {
        return;
    }
    if (m_zoomAnimation->state() == QAbstractAnimation::Running) {
        m_zoomAnimation->stop();
        invalidateStaticCache();
    }
    clearPenCursor();
    clearEraserCursor();
    const bool hadTextEditorOpen = (m_textEditor != nullptr)
        || (m_textEditorClosedMs > 0 && (nowMs() - m_textEditorClosedMs) < 120);
    setFocus(Qt::MouseFocusReason);
    finishTextEditor(true);
    m_rightClickOnSelection = false;
    if (m_polylineActive && button == Qt::RightButton) {
        finishActivePolyline();
        return;
    }
    const QPointF world = screenToWorld(screenPos);
    if (hadTextEditorOpen && m_tool == ToolType::Text && button == Qt::LeftButton) {
        const double tol = 8.0 / std::max(0.05, m_doc.viewport().zoom);
        const bool hitExisting = std::any_of(
            m_doc.texts().cbegin(), m_doc.texts().cend(),
            [&](const TextItem& item) { return hitTextBody(item, world, tol); });
        if (!hitExisting) {
            clearSelection();
            emit stateChanged();
            update();
            return;
        }
    }
    if ((isEraserTip || m_tool == ToolType::Eraser) && button == Qt::LeftButton) {
        if (m_polylineActive) {
            cancelActivePolyline();
        }
        m_activeGuides.clear();
        m_mode = InteractionMode::Erase;
        m_snapshotBeforeErase = currentSnapshot();
        m_erasedAnything = false;
        m_eraserWorldPos = world;
        m_showEraserCursor = true;
        applyEraseAt(world, false);
        updateCursorShape();
        return;
    }
    if (button == Qt::RightButton && !m_spaceHeld && hasSelection()) {
        m_rightClickOnSelection =
            selectionScreenRect().adjusted(-8.0, -8.0, 8.0, 8.0).contains(screenPos);
    }
    if (button == Qt::LeftButton && (mods & Qt::ControlModifier)) {
        if (const int naIdx = noteAnchorIndexAtWorld(world); naIdx >= 0) {
            activateNoteAnchor(m_doc.noteAnchors().at(naIdx));
            return;
        }
        if (const auto link = pdfLinkAtWorld(world); link.valid()) {
            activatePdfLink(link);
            return;
        }
    }
    if (button == Qt::MiddleButton || button == Qt::RightButton || m_spaceHeld
        || m_tool == ToolType::Hand) {
        m_mode = InteractionMode::Pan;
        m_panStartScreen = screenPos;
        m_panStartViewport = {m_doc.viewport().x, m_doc.viewport().y};
        updateCursorShape();
        return;
    }
    if (button != Qt::LeftButton) {
        return;
    }

    m_activeGuides.clear();
    if (m_tool == ToolType::Laser) {
        m_mode = InteractionMode::LaserTrail;
        m_laserDotFading = false;
        m_laserTrail.clear();
        m_laserTrail.append({world, nowMs(), true});
        m_laserTimer->start();
        updateLaserDirtyRect();
        return;
    }
    if (m_tool == ToolType::Fill) {
        beginFillAt(world);
        return;
    }

    if (m_tool == ToolType::Select && tryBeginSelectTool(world)) {
        return;
    }
    if (m_tool == ToolType::Lasso && tryBeginLassoTool(world)) {
        return;
    }
    if ((m_tool == ToolType::Text || m_tool == ToolType::Select
         || (m_tool == ToolType::Lasso && m_lassoFilter.media))
        && tryBeginTextInput(screenPos, world, false)) {
        return;
    }
    if (m_tool == ToolType::Select || m_tool == ToolType::Lasso || m_tool == ToolType::Text) {
        return;
    }

    const double zoom = m_doc.viewport().zoom;
    const bool drawingLine =
        (m_tool == ToolType::Polyline || (m_tool == ToolType::Shape && m_shapeKind == ShapeKind::Line));
    const bool writing = (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint);
    if (!m_polylineActive && hasSelection()) {
        if (auto* selected = findShapeById(m_selectedShapeId)) {
            if (!drawingLine && (writing || m_tool == ToolType::Shape)) {
                const int handle = hitTestHandle(*selected, world, (writing ? 12.0 : 10.0) / zoom);
                if (handle >= 0) {
                    m_shapeDragStartWorld = world;
                    startShapeEdit(*selected, InteractionMode::ShapeDragHandle, handle);
                    return;
                }
            }
            const double pad = 12.0 / zoom;
            const bool isLinearOrOpen = (selected->kind == ShapeKind::Line
                || selected->kind == ShapeKind::Curve
                || (selected->kind == ShapeKind::Polyline && !selected->closed)
                || selected->kind == ShapeKind::Axes
                || isEdgeMark(*selected)
                || isAutoVertexAngle(*selected));
            const bool insideSelected = isLinearOrOpen
                ? (hitTestHandle(*selected, world, pad) >= 0 || hitTestShape(*selected, world, pad))
                : selected->bounds.adjusted(-pad, -pad, pad, pad).contains(world);
            if (!insideSelected) {
                clearSelection();
                update();
                return;
            }
        } else if (!isPointInsideSelectionHandlesOrBounds(screenPos)) {
            clearSelection();
            update();
            return;
        }
    }

    if (m_tool == ToolType::Polyline) {
        beginPolylineTap(screenPos, world);
        return;
    }
    if (m_tool == ToolType::Shape) {
        beginShapeInput(world);
        return;
    }
    beginFreehandStroke(world, pressure, tiltX, tiltY, isHardwarePen, mods);
}

BoxSnapContext CanvasWidget::buildBoxSnapContext(const QSet<QString>& excludeShapeIds,
                                                 const QSet<QString>& excludeTextIds,
                                                 const QSet<QString>& excludeImageIds,
                                                 bool bypassSnap) const {
    BoxSnapContext ctx;
    ctx.zoom = std::max(0.05, m_doc.viewport().zoom);
    ctx.options = m_smartGuideOptions;
    ctx.bypassSnap = bypassSnap;
    const QRectF sheet = activeFiniteSheetRect();
    if (!sheet.isEmpty())
        ctx.sheetRect = sheet;

    for (const ShapeItem& s : m_doc.shapes()) {
        if (excludeShapeIds.contains(s.id) || s.kind == ShapeKind::ShadedRegion
            || isAutoVertexAngle(s) || isEdgeMark(s) || isHighlightOverlay(s)) {
            continue;
        }
        const QRectF b = shapeGeometryBounds(s);
        if (b.isValid() && (b.width() > 1.0 || b.height() > 1.0))
            ctx.otherBoxes.append(b);
    }
    for (const TextItem& t : m_doc.texts()) {
        if (excludeTextIds.contains(t.id))
            continue;
        const QRectF b = t.bounds.isValid() ? t.bounds : computeTextWorldBounds(t);
        if (b.isValid() && b.width() > 1.0 && b.height() > 1.0)
            ctx.otherBoxes.append(b);
    }
    for (const ImageItem& img : m_doc.images()) {
        if (img.isPdfPage || excludeImageIds.contains(img.id))
            continue;
        if (img.rect.isValid() && img.rect.width() > 1.0 && img.rect.height() > 1.0)
            ctx.otherBoxes.append(img.rect);
    }
    return ctx;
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
            if (m_textOriginalWrapWidth > 0.0)
                item.wrapWidth = std::max(20.0, m_textOriginalWrapWidth * scale);
            item.pos = anchor + (m_textOriginalPos - anchor) * scale;
            m_lastTextFontSize = item.fontSize;
        } else if (handle == 4 || handle == 5) {
            // Tiradores laterales: cambian wrapWidth en vivo sin tocar fontSize.
            const QPointF edge = m_textOriginalQuad.at(1) - m_textOriginalQuad.at(0);
            const double len = vecLength(edge);
            const QPointF axis = len > 1e-6 ? edge / len : QPointF(1.0, 0.0);
            const QPointF deltaVec = world - m_textDragStartWorld;
            const double delta = deltaVec.x() * axis.x() + deltaVec.y() * axis.y();
            const double baseWidth = m_textOriginalWrapWidth > 0.0 ? m_textOriginalWrapWidth : len;
            item.wrapWidth = std::clamp(baseWidth + (handle == 5 ? delta : -delta), 40.0, 20000.0);
            if (handle == 4)
                item.pos = m_textOriginalPos + axis * delta;
        } else if (handle == 6) {
            // Tirador de rotación con imantado suave a 15°/45° (±3°).
            const QPointF center = m_textOriginalQuad.boundingRect().center();
            const double angle = std::atan2(world.y() - center.y(), world.x() - center.x());
            double degrees = m_textOriginalRotation + qRadiansToDegrees(angle - m_textStartAngle);
            while (degrees > 180.0)
                degrees -= 360.0;
            while (degrees < -180.0)
                degrees += 360.0;
            if (m_smartGuidesEnabled && !bypass) {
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

void CanvasWidget::movePan(const QPointF& screen) {
    const QPointF delta = screen - m_panStartScreen;
    if (m_rightClickOnSelection) {
        if (std::hypot(delta.x(), delta.y()) < 4.0) {
            return;
        }
        m_rightClickOnSelection = false;
    }
    Viewport& vp = m_doc.viewport();
    vp.x = m_panStartViewport.x() + delta.x();
    vp.y = m_panStartViewport.y() + delta.y();
    clampFiniteViewport();
    if (!m_staticCacheDirty && !m_staticCache.isNull() && m_cacheViewport.zoom > 0.0
        && !hasSelection() && !m_hasActiveStroke && !m_hasActiveShape && m_viewportSettleTimer) {
        m_viewportSettleTimer->start(120);
        update();
    } else {
        if (m_viewportSettleTimer)
            m_viewportSettleTimer->stop();
        invalidateStaticCache();
    }
}

void CanvasWidget::moveErase(const QPointF& world, Qt::KeyboardModifiers mods) {
    Q_UNUSED(mods);
    const QPointF previous = m_eraserWorldPos;
    const int steps = std::max(
        1, int(std::ceil(pointDistance(world, previous) / std::max(0.5, m_eraserSize / 4.0))));
    for (int i = 1; i <= steps; ++i) {
        applyEraseAt(previous + (world - previous) * (double(i) / steps), false);
    }
    updateEraserCursor(world, true);
}

void CanvasWidget::moveLassoDraw(const QPointF& world) {
    if (m_tool == ToolType::Select || m_touchSelectionActive) {
        const QRectF r(m_lassoRectOrigin, world);
        m_lassoPolygon = QPolygonF{r.topLeft(), r.topRight(), r.bottomRight(), r.bottomLeft()};
    } else if (m_lassoPolygon.isEmpty()
               || pointDistance(world, m_lassoPolygon.back()) * m_doc.viewport().zoom > 1.0) {
        m_lassoPolygon.append(world);
    }
    update();
}

void CanvasWidget::moveLassoTransform(const QPointF& world) {
    auto& strokes = m_doc.strokes();
    auto& shapes = m_doc.shapes();
    auto& texts = m_doc.texts();
    auto& images = m_doc.images();
    strokes = m_snapshotBeforeLassoTransform.strokes;
    shapes = m_snapshotBeforeLassoTransform.shapes;

    if (m_mode == InteractionMode::LassoRotate) {
        const double angle = std::atan2(world.y() - m_lassoTransformCenter.y(),
                                        world.x() - m_lassoTransformCenter.x())
            - m_lassoStartAngle;
        rotateSelection(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds,
                        m_lassoTransformCenter, angle);
        if (!m_selectedTextIds.isEmpty() || !m_selectedImageIds.isEmpty()) {
            texts = m_snapshotBeforeLassoTransform.texts;
            images = m_snapshotBeforeLassoTransform.images;
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            auto rotatePt = [&](const QPointF& pt) {
                const QPointF d = pt - m_lassoTransformCenter;
                return m_lassoTransformCenter + QPointF(d.x() * c - d.y() * s, d.x() * s + d.y() * c);
            };
            for (auto& text : texts) {
                if (!text.locked && m_selectedTextIds.contains(text.id)) {
                    const QPointF oldCenter = text.bounds.center();
                    const QPointF delta = rotatePt(oldCenter) - oldCenter;
                    text.pos += delta;
                    text.bounds.translate(delta);
                }
            }
            for (auto& image : images) {
                if (!image.locked && m_selectedImageIds.contains(image.id)) {
                    const QPointF oldCenter = image.rect.center();
                    image.rect.translate(rotatePt(oldCenter) - oldCenter);
                }
            }
        }
    } else if (m_lassoHandleIndex >= 0 && m_lassoHandleIndex < 4) {
        QRectF bounds = computeSelectionBounds(m_snapshotBeforeLassoTransform.strokes,
                                               m_snapshotBeforeLassoTransform.shapes,
                                               m_selectedStrokeIds,
                                               m_selectedShapeIds);
        auto addRect = [&](const QRectF& r) {
            bounds = bounds.isNull() ? r : bounds.united(r);
        };
        for (const auto& text : m_snapshotBeforeLassoTransform.texts) {
            if (m_selectedTextIds.contains(text.id)) {
                addRect(text.bounds);
            }
        }
        for (const auto& image : m_snapshotBeforeLassoTransform.images) {
            if (m_selectedImageIds.contains(image.id)) {
                addRect(image.rect);
            }
        }
        const QVector<QPointF> corners{
            bounds.topLeft(),
            bounds.topRight(),
            bounds.bottomRight(),
            bounds.bottomLeft(),
        };
        const QPointF diagonal = corners.at(m_lassoHandleIndex) - m_lassoTransformCenter;
        const QPointF target = diagonal + world - m_lassoDragStartWorld;
        const double denominator = diagonal.x() * diagonal.x() + diagonal.y() * diagonal.y();
        const double scale = std::clamp(
            denominator > 1e-10
                ? (diagonal.x() * target.x() + diagonal.y() * target.y()) / denominator
                : 1.0,
            0.15,
            12.0);
        scaleSelection(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds,
                       m_lassoTransformCenter, scale, scale);
        if (!m_selectedTextIds.isEmpty() || !m_selectedImageIds.isEmpty()) {
            texts = m_snapshotBeforeLassoTransform.texts;
            images = m_snapshotBeforeLassoTransform.images;
            for (auto& text : texts) {
                if (!text.locked && m_selectedTextIds.contains(text.id)) {
                    const QPointF oldCenter = text.bounds.center();
                    const QPointF newCenter =
                        m_lassoTransformCenter + (oldCenter - m_lassoTransformCenter) * scale;
                    text.fontSize = std::clamp(text.fontSize * scale, 6.0, 240.0);
                    text.pos = m_lassoTransformCenter + (text.pos - m_lassoTransformCenter) * scale;
                    text.bounds = textBounds(text);
                    const QPointF drift = newCenter - text.bounds.center();
                    text.pos += drift;
                    text.bounds.translate(drift);
                }
            }
            for (auto& image : images) {
                if (!image.locked && m_selectedImageIds.contains(image.id)) {
                    const QPointF tl =
                        m_lassoTransformCenter + (image.rect.topLeft() - m_lassoTransformCenter) * scale;
                    const QPointF br =
                        m_lassoTransformCenter + (image.rect.bottomRight() - m_lassoTransformCenter) * scale;
                    image.rect = QRectF(tl, br).normalized();
                }
            }
        }
    }

    if (!m_selectedShapeIds.isEmpty()) {
        updateLinkedPreview(m_snapshotBeforeLassoTransform.shapes, m_selectedShapeIds);
    }
    m_lassoBounds = lassoSelectionBounds();
    update();
}

void CanvasWidget::moveImageTransform(const QPointF& world, Qt::KeyboardModifiers mods) {
    m_activeGuides.clear();
    const bool bypass = mods.testFlag(Qt::AltModifier);
    auto& images = m_doc.images();
    images = m_snapshotBeforeImageEdit.images;
    for (auto& image : images) {
        if (image.id != m_selectedImageId || image.isPdfPage) {
            continue;
        }
        if (m_mode == InteractionMode::ImageMove) {
            const QPointF rawDelta = world - m_imageDragStartWorld;
            const QRectF proposed = m_imageOriginalRect.translated(rawDelta);
            const auto snap = snapMovingBoxWithGuides(
                proposed, buildBoxSnapContext({}, {}, {image.id}, bypass));
            image.rect = proposed.translated(snap.delta);
            m_activeGuides = snap.guides;
        } else if (m_imageHandleIndex == 4) {
            const QPointF center = m_imageOriginalRect.center();
            const double angle = std::atan2(world.y() - center.y(), world.x() - center.x());
            double degrees = m_imageOriginalRotation + qRadiansToDegrees(angle - m_imageStartAngle);
            while (degrees > 180.0)
                degrees -= 360.0;
            while (degrees < -180.0)
                degrees += 360.0;
            if (m_smartGuidesEnabled && !bypass) {
                constexpr double step = 15.0;
                const double snapped = std::round(degrees / step) * step;
                if (std::abs(degrees - snapped) <= 3.0) {
                    degrees = snapped;
                    const double rad = qDegreesToRadians(degrees);
                    const double arm = std::max(45.0, m_imageOriginalRect.width() * 0.55);
                    m_activeGuides = {{
                        center - QPointF(std::cos(rad), std::sin(rad)) * arm,
                        center + QPointF(std::cos(rad), std::sin(rad)) * arm,
                        QStringLiteral("%1°").arg(qRound(degrees)),
                        true,
                        SmartGuideKind::Angle,
                    }};
                }
            }
            image.rotationDeg = degrees;
        } else if (m_imageHandleIndex >= 0 && m_imageHandleIndex < 4) {
            const QVector<QPointF> corners{
                m_imageOriginalRect.topLeft(),
                m_imageOriginalRect.topRight(),
                m_imageOriginalRect.bottomRight(),
                m_imageOriginalRect.bottomLeft(),
            };
            const QPointF anchor = corners.at((m_imageHandleIndex + 2) % 4);
            const QPointF diagonal = corners.at(m_imageHandleIndex) - anchor;
            const double rotRad = qDegreesToRadians(image.rotationDeg);
            const bool rotated = std::abs(image.rotationDeg) > 1e-3;
            QPointF dragDelta = world - m_imageDragStartWorld;
            if (rotated) {
                // Llevar el arrastre al marco local (sin rotar) de la imagen.
                const double c = std::cos(-rotRad), sn = std::sin(-rotRad);
                dragDelta = QPointF(dragDelta.x() * c - dragDelta.y() * sn, dragDelta.x() * sn + dragDelta.y() * c);
            }
            const QPointF target = diagonal + dragDelta;
            const double denominator = diagonal.x() * diagonal.x() + diagonal.y() * diagonal.y();
            const double scale = std::clamp(
                denominator > 1e-10
                    ? (diagonal.x() * target.x() + diagonal.y() * target.y()) / denominator
                    : 1.0,
                0.05,
                20.0);
            const QRectF proposed = QRectF(anchor, anchor + diagonal * scale).normalized();
            if (rotated) {
                // La rotación es alrededor del centro: recolocar para que la esquina opuesta quede fija en pantalla.
                const auto rot = [rotRad](const QPointF& v) {
                    const double c = std::cos(rotRad), sn = std::sin(rotRad);
                    return QPointF(v.x() * c - v.y() * sn, v.x() * sn + v.y() * c);
                };
                const QPointF c0 = m_imageOriginalRect.center();
                const QPointF anchorWorld = c0 + rot(anchor - c0);
                const QPointF newCenter = anchorWorld - rot(anchor - proposed.center());
                image.rect = proposed.translated(newCenter - proposed.center());
                m_activeGuides.clear();
                update();
                return;
            }
            const bool moveLeft = (m_imageHandleIndex == 0 || m_imageHandleIndex == 3);
            const bool moveRight = !moveLeft;
            const bool moveTop = (m_imageHandleIndex == 0 || m_imageHandleIndex == 1);
            const bool moveBottom = !moveTop;
            const auto snap = snapResizedBoxWithGuides(
                proposed, moveLeft, moveRight, moveTop, moveBottom,
                buildBoxSnapContext({}, {}, {image.id}, bypass), false);
            if (snap.snappedX || snap.snappedY) {
                // Conservar la relación de aspecto de la imagen ajustando al eje imantado.
                const double ratio = std::max(1e-4, m_imageOriginalRect.width() / std::max(1e-4, m_imageOriginalRect.height()));
                double newW = snap.snappedX ? snap.rect.width() : snap.rect.height() * ratio;
                double newH = newW / ratio;
                if (snap.snappedY && !snap.snappedX) {
                    newH = snap.rect.height();
                    newW = newH * ratio;
                }
                const double sx = (diagonal.x() >= 0.0) ? newW : -newW;
                const double sy = (diagonal.y() >= 0.0) ? newH : -newH;
                image.rect = QRectF(anchor, anchor + QPointF(sx, sy)).normalized();
                m_activeGuides = snap.guides;
            } else {
                image.rect = proposed;
            }
        }
    }
    update();
}

void CanvasWidget::moveShapeEdit(const QPointF& world, Qt::KeyboardModifiers mods) {
    const double zoom = m_doc.viewport().zoom;
    const bool bypass = mods.testFlag(Qt::AltModifier);
    const bool fineAngle = mods.testFlag(Qt::ShiftModifier);
    SmartGuideOptions opts = m_smartGuideOptions;
    if (bypass)
        opts.enabled = false;
    auto& shapes = m_doc.shapes();
    shapes = m_snapshotBeforeShapeEdit.shapes;
    if (auto* shape = findShapeById(m_selectedShapeId)) {
        shape->vertices = m_shapeDragOriginalVertices;
        shape->kind = m_shapeDragOriginalKind;
        shape->dimensionGap = m_shapeDragOriginalDimensionGap;
        const QPointF delta = world - m_shapeDragStartWorld;
        if (m_tool == ToolType::Select && std::hypot(delta.x(), delta.y()) * zoom <= 0.5) {
            m_activeGuides.clear();
            shape->bounds = computeShapeBounds(*shape);
        } else if (m_mode == InteractionMode::ShapeScale) {
            const QRectF box = shapeGeometryBounds(*shape);
            const bool horizontal = m_activeHandleIndex < 2;
            const bool towardStart = (m_activeHandleIndex % 2) == 0;
            const QPointF anchor = horizontal
                ? QPointF(towardStart ? box.right() : box.left(), box.center().y())
                : QPointF(box.center().x(), towardStart ? box.bottom() : box.top());
            const double oldSize = horizontal ? box.width() : box.height();
            if (oldSize < 1e-6) {
                return;
            }
            const double change = (towardStart ? -1.0 : 1.0) * (horizontal ? delta.x() : delta.y());
            double scale = std::clamp(1.0 + change / oldSize, 0.05, 20.0);
            scaleShape(*shape, anchor, horizontal ? scale : 1.0, horizontal ? 1.0 : scale);
            const QRectF next = shapeGeometryBounds(*shape);
            const auto rSnap = snapResizedBoxWithGuides(
                next,
                horizontal && towardStart,
                horizontal && !towardStart,
                !horizontal && towardStart,
                !horizontal && !towardStart,
                buildBoxSnapContext({shape->id}, {}, {}, bypass),
                false);
            if (rSnap.snappedX || rSnap.snappedY) {
                shape->vertices = m_shapeDragOriginalVertices;
                const double targetSize = horizontal ? rSnap.rect.width() : rSnap.rect.height();
                scale = std::clamp(targetSize / oldSize, 0.05, 20.0);
                scaleShape(*shape, anchor, horizontal ? scale : 1.0, horizontal ? 1.0 : scale);
                m_activeGuides = rSnap.guides;
            } else {
                const double guideMargin = 12.0 / zoom;
                if (horizontal) {
                    const double x = towardStart ? next.left() : next.right();
                    m_activeGuides = {{
                        QPointF(x, next.top() - guideMargin),
                        QPointF(x, next.bottom() + guideMargin),
                        {},
                        false,
                        SmartGuideKind::Align,
                    }};
                } else {
                    const double y = towardStart ? next.top() : next.bottom();
                    m_activeGuides = {{
                        QPointF(next.left() - guideMargin, y),
                        QPointF(next.right() + guideMargin, y),
                        {},
                        false,
                        SmartGuideKind::Align,
                    }};
                }
            }
        } else if (m_mode == InteractionMode::ShapeDragHandle) {
            const auto handles = getShapeHandles(*shape);
            const QPointF raw = (m_tool == ToolType::Select && m_activeHandleIndex >= 0
                                 && m_activeHandleIndex < handles.size())
                ? (handles.at(m_activeHandleIndex) + delta)
                : world;
            if (isCongruenceMarkShape(*shape)
                && constrainCongruenceMarkToEdge(*shape, shapes, m_activeHandleIndex, raw, delta)) {
                m_activeGuides.clear();
            } else {
                const auto anchor = handleAnchor(*shape, m_activeHandleIndex);
                const auto external =
                    snapPointWithGuides(raw, anchor, shapes, shape->id, zoom, opts, fineAngle);
                const auto result = snapShapeVertex(*shape, m_activeHandleIndex, external, raw, zoom, opts);
                m_activeGuides = result.guides;
                applyHandleDrag(*shape, m_activeHandleIndex, result.point);
            }
        } else {
            if (isCongruenceMarkShape(*shape)
                && constrainCongruenceMarkToEdge(*shape, shapes, -1, world, delta)) {
                m_activeGuides.clear();
            } else if (!m_shapeDragOriginalVertices.isEmpty()) {
                const QPointF origin = m_shapeDragOriginalVertices.front();
                const auto contactSnap =
                    snapPointWithGuides(origin + delta, std::nullopt, shapes, shape->id, zoom, false, opts);
                if (contactSnap.contact) {
                    m_activeGuides = contactSnap.guides;
                    translateShape(*shape, contactSnap.point - origin);
                } else {
                    const QRectF proposedBox = shapeGeometryBounds(*shape).translated(delta);
                    const auto boxSnap = snapMovingBoxWithGuides(
                        proposedBox, buildBoxSnapContext({shape->id}, {}, {}, bypass));
                    m_activeGuides = boxSnap.guides;
                    translateShape(*shape, delta + boxSnap.delta);
                }
            }
        }
    }
    updateLinkedPreview(m_snapshotBeforeShapeEdit.shapes, {m_selectedShapeId});
    update();
}

void CanvasWidget::moveShapeCreate(const QPointF& world, Qt::KeyboardModifiers mods) {
    if (!m_hasActiveShape) {
        return;
    }
    const double zoom = m_doc.viewport().zoom;
    const bool bypass = mods.testFlag(Qt::AltModifier);
    const bool fineAngle = mods.testFlag(Qt::ShiftModifier);
    SmartGuideOptions opts = m_smartGuideOptions;
    if (bypass)
        opts.enabled = false;
    const auto& shapes = m_doc.shapes();
    if (m_holdSnappedToShape) {
        if (pointDistance(world, m_shapeDragStartWorld) * zoom <= 1.0) {
            m_activeShape.vertices = m_shapeDragOriginalVertices;
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
            update();
            return;
        }
        m_activeShape.vertices = m_shapeDragOriginalVertices;
        const auto anchor = handleAnchor(m_activeShape, m_activeHandleIndex);
        const auto external =
            snapPointWithGuides(world, anchor, shapes, m_activeShape.id, zoom, opts, fineAngle);
        const auto result = opts.enabled
            ? snapShapeVertex(m_activeShape, m_activeHandleIndex, external, world, zoom, opts)
            : external;
        m_activeGuides = result.guides;
        applyHandleDrag(m_activeShape, m_activeHandleIndex, result.point);
        update();
        return;
    }

    // Only snap angles for Line shapes (not Rectangles, Circles, Ellipses, Triangles!).
    const bool allowAngleSnap = (m_activeShape.kind == ShapeKind::Line);
    const auto anchor = allowAngleSnap ? std::optional<QPointF>(m_shapeCreateOrigin) : std::nullopt;
    const auto snapResult =
        snapPointWithGuides(world, anchor, shapes, m_activeShape.id, zoom, opts, fineAngle);
    m_activeGuides = snapResult.guides;
    QPointF end = snapResult.point;
    QPointF start = m_shapeCreateOrigin;
    if (drawsFromEndpoints(m_activeShape.kind)
        && pointDistance(world, m_shapeDragStartWorld) * zoom > 3.0) {
        const auto reverse =
            snapPointWithGuides(m_shapeDragStartWorld, end, shapes, m_activeShape.id, zoom, false, opts);
        if (reverse.contact) {
            start = reverse.point;
        }
    }
    // Al crear rectángulos o elipses: imantar bordes/tamaño y proporción 1:1 (cuadrado/círculo perfecto).
    if ((m_activeShape.kind == ShapeKind::Rectangle || m_activeShape.kind == ShapeKind::Ellipse)
        && !snapResult.contact && opts.enabled && opts.alignXY
        && pointDistance(start, end) * zoom > 10.0) {
        const QRectF proposed = QRectF(start, end).normalized();
        const bool moveLeft = end.x() < start.x();
        const bool moveRight = !moveLeft;
        const bool moveTop = end.y() < start.y();
        const bool moveBottom = !moveTop;
        const auto boxSnap = snapResizedBoxWithGuides(
            proposed, moveLeft, moveRight, moveTop, moveBottom,
            buildBoxSnapContext({m_activeShape.id}, {}, {}, bypass), true);
        if (boxSnap.snappedX || boxSnap.snappedY) {
            end.setX(moveLeft ? boxSnap.rect.left() : boxSnap.rect.right());
            end.setY(moveTop ? boxSnap.rect.top() : boxSnap.rect.bottom());
            m_activeGuides = boxSnap.guides;
        }
    }
    const QPointF finalEnd = end;
    createShapeVertices(m_activeShape, start, finalEnd, m_polygonSides, m_quadVariant);
    if (m_activeShape.kind == ShapeKind::Triangle) {
        const QRectF r = QRectF(start, finalEnd).normalized();
        const int variant = m_triangleVariant;
        m_activeShape.shapeVariant = variant;
        if (variant == 0) {
            m_activeShape.vertices = {{r.left() + r.width() * 0.35, r.top()}, r.bottomRight(), r.bottomLeft()};
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
        } else if (variant == 2) {
            m_activeShape.vertices = {r.topLeft(), r.bottomRight(), r.bottomLeft()};
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
        } else if (variant == 3) {
            const double h = r.width() * std::sqrt(3.0) / 2.0;
            m_activeShape.vertices = {{r.center().x(), r.bottom() - h}, r.bottomRight(), r.bottomLeft()};
            m_activeShape.bounds = computeShapeBounds(m_activeShape);
        }
    }
    update();
}

void CanvasWidget::updatePdfHighlightSnap(const QPointF& world, bool force) {
    if (!m_highlighterSnapToText || m_activeStroke.tool != ToolType::Highlighter
        || m_holdSnappedToShape || m_activeStroke.points.isEmpty()) {
        m_activePdfHighlightRects.clear();
        return;
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!force && (nowMs - m_lastPdfHlQueryMs) < 20)
        return;
    m_lastPdfHlQueryMs = nowMs;

    const QPointF startWorld(m_rawStartPoint.x, m_rawStartPoint.y);
    const auto& images = m_doc.images();
    const ImageItem* pdfImg = nullptr;
    for (const auto& img : images) {
        if (img.isPdfPage && img.pdfPageIndex >= 0 && !img.pdfSourcePath.isEmpty()
            && img.rect.width() > 1.0 && img.rect.height() > 1.0
            && img.rect.contains(startWorld)) {
            pdfImg = &img;
            break;
        }
    }
    if (!pdfImg) {
        m_activePdfHighlightRects.clear();
        return;
    }

    const QPointF startNorm(
        std::clamp((startWorld.x() - pdfImg->rect.left()) / pdfImg->rect.width(), 0.0, 1.0),
        std::clamp((startWorld.y() - pdfImg->rect.top()) / pdfImg->rect.height(), 0.0, 1.0));
    const QPointF endNorm(
        std::clamp((world.x() - pdfImg->rect.left()) / pdfImg->rect.width(), 0.0, 1.0),
        std::clamp((world.y() - pdfImg->rect.top()) / pdfImg->rect.height(), 0.0, 1.0));

    const QVector<QRectF> normRects =
        PdfPageCache::textSelectionRects(pdfImg->pdfSourcePath, pdfImg->pdfPageIndex, startNorm, endNorm);
    m_activePdfHighlightRects.clear();
    m_activePdfHighlightRects.reserve(normRects.size());
    for (const QRectF& nr : normRects) {
        m_activePdfHighlightRects.append(QRectF(
            pdfImg->rect.left() + nr.left() * pdfImg->rect.width(),
            pdfImg->rect.top() + nr.top() * pdfImg->rect.height(),
            nr.width() * pdfImg->rect.width(),
            nr.height() * pdfImg->rect.height()));
    }
}

void CanvasWidget::moveFreehandStroke(const QPointF& world,
                                      double pressure,
                                      double tiltX,
                                      double tiltY,
                                      Qt::KeyboardModifiers mods) {
    if (!m_hasActiveStroke) {
        return;
    }
    const Viewport& vp = m_doc.viewport();
    m_holdLastWorld = world;
    if (m_holdToShapeEnabled && !m_holdSnappedToShape
        && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint
            || (m_activeStroke.tool == ToolType::Highlighter && m_activeStroke.tipStyle != 2))
        && pointDistance(world, m_holdAnchorWorld) * vp.zoom > 4.0) {
        m_holdAnchorWorld = world;
        m_holdTimer->start();
    }
    Q_UNUSED(mods);
    StrokePoint point = m_stabilizerFilter->filter(makeInputPoint(world, pressure, tiltX, tiltY));
    if (m_holdSnappedToShape) {
        m_liveInk.reset(m_liveInkLayer);
        m_liveInkPending = false;
        point = snappedPoint(m_rawStartPoint, point);
        m_activeStroke.points = {m_rawStartPoint, point};
    } else if (!m_activeStroke.points.isEmpty()) {
        const auto& last = m_activeStroke.points.back();
        if (pointDistance({point.x, point.y}, {last.x, last.y}) <= 0.001
            && std::abs(point.pressure - last.pressure) <= 0.001
            && std::abs(point.tiltX - last.tiltX) <= 0.01
            && std::abs(point.tiltY - last.tiltY) <= 0.01) {
            return;
        }
        m_inkSmoother.add(m_activeStroke, point);
        // Qt agrupa los update(): prepara la capa de tinta una vez al pintar.
        m_liveInkPending = true;
    }
    m_liveStrokeBounds.setCoords(std::min(m_liveStrokeBounds.left(), point.x),
                                std::min(m_liveStrokeBounds.top(), point.y),
                                std::max(m_liveStrokeBounds.right(), point.x),
                                std::max(m_liveStrokeBounds.bottom(), point.y));
    if (m_activeStroke.tool == ToolType::Highlighter && m_highlighterSnapToText && !m_holdSnappedToShape) {
        updatePdfHighlightSnap(world, false);
        for (const QRectF& hr : m_activePdfHighlightRects)
            m_liveStrokeBounds = m_liveStrokeBounds.united(hr);
    }

    const double dpr = devicePixelRatioF();
    const QSize pixels(int(std::ceil(width() * dpr)), int(std::ceil(height() * dpr)));
    const double zoom = vp.zoom;
    const QPointF offset(vp.x, vp.y);
    QRect nextDirty;
    if (m_activeStroke.tool == ToolType::Highlighter || m_holdSnappedToShape) {
        // Highlighter y forma automatica: comportamiento anterior (rect amplio).
        QRectF tailWorld = m_liveStrokeBounds;
        if (m_liveInk.usable(vp, pixels, dpr) && LiveInkRenderer::eligible(m_activeStroke)
            && !m_holdSnappedToShape) {
            const qsizetype fromPt = std::max<qsizetype>(0, m_liveInk.frozenPointIndex() - 2);
            const auto& pts = m_activeStroke.points;
            double l = pts[fromPt].x, r = l, t = pts[fromPt].y, b = t;
            for (qsizetype k = fromPt + 1; k < pts.size(); ++k) {
                l = std::min(l, pts[k].x);
                r = std::max(r, pts[k].x);
                t = std::min(t, pts[k].y);
                b = std::max(b, pts[k].y);
            }
            tailWorld.setCoords(l, t, r, b);
        }
        const QRectF screenBounds(tailWorld.topLeft() * zoom + offset,
                                  tailWorld.bottomRight() * zoom + offset);
        const double pad = m_activeStroke.size * zoom + 24.0;
        const double padX = screenBounds.width() / 6.0 + pad + 24.0;
        const double padY = screenBounds.height() / 6.0 + pad + 24.0;
        nextDirty = screenBounds.adjusted(-padX, -padY, padX, padY).toAlignedRect().intersected(rect());
    } else {
        // Solo cambia la cola del trazo + punta predicha; el fondo es la cache estatica opaca.
        const QRectF tailWorld = liveDirtyRect(m_activeStroke, zoom);
        const QRectF screenBounds(tailWorld.topLeft() * zoom + offset,
                                  tailWorld.bottomRight() * zoom + offset);
        const double pad = m_activeStroke.size * zoom + 6.0;
        nextDirty = screenBounds.adjusted(-pad, -pad, pad, pad).toAlignedRect().intersected(rect());
    }
    const QRect dirty = m_lastLiveDirtyRect.isEmpty() ? nextDirty : m_lastLiveDirtyRect.united(nextDirty);
    m_lastLiveDirtyRect = nextDirty;
    if (m_inkTrace)
        inkTraceEvent(point.timestampMs);
    if (!dirty.isEmpty())
        requestInkUpdate(dirty);
}

void CanvasWidget::updateHoverCursors(const QPointF& world, bool eraser, Qt::KeyboardModifiers mods) {
    const double zoom = m_doc.viewport().zoom;
    if (m_polylineActive) {
        m_polylineSnapClose = (m_polylineVertices.size() >= 3
                               && pointDistance(world, m_polylineVertices.front()) * zoom <= 14.0);
        if (m_polylineSnapClose) {
            m_polylineHoverWorld = m_polylineVertices.front();
            m_activeGuides.clear();
        } else {
            const auto anchor = m_polylineVertices.isEmpty()
                ? std::nullopt
                : std::optional<QPointF>(m_polylineVertices.back());
            SmartGuideOptions opts = m_smartGuideOptions;
            if (mods.testFlag(Qt::AltModifier))
                opts.enabled = false;
            const auto snap = snapPointWithGuides(world, anchor, m_doc.shapes(), m_activeShape.id, zoom,
                                                  opts, mods.testFlag(Qt::ShiftModifier));
            m_polylineHoverWorld = snap.point;
            m_activeGuides = snap.guides;
        }
        m_activeShape.vertices = m_polylineVertices;
        if (m_activeShape.vertices.isEmpty()
            || pointDistance(m_activeShape.vertices.back(), m_polylineHoverWorld) > 0.001) {
            m_activeShape.vertices.append(m_polylineHoverWorld);
        }
        m_activeShape.closed = false;
        m_activeShape.bounds = computeShapeBounds(m_activeShape);
        update();
        return;
    }
    if (m_tool == ToolType::Select && !m_spaceHeld && !eraser) {
        const auto* shape = std::as_const(*this).findShapeById(m_selectedShapeId);
        const int side = shape ? hitTestResizeHandle(*shape, world, zoom) : -1;
        const Qt::CursorShape nextCursor =
            (side < 0) ? Qt::ArrowCursor : (side < 2) ? Qt::SizeHorCursor : Qt::SizeVerCursor;
        if (cursor().shape() != nextCursor) {
            setCursor(nextCursor);
        }
    }
    if (!eraser && !m_spaceHeld && !m_doc.noteAnchors().isEmpty()) {
        const int naIdx = noteAnchorIndexAtWorld(world);
        const QString nextId = (naIdx >= 0) ? m_doc.noteAnchors().at(naIdx).id : QString();
        if (nextId != m_hoveredNoteAnchorId) {
            m_hoveredNoteAnchorId = nextId;
            if (naIdx >= 0) {
                const auto& na = m_doc.noteAnchors().at(naIdx);
                setToolTip(na.isReturn
                               ? (na.label.isEmpty() ? QStringLiteral("Volver a la lámina") : na.label)
                               : QStringLiteral("Ir al apunte #%1 (Ctrl+clic o clic en Mano/Selección)").arg(na.number));
                if (m_tool == ToolType::Hand || m_tool == ToolType::Select)
                    setCursor(Qt::PointingHandCursor);
            } else {
                setToolTip({});
                updateCursorShape();
            }
            update();
        }
    } else if (!m_hoveredNoteAnchorId.isEmpty()) {
        m_hoveredNoteAnchorId.clear();
        update();
    }
    const bool showPen = !eraser && !m_spaceHeld
        && (m_tool == ToolType::Pen || m_tool == ToolType::Ballpoint
            || m_tool == ToolType::Highlighter || m_tool == ToolType::Laser);
    updatePenCursor(world, showPen);
    updateEraserCursor(world, eraser || (m_tool == ToolType::Eraser));
}

void CanvasWidget::moveInput(const QPointF& screenPos,
                             double pressure,
                             double tiltX,
                             double tiltY,
                             bool isHardwarePen,
                             bool isEraserTip,
                             Qt::KeyboardModifiers mods) {
    Q_UNUSED(isHardwarePen);
    const QPointF world = screenToWorld(screenPos);
    switch (m_mode) {
    case InteractionMode::LaserTrail:
        m_laserDotFading = false;
        m_laserTrail.append({world, nowMs(), false});
        if (!m_laserTimer->isActive()) {
            m_laserTimer->start();
        }
        updateLaserDirtyRect();
        return;
    case InteractionMode::TextMove:
        moveText(world, mods);
        return;
    case InteractionMode::Pan:
        movePan(screenPos);
        return;
    case InteractionMode::Erase:
        moveErase(world, mods);
        return;
    case InteractionMode::LassoDraw:
        moveLassoDraw(world);
        return;
    case InteractionMode::LassoMove: {
        const QPointF rawDelta = world - m_lassoDragStartWorld;
        const auto snap = snapMovingBoxWithGuides(
            m_lassoBounds.translated(rawDelta),
            buildBoxSnapContext(m_selectedShapeIds, m_selectedTextIds, m_selectedImageIds,
                                mods.testFlag(Qt::AltModifier)));
        m_lassoPreviewDelta = rawDelta + snap.delta;
        m_activeGuides = snap.guides;
        update();
        return;
    }
    case InteractionMode::LassoScale:
    case InteractionMode::LassoRotate:
        moveLassoTransform(world);
        return;
    case InteractionMode::ImageMove:
    case InteractionMode::ImageResize:
        moveImageTransform(world, mods);
        return;
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeScale:
        moveShapeEdit(world, mods);
        return;
    case InteractionMode::ShapeCreate:
        moveShapeCreate(world, mods);
        return;
    case InteractionMode::Draw:
        moveFreehandStroke(world, pressure, tiltX, tiltY, mods);
        return;
    case InteractionMode::None:
        updateHoverCursors(world, isEraserTip, mods);
        return;
    }
}

void CanvasWidget::finishAutoGeometry(const ShapeItem& pulseShape) {
    m_hasActiveStroke = false;
    m_liveInk.reset(m_liveInkLayer);
    m_lastLiveDirtyRect = {};
    m_holdTimer->stop();
    m_shapePulseAnimation->stop();
    m_shapePulseShape = pulseShape;
    m_shapePulseAlpha = 1.0;
    m_shapePulseAnimation->start();
    invalidateStaticCache();
    m_mode = InteractionMode::None;
    m_linkedPreview = false;
    m_activeGuides.clear();
    m_activeHandleIndex = -1;
    updateCursorShape();
    saveAutosave();
    emit stateChanged();
    update();
}

bool CanvasWidget::tryCommitFreehandGeometry(Qt::KeyboardModifiers mods) {
    Q_UNUSED(mods);
    if (m_holdSnappedToShape) {
        return false;
    }
    if (m_activeStroke.tool != ToolType::Pen && m_activeStroke.tool != ToolType::Ballpoint) {
        return false;
    }
    const double zoom = m_doc.viewport().zoom;
    auto& shapes = m_doc.shapes();

    if (m_gestureOptions.angleArc || m_gestureOptions.rightAngle) {
        if (auto autoAngle = trySnapAngleArcAtVertex(m_activeStroke, shapes, zoom,
                                                     m_gestureOptions.angleArc,
                                                     m_gestureOptions.rightAngle)) {
            if (m_showAutoMeasurements && isAutoVertexAngle(*autoAngle)) {
                autoAngle->label.clear();
                autoAngle->bounds = computeShapeBounds(*autoAngle);
            }
            pushUndoSnapshot(currentSnapshot());
            shapes.append(*autoAngle);
            attachNewShape(shapes);
            finishAutoGeometry(*autoAngle);
            return true;
        }
    }

    return false;
}

void CanvasWidget::endInput(const QPointF& screenPos, Qt::KeyboardModifiers mods) {
    m_holdTimer->stop();
    if (m_mode == InteractionMode::None) {
        return;
    }
    if (m_mode == InteractionMode::LaserTrail) {
        m_mode = InteractionMode::None;
        if (!m_laserTrail.isEmpty()) {
            m_laserDotFading = true;
            m_laserDotReleaseMs = nowMs();
            m_laserTimer->start();
        }
        updateLaserDirtyRect();
        return;
    }

    bool documentChanged = false;
    bool skipFullRepaint = false;
    const double zoom = m_doc.viewport().zoom;
    const QPointF world = screenToWorld(screenPos);

    switch (m_mode) {
    case InteractionMode::None:
    case InteractionMode::LaserTrail:
        break;
    case InteractionMode::Pan:
        if (m_viewportSettleTimer)
            m_viewportSettleTimer->stop();
        if (m_tool == ToolType::Hand && !m_spaceHeld
            && pointDistance(screenPos, m_panStartScreen) < 6.0) {
            if (const int naIdx = noteAnchorIndexAtWorld(world); naIdx >= 0) {
                m_mode = InteractionMode::None;
                activateNoteAnchor(m_doc.noteAnchors().at(naIdx));
                return;
            }
            if (const auto link = pdfLinkAtWorld(world); link.valid()) {
                m_mode = InteractionMode::None;
                activatePdfLink(link);
                return;
            }
        }
        if (m_cacheViewport.x != m_doc.viewport().x || m_cacheViewport.y != m_doc.viewport().y
            || m_cacheViewport.zoom != m_doc.viewport().zoom) {
            invalidateStaticCache();
        }
        break;
    case InteractionMode::TextMove:
        moveText(world);
        if (pointDistance(world, m_textDragStartWorld) * zoom > 0.01) {
            if (m_textHandleIndex >= 0)
                writeAppSetting(QStringLiteral("text/fontSize"), m_lastTextFontSize);
            pushUndoSnapshot(m_snapshotBeforeTextEdit);
            documentChanged = true;
        }
        m_textHandleIndex = -1;
        invalidateStaticCache();
        break;
    case InteractionMode::LassoDraw: {
        if (m_tool == ToolType::Select || m_touchSelectionActive) {
            const QRectF selR = QRectF(m_lassoRectOrigin, world).normalized();
            m_lassoPolygon = QPolygonF({selR.topLeft(), selR.topRight(), selR.bottomRight(), selR.bottomLeft()});
        } else if (m_lassoPolygon.isEmpty() || pointDistance(world, m_lassoPolygon.back()) > 0.001) {
            m_lassoPolygon.append(world);
        }
        const auto& strokes = m_doc.strokes();
        const auto& shapes = m_doc.shapes();
        const auto& texts = m_doc.texts();
        const auto& images = m_doc.images();
        const LassoTargetFilter filter =
            (m_tool == ToolType::Lasso) ? m_lassoFilter : LassoTargetFilter{};
        // La capa base queda fuera del lazo: el profe encierra solo sus anotaciones.
        QVector<ShapeItem> selectableShapes;
        for (const auto& shape : shapes) {
            if (!shape.baseLayer)
                selectableShapes.append(shape);
        }
        selectByLasso(m_lassoPolygon, strokes, selectableShapes,
                      m_selectedStrokeIds, m_selectedShapeIds, filter);
        if (filter.media && m_lassoPolygon.size() >= 3) {
            const bool isRectSelect = (m_tool == ToolType::Select || m_touchSelectionActive);
            const QRectF selR = m_lassoPolygon.boundingRect();
            for (const auto& text : texts) {
                if (text.baseLayer)
                    continue;
                const QRectF tb = text.bounds.isEmpty() ? textBounds(text) : text.bounds;
                const QPolygonF tQuad = textOrientedQuad(text);
                const QRectF tRect = tQuad.size() == 4 ? tQuad.boundingRect() : tb;
                const bool hitText = isRectSelect
                    ? tRect.intersects(selR)
                    : (m_lassoPolygon.containsPoint(tRect.center(), Qt::OddEvenFill)
                       || m_lassoPolygon.intersects(tQuad.size() == 4 ? tQuad : QPolygonF(tb)));
                if (hitText) {
                    m_selectedTextIds.insert(text.id);
                }
            }
            for (const auto& image : images) {
                if (image.isPdfPage || image.baseLayer)
                    continue;
                if (isRectSelect ? image.rect.intersects(selR)
                                 : m_lassoPolygon.containsPoint(image.rect.center(), Qt::OddEvenFill)) {
                    m_selectedImageIds.insert(image.id);
                }
            }
        }
        expandLassoSelection();
        if (!hasLassoSelection()) {
            const double tapTol = 8.0 / zoom;
            if (filter.shapes) {
                for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
                    if (!it->baseLayer && it->kind != ShapeKind::ShadedRegion
                        && hitTestShape(*it, world, tapTol)) {
                        m_selectedShapeId = it->id;
                        break;
                    }
                }
            }
            if (filter.media && m_selectedShapeId.isEmpty()) {
                for (qsizetype i = images.size(); i-- > 0;) {
                    if (!images.at(i).isPdfPage && !images.at(i).baseLayer
                        && images.at(i).rect.contains(world)) {
                        m_selectedImageId = images.at(i).id;
                        break;
                    }
                }
            }
        }
        if (!hasLassoSelection() && m_selectedShapeId.isEmpty() && m_selectedImageId.isEmpty()
            && m_selectedTextId.isEmpty()) {
            const bool isTap = (pointDistance(world, m_lassoRectOrigin) * zoom < 6.0);
            if (isTap) {
                if (const int naIdx = noteAnchorIndexAtWorld(world); naIdx >= 0) {
                    m_lassoPolygon.clear();
                    m_mode = InteractionMode::None;
                    activateNoteAnchor(m_doc.noteAnchors().at(naIdx));
                    return;
                }
                if (m_tool == ToolType::Select) {
                    if (const auto link = pdfLinkAtWorld(world); link.valid()) {
                        m_lassoPolygon.clear();
                        m_mode = InteractionMode::None;
                        activatePdfLink(link);
                        return;
                    }
                }
            } else if (m_lassoPolygon.size() >= 3) {
                const QRectF selR = m_lassoPolygon.boundingRect();
                for (const auto& img : images) {
                    if (img.isPdfPage && img.rect.width() > 1.0 && img.rect.height() > 1.0) {
                        const QRectF inter = selR.intersected(img.rect);
                        if (inter.width() * zoom >= 18.0 && inter.height() * zoom >= 18.0) {
                            m_pdfRegionSelection = inter;
                            break;
                        }
                    }
                }
            }
        }
        m_lassoPolygon.clear();
        invalidateStaticCache();
        break;
    }
    case InteractionMode::LassoMove: {
        const QPointF delta = m_lassoPreviewDelta;
        m_lassoPreviewDelta = QPointF();
        if (std::hypot(delta.x(), delta.y()) * zoom > 0.01) {
            auto& strokes = m_doc.strokes();
            auto& shapes = m_doc.shapes();
            auto& texts = m_doc.texts();
            auto& images = m_doc.images();
            translateSelection(strokes, shapes, m_selectedStrokeIds, m_selectedShapeIds, delta);
            for (auto& text : texts) {
                if (!text.locked && m_selectedTextIds.contains(text.id)) {
                    text.pos += delta;
                    text.bounds.translate(delta);
                }
            }
            for (auto& image : images) {
                if (!image.locked && m_selectedImageIds.contains(image.id)) {
                    image.rect.translate(delta);
                }
            }
            if (!m_selectedShapeIds.isEmpty())
                updateShapeLinks(shapes, m_snapshotBeforeLassoTransform.shapes, m_selectedShapeIds);
            m_lassoBounds = lassoSelectionBounds();
            pushUndoSnapshot(m_snapshotBeforeLassoTransform);
            documentChanged = true;
        }
        invalidateStaticCache();
        break;
    }
    case InteractionMode::LassoScale:
    case InteractionMode::LassoRotate:
        moveLassoTransform(world);
        if (pointDistance(world, m_lassoDragStartWorld) * zoom > 0.01) {
            if (!m_selectedShapeIds.isEmpty())
                updateShapeLinks(m_doc.shapes(), m_snapshotBeforeLassoTransform.shapes, m_selectedShapeIds);
            pushUndoSnapshot(m_snapshotBeforeLassoTransform);
            documentChanged = true;
        }
        invalidateStaticCache();
        break;
    case InteractionMode::ImageMove:
    case InteractionMode::ImageResize:
        moveImageTransform(world);
        if (pointDistance(world, m_imageDragStartWorld) * zoom > 0.01) {
            pushUndoSnapshot(m_snapshotBeforeImageEdit);
            documentChanged = true;
        }
        invalidateStaticCache();
        break;
    case InteractionMode::ShapeMove:
    case InteractionMode::ShapeDragHandle:
    case InteractionMode::ShapeScale:
        moveShapeEdit(world);
        if (const auto* shape = findShapeById(m_selectedShapeId);
            shape
            && (shape->vertices != m_shapeDragOriginalVertices
                || shape->kind != m_shapeDragOriginalKind
                || shape->dimensionGap != m_shapeDragOriginalDimensionGap)) {
            pushUndoSnapshot(m_snapshotBeforeShapeEdit);
            documentChanged = true;
        }
        invalidateStaticCache();
        break;
    case InteractionMode::ShapeCreate:
        if (m_hasActiveShape) {
            if (!m_holdSnappedToShape) {
                moveShapeCreate(world, mods);
            }
            const QRectF bounds = computeShapeBounds(m_activeShape);
            const bool clickedFigure =
                !m_holdSnappedToShape && pointDistance(world, m_shapeDragStartWorld) * zoom <= 3.0;
            auto& shapes = m_doc.shapes();
            if (clickedFigure) {
                m_selectedShapeId.clear();
                for (auto it = shapes.crbegin(); it != shapes.crend(); ++it) {
                    if (it->kind != ShapeKind::ShadedRegion
                        && (hitTestHandle(*it, m_shapeDragStartWorld, 9.0 / zoom) >= 0
                            || hitTestShape(*it, m_shapeDragStartWorld, 6.0 / zoom))) {
                        m_selectedShapeId = it->id;
                        break;
                    }
                }
            } else if (std::max(bounds.width() - m_activeShape.size, bounds.height() - m_activeShape.size)
                           * zoom
                       > 3.0) {
                pushUndoSnapshot(m_snapshotBeforeShapeEdit);
                documentChanged = true;
                m_activeShape.bounds = bounds;
                shapes.append(m_activeShape);
                attachNewShape(shapes);
                m_selectedShapeId = m_activeShape.id;
            } else {
                m_selectedShapeId.clear();
            }
            m_hasActiveShape = false;
            m_holdSnappedToShape = false;
            invalidateStaticCache();
        }
        break;
    case InteractionMode::Erase:
        moveErase(world, mods);
        if (m_erasedAnything) {
            pushUndoSnapshot(m_snapshotBeforeErase);
            documentChanged = true;
        }
        m_snapshotBeforeErase = {};
        m_erasedAnything = false;
        clearEraserCursor();
        break;
    case InteractionMode::Draw:
        cancelPendingInkPacing();
        if (!m_hasActiveStroke) {
            break;
        }
        if (!m_activeStroke.points.isEmpty()) {
            const auto& last = m_activeStroke.points.back();
            const StrokePoint end = makeInputPoint(world, last.pressure, last.tiltX, last.tiltY);
            if (m_holdSnappedToShape) {
                m_activeStroke.points = {m_rawStartPoint, snappedPoint(m_rawStartPoint, end)};
            } else if (pointDistance({last.x, last.y}, {end.x, end.y}) > 0.001) {
                m_activeStroke.points.append(end);
                m_inkSmoother.push(m_activeStroke);
            }
        }
        if ((m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint)
            && m_activeStroke.tipStyle != int(PenTip::Ballpoint)
            && m_activeStroke.tipStyle != int(PenTip::Calligraphy)) {
            trimPenHooks(m_activeStroke, zoom);
        }
        if (m_fountainFlickEnabled && m_activeStroke.tool == ToolType::Pen
            && m_activeStroke.tipStyle == int(PenTip::Fountain)) {
            taperPenFlick(m_activeStroke, zoom);
        }
        m_liveInk.reset(m_liveInkLayer);
        if (m_inkTrace)
            inkTraceEnd();
        if (m_activeStroke.tool == ToolType::Highlighter && m_highlighterSnapToText
            && !m_holdSnappedToShape) {
            updatePdfHighlightSnap(world, true);
            if (!m_activePdfHighlightRects.isEmpty()) {
                pushUndoSnapshot(currentSnapshot());
                documentChanged = true;
                for (const QRectF& hr : m_activePdfHighlightRects) {
                    Stroke s = m_activeStroke;
                    s.id = freshId();
                    s.tipStyle = (m_highlighterTip == 1) ? 1 : 2;
                    s.size = std::clamp(hr.height() * 1.12, 4.0, 120.0);
                    StrokePoint a = m_rawStartPoint;
                    StrokePoint b = m_rawStartPoint;
                    a.x = hr.left();
                    a.y = hr.center().y();
                    a.pressure = 0.5;
                    b.x = hr.right();
                    b.y = hr.center().y();
                    b.pressure = 0.5;
                    s.points = {a, b};
                    s.bounds = computeBounds(s.points, strokeBoundsPadding(s));
                    m_doc.strokes().append(std::move(s));
                }
                m_activePdfHighlightRects.clear();
                m_hasActiveStroke = false;
                m_lastLiveDirtyRect = {};
                invalidateStaticCache();
                break;
            }
        }
        m_activePdfHighlightRects.clear();
        m_activeStroke.bounds = computeBounds(m_activeStroke.points, strokeBoundsPadding(m_activeStroke));
        if (tryCommitFreehandGeometry(mods)) {
            m_lastLiveDirtyRect = {};
            return;
        }
        pushUndoSnapshot(currentSnapshot());
        documentChanged = true;
        m_doc.strokes().append(m_activeStroke);
        if (m_smartCalcEnabled
            && (m_activeStroke.tool == ToolType::Pen || m_activeStroke.tool == ToolType::Ballpoint)) {
            runSmartCalcIfEquals();
        }
        m_hasActiveStroke = false;
        skipFullRepaint = appendStrokeToStaticCache(m_activeStroke);
        m_lastLiveDirtyRect = {};
        if (!skipFullRepaint)
            invalidateStaticCache();
        break;
    }

    m_mode = InteractionMode::None;
    m_linkedPreview = false;
    m_activeGuides.clear();
    m_activeHandleIndex = -1;
    updateCursorShape();
    if (documentChanged) {
        saveAutosave();
    }
    emit stateChanged();
    if (!skipFullRepaint)
        update();
}

void CanvasWidget::stampCongruenceMarkAt(const QPointF& worldPos, const QString& markSpec) {
    if (markSpec.trimmed().isEmpty()) {
        return;
    }
    auto candidate = m_doc.shapes();
    QString markId;
    if (!stampOrCycleCongruenceMark(candidate, worldPos, markSpec, m_color, m_size,
                                    m_doc.viewport().zoom, &markId)) {
        return;
    }
    pushUndoSnapshot(currentSnapshot());
    m_doc.shapes() = std::move(candidate);
    clearSelection();
    if (!markId.isEmpty()) {
        if (const auto* placed = findShapeById(markId)) {
            m_shapePulseAnimation->stop();
            m_shapePulseShape = *placed;
            m_shapePulseAlpha = 1.0;
            m_shapePulseAnimation->start();
            emit toastRequested(edgeMarkToast(parseEdgeMark(placed->label)));
        }
    }
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
}

void CanvasWidget::highlightSegmentAt(const QPointF& worldPos, const QColor& color, int style) {
    const QColor resolvedColor = color.isValid() ? color : m_color;
    const auto hl = createHighlightedSegment(m_doc.shapes(), worldPos, resolvedColor, m_size,
                                             m_doc.viewport().zoom, style);
    if (!hl) {
        return;
    }

    auto& shapes = m_doc.shapes();
    qsizetype existingIdx = -1;
    for (qsizetype i = 0; i < shapes.size(); ++i) {
        const auto& existing = shapes.at(i);
        if (isHighlightOverlay(existing) && sameHighlightGeometry(existing, *hl)) {
            existingIdx = i;
            break;
        }
    }

    pushUndoSnapshot(currentSnapshot());
    clearSelection();
    if (existingIdx >= 0) {
        const auto& existing = shapes.at(existingIdx);
        if (existing.color == hl->color && existing.label == hl->label
            && existing.linePattern == hl->linePattern) {
            shapes.removeAt(existingIdx);
            emit toastRequested(QStringLiteral("Resaltado quitado"));
        } else {
            ShapeItem updated = *hl;
            updated.id = existing.id;
            shapes[existingIdx] = updated;
            m_shapePulseAnimation->stop();
            m_shapePulseShape = updated;
            m_shapePulseAlpha = 1.0;
            m_shapePulseAnimation->start();
            emit toastRequested(QStringLiteral("Tramo resaltado ✓"));
        }
    } else {
        shapes.append(*hl);
        m_shapePulseAnimation->stop();
        m_shapePulseShape = *hl;
        m_shapePulseAlpha = 1.0;
        m_shapePulseAnimation->start();
        emit toastRequested(QStringLiteral("Tramo resaltado ✓"));
    }
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
}

void CanvasWidget::triggerHoldToShape() {
    if (!m_holdToShapeEnabled || m_mode != InteractionMode::Draw || !m_hasActiveStroke) {
        return;
    }
    const bool isHighlighter =
        (m_activeStroke.tool == ToolType::Highlighter && m_activeStroke.tipStyle != 2);
    if (!isHighlighter && m_activeStroke.tool != ToolType::Pen
        && m_activeStroke.tool != ToolType::Ballpoint) {
        return;
    }
    double total = 0.0;
    for (qsizetype i = 1; i < m_activeStroke.points.size(); ++i) {
        total += pointDistance({m_activeStroke.points[i - 1].x, m_activeStroke.points[i - 1].y},
                               {m_activeStroke.points[i].x, m_activeStroke.points[i].y});
    }
    const Viewport& vp = m_doc.viewport();

    if (isHighlighter) {
        if (total * vp.zoom < 16.0 || m_activeStroke.points.isEmpty()) {
            return;
        }
        m_holdSnappedToShape = true;
        m_liveInk.reset(m_liveInkLayer);
        m_lastLiveDirtyRect = {};
        m_activeStroke.points = {
            m_rawStartPoint,
            snappedPoint(m_rawStartPoint, m_activeStroke.points.back()),
        };
        m_holdTimer->stop();
        update();
        return;
    }

    if (total * vp.zoom < 6.0) {
        return;
    }

    if (m_gestureOptions.angleArc || m_gestureOptions.rightAngle) {
        if (auto autoAngle = trySnapAngleArcAtVertex(m_activeStroke, m_doc.shapes(), vp.zoom,
                                                     m_gestureOptions.angleArc,
                                                     m_gestureOptions.rightAngle)) {
            if (m_showAutoMeasurements && isAutoVertexAngle(*autoAngle)) {
                autoAngle->label.clear();
                autoAngle->bounds = computeShapeBounds(*autoAngle);
            }
            pushUndoSnapshot(currentSnapshot());
            m_doc.shapes().append(*autoAngle);
            attachNewShape(m_doc.shapes());
            finishAutoGeometry(*autoAngle);
            return;
        }
    }

    if (total * vp.zoom < 25.0) {
        return;
    }

    const auto recognized = recognizeFreehandShape(m_activeStroke, m_autoShapeOptions);
    if (!recognized) {
        return;
    }
    if (m_smartCalcEnabled && recognized->kind == ShapeKind::Line && !m_doc.strokes().isEmpty()) {
        // Si el trazo actual completa un signo "=" con el trazo anterior, no lo
        // convertimos en recta geométrica para que la calculadora pueda evaluarlo.
        const QVector<Stroke> pair = {m_doc.strokes().last(), m_activeStroke};
        const double worldPerPx = 1.0 / std::max(0.05, vp.zoom);
        if (detectEqualsSign(pair, worldPerPx).found) {
            return;
        }
    }
    // Nunca convertir trazos cortos sobre una arista en una Curva accidental.
    if (recognized->kind == ShapeKind::Curve) {
        const QRectF sb = computeBounds(m_activeStroke.points, 0.0);
        const double dim = std::max(sb.width(), sb.height());
        if (dim * vp.zoom < 150.0
            && isPointNearGeometryEdge(sb.center(), m_doc.shapes(), vp.zoom, 30.0)) {
            return;
        }
    }

    m_liveInk.reset(m_liveInkLayer);
    m_lastLiveDirtyRect = {};
    m_activeShape = *recognized;
    m_hasActiveShape = true;
    m_hasActiveStroke = false;
    m_holdSnappedToShape = true;
    m_selectedShapeId = m_activeShape.id;
    if (drawsFromEndpoints(m_activeShape.kind) && m_activeShape.vertices.size() >= 2) {
        auto& points = m_activeShape.vertices;
        const QPointF oldStart = points.front();
        const QPointF oldEnd = points.back();
        const QPointF rawStart(m_rawStartPoint.x, m_rawStartPoint.y);
        const auto start =
            snapPointWithGuides(rawStart, std::nullopt, m_doc.shapes(), m_activeShape.id, vp.zoom,
                                false, m_smartGuideOptions);
        const auto end = snapPointWithGuides(m_holdLastWorld, start.point, m_doc.shapes(),
                                             m_activeShape.id, vp.zoom, false, m_smartGuideOptions);
        if (end.contact) {
            points.back() = end.point;
        }
        const auto reverse =
            snapPointWithGuides(rawStart, points.back(), m_doc.shapes(), m_activeShape.id, vp.zoom,
                                false, m_smartGuideOptions);
        if (reverse.contact) {
            points.front() = reverse.point;
        }
        if (m_activeShape.kind == ShapeKind::Curve && points.size() >= 3) {
            points[1] += (points.front() - oldStart + points.back() - oldEnd) * 0.5;
        }
        m_activeShape.bounds = computeShapeBounds(m_activeShape);
    }
    m_snapshotBeforeShapeEdit = currentSnapshot();
    m_shapeDragOriginalVertices = m_activeShape.vertices;
    m_shapeDragStartWorld = m_holdLastWorld;
    m_activeHandleIndex = hitTestHandle(m_activeShape, m_holdLastWorld, 1e12);
    if (m_activeShape.kind == ShapeKind::Circle) {
        m_activeHandleIndex = 1;
    }
    m_mode = InteractionMode::ShapeCreate;
    m_holdTimer->stop();
    m_shapePulseAnimation->stop();
    m_shapePulseShape = m_activeShape;
    m_shapePulseAlpha = 1.0;
    m_shapePulseAnimation->start();
    invalidateStaticCache();
    emit stateChanged();
}

void CanvasWidget::applyEraseAt(const QPointF& worldPos, bool trimToIntersections) {
    const double radius = m_eraserSize / 2.0;

    bool anyStrokeNear = false;
    if (m_eraserTargets.ink || m_eraserTargets.highlighter) {
        for (const auto& stroke : m_doc.strokes()) {
            const bool isHighlight = (stroke.tool == ToolType::Highlighter);
            if (!(isHighlight ? m_eraserTargets.highlighter : m_eraserTargets.ink))
                continue;
            const double pad = radius + stroke.size + 4.0;
            if (stroke.bounds.adjusted(-pad, -pad, pad, pad).contains(worldPos)) {
                anyStrokeNear = true;
                break;
            }
        }
    }
    bool anyShapeNear = false;
    if (m_eraserTargets.shapes) {
        for (const auto& shape : m_doc.shapes()) {
            if (shape.locked || shape.baseLayer)
                continue;
            const double pad = radius + shape.size + 6.0;
            if (shape.bounds.adjusted(-pad, -pad, pad, pad).contains(worldPos)) {
                anyShapeNear = true;
                break;
            }
        }
    }
    bool anyCalcTextNear = false;
    if (m_eraserTargets.ink && !m_doc.texts().isEmpty()) {
        for (const auto& item : m_doc.texts()) {
            if (!item.isCalcResult || item.locked || item.baseLayer)
                continue;
            const double pad = radius + 6.0;
            if (item.bounds.adjusted(-pad, -pad, pad, pad).contains(worldPos)) {
                anyCalcTextNear = true;
                break;
            }
        }
    }
    if (!anyStrokeNear && !anyShapeNear && !anyCalcTextNear)
        return;

    QVector<Stroke> nextStrokes;
    QSet<QString> removedStrokeIds;
    bool changed = false;
    bool strokesChanged = false;

    if (anyStrokeNear) {
        nextStrokes.reserve(m_doc.strokes().size());
        for (const auto& stroke : m_doc.strokes()) {
            const bool isHighlight = (stroke.tool == ToolType::Highlighter);
            const bool canEraseStroke = isHighlight ? m_eraserTargets.highlighter : m_eraserTargets.ink;
            if (!canEraseStroke) {
                nextStrokes.append(stroke);
                continue;
            }
            if (m_eraserMode == EraserMode::Stroke) {
                if (hitTestStroke(stroke, worldPos, radius)) {
                    changed = true;
                    strokesChanged = true;
                    removedStrokeIds.insert(stroke.id);
                } else {
                    nextStrokes.append(stroke);
                }
            } else {
                if (const auto split = eraseStrokePartially(stroke, worldPos, radius)) {
                    changed = true;
                    strokesChanged = true;
                    removedStrokeIds.insert(stroke.id);
                    nextStrokes += *split;
                } else {
                    nextStrokes.append(stroke);
                }
            }
        }
    }

    auto pruneSelections = [&](const QSet<QString>& goneStrokes,
                               const QSet<QString>& goneShapes,
                               const QSet<QString>& goneTexts) {
        const bool hadLasso = hasLassoSelection();
        m_selectedStrokeIds.subtract(goneStrokes);
        m_selectedShapeIds.subtract(goneShapes);
        m_selectedTextIds.subtract(goneTexts);
        if (goneShapes.contains(m_selectedShapeId)) {
            m_selectedShapeId.clear();
        }
        if (goneTexts.contains(m_selectedTextId)) {
            m_selectedTextId.clear();
        }
        if (hadLasso) {
            m_lassoBounds = hasLassoSelection() ? lassoSelectionBounds() : QRectF();
        }
    };

    QVector<ShapeItem> shapes;
    QSet<QString> removedShapeIds;
    bool shapesChanged = false;
    auto eraseShapes = [&](bool shading) {
        if (!m_eraserTargets.shapes || !anyShapeNear) {
            return;
        }
        if (shapes.isEmpty())
            shapes = m_doc.shapes();
        if (!shading && (m_eraserMode == EraserMode::Partial || trimToIntersections)) {
            QVector<ShapeItem> nextShapes;
            nextShapes.reserve(shapes.size());
            for (const auto& shape : shapes) {
                // La capa base de la diapositiva jamás se borra al dictar.
                if (shape.locked || shape.baseLayer || shape.kind == ShapeKind::ShadedRegion) {
                    nextShapes.append(shape);
                    continue;
                }
                const bool partialSupported = shape.kind == ShapeKind::Line
                    || shape.kind == ShapeKind::Polyline || shape.kind == ShapeKind::Triangle
                    || shape.kind == ShapeKind::Rectangle || shape.kind == ShapeKind::Circle
                    || shape.kind == ShapeKind::Ellipse || shape.kind == ShapeKind::Curve
                    || shape.kind == ShapeKind::Arc;
                if (partialSupported) {
                    if (const auto split =
                            eraseShapePartially(shape, shapes, worldPos, radius, trimToIntersections)) {
                        changed = true;
                        shapesChanged = true;
                        removedShapeIds.insert(shape.id);
                        nextShapes += *split;
                    } else {
                        nextShapes.append(shape);
                    }
                } else if (hitTestShape(shape, worldPos, radius)) {
                    changed = true;
                    shapesChanged = true;
                    removedShapeIds.insert(shape.id);
                } else {
                    nextShapes.append(shape);
                }
            }
            shapes = std::move(nextShapes);
            return;
        }
        QVector<ShapeItem> keptShapes;
        keptShapes.reserve(shapes.size());
        for (const auto& shape : shapes) {
            if (!shape.locked && !shape.baseLayer
                && (shape.kind == ShapeKind::ShadedRegion) == shading
                && hitTestShape(shape, worldPos, radius)) {
                changed = true;
                shapesChanged = true;
                removedShapeIds.insert(shape.id);
            } else {
                keptShapes.append(shape);
            }
        }
        shapes = std::move(keptShapes);
    };

    eraseShapes(false);

    QVector<TextItem> nextTexts;
    QSet<QString> removedTextIds;
    bool textsChanged = false;
    if (!m_doc.texts().isEmpty() && (m_eraserTargets.ink || !removedStrokeIds.isEmpty())) {
        nextTexts.reserve(m_doc.texts().size());
        for (const auto& item : m_doc.texts()) {
            if (!item.isCalcResult || item.locked || item.baseLayer) {
                nextTexts.append(item);
                continue;
            }
            bool remove = m_eraserTargets.ink && hitTestTextItem(item, worldPos, radius);
            if (!remove && !removedStrokeIds.isEmpty()) {
                for (const QString& sid : item.calcSourceStrokeIds) {
                    if (removedStrokeIds.contains(sid)) {
                        remove = true;
                        break;
                    }
                }
            }
            if (remove) {
                changed = true;
                textsChanged = true;
                removedTextIds.insert(item.id);
            } else {
                nextTexts.append(item);
            }
        }
    }

    if (!changed) {
        eraseShapes(true);
    }

    if (changed) {
        if (!removedShapeIds.isEmpty() && m_eraserMode == EraserMode::Stroke) {
            QVector<QPointF> erasedVertices;
            for (const ShapeItem& orig : m_doc.shapes()) {
                if (removedShapeIds.contains(orig.id) && !isAutoVertexAngle(orig)) {
                    if (orig.kind == ShapeKind::Rectangle && orig.vertices.size() == 2) {
                        const QRectF r = QRectF(orig.vertices[0], orig.vertices[1]).normalized();
                        erasedVertices << r.topLeft() << r.topRight() << r.bottomRight() << r.bottomLeft();
                    } else {
                        erasedVertices.append(orig.vertices);
                    }
                }
            }
            const double angleTol = 6.0 / std::max(0.25, m_doc.viewport().zoom);
            shapes.removeIf([&](const ShapeItem& s) {
                if (s.locked || s.baseLayer || !isAutoVertexAngle(s))
                    return false;
                for (const auto& att : s.attachments) {
                    if (removedShapeIds.contains(att.targetId))
                        return true;
                }
                if (!s.vertices.isEmpty()) {
                    for (const QPointF& v : erasedVertices) {
                        if (pointDistance(s.vertices.front(), v) <= angleTol)
                            return true;
                    }
                }
                return false;
            });
        }
        if (shapesChanged && (shapes.size() != m_doc.shapes().size() || !removedShapeIds.isEmpty())) {
            updateShapeLinks(shapes, m_doc.shapes(), {});
        }
        if (strokesChanged)
            m_doc.strokes() = std::move(nextStrokes);
        if (shapesChanged)
            m_doc.shapes() = std::move(shapes);
        if (textsChanged) {
            m_doc.texts() = std::move(nextTexts);
        }
        pruneSelections(removedStrokeIds, removedShapeIds, removedTextIds);
        m_erasedAnything = true;
        invalidateStaticCache();
    }
}

} // namespace finily
