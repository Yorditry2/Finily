#include "ui/CanvasWidget.h"
#include "ui/CanvasWidgetInternal.h"
#include "core/Utils.h"
#include "engine/GeometryEngine.h"
#include "engine/PageLayers.h"

#include <QPainter>

#include <algorithm>
#include <cmath>

namespace finily {

// ---------------- Capas por página ----------------

QVector<PageLayer> CanvasWidget::currentLayers() const {
    const auto& layers = m_doc.currentPage().layers;
    if (layers.isEmpty())
        return {PageLayer{QString(), tr("Capa 1"), true, false, 1.0}};
    return layers;
}

void CanvasWidget::ensureLayersMaterialized() {
    auto& page = m_doc.currentPage();
    if (!page.layers.isEmpty())
        return;
    page.layers.append(PageLayer{QStringLiteral("layer_0"), tr("Capa 1"), true, false, 1.0});
    page.activeLayerId = QStringLiteral("layer_0");
}

QString CanvasWidget::itemLayerKey(const QString& layerId) const {
    const auto& layers = m_doc.currentPage().layers;
    if (layers.isEmpty())
        return QString();
    if (!layerId.isEmpty()) {
        for (const auto& l : layers) {
            if (l.id == layerId)
                return layerId;
        }
    }
    return layers.first().id;
}

QString CanvasWidget::activeLayerId() const {
    const auto& page = m_doc.currentPage();
    if (page.layers.isEmpty())
        return QString();
    if (!page.activeLayerId.isEmpty()) {
        for (const auto& l : page.layers) {
            if (l.id == page.activeLayerId)
                return page.activeLayerId;
        }
    }
    return page.layers.first().id;
}

void CanvasWidget::setActiveLayer(const QString& layerId) {
    auto& page = m_doc.currentPage();
    if (page.layers.isEmpty())
        return;
    for (const auto& l : page.layers) {
        if (l.id == layerId) {
            if (page.activeLayerId != layerId) {
                page.activeLayerId = layerId;
                pruneSelectionForHiddenOrLockedLayers();
                invalidateStaticCache();
                emit stateChanged();
                update();
            }
            return;
        }
    }
}

bool CanvasWidget::isLayerVisible(const QString& layerId) const {
    const auto& layers = m_doc.currentPage().layers;
    if (layers.isEmpty())
        return true;
    const QString key = itemLayerKey(layerId);
    for (const auto& l : layers) {
        if (l.id == key)
            return l.visible;
    }
    return true;
}

bool CanvasWidget::isLayerEditable(const QString& layerId) const {
    const auto& layers = m_doc.currentPage().layers;
    if (layers.isEmpty())
        return true;
    const QString key = itemLayerKey(layerId);
    for (const auto& l : layers) {
        if (l.id == key)
            return l.visible && !l.locked && key == activeLayerId(); // solo se toca la capa elegida
    }
    return true;
}

double CanvasWidget::layerOpacity(const QString& layerId) const {
    const auto& layers = m_doc.currentPage().layers;
    if (layers.isEmpty())
        return 1.0;
    const QString key = itemLayerKey(layerId);
    for (const auto& l : layers) {
        if (l.id == key)
            return std::clamp(l.opacity, 0.05, 1.0);
    }
    return 1.0;
}

bool CanvasWidget::isActiveLayerEditable() const {
    return isLayerEditable(activeLayerId());
}

void CanvasWidget::pruneSelectionForHiddenOrLockedLayers() {
    if (!m_selectedShapeId.isEmpty()) {
        if (const auto* s = findShapeById(m_selectedShapeId); !s || !isLayerEditable(s->layerId))
            m_selectedShapeId.clear();
    }
    if (!m_selectedImageId.isEmpty()) {
        bool keep = false;
        for (const auto& img : m_doc.images()) {
            if (img.id == m_selectedImageId && isLayerEditable(img.layerId)) {
                keep = true;
                break;
            }
        }
        if (!keep)
            m_selectedImageId.clear();
    }
    if (!m_selectedTextId.isEmpty()) {
        bool keep = false;
        for (const auto& t : m_doc.texts()) {
            if (t.id == m_selectedTextId && isLayerEditable(t.layerId)) {
                keep = true;
                break;
            }
        }
        if (!keep)
            m_selectedTextId.clear();
    }
    m_selectedStrokeIds.removeIf([&](const QString& id) {
        for (const auto& st : m_doc.strokes())
            if (st.id == id)
                return !isLayerEditable(st.layerId);
        return true;
    });
    m_selectedShapeIds.removeIf([&](const QString& id) {
        for (const auto& sh : m_doc.shapes())
            if (sh.id == id)
                return !isLayerEditable(sh.layerId);
        return true;
    });
    m_selectedTextIds.removeIf([&](const QString& id) {
        for (const auto& t : m_doc.texts())
            if (t.id == id)
                return !isLayerEditable(t.layerId);
        return true;
    });
    m_selectedImageIds.removeIf([&](const QString& id) {
        for (const auto& img : m_doc.images())
            if (img.id == id)
                return !isLayerEditable(img.layerId);
        return true;
    });
    if (hasLassoSelection())
        m_lassoBounds = lassoSelectionBounds();
    else
        m_lassoBounds = QRectF();
}

QString CanvasWidget::addLayer(const QString& name) {
    pushUndoSnapshot(currentSnapshot());
    ensureLayersMaterialized();
    auto& page = m_doc.currentPage();
    PageLayer layer;
    layer.id = freshId();
    const QString cleaned = name.trimmed().left(48);
    layer.name = cleaned.isEmpty() ? tr("Capa %1").arg(page.layers.size() + 1) : cleaned;
    layer.visible = true;
    layer.locked = false;
    layer.opacity = 1.0;
    page.layers.append(layer);
    page.activeLayerId = layer.id;
    pruneSelectionForHiddenOrLockedLayers();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
    return layer.id;
}

bool CanvasWidget::removeLayer(const QString& layerId) {
    auto& page = m_doc.currentPage();
    if (page.layers.size() <= 1)
        return false;
    qsizetype idx = -1;
    for (qsizetype i = 0; i < page.layers.size(); ++i) {
        if (page.layers.at(i).id == layerId) {
            idx = i;
            break;
        }
    }
    if (idx < 0)
        return false;
    pushUndoSnapshot(currentSnapshot());
    const QString fallbackId = (idx == 0) ? page.layers.at(1).id : page.layers.first().id;
    // Remap orphaned items before deleting so only this layer's items disappear.
    for (auto& st : page.strokes)
        if (itemLayerKey(st.layerId) != layerId)
            st.layerId = itemLayerKey(st.layerId);
    for (auto& sh : page.shapes)
        if (itemLayerKey(sh.layerId) != layerId)
            sh.layerId = itemLayerKey(sh.layerId);
    for (auto& img : page.images)
        if (!img.isPdfPage && itemLayerKey(img.layerId) != layerId)
            img.layerId = itemLayerKey(img.layerId);
    for (auto& t : page.texts)
        if (itemLayerKey(t.layerId) != layerId)
            t.layerId = itemLayerKey(t.layerId);

    QVector<ShapeItem> removedShapes;
    const QVector<ShapeItem> shapesBefore = page.shapes;
    for (const auto& sh : shapesBefore) {
        if (itemLayerKey(sh.layerId) == layerId)
            removedShapes.append(sh);
    }
    page.strokes.removeIf([&](const Stroke& st) { return itemLayerKey(st.layerId) == layerId; });
    page.shapes.removeIf([&](const ShapeItem& sh) { return itemLayerKey(sh.layerId) == layerId; });
    page.images.removeIf([&](const ImageItem& img) { return !img.isPdfPage && itemLayerKey(img.layerId) == layerId; });
    page.texts.removeIf([&](const TextItem& t) { return itemLayerKey(t.layerId) == layerId; });
    if (!removedShapes.isEmpty()) {
        removeOrphanAngles(page.shapes, removedShapes, m_doc.viewport().zoom);
        updateShapeLinks(page.shapes, shapesBefore, {});
    }
    page.layers.removeAt(idx);
    if (page.activeLayerId == layerId)
        page.activeLayerId = (idx > 0 && idx - 1 < page.layers.size()) ? page.layers.at(idx - 1).id : fallbackId;
    pruneSelectionForHiddenOrLockedLayers();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
    return true;
}

bool CanvasWidget::renameLayer(const QString& layerId, const QString& name) {
    const QString cleaned = name.trimmed().left(48);
    if (cleaned.isEmpty())
        return false;
    auto& page = m_doc.currentPage();
    if (page.layers.isEmpty()) {
        if (!layerId.isEmpty())
            return false;
        pushUndoSnapshot(currentSnapshot());
        ensureLayersMaterialized();
        m_doc.currentPage().layers[0].name = cleaned;
        saveAutosave();
        emit stateChanged();
        return true;
    }
    const auto& layers = page.layers;
    qsizetype idx = -1;
    for (qsizetype i = 0; i < layers.size(); ++i) {
        if (layers.at(i).id == layerId) {
            idx = i;
            break;
        }
    }
    if (idx < 0 || layers.at(idx).name == cleaned)
        return false;
    pushUndoSnapshot(currentSnapshot());
    // Indexar después de pushUndoSnapshot para que Qt separe la copia COW antes de mutar.
    m_doc.currentPage().layers[idx].name = cleaned;
    saveAutosave();
    emit stateChanged();
    return true;
}

bool CanvasWidget::setLayerVisible(const QString& layerId, bool visible) {
    auto& page = m_doc.currentPage();
    if (page.layers.isEmpty()) {
        if (!layerId.isEmpty() || visible)
            return false;
        pushUndoSnapshot(currentSnapshot());
        ensureLayersMaterialized();
        m_doc.currentPage().layers[0].visible = false;
        pruneSelectionForHiddenOrLockedLayers();
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return true;
    }
    const auto& layers = page.layers;
    qsizetype idx = -1;
    for (qsizetype i = 0; i < layers.size(); ++i) {
        if (layers.at(i).id == layerId) {
            idx = i;
            break;
        }
    }
    if (idx < 0 || layers.at(idx).visible == visible)
        return false;
    pushUndoSnapshot(currentSnapshot());
    // Indexar después de pushUndoSnapshot para que Qt separe la copia COW antes de mutar.
    m_doc.currentPage().layers[idx].visible = visible;
    pruneSelectionForHiddenOrLockedLayers();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
    return true;
}

bool CanvasWidget::setLayerLocked(const QString& layerId, bool locked) {
    auto& page = m_doc.currentPage();
    if (page.layers.isEmpty()) {
        if (!layerId.isEmpty() || !locked)
            return false;
        pushUndoSnapshot(currentSnapshot());
        ensureLayersMaterialized();
        m_doc.currentPage().layers[0].locked = true;
        pruneSelectionForHiddenOrLockedLayers();
        invalidateStaticCache();
        saveAutosave();
        emit stateChanged();
        update();
        return true;
    }
    const auto& layers = page.layers;
    qsizetype idx = -1;
    for (qsizetype i = 0; i < layers.size(); ++i) {
        if (layers.at(i).id == layerId) {
            idx = i;
            break;
        }
    }
    if (idx < 0 || layers.at(idx).locked == locked)
        return false;
    pushUndoSnapshot(currentSnapshot());
    // Indexar después de pushUndoSnapshot para que Qt separe la copia COW antes de mutar.
    m_doc.currentPage().layers[idx].locked = locked;
    pruneSelectionForHiddenOrLockedLayers();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
    return true;
}

bool CanvasWidget::setLayerOpacity(const QString& layerId, double opacity, bool live) {
    const double clamped = std::clamp(opacity, 0.05, 1.0);
    auto& page = m_doc.currentPage();
    if (page.layers.isEmpty()) {
        if (!layerId.isEmpty())
            return false;
        if (std::abs(clamped - 1.0) < 1e-3 && (live || !m_styleBefore))
            return false;
        recordStyleStep(live);
        ensureLayersMaterialized();
        m_doc.currentPage().layers[0].opacity = clamped;
        invalidateStaticCache();
        if (!live) {
            m_doc.markDirty();
            saveAutosave();
        }
        announceStyle(live);
        update();
        return true;
    }
    const auto& layers = page.layers;
    qsizetype idx = -1;
    for (qsizetype i = 0; i < layers.size(); ++i) {
        if (layers.at(i).id == layerId) {
            idx = i;
            break;
        }
    }
    if (idx < 0 || (std::abs(layers.at(idx).opacity - clamped) < 1e-3 && (live || !m_styleBefore)))
        return false;
    recordStyleStep(live);
    // Indexar después de recordStyleStep para que Qt separe la copia COW antes de mutar.
    m_doc.currentPage().layers[idx].opacity = clamped;
    invalidateStaticCache();
    if (!live) {
        m_doc.markDirty();
        saveAutosave();
    }
    announceStyle(live);
    update();
    return true;
}

bool CanvasWidget::moveLayer(int fromIndex, int toIndex) {
    auto& page = m_doc.currentPage();
    const int n = int(page.layers.size());
    if (n <= 1 || fromIndex < 0 || fromIndex >= n || toIndex < 0 || toIndex >= n || fromIndex == toIndex)
        return false;
    pushUndoSnapshot(currentSnapshot());
    const QString oldBase = page.layers.first().id;
    // Materialize empty layerId onto oldBase before reordering so items stay in their layer.
    for (auto& st : page.strokes)
        if (st.layerId.isEmpty()) st.layerId = oldBase;
    for (auto& sh : page.shapes)
        if (sh.layerId.isEmpty()) sh.layerId = oldBase;
    for (auto& img : page.images)
        if (!img.isPdfPage && img.layerId.isEmpty()) img.layerId = oldBase;
    for (auto& t : page.texts)
        if (t.layerId.isEmpty()) t.layerId = oldBase;
    page.layers.move(fromIndex, toIndex);
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
    return true;
}

bool CanvasWidget::mergeLayerDown(const QString& layerId) {
    auto& page = m_doc.currentPage();
    if (page.layers.size() <= 1)
        return false;
    qsizetype idx = -1;
    for (qsizetype i = 0; i < page.layers.size(); ++i) {
        if (page.layers.at(i).id == layerId) {
            idx = i;
            break;
        }
    }
    if (idx <= 0)
        return false;
    pushUndoSnapshot(currentSnapshot());
    const QString belowId = page.layers.at(idx - 1).id;
    for (auto& st : page.strokes)
        if (itemLayerKey(st.layerId) == layerId) st.layerId = belowId;
    for (auto& sh : page.shapes)
        if (itemLayerKey(sh.layerId) == layerId) sh.layerId = belowId;
    for (auto& img : page.images)
        if (!img.isPdfPage && itemLayerKey(img.layerId) == layerId) img.layerId = belowId;
    for (auto& t : page.texts)
        if (itemLayerKey(t.layerId) == layerId) t.layerId = belowId;
    page.layers.removeAt(idx);
    if (page.activeLayerId == layerId)
        page.activeLayerId = belowId;
    pruneSelectionForHiddenOrLockedLayers();
    invalidateStaticCache();
    saveAutosave();
    emit stateChanged();
    update();
    return true;
}

// Tocar algo de otra capa no hace nada: se dice en cuál está.
void CanvasWidget::tellOtherLayer(const QPointF& world) {
    const auto& page = m_doc.currentPage();
    if (page.layers.size() < 2 || hasSelection())
        return;
    const QString id = itemUnder(world, [](int) { return true; }).id;
    if (id.isEmpty())
        return;
    QString owner;
    forEachItemLayer([&](const QString& item, const QString& layer) {
        if (item == id)
            owner = itemLayerKey(layer);
    });
    if (owner == activeLayerId())
        return;
    for (const auto& l : page.layers)
        if (l.id == owner && l.visible)
            emit toastRequested(tr("Eso está en «%1»").arg(l.name));
}

QPixmap CanvasWidget::layerThumb(const QString& layerId, const QSize& size, double dpr) const {
    QPixmap out(size * dpr);
    out.setDevicePixelRatio(dpr);
    out.fill(paperColor());
    const auto slices = pageSlices(m_doc.currentPage(), true);
    QRectF area = currentSheetWorldRect();
    if (!hasFiniteSheet() || area.isEmpty()) {
        area = {};
        for (const auto& slice : slices)
            area |= slice.bounds();
        area.adjust(-12.0, -12.0, 12.0, 12.0);
    }
    QPainter p(&out);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const double scale = std::min(size.width() / area.width(), size.height() / area.height());
    p.translate(size.width() / 2.0, size.height() / 2.0);
    p.scale(scale, scale);
    p.translate(-area.center());
    for (const auto& slice : slices)
        if (slice.id == layerId || slices.size() == 1)
            slice.draw(p, !isCurrentSheetDark());
    return out;
}

int CanvasWidget::layerItemCount(const QString& layerId) const {
    const auto& page = m_doc.currentPage();
    int count = 0;
    for (const auto& st : page.strokes)
        if (itemLayerKey(st.layerId) == layerId) ++count;
    for (const auto& sh : page.shapes)
        if (itemLayerKey(sh.layerId) == layerId) ++count;
    for (const auto& img : page.images)
        if (!img.isPdfPage && itemLayerKey(img.layerId) == layerId) ++count;
    for (const auto& t : page.texts)
        if (itemLayerKey(t.layerId) == layerId) ++count;
    return count;
}

} // namespace finily
